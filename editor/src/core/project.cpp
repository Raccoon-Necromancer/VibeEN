#include <rccfrg/editor/project.hpp>

#include <rccfrg/editor/database_documents.hpp>
#include <rccfrg/editor/event_documents.hpp>
#include <rccfrg/editor/history.hpp>
#include <rccfrg/editor/map_documents.hpp>
#include <rccfrg/editor/tilemap_documents.hpp>

#include <rccfrg/core/file.hpp>
#include <rccfrg/core/jobs.hpp>
#include <rccfrg/core/log.hpp>
#include <rccfrg/core/message.hpp>
#include <rccfrg/core/profiler.hpp>
#include <rccfrg/core/vfs.hpp>
#include <rccfrg/data/tilemap.hpp>
#include <rccfrg/gameplay/formula.hpp>
#include <rccfrg/script/expression_engine.hpp>

#include <algorithm>
#include <chrono>
#include <exception>
#include <filesystem>
#include <set>
#include <stdexcept>
#include <system_error>

namespace rccfrg::editor {

namespace {

std::span<const std::uint8_t> bytesOf(const std::string& text) {
    return {reinterpret_cast<const std::uint8_t*>(text.data()), text.size()};
}

// Документ, прочитанный с диска: карта старой версии — в версию 5 (доработка M13d, upgradeMapDocument); фанфары
// победы «Системы» — в джингл победы (M15a, upgradeSystemDocument).
void upgradeDocument(std::string_view path, JsonDocument& document) {
    if (path.starts_with(kMapsDir) && path != kMapIndexPath) {
        (void)upgradeMapDocument(document);
    } else if (path == "data/database/system.json") {
        (void)upgradeSystemDocument(document);
    }
}

// Время изменения и размер файла на диске (файл не читается); файла нет — nullopt и 0.
struct DiskStamp {
    std::optional<std::int64_t> modified;
    std::uintmax_t size = 0;
};

DiskStamp diskStamp(const std::string& fullPath) {
    DiskStamp stamp;
    stamp.modified = core::fileModifiedTime(fullPath);
    std::error_code ec;
    const std::uintmax_t size = std::filesystem::file_size(core::fsPath(fullPath), ec);
    stamp.size = ec ? 0 : size;
    return stamp;
}

} // namespace

data::LoadResult<std::unique_ptr<EditorProject>> EditorProject::open(const std::string& projectFile) {
    using Result = data::LoadResult<std::unique_ptr<EditorProject>>;
    if (!core::fileExists(projectFile)) {
        return Result::failure(data::fieldIssue(projectFile, {}, core::msg("check.noFile", "файла нет")));
    }
    std::unique_ptr<EditorProject> project(new EditorProject());
    project->m_projectFile = projectFile;
    const std::size_t slash = projectFile.find_last_of("/\\");
    project->m_projectFileName = slash == std::string::npos ? projectFile : projectFile.substr(slash + 1);
    // Схема project:// (шаг M12b) — папка этого проекта; пути документов — "project://…".
    project->mount();
    project->m_checkFile = "project://" + project->m_projectFileName;
    project->m_game.paths = data::ProjectPaths("project://");
    // Файл проекта — корень всего остального: без JSON в нём проект не открыть.
    std::string error;
    if (project->document(project->m_projectFileName, &error) == nullptr) {
        return Result::failure(std::move(error));
    }
    project->refresh();
    RCCFRG_LOG_INFO("editor", "Проект открыт: %s", projectFile.c_str());
    if (!project->m_issues.empty()) {
        RCCFRG_LOG_INFO("editor", "Ошибок в данных: %zu (панель «Проверка»)", project->m_issues.size());
    }
    return Result::success(std::move(project));
}

namespace {

data::DataIssue checkFormulas(const data::Database& database);

// Открытие в фоне: данные проекта после проверки и документы, которые сразу в памяти.
struct OpenedDocument {
    std::string path;
    JsonDocument document;
    std::shared_ptr<const std::string> text; // у файлов в виде карты — текст в стабильном виде (textOf), иначе nullptr
};
struct OpenedProject {
    gameplay::ProjectData data;
    std::vector<OpenedDocument> documents;
};

using ReadFile = std::pair<std::string, std::optional<core::Bytes>>;

} // namespace

core::Future<std::unique_ptr<EditorProject>> EditorProject::openAsync(const std::string& projectFile,
                                                                      const std::shared_ptr<OpenProgress>& progress) {
    using core::Future;
    using Result = std::unique_ptr<EditorProject>;
    if (!core::fileExists(projectFile)) {
        return Future<Result>::failure(
            data::fieldIssue(projectFile, {}, core::msg("check.noFile", "файла нет")).message);
    }
    // Проект — в главном потоке; фоновая работа берёт только копии путей.
    auto holder = std::make_shared<Result>(new EditorProject());
    EditorProject& project = **holder;
    project.m_projectFile = projectFile;
    const std::size_t slash = projectFile.find_last_of("/\\");
    project.m_projectFileName = slash == std::string::npos ? projectFile : projectFile.substr(slash + 1);
    project.mount();
    project.m_checkFile = "project://" + project.m_projectFileName;
    project.m_game.paths = data::ProjectPaths("project://");
    const auto began = std::chrono::steady_clock::now();

    // Список файлов: файл проекта, данные (data/…/*.json) и манифесты плагинов.
    return core::runInBackground([name = project.m_projectFileName] {
               std::vector<std::string> list{name};
               for (const std::string& file : core::listFiles("project://data/")) {
                   if (file.ends_with(".json")) {
                       list.push_back("data/" + file);
                   }
               }
               for (const std::string& entry : core::listDirectory("project://plugins/")) {
                   list.push_back("plugins/" + entry + "/plugin.json");
               }
               return list;
           })
        .then([progress](Future<std::vector<std::string>>& listed) {
            if (listed.failed()) {
                return Future<std::vector<ReadFile>>::failure(listed.error());
            }
            const std::vector<std::string> list = listed.take();
            progress->total = list.size();
            std::vector<Future<ReadFile>> reads;
            reads.reserve(list.size());
            for (const std::string& path : list) {
                // Предзагрузка: чтение, которое нужно сейчас (картинка окна), идёт раньше.
                reads.push_back(core::readFileAsync("project://" + path, core::ReadPriority::Prefetch)
                                    .then([progress, path](Future<core::Bytes>& read) {
                                        ++progress->read;
                                        return ReadFile{path, read.ok() ? std::optional(read.take()) : std::nullopt};
                                    }));
            }
            return core::whenAll(std::move(reads));
        })
        .then([checkFile = project.m_checkFile, name = project.m_projectFileName](Future<std::vector<ReadFile>>& done) {
            if (done.failed()) {
                return Future<OpenedProject>::failure(done.error());
            }
            auto files = std::make_shared<std::map<std::string, core::Bytes, std::less<>>>();
            for (ReadFile& file : done.get()) {
                if (file.second) {
                    files->emplace(std::move(file.first), std::move(*file.second));
                }
            }
            return core::runInBackground([files, checkFile, name] {
                // Файл проекта — корень всего остального: без JSON в нём проект не открыть.
                const auto projectBytes = files->find(name);
                if (projectBytes == files->end()) {
                    throw std::runtime_error(core::msg("data.readFailed", "{0}: не удалось прочитать файл", checkFile));
                }
                std::string parseError;
                if (!data::parseJsonDocument(projectBytes->second, parseError)) {
                    throw std::runtime_error(checkFile + ": " + parseError);
                }
                const data::ProjectPaths paths("project://");
                const gameplay::ProjectFiles source =
                    [files, paths](const std::string& path) -> std::optional<std::vector<std::uint8_t>> {
                    if (const auto it = files->find(path); it != files->end()) {
                        return it->second;
                    }
                    const std::string full = paths.resolve(path);
                    if (!core::fileExists(full)) {
                        return std::nullopt;
                    }
                    return core::readFile(full);
                };
                // Документ файла (JSON) и текст карты — окно карты разбирает его сразу (на главном потоке — 200 мс
                // у карты 256×256 в отладочной сборке).
                const auto parse = [](const std::string& path, const core::Bytes& bytes) {
                    std::optional<OpenedDocument> result;
                    std::string error;
                    if (std::optional<JsonDocument> document = data::parseJsonDocument(bytes, error)) {
                        upgradeDocument(path, *document);
                        std::shared_ptr<const std::string> text;
                        if (data::jsonStyleForPath(path) == data::JsonStyle::Map) {
                            text =
                                std::make_shared<const std::string>(data::writeJson(*document, data::JsonStyle::Map));
                        }
                        result = OpenedDocument{path, std::move(*document), std::move(text)};
                    }
                    return result;
                };
                // Документы: всё, кроме карт; из карт — дерево и стартовая (её окно карты покажет сразу). Всё, кроме
                // стартовой карты (её знает только проверка), разбирается параллельно с проверкой (M12d): задачи
                // по нескольку файлов на рабочих потоках.
                std::vector<std::pair<const std::string*, const core::Bytes*>> listed;
                for (const auto& [path, bytes] : *files) {
                    if (!path.starts_with(kMapsDir) || path == kMapIndexPath) {
                        listed.emplace_back(&path, &bytes);
                    }
                }
                std::vector<std::optional<OpenedDocument>> parsed(listed.size());
                const core::TaskHandle parsing = core::jobs().schedule([&] {
                    core::jobs().parallelFor(listed.size(), 4, [&](std::size_t begin, std::size_t end) {
                        for (std::size_t i = begin; i < end; ++i) {
                            parsed[i] = parse(*listed[i].first, *listed[i].second);
                        }
                    });
                });
                // Задача читает listed и parsed: дождаться её и при исключении проверки.
                struct WaitParsing {
                    const core::TaskHandle& task;
                    explicit WaitParsing(const core::TaskHandle& waited) : task(waited) {}
                    WaitParsing(const WaitParsing&) = delete;
                    WaitParsing& operator=(const WaitParsing&) = delete;
                    ~WaitParsing() { core::jobs().wait(task); } // ждущий разбирает файлы сам
                };
                OpenedProject opened;
                {
                    const WaitParsing waitParsing{parsing};
                    const core::ScopedTiming timing("project-check");
                    opened.data = gameplay::checkProject(checkFile, source, checkFormulas, nullptr);
                }
                opened.documents.reserve(parsed.size() + 1);
                for (std::optional<OpenedDocument>& document : parsed) {
                    if (document) {
                        opened.documents.push_back(std::move(*document));
                    }
                }
                const gameplay::GameData& game = opened.data.game;
                if (const data::MapIndexEntry* entry = game.maps.find(game.project.startMap); entry != nullptr) {
                    const std::string startMap = std::string(kMapsDir) + entry->file;
                    if (const auto it = files->find(startMap); it != files->end()) {
                        if (std::optional<OpenedDocument> document = parse(it->first, it->second)) {
                            opened.documents.push_back(std::move(*document));
                        }
                    }
                }
                return opened;
            });
        })
        .then([holder, began](Future<OpenedProject>& done) {
            if (done.failed()) {
                return Future<Result>::failure(done.error());
            }
            EditorProject& opened = **holder;
            OpenedProject result = done.take();
            for (OpenedDocument& document : result.documents) {
                File file;
                file.style = data::jsonStyleForPath(document.path);
                file.onDisk = true;
                file.document = std::move(document.document);
                file.revision = opened.m_nextRevision++;
                if (document.text) {
                    file.text = std::move(document.text);
                    file.textRevision = file.revision;
                }
                opened.m_files.insert_or_assign(document.path, std::move(file));
            }
            opened.applyCheck(
                CheckResult{std::move(result.data), opened.m_editCount, opened.databaseRevision(), nullptr});
            if (core::timingLog()) {
                core::logTiming(
                    "project-open",
                    std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - began).count());
            }
            RCCFRG_LOG_INFO("editor", "Проект открыт: %s", opened.m_projectFile.c_str());
            if (!opened.m_issues.empty()) {
                RCCFRG_LOG_INFO("editor", "Ошибок в данных: %zu (панель «Проверка»)", opened.m_issues.size());
            }
            return Future<Result>::resolved(std::move(*holder));
        });
}

