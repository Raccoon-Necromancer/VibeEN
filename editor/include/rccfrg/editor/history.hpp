#pragma once

// Отмена и повтор: каждое действие — шаг истории с содержимым затронутых файлов до и после.
// Файлы проекта небольшие (карта 40×30 — десятки килобайт), поэтому шаг хранит документы
// целиком: так одним механизмом отменяются и мазок кистью, и создание или удаление карты.

#include <rccfrg/editor/project.hpp>

#include <deque>
#include <optional>
#include <string>
#include <vector>

namespace rccfrg::editor {

struct FileState {
    std::string path;
    std::optional<JsonDocument> content; // nullopt — файла нет
};

struct EditStep {
    std::string label;
    std::vector<FileState> before;
    std::vector<FileState> after;
    // Ключ серии: шаг с тем же ключом, что у последнего в истории, сливается с ним (серия нажатий
    // стрелок у кадра — один шаг, как мазок кисти; решение 8 плана M6c). Пусто — не сливается.
    std::string series;
};

class History {
public:
    static constexpr std::size_t kMaxSteps = 200;

    void push(EditStep step);
    [[nodiscard]] bool canUndo() const noexcept { return !m_undo.empty(); }
    [[nodiscard]] bool canRedo() const noexcept { return !m_redo.empty(); }
    [[nodiscard]] const std::string& undoLabel() const;
    [[nodiscard]] const std::string& redoLabel() const;
    // Затронутые файлы последнего отменённого или повторённого шага — чтобы обновить их отображение.
    const std::vector<std::string>& undo(EditorProject& project);
    const std::vector<std::string>& redo(EditorProject& project);
    void clear();
    [[nodiscard]] std::size_t size() const noexcept { return m_undo.size(); }

private:
    std::deque<EditStep> m_undo;
    std::vector<EditStep> m_redo;
    std::vector<std::string> m_touched;
};

// Правка: запоминает файлы до неё, после commit() кладёт шаг в историю (если что-то изменилось).
//
//   Transaction edit(project, "Карандаш", {mapPath});
//   ... project.edit(mapPath) ...
//   edit.commit(history);
class Transaction {
public:
    Transaction() = default;
    Transaction(EditorProject& project, std::string label, std::vector<std::string> paths);

    [[nodiscard]] bool active() const noexcept { return m_project != nullptr; }
    // Серия правок (EditStep::series): шаги с одним ключом подряд сливаются в один.
    void setSeries(std::string series) { m_step.series = std::move(series); }
    // Добавить файл, который тоже будет изменён (до первой его правки).
    void touch(const std::string& path);
    // true — шаг добавлен (файлы действительно изменились).
    bool commit(History& history);
    // Вернуть файлы как были и ничего не добавлять в историю.
    void cancel();

private:
    EditorProject* m_project = nullptr;
    EditStep m_step;
};

} // namespace rccfrg::editor
