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

// Файловые операции шага (вперёд или обратно) и запись документов шага: данные на диске ссылаются
// на файлы, которые на диске есть.
void applyMoves(EditorProject& project, const EditStep& step, bool forward, const std::vector<std::string>& touched) {
    if (step.moves.empty()) {
        return;
    }
    std::string error;
    const auto run = [&](const FileMove& move) {
        const FileMove applied = forward ? move : FileMove{move.to, move.from, move.licenses};
        if (!moveProjectFile(project, applied, error)) {
            RCCFRG_LOG_ERROR("editor", "%s", error.c_str());
        }
    };
    if (forward) {
        std::for_each(step.moves.begin(), step.moves.end(), run);
    } else {
        std::for_each(step.moves.rbegin(), step.moves.rend(), run);
    }
    if (!project.saveFiles(touched, error)) {
        RCCFRG_LOG_ERROR("editor", "%s", error.c_str());
    }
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
    const auto fsPath = [](const std::string& utf8) { return std::filesystem::path(std::u8string(utf8.begin(), utf8.end())); };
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
                !core::writeFileAtomic(licenses, {reinterpret_cast<const std::uint8_t*>(renamed.data()), renamed.size()})) {
                error = licenses + ": не удалось записать";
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
    if (!m_undo.empty()) {
        EditStep step = std::move(m_undo.back());
        m_undo.pop_back();
        apply(project, step.before, m_touched);
        applyMoves(project, step, false, m_touched);
        m_redo.push_back(std::move(step));
    }
    return m_touched;
}

const std::vector<std::string>& History::redo(EditorProject& project) {
    m_touched.clear();
    if (!m_redo.empty()) {
        EditStep step = std::move(m_redo.back());
        m_redo.pop_back();
        apply(project, step.after, m_touched);
        applyMoves(project, step, true, m_touched);
        m_undo.push_back(std::move(step));
    }
    return m_touched;
}

void History::clear() {
    m_undo.clear();
    m_redo.clear();
}

Transaction::Transaction(EditorProject& project, std::string label, std::vector<std::string> paths)
    : m_project(&project) {
    m_step.label = std::move(label);
    for (std::string& path : paths) {
        touch(path);
    }
}

void Transaction::touch(const std::string& path) {
    if (m_project == nullptr || path.empty() ||
        std::any_of(m_step.before.begin(), m_step.before.end(), [&](const FileState& s) { return s.path == path; })) {
        return;
    }
    m_step.before.push_back({path, m_project->snapshot(path)});
    m_cleanBefore.push_back(!m_project->fileDirty(path));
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
    m_cleanBefore.clear();
    return changed;
}

std::vector<std::string> Transaction::paths() const {
    std::vector<std::string> paths;
    for (const FileState& state : m_step.before) {
        paths.push_back(state.path);
    }
    return paths;
}

void Transaction::cancel() {
    if (m_project != nullptr) {
        for (std::size_t i = 0; i < m_step.before.size(); ++i) {
            const FileState& before = m_step.before[i];
            if (m_project->snapshot(before.path) != before.content) {
                m_project->setDocument(before.path, before.content);
            }
            if (i < m_cleanBefore.size() && m_cleanBefore[i]) {
                m_project->markClean(before.path); // как было до правки — несохранённого нет
            }
        }
    }
    m_project = nullptr;
    m_step = {};
    m_cleanBefore.clear();
}

} // namespace rccfrg::editor