void EditorProject::mount() const {
    const std::size_t slash = m_projectFile.find_last_of("/\\");
    core::mountDirectory(core::kProjectScheme, slash == std::string::npos ? "." : m_projectFile.substr(0, slash + 1));
}

EditorProject::~EditorProject() {
    if (m_pendingCheck) {
        core::jobs().wait(m_pendingCheck->task); // задача читает m_game
    }
}

namespace {

// Формулы навыков — выражения JavaScript: их компилирует модуль script, как при загрузке игры. Свой движок на
// каждую проверку — и в фоновом потоке тоже.
data::DataIssue checkFormulas(const data::Database& database) {
    std::vector<std::string> keys;
    keys.reserve(database.system.battle.params.size());
    for (const data::FormulaParam& param : database.system.battle.params) {
        keys.push_back(param.key);
    }
    script::ExpressionEngine engine(std::move(keys));
    return gameplay::compileDatabaseFormulas(engine, database, "data/database/skills.json");
}

} // namespace

void EditorProject::refresh() {
    if (m_pendingCheck) {
        core::jobs().wait(m_pendingCheck->task); // её снимок старше: итог не нужен
        m_pendingCheck.reset();
    }
    const core::ScopedTiming timing("project-check");
    CheckResult result{gameplay::checkProject(m_checkFile, files(), checkFormulas, &m_game), m_editCount,
                       databaseRevision(), nullptr};
    applyCheck(std::move(result));
}

