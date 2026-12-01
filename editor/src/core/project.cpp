#include <rccfrg/editor/project.hpp>

#include <rccfrg/editor/event_documents.hpp>

#include <rccfrg/core/file.hpp>
#include <rccfrg/core/log.hpp>
#include <rccfrg/data/tileset.hpp>
#include <rccfrg/gameplay/formula.hpp>
#include <rccfrg/script/expression_engine.hpp>

#include <algorithm>
#include <filesystem>
#include <set>
#include <system_error>

namespace rccfrg::editor {

namespace {

std::span<const std::uint8_t> bytesOf(const std::string& text) {
    return {reinterpret_cast<const std::uint8_t*>(text.data()), text.size()};
}

std::string parentDir(const std::string& path) {
    const std::size_t slash = path.find_last_of("/\\");
    return slash == std::string::npos ? std::string() : path.substr(0, slash);
}

} // namespace

data::LoadResult<std::unique_ptr<EditorProject>> EditorProject::open(const std::string& projectFile) {
    using Result = data::LoadResult<std::unique_ptr<EditorProject>>;
    if (!core::fileExists(projectFile)) {
        return Result::failure(projectFile + ": файла нет");
    }
    std::unique_ptr<EditorProject> project(new EditorProject());
    project->m_projectFile = projectFile;
    const std::size_t slash = projectFile.find_last_of("/\\");
    project->m_projectFileName = slash == std::string::npos ? projectFile : projectFile.substr(slash + 1);
    project->m_game.paths = data::ProjectPaths::fromProjectFile(projectFile);
    // Файл проекта — корень всего остального: без JSON в нём проект не открыть.
    std::string error;
    if (project->document(project->m_projectFileName, &error) == nullptr) {
        return Result::failure(std::move(error));
    }
    project->refresh();
    RCCFRG_LOG_INFO("editor", "Проект открыт: %s", projectFile.c_str());
    if (project->errorCount() != 0) {
        RCCFRG_LOG_INFO("editor", "Ошибок в данных: %zu (панель «Проверка»)", project->errorCount());
    }
    return Result::success(std::move(project));
}

namespace {

// Формулы навыков — выражения JavaScript: их компилирует модуль script, как при загрузке игры.
std::string checkFormulas(const data::Database& database) {
    std::vector<std::string> keys;
    for (const data::FormulaParam& param : database.system.battle.params) {
        keys.push_back(param.key);
    }
    script::ExpressionEngine engine(std::move(keys));
    return gameplay::compileDatabaseFormulas(engine, database, "data/database/skills.json");
}

} // namespace

std::size_t EditorProject::errorCount() const noexcept {
    return static_cast<std::size_t>(std::count_if(m_issues.begin(), m_issues.end(), [](const gameplay::ProjectIssue& issue) {
        return issue.severity == gameplay::IssueSeverity::Error;
    }));
}

void EditorProject::refresh() {
    gameplay::ProjectData data = gameplay::checkProject(m_projectFile, files(), checkFormulas, &m_game);
    m_game = std::move(data.game);
    m_issues = std::move(data.issues);
    m_checkedEdit = m_editCount;
    ++m_checkCount;
    if (m_warningSource) {
        for (gameplay::ProjectIssue& warning : m_warningSource()) {
            warning.severity = gameplay::IssueSeverity::Warning;
            m_issues.push_back(std::move(warning));
        }
    }
}

std::vector<gameplay::ProjectIssue> EditorProject::checkErrors() {
    return gameplay::checkProject(m_projectFile, files(), checkFormulas, &m_game).issues;
}

EditorProject::File* EditorProject::load(std::string_view path, std::string* error) {
    if (const auto it = m_files.find(path); it != m_files.end()) {
        return &it->second;
    }
    File file;
    file.style = data::jsonStyleForPath(path);
    const std::string fullPath = paths().resolve(path);
    if (core::fileExists(fullPath)) {
        file.onDisk = true;
        const std::optional<std::vector<std::uint8_t>> bytes = core::readFile(fullPath);
        if (!bytes) {
            if (error != nullptr) {
                *error = fullPath + ": не удалось прочитать файл";
            }
            return nullptr;
        }
        std::string parseError;
        file.document = data::parseJsonDocument(*bytes, parseError);
        if (!file.document) {
            if (error != nullptr) {
                *error = fullPath + ": " + parseError;
            }
            return nullptr;
        }
    }
    file.revision = m_nextRevision++;
    return &m_files.emplace(std::string(path), std::move(file)).first->second;
}

const JsonDocument* EditorProject::document(std::string_view path, std::string* error) {
    File* file = load(path, error);
    if (file == nullptr) {
        return nullptr;
    }
    if (!file->document && error != nullptr) {
        *error = std::string(path) + ": файла нет";
    }
    return file->document ? &*file->document : nullptr;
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
    File* file = load(path, nullptr);
    if (file == nullptr) {
        // Файл на диске не разбирается — заменяем его содержимое целиком.
        File replacement;
        replacement.style = data::jsonStyleForPath(path);
        replacement.onDisk = core::fileExists(paths().resolve(path));
        file = &m_files.insert_or_assign(std::string(path), std::move(replacement)).first->second;
    }
    file->document = std::move(document);
    file->dirty = true;
    file->revision = m_nextRevision++;
    ++m_editCount;
}

std::optional<JsonDocument> EditorProject::snapshot(std::string_view path) {
    File* file = load(path, nullptr);
    if (file == nullptr) {
        return std::nullopt;
    }
    return file->document;
}

std::uint64_t EditorProject::revision(std::string_view path) const {
    const auto it = m_files.find(path);
    return it == m_files.end() ? 0 : it->second.revision;
}

gameplay::ProjectFiles EditorProject::files() {
    return [this](const std::string& path) -> std::optional<std::vector<std::uint8_t>> {
        if (const auto it = m_files.find(path); it != m_files.end()) {
            if (!it->second.document) {
                return std::nullopt;
            }
            const std::string text = data::writeJson(*it->second.document, it->second.style);
            return std::vector<std::uint8_t>(text.begin(), text.end());
        }
        const std::string full = paths().resolve(path);
        if (!core::fileExists(full)) {
            return std::nullopt;
        }
        return core::readFile(full);
    };
}

bool EditorProject::fileDirty(std::string_view path) const {
    const auto it = m_files.find(path);
    return it != m_files.end() && it->second.dirty;
}

void EditorProject::markClean(std::string_view path) {
    if (const auto it = m_files.find(path); it != m_files.end()) {
        it->second.dirty = false;
    }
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
        if (file.document) {
            const std::string text = data::writeJson(*file.document, file.style);
            const std::string dir = parentDir(fullPath);
            if ((!dir.empty() && !core::createDirectories(dir)) || !core::writeFileAtomic(fullPath, bytesOf(text))) {
                error = fullPath + ": не удалось записать файл";
                return false;
            }
            file.onDisk = true;
        } else if (file.onDisk) {
            if (!core::removeFile(fullPath)) {
                error = fullPath + ": не удалось удалить файл";
                return false;
            }
            file.onDisk = false;
        }
        file.dirty = false;
    }
    return true;
}

