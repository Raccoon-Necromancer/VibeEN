#include <rccfrg/editor/history.hpp>

#include <algorithm>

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

} // namespace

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
}

bool Transaction::commit(History& history) {
    if (m_project == nullptr) {
        return false;
    }
    bool changed = false;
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

void Transaction::cancel() {
    if (m_project != nullptr) {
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