bool EditorProject::startCheck() {
    if (m_pendingCheck) {
        return false;
    }
    // Задача читает m_game (прошлые данные), пока главный поток только читает его же: меняется он в applyCheck,
    // после задачи.
    std::shared_ptr<SnapshotTexts> texts;
    gameplay::ProjectFiles files = snapshotFiles(true, &texts);
    auto result = std::make_shared<std::optional<CheckResult>>();
    core::TaskHandle task = core::jobs().schedule(
        [result, projectFile = m_checkFile, files = std::move(files), texts = std::move(texts), previous = &m_game,
         edit = m_editCount, database = databaseRevision()] {
            const core::ScopedTiming timing("project-check");
            *result =
                CheckResult{gameplay::checkProject(projectFile, files, checkFormulas, previous), edit, database, texts};
        },
        {}, core::JobPriority::Background);
    m_pendingCheck = PendingCheck{std::move(task), std::move(result)};
    return true;
}

bool EditorProject::finishCheck() {
    if (!m_pendingCheck || !m_pendingCheck->task.done()) {
        return false;
    }
    std::shared_ptr<std::optional<CheckResult>> result = std::move(m_pendingCheck->result);
    m_pendingCheck.reset();
    if (!*result) {
        return false; // задачу отбросила остановка планировщика (выход)
    }
    applyCheck(std::move(**result));
    return true;
}

void EditorProject::applyCheck(CheckResult result) {
    // Тексты, которые записала проверка, — в кэш, если документ с тех пор не менялся.
    if (result.texts != nullptr) {
        for (const auto& [path, entry] : *result.texts) {
            const auto it = m_files.find(path);
            if (entry.revision != 0 && entry.text != nullptr && it != m_files.end() && it->second.document &&
                it->second.revision == entry.revision && it->second.textRevision != entry.revision) {
                it->second.text = entry.text;
                it->second.textRevision = entry.revision;
            }
        }
    }
    m_game = std::move(result.data.game);
    m_issues = std::move(result.data.issues);
    m_warnings = std::move(result.data.warnings);
    m_checkedEdit = result.edit;
    ++m_checkCount;
    if (m_databaseCheck == 0 || result.database != m_checkedDatabase) {
        m_databaseCheck = m_checkCount;
        m_checkedDatabase = std::move(result.database);
    }
}

EditorProject::DatabaseRevision EditorProject::databaseRevision() const {
    DatabaseRevision revision;
    for (auto it = m_files.lower_bound(kDatabaseDir); it != m_files.end() && it->first.starts_with(kDatabaseDir);
         ++it) {
        revision.emplace_back(it->first, it->second.revision);
    }
    return revision;
}

std::shared_ptr<const std::string> EditorProject::textOf(File& file) {
    if (!file.document) {
        return nullptr;
    }
    if (!file.text || file.textRevision != file.revision) {
        file.text = std::make_shared<const std::string>(data::writeJson(*file.document, file.style));
        file.textRevision = file.revision;
    }
    return file.text;
}

