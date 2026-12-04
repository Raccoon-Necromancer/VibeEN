#include <rccfrg/editor/history.hpp>

#include <rccfrg/core/message.hpp>

#include <rccfrg/core/file.hpp>
#include <rccfrg/core/log.hpp>
#include <rccfrg/core/profiler.hpp>
#include <rccfrg/editor/assets.hpp>

#include <algorithm>

namespace rccfrg::editor {

namespace {

const std::string kEmpty;

FileState stateOf(EditorProject& project, const std::string& path) {
    return {path, project.snapshot(path), project.brokenBytes(path)};
}

bool sameState(const FileState& a, const FileState& b) {
    return a.content == b.content && a.bytes == b.bytes;
}

// Файл, который не разбирался как JSON, получает свои байты, а не «файла нет».
void restore(EditorProject& project, const FileState& state) {
    if (state.bytes) {
        project.restoreBytes(state.path, *state.bytes);
    } else {
        project.setDocument(state.path, state.content);
    }
}

// Изменённое место — значение целиком.
void replaced(std::vector<JsonSplice>& out, const JsonDocument::json_pointer& at, const JsonDocument& a,
              const JsonDocument& b) {
    JsonSplice splice;
    splice.at = at;
    splice.before.push_back(a);
    splice.after.push_back(b);
    out.push_back(std::move(splice));
}

// Отрезок массива [index, index + count) в a заменён на [index, index + countB) из b.
void splicedRange(std::vector<JsonSplice>& out, const JsonDocument::json_pointer& at, const JsonDocument& a,
                  const JsonDocument& b, std::size_t index, std::size_t countA, std::size_t countB) {
    JsonSplice splice;
    splice.at = at;
    splice.array = true;
    splice.index = index;
    const auto ia = static_cast<std::ptrdiff_t>(index);
    splice.before.assign(a.begin() + ia, a.begin() + ia + static_cast<std::ptrdiff_t>(countA));
    splice.after.assign(b.begin() + ia, b.begin() + ia + static_cast<std::ptrdiff_t>(countB));
    out.push_back(std::move(splice));
}

// Равенство для истории: как ==, но целое и дробное число различаются (1 и 1.0 пишутся в файл по-разному);
// целые со знаком и без — нет (разбор даёт 5u, правка поля — 5).
bool identical(const JsonDocument& a, const JsonDocument& b) {
    using Type = JsonDocument::value_t;
    if (a.type() != b.type()) {
        return a.is_number_integer() && b.is_number_integer() && a == b;
    }
    // Массивы и простые значения — напрямую, без проверок operator[] и общего operator== (M7b: сравнение
    // карты 256×256 после мазка).
    switch (a.type()) {
    case Type::array: {
        const auto& x = a.get_ref<const JsonDocument::array_t&>();
        const auto& y = b.get_ref<const JsonDocument::array_t&>();
        return std::equal(x.begin(), x.end(), y.begin(), y.end(), identical);
    }
    case Type::object: {
        if (a.size() != b.size()) {
            return false;
        }
        for (auto ia = a.begin(), ib = b.begin(); ia != a.end(); ++ia, ++ib) {
            if (ia.key() != ib.key() || !identical(*ia, *ib)) {
                return false;
            }
        }
        return true;
    }
    case Type::number_integer:
        return a.get_ref<const JsonDocument::number_integer_t&>() == b.get_ref<const JsonDocument::number_integer_t&>();
    case Type::number_unsigned:
        return a.get_ref<const JsonDocument::number_unsigned_t&>() ==
               b.get_ref<const JsonDocument::number_unsigned_t&>();
    case Type::string:
        return a.get_ref<const std::string&>() == b.get_ref<const std::string&>();
    default:
        return a == b;
    }
}

bool sameContainer(const JsonDocument& a, const JsonDocument& b) {
    return (a.is_object() && b.is_object()) || (a.is_array() && b.is_array());
}

// Простые значения, между которыми столько равных или меньше, идут одним отрезком: отдельный отрезок на каждую
// клетку мазка «через одну» весил бы больше самих клеток.
constexpr std::size_t kRunGap = 4;

void diffInto(const JsonDocument& a, const JsonDocument& b, JsonDocument::json_pointer& at,
              std::vector<JsonSplice>& out) {
    if (a.is_object() && b.is_object()) {
        bool sameKeys = a.size() == b.size();
        for (auto ia = a.begin(), ib = b.begin(); sameKeys && ia != a.end(); ++ia, ++ib) {
            sameKeys = ia.key() == ib.key();
        }
        if (!sameKeys) {
            replaced(out, at, a, b);
            return;
        }
        for (auto ia = a.begin(), ib = b.begin(); ia != a.end(); ++ia, ++ib) {
            if (sameContainer(*ia, *ib)) {
                at.push_back(ia.key());
                diffInto(*ia, *ib, at, out);
                at.pop_back();
            } else if (!identical(*ia, *ib)) {
                at.push_back(ia.key());
                replaced(out, at, *ia, *ib);
                at.pop_back();
            }
        }
        return;
    }
    if (a.is_array() && b.is_array()) {
        // Общие начало и конец; между ними — отрезок или (при той же длине) поэлементно.
        const auto& xs = a.get_ref<const JsonDocument::array_t&>();
        const auto& ys = b.get_ref<const JsonDocument::array_t&>();
        const std::size_t na = xs.size();
        const std::size_t nb = ys.size();
        std::size_t prefix = 0;
        while (prefix < na && prefix < nb && identical(xs[prefix], ys[prefix])) {
            ++prefix;
        }
        std::size_t suffix = 0;
        while (suffix < na - prefix && suffix < nb - prefix && identical(xs[na - 1 - suffix], ys[nb - 1 - suffix])) {
            ++suffix;
        }
        if (na != nb) {
            splicedRange(out, at, a, b, prefix, na - prefix - suffix, nb - prefix - suffix);
            return;
        }
        const std::size_t end = na - suffix;
        std::size_t runStart = 0;
        std::size_t runEnd = 0; // отрезок простых значений [runStart, runEnd); пустой — runEnd == runStart
        bool run = false;
        const auto closeRun = [&] {
            if (run) {
                splicedRange(out, at, a, b, runStart, runEnd - runStart, runEnd - runStart);
                run = false;
            }
        };
        for (std::size_t i = prefix; i < end; ++i) {
            const JsonDocument& x = xs[i];
            const JsonDocument& y = ys[i];
            if (sameContainer(x, y)) {
                if (identical(x, y)) {
                    continue;
                }
                closeRun();
                at.push_back(std::to_string(i));
                diffInto(x, y, at, out);
                at.pop_back();
                continue;
            }
            if (identical(x, y)) {
                continue;
            }
            if (run && i - runEnd <= kRunGap) {
                runEnd = i + 1;
            } else {
                closeRun();
                run = true;
                runStart = i;
                runEnd = i + 1;
            }
        }
        closeRun();
        return;
    }
    if (!identical(a, b)) {
        replaced(out, at, a, b);
    }
}

// Значение по пути: nullptr — пути нет.
const JsonDocument* find(const JsonDocument& document, const JsonDocument::json_pointer& at) {
    try {
        return &document.at(at);
    } catch (const JsonDocument::exception&) {
        return nullptr;
    }
}

// В документе сейчас — то, что изменение ожидает: expected у отрезка или значения.
bool matches(const JsonDocument& document, const JsonSplice& splice, bool forward) {
    const std::vector<JsonDocument>& expected = forward ? splice.before : splice.after;
    const JsonDocument* target = find(document, splice.at);
    if (target == nullptr) {
        return false;
    }
    if (!splice.array) {
        return expected.size() == 1 && identical(*target, expected.front());
    }
    if (!target->is_array() || splice.index > target->size() || expected.size() > target->size() - splice.index) {
        return false;
    }
    for (std::size_t i = 0; i < expected.size(); ++i) {
        if (!identical((*target)[splice.index + i], expected[i])) {
            return false;
        }
    }
    return true;
}

void applySplice(JsonDocument& document, const JsonSplice& splice, bool forward) {
    const std::vector<JsonDocument>& from = forward ? splice.before : splice.after;
    const std::vector<JsonDocument>& to = forward ? splice.after : splice.before;
    JsonDocument& target = document.at(splice.at);
    if (!splice.array) {
        target = to.front();
        return;
    }
    auto& items = target.get_ref<JsonDocument::array_t&>();
    const auto first = items.begin() + static_cast<std::ptrdiff_t>(splice.index);
    if (from.size() == to.size()) {
        std::copy(to.begin(), to.end(), first);
        return;
    }
    items.erase(first, first + static_cast<std::ptrdiff_t>(from.size()));
    items.insert(items.begin() + static_cast<std::ptrdiff_t>(splice.index), to.begin(), to.end());
}

// Последние изменения файла в списке (их применяют первыми): с ними сверяется документ перед отменой (forward =
// false) или первые — перед повтором.
const FileChange* firstApplied(const std::vector<FileChange>& changes, const std::string& path, bool forward) {
    if (forward) {
        for (const FileChange& change : changes) {
            if (change.path == path) {
                return &change;
            }
        }
        return nullptr;
    }
    for (auto it = changes.rbegin(); it != changes.rend(); ++it) {
        if (it->path == path) {
            return &*it;
        }
    }
    return nullptr;
}

// Изменения шага — назад (отмена) или вперёд (повтор). Сначала каждый файл сверяется с изменениями, которые
// применятся к нему первыми: файл изменили вне редактора — false (текст в error), ничего не тронуто.
bool applyChanges(EditorProject& project, const std::vector<FileChange>& changes, bool forward,
                  std::vector<std::string>& touched, std::string& error) {
    touched.clear();
    for (const FileChange& change : changes) {
        if (std::find(touched.begin(), touched.end(), change.path) != touched.end()) {
            continue;
        }
        touched.push_back(change.path);
        const FileChange* first = firstApplied(changes, change.path, forward);
        if (first->whole) {
            continue;
        }
        const JsonDocument* document = project.document(first->path);
        if (document == nullptr) {
            error = core::msg("history.noDocument", "{0}: файл изменён вне редактора (документа нет)", first->path);
            return false;
        }
        const auto mismatch = [&](const JsonSplice& splice) { return !matches(*document, splice, forward); };
        if (forward ? std::any_of(first->splices.begin(), first->splices.end(), mismatch)
                    : std::any_of(first->splices.rbegin(), first->splices.rend(), mismatch)) {
            error = core::msg("history.stepMismatch", "{0}: файл изменён вне редактора — шаг не совпадает с ним",
                              first->path);
            return false;
        }
    }
    const auto applyOne = [&](const FileChange& change) {
        if (change.whole) {
            restore(project, forward ? change.after : change.before);
            return;
        }
        JsonDocument* document = project.edit(change.path);
        if (document == nullptr) {
            return; // сверено выше: документ есть
        }
        if (!applyJsonSplices(*document, change.splices, forward)) {
            RCCFRG_LOG_ERROR("editor", "%s: шаг истории не совпадает с документом", change.path.c_str());
        }
    };
    if (forward) {
        std::for_each(changes.begin(), changes.end(), applyOne);
    } else {
        std::for_each(changes.rbegin(), changes.rend(), applyOne);
    }
    return true;
}

// Файловые операции шага (вперёд или обратно) — до документов: при ошибке сделанные откатываются,
// документы не трогаются, шаг остаётся, где был. Раньше ошибка только писалась в лог, а документы
// применялись и записывались — данные ссылались на файл, которого на месте нет.
bool runMoves(EditorProject& project, const EditStep& step, bool forward, std::string& error) {
    std::vector<FileMove> done;
    const auto run = [&](const FileMove& move) {
        const FileMove applied = forward ? move : FileMove{move.to, move.from, move.licenses};
        if (!moveProjectFile(project, applied, error)) {
            return false;
        }
        done.push_back(applied);
        return true;
    };
    bool ok = true;
    if (forward) {
        for (const FileMove& move : step.moves) {
            ok = run(move);
            if (!ok) {
                break;
            }
        }
    } else {
        for (auto it = step.moves.rbegin(); it != step.moves.rend(); ++it) {
            ok = run(*it);
            if (!ok) {
                break;
            }
        }
    }
    if (!ok) {
        std::string ignored;
        for (auto it = done.rbegin(); it != done.rend(); ++it) {
            (void)moveProjectFile(project, {it->to, it->from, it->licenses}, ignored);
        }
    }
    return ok;
}

} // namespace

bool moveProjectFile(EditorProject& project, const FileMove& move, std::string& error) {
    if (!project.moveFile(move.from, move.to, error)) {
        return false;
    }
    RCCFRG_LOG_INFO("editor", "Файл перенесён: %s → %s", move.from.c_str(), move.to.c_str());
    if (move.licenses) {
        const std::string licenses = project.paths().resolve(kLicensesPath);
        if (const auto bytes = core::readFile(licenses)) {
            const std::string text(bytes->begin(), bytes->end());
            const std::string renamed = renameInLicenses(text, move.from, move.to);
            if (renamed != text &&
                !core::writeFileAtomic(licenses,
                                       {reinterpret_cast<const std::uint8_t*>(renamed.data()), renamed.size()})) {
                error = core::msg("editor.writeFailedShort", "{0}: не удалось записать", licenses);
                std::string ignored;
                (void)project.moveFile(move.to, move.from, ignored); // перенос — обратно: всё как было
                return false;
            }
        }
    }
    return true;
}

void History::push(EditStep step) {
    if (!step.series.empty() && !m_undo.empty() && m_undo.back().series == step.series) {
        // Продолжение серии: её изменения — после изменений прошлых шагов серии (отмена идёт с конца).
        EditStep& last = m_undo.back();
        for (FileChange& change : step.changes) {
            last.changes.push_back(std::move(change));
        }
        m_redo.clear();
        return;
    }
    m_undo.push_back(std::move(step));
    if (m_undo.size() > kMaxSteps) {
        m_undo.pop_front();
    }
    m_redo.clear();
}

const std::string& History::undoLabel() const {
    return m_undo.empty() ? kEmpty : m_undo.back().label;
}

const std::string& History::redoLabel() const {
    return m_redo.empty() ? kEmpty : m_redo.back().label;
}

const std::vector<std::string>& History::undo(EditorProject& project) {
    const core::ScopedTiming timing("history-undo");
    m_touched.clear();
    m_error.clear();
    if (!m_undo.empty()) {
        if (!runMoves(project, m_undo.back(), false, m_error)) {
            RCCFRG_LOG_ERROR("editor", "Отменить «%s» нельзя: %s", m_undo.back().label.c_str(), m_error.c_str());
            return m_touched;
        }
        if (!applyChanges(project, m_undo.back().changes, false, m_touched, m_error)) {
            (void)runMoves(project, m_undo.back(), true, m_error); // файловые операции — обратно, как были
            RCCFRG_LOG_ERROR("editor", "Отменить «%s» нельзя: %s", m_undo.back().label.c_str(), m_error.c_str());
            m_touched.clear();
            return m_touched;
        }
        EditStep step = std::move(m_undo.back());
        m_undo.pop_back();
        saveStep(project, step);
        m_redo.push_back(std::move(step));
    }
    return m_touched;
}

const std::vector<std::string>& History::redo(EditorProject& project) {
    const core::ScopedTiming timing("history-redo");
    m_touched.clear();
    m_error.clear();
    if (!m_redo.empty()) {
        if (!runMoves(project, m_redo.back(), true, m_error)) {
            RCCFRG_LOG_ERROR("editor", "Повторить «%s» нельзя: %s", m_redo.back().label.c_str(), m_error.c_str());
            return m_touched;
        }
        if (!applyChanges(project, m_redo.back().changes, true, m_touched, m_error)) {
            (void)runMoves(project, m_redo.back(), false, m_error);
            RCCFRG_LOG_ERROR("editor", "Повторить «%s» нельзя: %s", m_redo.back().label.c_str(), m_error.c_str());
            m_touched.clear();
            return m_touched;
        }
        EditStep step = std::move(m_redo.back());
        m_redo.pop_back();
        saveStep(project, step);
        m_undo.push_back(std::move(step));
    }
    return m_touched;
}

void History::saveStep(EditorProject& project, const EditStep& step) {
    // Шаг с файловыми операциями (и записанный на диск сразу) записывает свои документы сразу: данные на
    // диске ссылаются на файлы, которые на диске есть.
    std::string error;
    if ((step.saved || !step.moves.empty()) && !project.saveFiles(m_touched, error)) {
        RCCFRG_LOG_ERROR("editor", "%s", error.c_str());
    }
}

void History::clear() {
    m_undo.clear();
    m_redo.clear();
}

Transaction::Transaction(EditorProject& project, std::string label, const std::vector<std::string>& paths)
    : m_project(&project) {
    const core::ScopedTiming timing("edit-begin");
    m_step.label = std::move(label);
    for (const std::string& path : paths) {
        touch(path);
    }
}

void Transaction::touch(const std::string& path) {
    if (m_project == nullptr || path.empty() ||
        std::any_of(m_before.begin(), m_before.end(), [&](const FileState& s) { return s.path == path; })) {
        return;
    }
    m_before.push_back(stateOf(*m_project, path));
}

bool Transaction::commit(History& history) {
    if (m_project == nullptr) {
        return false;
    }
    const core::ScopedTiming timing("edit-commit");
    bool changed = !m_step.moves.empty();
    std::vector<std::pair<std::string, JsonDocument>> spares;
    for (FileState& before : m_before) {
        FileChange change;
        change.path = before.path;
        // Документ был и остался — изменённые места; иначе — состояния целиком (сравнение без копии документа).
        const JsonDocument* now = m_project->document(before.path);
        if (before.content && now != nullptr) {
            change.splices = diffJson(*before.content, *now);
            // Копия «до», доведённая изменениями до документа, — запас для следующей правки файла
            // (EditorProject::keepSpareCopies).
            if (applyJsonSplices(*before.content, change.splices, true)) {
                spares.emplace_back(before.path, std::move(*before.content));
            }
            if (change.splices.empty()) {
                continue;
            }
        } else {
            FileState after = stateOf(*m_project, before.path);
            if (sameState(before, after)) {
                // Не изменился (и файл с ошибкой JSON, который шаг не изменил, в шаг не входит: отмена не
                // вернула бы его старые байты поверх исправленных вне редактора).
                continue;
            }
            change.whole = true;
            change.before = std::move(before);
            change.after = std::move(after);
        }
        changed = true;
        m_step.changes.push_back(std::move(change));
    }
    if (changed) {
        history.push(std::move(m_step));
    }
    m_project->keepSpareCopies(std::move(spares));
    m_project = nullptr;
    m_step = {};
    m_before.clear();
    return changed;
}

std::vector<std::string> Transaction::paths() const {
    std::vector<std::string> paths;
    paths.reserve(m_before.size());
    for (const FileState& state : m_before) {
        paths.push_back(state.path);
    }
    return paths;
}

void Transaction::cancel() {
    if (m_project != nullptr) {
        // Сделанные файловые операции — обратно (раньше файл оставался, например, под именем
        // *.rename.tmp, которое панель «Ресурсы» не показывает).
        std::string error;
        for (auto it = m_step.moves.rbegin(); it != m_step.moves.rend(); ++it) {
            if (!moveProjectFile(*m_project, {it->to, it->from, it->licenses}, error)) {
                RCCFRG_LOG_ERROR("editor", "%s", error.c_str());
            }
        }
        for (const FileState& before : m_before) {
            if (!sameState(stateOf(*m_project, before.path), before)) {
                restore(*m_project, before);
            }
        }
    }
    m_project = nullptr;
    m_step = {};
    m_before.clear();
}

bool identicalJson(const JsonDocument& a, const JsonDocument& b) {
    return identical(a, b);
}

std::vector<JsonSplice> diffJson(const JsonDocument& a, const JsonDocument& b) {
    std::vector<JsonSplice> out;
    JsonDocument::json_pointer at;
    diffInto(a, b, at, out);
    return out;
}

bool applyJsonSplices(JsonDocument& document, const std::vector<JsonSplice>& splices, bool forward) {
    // Отрезки одного сравнения (diffJson) не пересекаются и не сдвигают друг друга — их можно сверить до применения.
    const auto mismatch = [&](const JsonSplice& splice) { return !matches(document, splice, forward); };
    if (forward ? std::any_of(splices.begin(), splices.end(), mismatch)
                : std::any_of(splices.rbegin(), splices.rend(), mismatch)) {
        return false;
    }
    if (forward) {
        for (const JsonSplice& splice : splices) {
            applySplice(document, splice, true);
        }
    } else {
        for (auto it = splices.rbegin(); it != splices.rend(); ++it) {
            applySplice(document, *it, false);
        }
    }
    return true;
}

} // namespace rccfrg::editor
