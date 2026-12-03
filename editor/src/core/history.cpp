#include <rccfrg/editor/history.hpp>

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

void apply(EditorProject& project, const std::vector<FileState>& states, std::vector<std::string>& touched) {
    touched.clear();
    for (const FileState& state : states) {
        restore(project, state);
        touched.push_back(state.path);
    }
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
                error = licenses + ": не удалось записать";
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
        // Продолжение серии: «до» — от первого шага серии, «после» — от этого.
        EditStep& last = m_undo.back();
        for (FileState& before : step.before) {
            const auto same = [&](const FileState& s) { return s.path == before.path; };
            if (std::none_of(last.before.begin(), last.before.end(), same)) {
                last.before.push_back(std::move(before));
            }
        }
        for (FileState& after : step.after) {
            const auto same = [&](const FileState& s) { return s.path == after.path; };
            const auto it = std::find_if(last.after.begin(), last.after.end(), same);
            if (it != last.after.end()) {
                *it = std::move(after);
            } else {
                last.after.push_back(std::move(after));
            }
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
        EditStep step = std::move(m_undo.back());
        m_undo.pop_back();
        apply(project, step.before, m_touched);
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
        EditStep step = std::move(m_redo.back());
        m_redo.pop_back();
        apply(project, step.after, m_touched);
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
        std::any_of(m_step.before.begin(), m_step.before.end(), [&](const FileState& s) { return s.path == path; })) {
        return;
    }
    m_step.before.push_back(stateOf(*m_project, path));
}

bool Transaction::commit(History& history) {
    if (m_project == nullptr) {
        return false;
    }
    const core::ScopedTiming timing("edit-commit");
    bool changed = !m_step.moves.empty();
    std::vector<FileState> before;
    for (FileState& state : m_step.before) {
        FileState after = stateOf(*m_project, state.path);
        if (state.bytes && sameState(state, after)) {
            // Файл с ошибкой JSON, который шаг не изменил, в шаг не входит: отмена не вернула бы его
            // старые байты поверх исправленных вне редактора.
            continue;
        }
        changed = changed || !sameState(state, after);
        before.push_back(std::move(state));
        m_step.after.push_back(std::move(after));
    }
    m_step.before = std::move(before);
    if (changed) {
        history.push(std::move(m_step));
    }
    m_project = nullptr;
    m_step = {};
    return changed;
}

std::vector<std::string> Transaction::paths() const {
    std::vector<std::string> paths;
    paths.reserve(m_step.before.size());
    for (const FileState& state : m_step.before) {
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
        for (const FileState& before : m_step.before) {
            if (!sameState(stateOf(*m_project, before.path), before)) {
                restore(*m_project, before);
            }
        }
    }
    m_project = nullptr;
    m_step = {};
}

} // namespace rccfrg::editor
