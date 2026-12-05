#pragma once

#include <rccfrg/render/renderer.hpp>

#include <optional>

namespace rccfrg::input {
class Input;
}

namespace rccfrg::ui {

// Что произошло со списком за шаг.
enum class ListEvent { None, Ok, Cancel, PageUp, PageDown };

struct ListResult {
    ListEvent event = ListEvent::None;
    bool moved = false; // курсор сдвинулся (для звука курсора)
};

// Где на экране пункты: область пунктов в координатах прохода UI (физические пиксели от угла
// области вывода) и высота строки.
struct ListGeometry {
    render::RectF content;
    float rowHeight = 1.0f;
};

// Курсор и прокрутка списка или сетки (11.3) — без рисования, чтобы проверять без окна.
//
// Клавиши, крестовина и стик: ↑/↓ — строка (с автоповтором; от края по одиночному нажатию —
// на другой край), ←/→ — колонка в сетке, «действие» — Ok, «отмена» — Cancel, PageUp/PageDown —
// события (их обрабатывает экран). Список прокручивается за курсором.
class SelectableList {
public:
    // Число пунктов, колонки, видимые строки. Прокрутку они только зажимают в допустимые
    // пределы; смена числа видимых строк (изменился размер окна) оставляет курсор на виду.
    void setCount(int count);
    void setColumns(int columns);
    void setVisibleRows(int rows);

    [[nodiscard]] int count() const noexcept { return m_count; }
    [[nodiscard]] int columns() const noexcept { return m_columns; }
    [[nodiscard]] int visibleRows() const noexcept { return m_visibleRows; }
    [[nodiscard]] int rows() const noexcept { return (m_count + m_columns - 1) / m_columns; }
    // -1 — список пуст.
    [[nodiscard]] int index() const noexcept { return m_index; }
    void setIndex(int index);
    // Вернуть курсор после раскладки (пункт тот же, число пунктов могло измениться) — без прокрутки
    // к нему: экран раскладывается каждый кадр, а прокрутку у списка задали раньше (setTopRow).
    void restoreIndex(int index);
    [[nodiscard]] int topRow() const noexcept { return m_top; }
    void setTopRow(int row);
    [[nodiscard]] int maxTopRow() const noexcept;
    [[nodiscard]] bool canScrollUp() const noexcept { return m_top > 0; }
    [[nodiscard]] bool canScrollDown() const noexcept { return m_top < maxTopRow(); }

    // Прямоугольник пункта на экране (если пункт виден).
    [[nodiscard]] std::optional<render::RectF> itemRect(const ListGeometry& geometry, int index) const;

    // Шаг ввода. focused == false — список не в фокусе: клавиши его не трогают.
    ListResult update(const input::Input& input, bool focused = true);

private:
    void ensureVisible();
    bool moveTo(int index);

    int m_count = 0;
    int m_columns = 1;
    int m_visibleRows = 1;
    int m_index = -1;
    int m_top = 0;
};

} // namespace rccfrg::ui