EditorProject::File* EditorProject::load(std::string_view path, std::string* error) {
    if (const auto it = m_files.find(path); it != m_files.end()) {
        return &it->second;
    }
    File file;
    file.style = data::jsonStyleForPath(path);
    const std::string fullPath = paths().resolve(path);
    // Файл с ошибкой JSON в памяти не остаётся. Пока он тот же (время изменения и размер), он не открывается, не
    // читается и не разбирается заново — ошибка та же: раньше большая карта с ошибкой читалась и разбиралась при
    // каждом обращении, а панели обращаются к ней каждый кадр.
    const DiskStamp disk = diskStamp(fullPath);
    if (const auto failed = m_failures.find(path); failed != m_failures.end()) {
        if (disk.modified && failed->second.modified == disk.modified && failed->second.size == disk.size) {
            if (error != nullptr) {
                *error = failed->second.error;
            }
            return nullptr;
        }
        m_failures.erase(failed);
    }
    if (core::fileExists(fullPath)) {
        file.onDisk = true;
        const std::optional<std::vector<std::uint8_t>> bytes = core::readFile(fullPath);
        if (!bytes) {
            // Не запоминается: право на чтение могли вернуть, не меняя файла.
            if (error != nullptr) {
                *error = core::msg("data.readFailed", "{0}: не удалось прочитать файл", fullPath);
            }
            return nullptr;
        }
        std::string parseError;
        file.document = data::parseJsonDocument(*bytes, parseError);
        if (file.document) {
            upgradeDocument(path, *file.document);
        }
        if (!file.document) {
            std::string message = fullPath + ": " + parseError;
            if (error != nullptr) {
                *error = message;
            }
            if (disk.modified) {
                m_failures.insert_or_assign(std::string(path), Failure{disk.modified, disk.size, std::move(message)});
            }
            return nullptr;
        }
    }
    file.revision = m_nextRevision++;
    return &m_files.emplace(std::string(path), std::move(file)).first->second;
}

void EditorProject::forgetFailure(std::string_view path) {
    if (const auto it = m_failures.find(path); it != m_failures.end()) {
        m_failures.erase(it);
    }
}

const JsonDocument* EditorProject::document(std::string_view path, std::string* error) {
    File* file = load(path, error);
    if (file == nullptr) {
        return nullptr;
    }
    if (!file->document && error != nullptr) {
        if (file->bytes) {
            std::string parseError;
            (void)data::parseJsonDocument(bytesOf(*file->bytes), parseError);
            *error = paths().resolve(path) + ": " + parseError;
        } else {
            *error = core::msg("editor.noFile", "{0}: файла нет", std::string(path));
        }
    }
    return file->document ? &*file->document : nullptr;
}

bool EditorProject::broken(std::string_view path) {
    const File* file = load(path, nullptr);
    if (file == nullptr) {
        // Ошибка JSON (запомненная — файл есть) или файл не читается.
        return m_failures.contains(path) || core::fileExists(paths().resolve(path));
    }
    return file->bytes.has_value();
}

std::optional<std::string> EditorProject::brokenBytes(std::string_view path) {
    if (const File* file = load(path, nullptr)) {
        return file->bytes;
    }
    const std::optional<std::vector<std::uint8_t>> bytes = core::readFile(paths().resolve(path));
    if (!bytes) {
        return std::nullopt;
    }
    return std::string(bytes->begin(), bytes->end());
}

void EditorProject::restoreBytes(std::string_view path, std::string bytes) {
    forgetFailure(path);
    const std::string fullPath = paths().resolve(path);
    const bool onDisk = core::fileExists(fullPath);
    const std::optional<std::vector<std::uint8_t>> current = onDisk ? core::readFile(fullPath) : std::nullopt;
    const auto it = m_files.find(path);
    if (current && std::string(current->begin(), current->end()) == bytes) {
        // На диске — эти же байты: файл читается с диска, как любой файл с ошибкой JSON.
        if (it != m_files.end()) {
            m_files.erase(it);
            ++m_nextRevision;
            ++m_editCount;
        }
        return;
    }
    File& file = it != m_files.end() ? it->second : m_files.emplace(std::string(path), File{}).first->second;
    file.style = data::jsonStyleForPath(path);
    file.document.reset();
    file.bytes = std::move(bytes);
    file.onDisk = onDisk;
    file.dirty = true;
    file.revision = m_nextRevision++;
    ++m_editCount;
}

JsonDocument* EditorProject::edit(std::string_view path) {
    File* file = load(path, nullptr);
    if (file == nullptr || !file->document) {
        return nullptr;
    }
    file->dirty = true;
    file->revision = m_nextRevision++;
    ++m_editCount;
    return &*file->document;
}

void EditorProject::setDocument(std::string_view path, std::optional<JsonDocument> document) {
    // Запомненная ошибка JSON забывается после load(): с ней load() не читает и не разбирает файл заново (раньше
    // она забывалась до load(), и файл с ошибкой читался, разбирался и запоминался снова — ради замены целиком).
    File* file = load(path, nullptr);
    if (file == nullptr) {
        // Файл на диске не разбирается (или не читается) — заменяем его содержимое целиком. Путь теперь в
        // памяти: запомненная ошибка больше не нужна.
        File replacement;
        replacement.style = data::jsonStyleForPath(path);
        replacement.onDisk = core::fileExists(paths().resolve(path));
        file = &m_files.insert_or_assign(std::string(path), std::move(replacement)).first->second;
        forgetFailure(path);
    }
    file->document = std::move(document);
    file->bytes.reset();
    file->dirty = true;
    file->revision = m_nextRevision++;
    ++m_editCount;
}

bool EditorProject::exists(std::string_view path) {
    return document(path) != nullptr || broken(path);
}

bool EditorProject::unsaved(std::string_view path) const {
    const auto it = m_files.find(path);
    return it != m_files.end() && it->second.dirty && (it->second.document || it->second.bytes);
}

bool EditorProject::createDocument(std::string_view path, JsonDocument document, std::string& error) {
    if (broken(path)) {
        error = core::msg("editor.unparsed", "{0} не разбирается — исправьте его (панель «Проверка» → файл)",
                          std::string(path));
        return false;
    }
    if (this->document(path) != nullptr) {
        error = core::msg("editor.fileExists", "{0}: файл уже есть", std::string(path));
        return false;
    }
    setDocument(path, std::move(document));
    return true;
}

