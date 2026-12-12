#include <rccfrg/ui/letter_grid.hpp>

#include <rccfrg/input/input.hpp>
#include <rccfrg/render/graphemes.hpp>

#include <algorithm>
#include <cmath>
#include <tuple>

namespace rccfrg::ui {

using input::Action;
using render::Color;
using render::RectF;

namespace {

// Размеры в лп интерфейса.
constexpr float kTabs = 36.0f; // вкладки страниц
constexpr float kTabGap = 6.0f;
constexpr float kTabPad = 14.0f;
constexpr float kLetterFont = 26.0f;
constexpr float kCommandFont = 22.0f;
constexpr float kTabFont = 20.0f;
constexpr float kMaxCell = 58.0f; // ширина клетки буквы
constexpr float kCommandPad = 18.0f; // отступ подписи команды от краёв строки
constexpr float kMinCommandsWidth = 150.0f;
constexpr float kColumnGap = 14.0f; // между буквами и командами

} // namespace

void LetterGrid::setPages(std::span<const data::LetterPage> pages) {
    m_pages.clear();
    for (const data::LetterPage& source : pages) {
        Page page;
        page.label = source.label;
        page.columns = std::clamp(source.columns, 1, data::kMaxLetterColumns);
        const std::vector<std::size_t> bounds = render::graphemeBoundaries(source.letters);
        for (std::size_t i = 0; i + 1 < bounds.size(); ++i) {
            page.letters.emplace_back(source.letters.substr(bounds[i], bounds[i + 1] - bounds[i]));
        }
        if (!page.letters.empty()) {
            m_pages.push_back(std::move(page));
        }
    }
    m_page = 0;
    m_row = 0;
    m_column = 0;
    m_top = 0;
    m_onCommands = m_pages.empty();
    clampCursor();
}

void LetterGrid::setCommands(std::span<const GridCommand> commands) {
    m_commands.clear();
    for (const GridCommand command : commands) {
        if (command == GridCommand::Page && m_pages.size() < 2) {
            continue;
        }
        if (command != GridCommand::Count) {
            m_commands.push_back(command);
        }
    }
    m_command = std::clamp(m_command, 0, std::max(0, static_cast<int>(m_commands.size()) - 1));
}

void LetterGrid::setPage(int page) {
    if (m_pages.empty()) {
        return;
    }
    m_page = std::clamp(page, 0, pageCount() - 1);
    clampCursor();
}

GridCommand LetterGrid::command() const noexcept {
    if (!onCommands() || m_commands.empty()) {
        return GridCommand::Count;
    }
    return m_commands[static_cast<std::size_t>(commandIndex())];
}

std::string_view LetterGrid::letter() const noexcept {
    if (onCommands()) {
        return {};
    }
    const Page& page = m_pages[static_cast<std::size_t>(m_page)];
    const int index = m_row * page.columns + m_column;
    return index < static_cast<int>(page.letters.size())
               ? std::string_view(page.letters[static_cast<std::size_t>(index)])
               : std::string_view();
}

void LetterGrid::selectLetter(int row, int column) {
    if (m_pages.empty()) {
        return;
    }
    m_onCommands = false;
    m_row = row;
    m_column = column;
    clampCursor();
}

void LetterGrid::selectCommand(GridCommand command) {
    const auto it = std::find(m_commands.begin(), m_commands.end(), command);
    if (it != m_commands.end()) {
        m_onCommands = true;
        m_command = static_cast<int>(it - m_commands.begin());
    }
}

int LetterGrid::pageRows(int page) const noexcept {
    if (page < 0 || page >= pageCount()) {
        return 0;
    }
    const Page& p = m_pages[static_cast<std::size_t>(page)];
    return (static_cast<int>(p.letters.size()) + p.columns - 1) / p.columns;
}

int LetterGrid::rowLength(int page, int row) const noexcept {
    if (page < 0 || page >= pageCount() || row < 0) {
        return 0;
    }
    const Page& p = m_pages[static_cast<std::size_t>(page)];
    return std::clamp(static_cast<int>(p.letters.size()) - row * p.columns, 0, p.columns);
}

int LetterGrid::rows() const noexcept {
    int rows = static_cast<int>(m_commands.size());
    for (int page = 0; page < pageCount(); ++page) {
        rows = std::max(rows, pageRows(page));
    }
    return std::max(1, rows);
}

void LetterGrid::setVisibleRows(int rows) {
    m_visibleRows = std::max({1, rows, static_cast<int>(m_commands.size())});
    ensureVisible();
}

float LetterGrid::tabsHeight() const noexcept {
    return m_pages.size() > 1 ? kTabs : 0.0f;
}

int LetterGrid::commandIndex() const noexcept {
    return std::clamp(m_command, 0, std::max(0, static_cast<int>(m_commands.size()) - 1));
}

void LetterGrid::clampCursor() {
    if (m_pages.empty()) {
        m_onCommands = true;
        m_row = 0;
        m_column = 0;
        m_top = 0;
        return;
    }
    m_row = std::clamp(m_row, 0, pageRows(m_page) - 1);
    m_column = std::clamp(m_column, 0, rowLength(m_page, m_row) - 1);
    ensureVisible();
}

void LetterGrid::ensureVisible() {
    const int rows = pageRows(m_page);
    if (!m_onCommands) {
        if (m_row < m_top) {
            m_top = m_row;
        } else if (m_row >= m_top + m_visibleRows) {
            m_top = m_row - m_visibleRows + 1;
        }
    }
    m_top = std::clamp(m_top, 0, std::max(0, rows - m_visibleRows));
}

void LetterGrid::enterLetters(int visualRow, bool fromRight) {
    m_onCommands = false;
    m_row = std::clamp(m_top + visualRow, 0, pageRows(m_page) - 1);
    m_column = fromRight ? rowLength(m_page, m_row) - 1 : 0;
    clampCursor();
}

GridStep LetterGrid::update(const input::Input& in) {
    GridStep step;
    const auto before = std::make_tuple(m_page, onCommands(), m_row, m_column, commandIndex());
    const int count = static_cast<int>(m_commands.size());
    if (pageCount() > 1) {
        if (in.isTriggered(Action::PageDown)) {
            setPage((m_page + 1) % pageCount());
        } else if (in.isTriggered(Action::PageUp)) {
            setPage((m_page + pageCount() - 1) % pageCount());
        }
    }
    if (!onCommands()) {
        const int rows = pageRows(m_page);
        if (in.isRepeated(Action::Down)) {
            if (m_row + 1 < rows) {
                ++m_row;
            } else if (in.isTriggered(Action::Down)) {
                m_row = 0; // с последней строки — на первую
            }
        } else if (in.isRepeated(Action::Up)) {
            if (m_row > 0) {
                --m_row;
            } else if (in.isTriggered(Action::Up)) {
                m_row = rows - 1;
            }
        }
        m_column = std::min(m_column, rowLength(m_page, m_row) - 1); // неполная последняя строка
        ensureVisible();
        if (in.isRepeated(Action::Right)) {
            if (m_column + 1 < rowLength(m_page, m_row)) {
                ++m_column;
            } else if (count > 0) {
                // Справа от строки — команды, напротив неё (видимая строка).
                m_onCommands = true;
                m_command = std::clamp(m_row - m_top, 0, count - 1);
            }
        } else if (in.isRepeated(Action::Left)) {
            if (m_column > 0) {
                --m_column;
            } else if (in.isTriggered(Action::Left) && count > 0) {
                m_onCommands = true; // с левого края — по кругу на команды
                m_command = std::clamp(m_row - m_top, 0, count - 1);
            }
        }
    } else if (count > 0) {
        if (in.isRepeated(Action::Down)) {
            if (m_command + 1 < count) {
                ++m_command;
            } else if (in.isTriggered(Action::Down)) {
                m_command = 0;
            }
        } else if (in.isRepeated(Action::Up)) {
            if (m_command > 0) {
                --m_command;
            } else if (in.isTriggered(Action::Up)) {
                m_command = count - 1;
            }
        }
        if (!m_pages.empty()) {
            if (in.isRepeated(Action::Left)) {
                enterLetters(m_command, true);
            } else if (in.isTriggered(Action::Right)) {
                enterLetters(m_command, false); // с правого края — по кругу к началу строки
            }
        }
    }
    if (in.isTriggered(Action::Menu)) {
        selectCommand(GridCommand::Done);
    }
    step.moved = before != std::make_tuple(m_page, onCommands(), m_row, m_column, commandIndex());

    if (in.isTriggered(Action::Ok)) {
        if (!onCommands()) {
            step.event = GridEvent::Letter;
            step.letter = std::string(letter());
        } else {
            switch (command()) {
            case GridCommand::Space:
                step.event = GridEvent::Space;
                break;
            case GridCommand::Erase:
                step.event = GridEvent::Erase;
                break;
            case GridCommand::Page:
                setPage((m_page + 1) % std::max(1, pageCount()));
                step.moved = true;
                break;
            case GridCommand::Keyboard:
                step.event = GridEvent::Keyboard;
                break;
            case GridCommand::Reset:
                step.event = GridEvent::Reset;
                break;
            case GridCommand::Done:
                step.event = GridEvent::Done;
                break;
            case GridCommand::Count:
                break;
            }
        }
    } else if (in.isTriggered(Action::Cancel)) {
        step.event = GridEvent::Erase;
    }
    return step;
}

void LetterGrid::draw(const UiPainter& painter, const RectF& rect, const GridLabels& labels, float pulse) const {
    const Color text = painter.color("text", colors::kText);
    const Color accent = painter.color("accent", colors::kAccent);
    const Color muted = painter.color("muted", colors::kMuted);

    // Вкладки страниц: нынешняя — цветом акцента и чертой снизу.
    float top = rect.y;
    if (m_pages.size() > 1) {
        const float tabs = painter.px(kTabs);
        float x = rect.x;
        const float line = std::max(1.0f, std::round(painter.px(2.0f)));
        for (int i = 0; i < pageCount(); ++i) {
            const std::string& label = m_pages[static_cast<std::size_t>(i)].label;
            const float width = std::round(painter.textWidth(label, kTabFont) + painter.px(kTabPad) * 2.0f);
            const bool current = i == m_page;
            if (current) {
                painter.fill({x, top + tabs - line * 2.0f, width, line}, accent);
            }
            painter.textIn(label, {x, top, width, tabs - line * 2.0f}, kTabFont, current ? accent : muted,
                           render::TextAlign::Center);
            x += width + painter.px(kTabGap);
        }
        top += tabs;
    }
    const float bodyHeight = rect.y + rect.height - top;
    const float rowHeight = std::floor(bodyHeight / static_cast<float>(std::max(1, m_visibleRows)));

    // Колонка команд справа: ширина — по самой длинной подписи.
    float commandsWidth = 0.0f;
    if (!m_commands.empty()) {
        commandsWidth = painter.px(kMinCommandsWidth);
        for (const GridCommand command : m_commands) {
            const std::string& label = labels.commands[static_cast<std::size_t>(command)];
            commandsWidth =
                std::max(commandsWidth, painter.textWidth(label, kCommandFont) + painter.px(kCommandPad) * 2);
        }
        commandsWidth = std::round(std::min(commandsWidth, rect.width * 0.45f));
        const float x = rect.x + rect.width - commandsWidth;
        for (std::size_t i = 0; i < m_commands.size(); ++i) {
            const RectF row{x, top + rowHeight * static_cast<float>(i), commandsWidth, rowHeight};
            if (onCommands() && static_cast<int>(i) == commandIndex()) {
                painter.cursor(row, pulse);
            }
            const float inset = painter.px(kCommandPad);
            const GridCommand command = m_commands[i];
            painter.textIn(labels.commands[static_cast<std::size_t>(command)],
                           {row.x + inset, row.y, row.width - inset * 2.0f, row.height}, kCommandFont,
                           command == GridCommand::Done ? accent : text);
        }
    }
    if (m_pages.empty()) {
        return;
    }

    // Буквы: клетки по колонкам страницы, блок — посередине области слева от команд.
    const Page& page = m_pages[static_cast<std::size_t>(m_page)];
    const float lettersWidth = rect.width - commandsWidth - (commandsWidth > 0.0f ? painter.px(kColumnGap) : 0.0f);
    const float cell = std::floor(std::min(painter.px(kMaxCell), lettersWidth / static_cast<float>(page.columns)));
    const float left = std::round(rect.x + (lettersWidth - cell * static_cast<float>(page.columns)) / 2.0f);
    const int rows = pageRows(m_page);
    for (int visual = 0; visual < m_visibleRows && m_top + visual < rows; ++visual) {
        const int row = m_top + visual;
        for (int column = 0; column < rowLength(m_page, row); ++column) {
            const RectF box{left + cell * static_cast<float>(column), top + rowHeight * static_cast<float>(visual),
                            cell, rowHeight};
            const bool selected = !onCommands() && row == m_row && column == m_column;
            if (selected) {
                painter.cursor(box, pulse);
            }
            const int index = row * page.columns + column;
            painter.textIn(page.letters[static_cast<std::size_t>(index)], box, kLetterFont, selected ? accent : text,
                           render::TextAlign::Center);
        }
    }
    // Строки за краем — стрелки прокрутки у букв.
    const float arrowX = left + cell * static_cast<float>(page.columns) / 2.0f;
    if (m_top > 0) {
        painter.arrow(arrowX, top - painter.px(4.0f), 14.0f, true);
    }
    if (m_top + m_visibleRows < rows) {
        painter.arrow(arrowX, top + rowHeight * static_cast<float>(m_visibleRows) + painter.px(4.0f), 14.0f, false);
    }
}

} // namespace rccfrg::ui
