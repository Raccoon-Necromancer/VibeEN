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
    bool scrolled = false;
    bool touch = false; // Ok пришёл от тапа или щелчка мыши, а не от кнопки
    bool tapped = false; // в этом шаге тап по пункту (с Ok или только выделение)
};

// Где на экране пункты: область пунктов в координатах прохода UI (физические пиксели от угла
// области вывода), высота строки и ширина колонки, сдвиг области вывода в окне (координаты
// указателя — от угла окна), порог свайпа.
struct ListGeometry {
    render::RectF content;
    float rowHeight = 1.0f;
    float outputX = 0.0f;
    float outputY = 0.0f;
    float dragThreshold = 12.0f; // в пикселях; касание, сдвинувшееся меньше, — тап
};

// Курсор и прокрутка списка или сетки (11.3) — без рисования, чтобы проверять без окна.
//
// Клавиши, крестовина и стик: ↑/↓ — строка (с автоповтором; от края по одиночному нажатию —
// на другой край), ←/→ — колонка в сетке, «действие» — Ok, «отмена» — Cancel, PageUp/PageDown —
// события (их обрабатывает экран). Мышь: наведение двигает курсор, колесо прокручивает, щелчок
// по пункту — Ok. Касание: тап по пункту — выбрать его и Ok, вертикальный свайп — прокрутка.
class SelectableList {
public:
    // Число пунктов, колонки, видимые строки. Прокрутку они только зажимают в допустимые
    // пределы и не возвращают к курсору — иначе свайп отменялся бы каждый кадр. Исключение —
    // смена числа видимых строк (изменился размер окна): курсор остаётся на виду. Другое число
    // пунктов (вещь кончилась, продана) начинает двойной тап заново: под выделенным номером теперь
    // может быть другой пункт.
    void setCount(int count);
    void setColumns(int columns);
    void setVisibleRows(int rows);

    // Двойной тап: первый тап по пункту выделяет его, второй по выделенному — Ok (предметы,
    // снаряжение, товары: сначала видно описание и сравнение). Иначе тап — сразу Ok.
    void setTapToConfirm(bool enabled) noexcept { m_tapToConfirm = enabled; }
    // Забыть выделение первым тапом: экран видит, что пункты сменились, хоть их и столько же.
    void forgetTapSelection() noexcept { m_tapSelected = -1; }
    // Спрятать курсор (список открыли пальцем, ничего ещё не выбрано). Клавиша или тап его покажут;
    // пока он скрыт, клавиша «действие» только показывает его.
    void hideCursor() noexcept { m_cursorHidden = true; }
    [[nodiscard]] bool cursorHidden() const noexcept { return m_cursorHidden; }
    // Прокрутить на rows строк (кнопки ▲/▼); курсор остаётся среди видимых строк. true — сдвинулось.
    bool scrollBy(int rows);

    [[nodiscard]] int count() const noexcept { return m_count; }
    [[nodiscard]] int columns() const noexcept { return m_columns; }
    [[nodiscard]] int visibleRows() const noexcept { return m_visibleRows; }
    [[nodiscard]] int rows() const noexcept { return (m_count + m_columns - 1) / m_columns; }
    // -1 — список пуст.
    [[nodiscard]] int index() const noexcept { return m_index; }
    void setIndex(int index);
    // Вернуть курсор после раскладки (пункт тот же, число пунктов могло измениться) — без прокрутки
    // к нему: экран раскладывается каждый кадр, и setIndex возвращал бы к курсору список, который
    // только что прокрутили свайпом.
    void restoreIndex(int index);
    [[nodiscard]] int topRow() const noexcept { return m_top; }
    void setTopRow(int row);
    [[nodiscard]] int maxTopRow() const noexcept;
    [[nodiscard]] bool canScrollUp() const noexcept { return m_top > 0; }
    [[nodiscard]] bool canScrollDown() const noexcept { return m_top < maxTopRow(); }

    // Пункт в точке (координаты прохода UI); nullopt — мимо пунктов.
    [[nodiscard]] std::optional<int> itemAt(const ListGeometry& geometry, float x, float y) const;
    // Прямоугольник пункта на экране (если пункт виден).
    [[nodiscard]] std::optional<render::RectF> itemRect(const ListGeometry& geometry, int index) const;

    // Шаг ввода. keys == false — список не в фокусе: клавиши не трогает, указатель тоже.
    ListResult update(const input::Input& input, const ListGeometry& geometry, bool keys = true);
    // Забыть начатое касание (экран сменился).
    void cancelTouch() noexcept { m_touch.reset(); }

private:
    struct Touch {
        float startY = 0.0f;
        int startTop = 0;
        std::optional<int> item;
        bool dragging = false;
    };

    void ensureVisible();
    bool moveTo(int index);

    int m_count = 0;
    int m_columns = 1;
    int m_visibleRows = 1;
    int m_index = -1;
    int m_top = 0;
    std::optional<Touch> m_touch;
    bool m_tapToConfirm = false;
    bool m_cursorHidden = false;
    int m_tapSelected = -1; // пункт, выделенный первым тапом (двойной тап)
    bool m_mouseKnown = false;
    float m_lastMouseX = -1.0f;
    float m_lastMouseY = -1.0f;
    float m_wheel = 0.0f; // накопленная дробная прокрутка колесом
};

} // namespace rccfrg::ui