bool EditorProject::save(std::string& error) {
    int written = 0;
    int removed = 0;
    for (auto& [path, file] : m_files) {
        if (!file.dirty) {
            continue;
        }
        const std::string fullPath = paths().resolve(path);
        if (file.document) {
            const std::string text = data::writeJson(*file.document, file.style);
            const std::string dir = parentDir(fullPath);
            if ((!dir.empty() && !core::createDirectories(dir)) || !core::writeFileAtomic(fullPath, bytesOf(text))) {
                error = fullPath + ": не удалось записать файл";
                return false;
            }
            file.onDisk = true;
            ++written;
        } else if (file.onDisk) {
            if (!core::removeFile(fullPath)) {
                error = fullPath + ": не удалось удалить файл";
                return false;
            }
            file.onDisk = false;
            ++removed;
        }
        file.dirty = false;
    }
    RCCFRG_LOG_INFO("editor", "Сохранено: файлов записано %d, удалено %d", written, removed);
    refresh();
    return true;
}

std::vector<std::string> EditorProject::jsonFiles() {
    std::set<std::string> files;
    const std::filesystem::path root =
        paths().root().empty() ? std::filesystem::path(".") : std::filesystem::path(paths().root());
    std::error_code ec;
    for (auto it = std::filesystem::recursive_directory_iterator(root, ec);
         !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
        const std::filesystem::path& path = it->path();
        const std::string extension = path.extension().string();
        if (!it->is_regular_file() || (extension != ".json" && extension != ".rccfrg")) {
            continue;
        }
        const std::string relative = std::filesystem::relative(path, root).generic_string();
        if (!relative.starts_with(".")) {
            files.insert(relative);
        }
    }
    // Файлы в памяти: созданные — добавить, удалённые — убрать.
    for (const auto& [path, file] : m_files) {
        if (file.document) {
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
        return Result::failure("Карты \"" + std::string(mapId) + "\" нет в дереве карт");
    }
    std::string error;
    const JsonDocument* map = document(path, &error);
    if (map == nullptr) {
        return Result::failure(error);
    }
    const std::string text = data::writeJson(*map, data::JsonStyle::Map);
    Result parsed = data::parseMap(bytesOf(text), path, &m_game.database);
    if (!parsed) {
        return parsed;
    }
    const data::TilesetDef* tileset = tilesets().find(parsed.value->tileset);
    if (tileset == nullptr) {
        return Result::failure(path + ": поле «tileset»: тайлсета \"" + parsed.value->tileset +
                               "\" нет в data/database/tilesets.json");
    }
    if (std::string tilesError = data::validateMapTiles(*parsed.value, *tileset); !tilesError.empty()) {
        return Result::failure(path + ": " + tilesError);
    }
    return parsed;
}

const data::TilesetDatabase& EditorProject::tilesets() {
    const std::string path = "data/database/tilesets.json";
    const JsonDocument* document = this->document(path);
    const std::uint64_t current = revision(path);
    if (current != m_tilesetsRevision) {
        if (m_tilesetsRevision == 0) {
            m_tilesets = m_game.tilesets;
        }
        m_tilesetsRevision = current;
        if (document != nullptr) {
            const std::string text = data::writeJson(*document, data::JsonStyle::Compact);
            if (data::LoadResult<data::TilesetDatabase> parsed = data::parseTilesets(bytesOf(text), path)) {
                m_tilesets = std::move(*parsed.value);
            }
        }
    }
    return m_tilesets;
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

} // namespace rccfrg::editor