std::optional<JsonDocument> EditorProject::snapshot(std::string_view path) {
    File* file = load(path, nullptr);
    if (file == nullptr) {
        return std::nullopt;
    }
    const auto spare =
        std::find_if(m_spareCopies.begin(), m_spareCopies.end(), [&](const auto& copy) { return copy.first == path; });
    if (spare != m_spareCopies.end()) {
        std::optional<JsonDocument> copy(std::move(spare->second));
        m_spareCopies.erase(spare);
        // Документ после шага меняли и без истории (отмена, перечитывание с диска) — запас устарел.
        if (file->document && identicalJson(*copy, *file->document)) {
            return copy;
        }
    }
    return file->document;
}

void EditorProject::keepSpareCopies(std::vector<std::pair<std::string, JsonDocument>> copies) {
    m_spareCopies = std::move(copies);
}

std::uint64_t EditorProject::revision(std::string_view path) const {
    if (const auto it = m_files.find(path); it != m_files.end()) {
        return it->second.revision;
    }
    const auto moved = m_moveRevisions.find(path);
    return moved == m_moveRevisions.end() ? 0 : moved->second;
}

FileStamp EditorProject::stamp(std::string_view path) const {
    FileStamp stamp;
    stamp.revision = revision(path);
    if (!m_files.contains(path)) {
        const DiskStamp disk = diskStamp(paths().resolve(path));
        stamp.modified = disk.modified;
        stamp.size = disk.size;
    }
    return stamp;
}

std::optional<std::string> EditorProject::jsonText(std::string_view path, bool& parsed) {
    parsed = false;
    if (const JsonDocument* document = this->document(path)) {
        parsed = true;
        return data::writeJson(*document, data::jsonStyleForPath(path));
    }
    return brokenBytes(path);
}

gameplay::ProjectFiles EditorProject::files() {
    return snapshotFiles(false, nullptr);
}

gameplay::ProjectFiles EditorProject::snapshotFiles(bool deferText, std::shared_ptr<SnapshotTexts>* texts) {
    // Снимок: тексты документов (общие с кэшем — не копии), байты файлов с ошибкой JSON, nullptr — файла нет
    // (удалён в редакторе). Чего в памяти нет — читается с диска.
    auto snapshot = std::make_shared<SnapshotTexts>();
    for (auto& [path, file] : m_files) {
        SnapshotText entry;
        if (file.bytes) {
            entry.text = std::make_shared<const std::string>(*file.bytes);
        } else if (file.document && deferText && (!file.text || file.textRevision != file.revision)) {
            entry.document = std::make_shared<const JsonDocument>(*file.document);
            entry.style = file.style;
            entry.revision = file.revision;
        } else {
            entry.text = textOf(file);
        }
        snapshot->emplace(path, std::move(entry));
    }
    if (texts != nullptr) {
        *texts = snapshot;
    }
    // Снимок читает один поток (проверка — у себя): текст из копии документа пишется при первом чтении.
    return [snapshot, paths = paths()](const std::string& path) -> std::optional<std::vector<std::uint8_t>> {
        if (const auto it = snapshot->find(path); it != snapshot->end()) {
            SnapshotText& entry = it->second;
            if (entry.text == nullptr && entry.document != nullptr) {
                entry.text = std::make_shared<const std::string>(data::writeJson(*entry.document, entry.style));
                entry.document.reset();
            }
            if (entry.text == nullptr) {
                return std::nullopt;
            }
            return std::vector<std::uint8_t>(entry.text->begin(), entry.text->end());
        }
        const std::string full = paths.resolve(path);
        if (!core::fileExists(full)) {
            return std::nullopt;
        }
        return core::readFile(full);
    };
}

bool EditorProject::dirty() const {
    for (const auto& [path, file] : m_files) {
        if (file.dirty) {
            return true;
        }
    }
    return false;
}

std::vector<std::string> EditorProject::dirtyFiles() const {
    std::vector<std::string> result;
    for (const auto& [path, file] : m_files) {
        if (file.dirty) {
            result.push_back(path);
        }
    }
    return result;
}

bool EditorProject::saveFiles(const std::vector<std::string>& paths, std::string& error) {
    for (const std::string& path : paths) {
        const auto it = m_files.find(path);
        if (it == m_files.end() || !it->second.dirty) {
            continue;
        }
        File& file = it->second;
        const std::string fullPath = this->paths().resolve(path);
        forgetFailure(path);
        if (file.document || file.bytes) {
            // Файл, который не разбирается как JSON (вернула отмена), — его байты как есть.
            const std::shared_ptr<const std::string> text = file.document ? textOf(file) : nullptr;
            const std::string& bytes = text != nullptr ? *text : *file.bytes;
            const std::string dir = core::parentPath(fullPath);
            if ((!dir.empty() && !core::createDirectories(dir)) || !core::writeFileAtomic(fullPath, bytesOf(bytes))) {
                error = core::msg("editor.writeFailed", "{0}: не удалось записать файл", fullPath);
                return false;
            }
            file.onDisk = true;
        } else if (file.onDisk) {
            if (!core::removeFile(fullPath)) {
                error = core::msg("editor.deleteFailed", "{0}: не удалось удалить файл", fullPath);
                return false;
            }
            file.onDisk = false;
        }
        file.dirty = false;
    }
    return true;
}

