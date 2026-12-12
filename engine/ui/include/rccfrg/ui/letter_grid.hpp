#pragma once

#include <rccfrg/data/controls.hpp>
#include <rccfrg/render/renderer.hpp>
#include <rccfrg/ui/ui_kit.hpp>

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace rccfrg::input {
class Input;
}

namespace rccfrg::ui {

// Команды сетки букв — колонка справа от букв.
enum class GridCommand : std::uint8_t { Space, Erase, Page, Keyboard, Reset, Done, Count };

inline constexpr std::size_t kGridCommandCount = static_cast<std::size_t>(GridCommand::Count);

// Что выбрали в сетке за шаг. Смену страницы сетка делает сама.
enum class GridEvent : std::uint8_t { None, Letter, Space, Erase, Keyboard, Reset, Done };

struct GridStep {
    GridEvent event = GridEvent::None;
    std::string letter; // у Letter
    bool moved = false; // курсор сдвинулся или сменилась страница — звук курсора
};

// Подписи команд по GridCommand.
struct GridLabels {
    std::array<std::string, kGridCommandCount> commands;
};

// Сетка букв (M16b, решение 5 плана M16): набор текста геймпадом и экранным геймпадом, без клавиатуры. Страницы — по
// языку или из проекта (data/controls.hpp), каждая графема страницы — клетка. Сверху — вкладки страниц, справа от букв
// — колонка команд.
//
// Курсор — клавиши, крестовина и стик, с автоповтором (как у SelectableList): ↑/↓ — строка букв (с последней строки на
// первую и обратно — одиночным нажатием), ←/→ — буква в строке; справа от строки — колонка команд, с её правого края и
// с левого края строки — переход по кругу (одиночным нажатием). В колонке команд ↑/↓ — команда, ← — назад к буквам. Под
// курсором пусто в неполной последней строке — курсор встаёт на её последнюю букву. PageUp/PageDown и команда
// «Страница» — другая страница (по кругу), «действие» — буква или команда, «отмена» — стереть букву, «меню» — курсор на
// «Готово». Букв больше, чем помещается, — строки прокручиваются за курсором, колонка команд стоит на месте.
class LetterGrid {
public:
    struct Page {
        std::string label;
        int columns = 10;
        std::vector<std::string> letters; // графемы
    };

    // Страницы (буквы делятся на графемы; страница без букв пропускается) — курсор на первую букву первой страницы.
    void setPages(std::span<const data::LetterPage> pages);
    // Команды колонки по порядку; «Страница» — только у сетки из нескольких страниц.
    void setCommands(std::span<const GridCommand> commands);

    [[nodiscard]] const std::vector<Page>& pages() const noexcept { return m_pages; }
    [[nodiscard]] int pageCount() const noexcept { return static_cast<int>(m_pages.size()); }
    [[nodiscard]] int page() const noexcept { return m_page; }
    void setPage(int page);
    [[nodiscard]] std::span<const GridCommand> commands() const noexcept { return m_commands; }

    // Курсор: на букве (строка и колонка страницы) или на команде.
    [[nodiscard]] bool onCommands() const noexcept { return m_onCommands || m_pages.empty(); }
    [[nodiscard]] int row() const noexcept { return m_row; }
    [[nodiscard]] int column() const noexcept { return m_column; }
    // Команда под курсором; курсор на букве — Count.
    [[nodiscard]] GridCommand command() const noexcept;
    // Буква под курсором; курсор на команде — пусто.
    [[nodiscard]] std::string_view letter() const noexcept;
    void selectLetter(int row, int column);
    // Курсор на команду (нет её в колонке — не двигается).
    void selectCommand(GridCommand command);

    // Строки сетки: у самой длинной страницы, но не меньше команд, — раскладка не прыгает при смене страницы.
    [[nodiscard]] int rows() const noexcept;
    // Строк букв видно (раскладка экрана; не меньше команд) и первая видимая.
    void setVisibleRows(int rows);
    [[nodiscard]] int visibleRows() const noexcept { return m_visibleRows; }
    [[nodiscard]] int topRow() const noexcept { return m_top; }
    // Строк букв у страницы и букв в её строке.
    [[nodiscard]] int pageRows(int page) const noexcept;
    [[nodiscard]] int rowLength(int page, int row) const noexcept;

    GridStep update(const input::Input& in);

    // Вкладки, буквы и команды в rect (пиксели прохода UI, без рамки окна); pulse — «дыхание» курсора. Высота строки —
    // по rect и видимым строкам.
    void draw(const UiPainter& painter, const render::RectF& rect, const GridLabels& labels, float pulse) const;
    // Высота вкладок страниц в лп (у сетки из одной страницы их нет).
    [[nodiscard]] float tabsHeight() const noexcept;

private:
    [[nodiscard]] int commandIndex() const noexcept;
    void clampCursor();
    void ensureVisible();
    // Курсор в буквы на видимую строку visualRow колонки команд: к последней букве строки (fromRight) или к первой.
    void enterLetters(int visualRow, bool fromRight);

    std::vector<Page> m_pages;
    std::vector<GridCommand> m_commands;
    int m_page = 0;
    bool m_onCommands = false;
    int m_row = 0;
    int m_column = 0;
    int m_command = 0;
    int m_visibleRows = 1;
    int m_top = 0;
};

} // namespace rccfrg::ui
