#include <rccfrg/editor/history.hpp>

#include <rccfrg/core/file.hpp>
#include <rccfrg/core/log.hpp>
#include <rccfrg/editor/assets.hpp>

#include <algorithm>
#include <filesystem>
#include <system_error>

namespace rccfrg::editor {

namespace {

const std::string kEmpty;

void apply(EditorProject& project, const std::vector<FileState>& states, std::vector<std::string>& touched) {
    touched.clear();
    for (const FileState& state : states) {
        project.setDocument(state.path, state.content);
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

std::string parentOf(const std::string& path) {
    const std::size_t slash = path.find_last_of('/');
    return slash == std::string::npos ? std::string() : path.substr(0, slash);
}

} // namespace

bool moveProjectFile(const EditorProject& project, const FileMove& move, std::string& error) {
    const data::ProjectPaths& paths = project.paths();
    const std::string from = paths.resolve(move.from);
    const std::string to = paths.resolve(move.to);
    if (!core::fileExists(from)) {
        error = move.from + ": файла нет — перенести в " + move.to + " нельзя";
        return false;
    }
    if (core::fileExists(to)) {
        error = move.to + ": файл уже есть";
        return false;
    }
    const std::string dir = parentOf(to);
    if (!dir.empty() && !core::createDirectories(dir)) {
        error = dir + ": не удалось создать папку";
        return false;
    }
    std::error_code ec;
    const auto fsPath = [](const std::string& utf8) {
        return std::filesystem::path(std::u8string(utf8.begin(), utf8.end()));
    };
    std::filesystem::rename(fsPath(from), fsPath(to), ec);
    if (ec) {
        error = move.from + " → " + move.to + ": " + ec.message();
        return false;
    }
    RCCFRG_LOG_INFO("editor", "Файл перенесён: %s → %s", move.from.c_str(), move.to.c_str());
    if (move.licenses) {
        const std::string licenses = paths.resolve(kLicensesPath);
        if (const auto bytes = core::readFile(licenses)) {
            const std::string text(bytes->begin(), bytes->end());
            const std::string renamed = renameInLicenses(text, move.from, move.to);
            if (renamed != text &&
                !core::writeFileAtomic(licenses,
                                       {reinterpret_cast<const std::uint8_t*>(renamed.data()), renamed.size()})) {
                error = licenses + ": не удалось записать";
                std::filesystem::rename(fsPath(to), fsPath(from), ec); // перенос — обратно: всё как было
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
        saveMoved(project, step);
        m_redo.push_back(std::move(step));
    }
    return m_touched;
}

const std::vector<std::string>& History::redo(EditorProject& project) {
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
        saveMoved(project, step);
        m_undo.push_back(std::move(step));
    }
    return m_touched;
}

void History::saveMoved(EditorProject& project, const EditStep& step) {
    // Шаг с файловыми операциями записывает свои документы сразу: данные на диске ссылаются на файлы,
    // которые на диске есть.
    std::string error;
    if (!step.moves.empty() && !project.saveFiles(m_touched, error)) {
        RCCFRG_LOG_ERROR("editor", "%s", error.c_str());
    }
}

void History::clear() {
    m_undo.clear();
    m_redo.clear();
}

Transaction::Transaction(EditorProject& project, std::string label, const std::vector<std::string>& paths)
    : m_project(&project) {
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
    m_step.before.push_back({path, m_project->snapshot(path)});
}

bool Transaction::commit(History& history) {
    if (m_project == nullptr) {
        return false;
    }
    bool changed = !m_step.moves.empty();
    for (const FileState& before : m_step.before) {
        FileState after{before.path, m_project->snapshot(before.path)};
        changed = changed || after.content != before.content;
        m_step.after.push_back(std::move(after));
    }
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
            if (m_project->snapshot(before.path) != before.content) {
                m_project->setDocument(before.path, before.content);
            }
        }
    }
    m_project = nullptr;
    m_step = {};
}

} // namespace rccfrg::editor