bool EditorProject::save(std::string& error) {
    const core::ScopedTiming timing("project-save");
    int written = 0;
    int removed = 0;
    for (auto& [path, file] : m_files) {
        if (!file.dirty) {
            continue;
        }
        const std::string fullPath = paths().resolve(path);
        forgetFailure(path);
        if (file.document || file.bytes) {
            // Файл, который не разбирается как JSON (вернула отмена), — его байты как есть.
            const std::shared_ptr<const std::string> text = file.document ? textOf(file) : nullptr;
            const std::string& bytes = text != nullptr ? *text : *file.bytes;
            const std::string dir = core::parentPath(fullPath);
            if ((!dir.empty() && !core::createDirectories(dir)) || !core::writeFileAtomic(fullPath, bytesOf(bytes))) {
                error = core::msg("editor.writeFailed", "{0}: не удалось записать файл", fullPath);
                return false;
            }
            file.onDisk = true;
            ++written;
        } else if (file.onDisk) {
            if (!core::removeFile(fullPath)) {
                error = core::msg("editor.deleteFailed", "{0}: не удалось удалить файл", fullPath);
                return false;
            }
            file.onDisk = false;
            ++removed;
        }
        file.dirty = false;
    }
    RCCFRG_LOG_INFO("editor", "Сохранено: файлов записано %d, удалено %d", written, removed);
    // Запись документов не меняет: проверка — только если их правили после последней (или она ещё идёт). Раньше
    // проверка шла всегда, и большой проект замирал при каждом сохранении (M7b).
    if (m_checkedEdit != m_editCount || m_pendingCheck) {
        refresh();
    }
    return true;
}

std::vector<std::string> EditorProject::jsonFiles() {
    std::set<std::string> files;
    const std::filesystem::path root =
        paths().root().empty() ? std::filesystem::path(".") : core::fsPath(paths().root());
    std::error_code ec;
    for (auto it = std::filesystem::recursive_directory_iterator(
             root, std::filesystem::directory_options::skip_permission_denied, ec);
         !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
        const std::filesystem::path& path = it->path();
        const std::string extension = core::utf8Path(path.extension());
        if (!it->is_regular_file() || (extension != ".json" && extension != ".rccfrg")) {
            continue;
        }
        // Путь — по месту файла в проекте: std::filesystem::relative раскрывает ссылки (symlink), и файл-ссылка
        // на JSON вне проекта получал путь «../…» и выпадал из списка.
        const std::string relative = core::utf8Path(path.lexically_relative(root));
        if (!relative.starts_with(".")) {
            files.insert(relative);
        }
    }
    // Файлы в памяти: созданные — добавить, удалённые — убрать.
    for (const auto& [path, file] : m_files) {
        if (file.document || file.bytes) {
            files.insert(path);
        } else {
            files.erase(path);
        }
    }
    return {files.begin(), files.end()};
}

void EditorProject::forgetClean(std::string_view prefix) {
    for (auto it = m_files.begin(); it != m_files.end();) {
        if (!it->second.dirty && it->first.starts_with(prefix)) {
            it = m_files.erase(it);
        } else {
            ++it;
        }
    }
    // Запомненные ошибки JSON — тоже: файл изменили вне редактора, а время изменения у него могло остаться тем же.
    std::erase_if(m_failures, [&](const auto& failure) { return failure.first.starts_with(prefix); });
}

bool EditorProject::moveFile(std::string_view from, std::string_view to, std::string& error) {
    const std::string fromPath = paths().resolve(from);
    const std::string toPath = paths().resolve(to);
    const auto unsaved = [](const File& file) { return file.dirty && (file.document || file.bytes); };
    // Файла на диске нет, но он есть в памяти — несохранённые документ или байты (отмена шага после
    // сохранения, которое удалило файл): переносится только запись в памяти.
    const auto source = m_files.find(from);
    const bool onDisk = core::fileExists(fromPath);
    if (!onDisk && (source == m_files.end() || !unsaved(source->second))) {
        error = core::msg("editor.moveNoFile", "{0}: файла нет — перенести в {1} нельзя", std::string(from),
                          std::string(to));
        return false;
    }
    const auto target = m_files.find(to);
    if (core::fileExists(toPath) || (target != m_files.end() && unsaved(target->second))) {
        error = core::msg("editor.fileExists", "{0}: файл уже есть", std::string(to));
        return false;
    }
    if (onDisk) {
        const std::string dir = core::parentPath(toPath);
        if (!dir.empty() && !core::createDirectories(dir)) {
            error = core::msg("editor.mkdirFailed", "{0}: не удалось создать папку", dir);
            return false;
        }
        std::error_code ec;
        std::filesystem::rename(core::fsPath(fromPath), core::fsPath(toPath), ec);
        if (ec) {
            error = std::string(from) + " → " + std::string(to) + ": " + ec.message();
            return false;
        }
    }
    // Несохранённые правки (и удаление) относятся к файлу, а не к пути: документ — под новый путь.
    // Неизменённые забываются с обеих сторон: под старым путём файла больше нет, а под новым могло быть
    // запомнено «файла нет».
    std::optional<File> moved;
    if (source != m_files.end()) {
        if (source->second.dirty) {
            moved = std::move(source->second);
        }
        m_files.erase(source);
    }
    if (const auto it = m_files.find(to); it != m_files.end()) {
        m_files.erase(it);
    }
    // Номер правки меняется под обоими путями и без записи в памяти (файл с ошибкой JSON): окно «JSON
    // файла» видит, что файл ушёл или пришёл.
    const std::uint64_t moveRevision = m_nextRevision++;
    m_moveRevisions.insert_or_assign(std::string(from), moveRevision);
    m_moveRevisions.insert_or_assign(std::string(to), moveRevision);
    forgetFailure(from);
    forgetFailure(to);
    if (moved) {
        moved->style = data::jsonStyleForPath(to);
        moved->onDisk = onDisk;
        moved->revision = m_nextRevision++;
        m_files.emplace(std::string(to), std::move(*moved));
    }
    ++m_editCount;
    return true;
}

void EditorProject::markAllDirty() {
    for (const std::string& path : jsonFiles()) {
        if (edit(path) == nullptr) {
            RCCFRG_LOG_WARN("editor", "%s: не JSON, пропускаем", path.c_str());
        }
    }
}

std::map<std::string, int, std::less<>> EditorProject::stringKeyUses() {
    std::map<std::string, int, std::less<>> uses;
    for (const std::string& path : jsonFiles()) {
        if (path.starts_with("data/strings/")) {
            continue;
        }
        if (const JsonDocument* document = this->document(path)) {
            countStringKeys(*document, uses);
        }
    }
    return uses;
}

data::MapIndex EditorProject::mapIndex() {
    const JsonDocument* index = document(kMapIndexPath);
    if (index == nullptr) {
        return {};
    }
    const std::string text = data::writeJson(*index, data::JsonStyle::Compact);
    data::LoadResult<data::MapIndex> parsed = data::parseMapIndex(bytesOf(text), kMapIndexPath);
    return parsed ? std::move(*parsed.value) : data::MapIndex{};
}

std::string EditorProject::mapPath(std::string_view mapId) {
    const data::MapIndex index = mapIndex();
    const data::MapIndexEntry* entry = index.find(mapId);
    return entry == nullptr ? std::string() : std::string(kMapsDir) + entry->file;
}

data::LoadResult<data::MapDef> EditorProject::parseMap(std::string_view mapId) {
    using Result = data::LoadResult<data::MapDef>;
    const std::string path = mapPath(mapId);
    if (path.empty()) {
        return Result::failure(core::msg("editor.noMapInTree", "Карты \"{0}\" нет в дереве карт", mapId));
    }
    std::string error;
    const JsonDocument* map = document(path, &error);
    if (map == nullptr) {
        return Result::failure(error);
    }
    // Текст — из кэша, если файл пишется в виде карты (так у файлов карт).
    std::shared_ptr<const std::string> text;
    if (const auto it = m_files.find(path); it != m_files.end() && it->second.style == data::JsonStyle::Map) {
        text = textOf(it->second);
    } else {
        text = std::make_shared<const std::string>(data::writeJson(*map, data::JsonStyle::Map));
    }
    return checkMapTiles(data::parseMap(bytesOf(*text), path, &m_game.database), path);
}

core::Future<EditorProject::ParsedMap> EditorProject::parseMapAsync(std::string_view mapId) {
    using core::Future;
    using Result = data::LoadResult<data::MapDef>;
    const std::string path = mapPath(mapId);
    const auto now = [&] {
        Result map = parseMap(mapId);
        return Future<ParsedMap>::resolved(ParsedMap{std::move(map), mapParseKey(path)});
    };
    if (path.empty() || m_failures.contains(path)) {
        return now();
    }
    // Ключ — на момент запроса: правка карты, тайлмапов или базы данных за время разбора его сменит, и окно карты
    // разберёт её заново.
    const MapParseKey key = mapParseKey(path);
    auto database = std::make_shared<const data::Database>(m_game.database);
    std::string id(mapId);
    if (const auto it = m_files.find(path); it != m_files.end()) {
        if (!it->second.document) {
            return now();
        }
        // Текст — из кэша, если файл пишется в виде карты (так у файлов карт), как у parseMap. Устаревший пишется в
        // фоне из копии документа (текст карты 256×256 — 25 мс главного потока, копия — 5, M7b) и возвращается в кэш.
        File& file = it->second;
        const bool mapStyle = file.style == data::JsonStyle::Map;
        std::shared_ptr<const std::string> text =
            mapStyle && file.text && file.textRevision == file.revision ? file.text : nullptr;
        std::shared_ptr<const JsonDocument> copy =
            text ? nullptr : std::make_shared<const JsonDocument>(*file.document);
        struct Parsed {
            std::shared_ptr<const std::string> text;
            Result map;
        };
        return core::runInBackground([text, copy, path, database] {
                   Parsed parsed{text, {}};
                   if (!parsed.text) {
                       parsed.text = std::make_shared<const std::string>(data::writeJson(*copy, data::JsonStyle::Map));
                   }
                   parsed.map = data::parseMap(bytesOf(*parsed.text), path, database.get());
                   return parsed;
               })
            .then([this, path, key, mapStyle, revision = file.revision](Future<Parsed>& done) {
                if (done.failed()) {
                    return ParsedMap{Result::failure(done.error()), key};
                }
                Parsed& parsed = done.get();
                if (const auto cached = m_files.find(path); mapStyle && cached != m_files.end() &&
                                                            cached->second.revision == revision &&
                                                            cached->second.textRevision != revision) {
                    cached->second.text = parsed.text;
                    cached->second.textRevision = revision;
                }
                return ParsedMap{checkMapTiles(std::move(parsed.map), path), key};
            });
    }
    if (!core::fileExists(paths().resolve(path))) {
        return now();
    }
    struct Loaded {
        std::optional<JsonDocument> document;
        Result map;
    };
    return core::readFileAsync(paths().resolve(path))
        .then([path, database](Future<core::Bytes>& read) {
            if (read.failed()) {
                return Future<Loaded>::failure(read.error());
            }
            return core::runInBackground([path, database, bytes = read.take()] {
                Loaded loaded;
                std::string error;
                loaded.document = data::parseJsonDocument(bytes, error);
                if (loaded.document) {
                    upgradeDocument(path, *loaded.document); // разбор движка переводит коды сам
                    loaded.map = data::parseMap(bytes, path, database.get());
                }
                return loaded;
            });
        })
        .then([this, id, path, key](Future<Loaded>& done) {
            // Не прочиталась, не JSON или документ за это время уже в памяти (его могли и править) — как parseMap: он
            // запомнит ошибку JSON, как load, а документ в памяти разберёт заново.
            if (done.failed() || !done.get().document || m_files.contains(path)) {
                Result map = parseMap(id);
                return ParsedMap{std::move(map), mapParseKey(path)};
            }
            Loaded& loaded = done.get();
            File file;
            file.style = data::jsonStyleForPath(path);
            file.onDisk = true;
            file.document = std::move(loaded.document);
            file.revision = m_nextRevision++;
            m_files.emplace(path, std::move(file));
            MapParseKey parsedKey = key;
            parsedKey.file = stamp(path); // документ теперь в памяти: номер правки вместо времени изменения файла
            return ParsedMap{checkMapTiles(std::move(loaded.map), path), parsedKey};
        });
}

data::LoadResult<data::MapDef> EditorProject::checkMapTiles(data::LoadResult<data::MapDef> parsed,
                                                            const std::string& path) {
    if (!parsed) {
        return parsed;
    }
    if (std::string tilesError = data::validateMapTiles(*parsed.value, tilemaps()); !tilesError.empty()) {
        return data::LoadResult<data::MapDef>::failure(data::fieldIssue(path, {}, tilesError));
    }
    return parsed;
}

MapParseKey EditorProject::mapParseKey(std::string_view path) const {
    return {stamp(path), tilemapsRevision(), m_databaseCheck};
}

std::uint64_t EditorProject::tilemapsRevision() const {
    std::uint64_t latest = 0;
    for (auto it = m_files.lower_bound(kTilemapsDir); it != m_files.end() && it->first.starts_with(kTilemapsDir);
         ++it) {
        latest = std::max(latest, it->second.revision);
    }
    for (auto it = m_moveRevisions.lower_bound(kTilemapsDir);
         it != m_moveRevisions.end() && it->first.starts_with(kTilemapsDir); ++it) {
        latest = std::max(latest, it->second);
    }
    return latest;
}

const data::TilemapDatabase& EditorProject::tilemaps() {
    // Перечитать список (index.json читается в документ, если ещё не), затем — номер правки всех файлов.
    const std::vector<std::string> ids = tilemapIds(*this);
    for (const std::string& id : ids) {
        (void)document(tilemapPath(id));
    }
    const std::uint64_t current = tilemapsRevision() + 1; // 0 — ещё не разбирались
    if (current == m_tilemapsRevision) {
        return m_tilemaps;
    }
    if (m_tilemapsRevision == 0) {
        m_tilemaps = m_game.tilemaps;
    }
    m_tilemapsRevision = current;
    data::TilemapDatabase parsed;
    for (const std::string& id : ids) {
        const std::string path = tilemapPath(id);
        const JsonDocument* file = document(path);
        std::optional<data::TilemapDef> tilemap = file == nullptr ? std::nullopt : tilemapOf(*file);
        if (tilemap && tilemap->id == id) {
            parsed.tilemaps.push_back(std::move(*tilemap));
        } else if (const data::TilemapDef* previous = m_tilemaps.find(id)) {
            parsed.tilemaps.push_back(*previous);
        }
    }
    m_tilemaps = std::move(parsed);
    return m_tilemaps;
}

std::string EditorProject::stringsPath() const {
    return "data/strings/" + m_game.project.language + ".json";
}

std::string EditorProject::text(std::string_view keyOrText) {
    if (!keyOrText.starts_with(data::kStringKeyPrefix)) {
        return std::string(keyOrText);
    }
    const std::string key(keyOrText.substr(data::kStringKeyPrefix.size()));
    if (const JsonDocument* strings = document(stringsPath()); strings != nullptr && strings->contains("strings")) {
        const JsonDocument& table = (*strings)["strings"];
        if (const auto it = table.find(key); it != table.end() && it->is_string()) {
            return it->get<std::string>();
        }
    }
    return std::string(keyOrText);
}

std::string EditorProject::setText(std::string_view currentValue, const std::string& text) {
    if (currentValue.starts_with(data::kStringKeyPrefix)) {
        if (JsonDocument* strings = edit(stringsPath()); strings != nullptr && strings->is_object()) {
            (*strings)["strings"][std::string(currentValue.substr(data::kStringKeyPrefix.size()))] = text;
            return std::string(currentValue);
        }
    }
    return text;
}

bool reportMapError(std::string_view shownMap, std::string_view shownError, std::string_view map,
                    std::string_view error) {
    return shownMap != map || shownError != error;
}

std::string recentProjectKey(std::string_view projectFile) {
    try {
        return core::utf8Path(core::fsPath(projectFile).lexically_normal());
    } catch (const std::exception&) {
        // Не UTF-8 (до M7a на Windows путь с не-ASCII записывался в кодовой странице ANSI): std::filesystem
        // не переводит его в UTF-16 и бросает — запись как есть.
        return std::string(projectFile);
    }
}

void normalizeRecentProjects(std::vector<std::string>& recent) {
    std::vector<std::string> result;
    for (const std::string& entry : recent) {
        if (entry.empty()) {
            continue;
        }
        std::string key = recentProjectKey(entry);
        if (std::find(result.begin(), result.end(), key) == result.end()) {
            result.push_back(std::move(key));
        }
    }
    recent = std::move(result);
}

void addRecentProject(std::vector<std::string>& recent, std::string_view projectFile, std::size_t max) {
    removeRecentProject(recent, projectFile);
    recent.insert(recent.begin(), recentProjectKey(projectFile));
    if (recent.size() > max) {
        recent.resize(max);
    }
}

void removeRecentProject(std::vector<std::string>& recent, std::string_view projectFile) {
    const std::string key = recentProjectKey(projectFile);
    std::erase_if(recent, [&](const std::string& entry) { return recentProjectKey(entry) == key; });
}

} // namespace rccfrg::editor
