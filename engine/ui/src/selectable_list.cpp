#include <rccfrg/ui/selectable_list.hpp>

#include <rccfrg/input/input.hpp>

#include <algorithm>
#include <cmath>

namespace rccfrg::ui {

using input::Action;

void SelectableList::setCount(int count) {
    count = std::max(0, count);
    if (count != m_count) {
        // Пункты добавились или пропали (последняя штука вещи кончилась — следующие сдвинулись):
        // выделение первым тапом — у прежнего пункта, иначе один тап подтвердил бы чужой.
        forgetTapSelection();
    }
    m_count = count;
    if (m_count == 0) {
        m_index = -1;
    } else {
        m_index = std::clamp(m_index < 0 ? 0 : m_index, 0, m_count - 1);
    }
    m_top = std::clamp(m_top, 0, maxTopRow());
}

void SelectableList::setColumns(int columns) {
    m_columns = std::max(1, columns);
    setCount(m_count);
}

void SelectableList::setVisibleRows(int rows) {
    const int visible = std::max(1, rows);
    const bool changed = visible != m_visibleRows;
    m_visibleRows = visible;
    m_top = std::clamp(m_top, 0, maxTopRow());
    if (changed) {
        ensureVisible();
    }
}

bool SelectableList::scrollBy(int rows) {
    const int top = m_top;
    setTopRow(m_top + rows);
    if (m_index >= 0) {
        const int row = m_index / m_columns;
        const int column = m_index % m_columns;
        if (row < m_top) {
            m_index = std::min(m_count - 1, m_top * m_columns + column);
        } else if (row >= m_top + m_visibleRows) {
            m_index = std::min(m_count - 1, (m_top + m_visibleRows - 1) * m_columns + column);
        }
    }
    return m_top != top;
}

void SelectableList::setIndex(int index) {
    // Экран сам ставит курсор — открыл список заново или сменил его содержимое (другой персонаж,
    // категория, режим магазина): выделение первым тапом — от прежнего списка, двойной тап
    // начинается заново. Иначе первый же тап по тому же номеру сразу подтверждал бы чужой пункт.
    forgetTapSelection();
    if (m_count == 0) {
        m_index = -1;
        return;
    }
    m_index = std::clamp(index, 0, m_count - 1);
    ensureVisible();
}

void SelectableList::restoreIndex(int index) {
    m_index = m_count == 0 ? -1 : std::clamp(index, 0, m_count - 1);
}

void SelectableList::setTopRow(int row) {
    m_top = std::clamp(row, 0, maxTopRow());
}

int SelectableList::maxTopRow() const noexcept {
    return std::max(0, rows() - m_visibleRows);
}

void SelectableList::ensureVisible() {
    if (m_index < 0) {
        return;
    }
    const int row = m_index / m_columns;
    if (row < m_top) {
        m_top = row;
    } else if (row >= m_top + m_visibleRows) {
        m_top = row - m_visibleRows + 1;
    }
    m_top = std::clamp(m_top, 0, maxTopRow());
}

bool SelectableList::moveTo(int index) {
    if (m_count == 0) {
        return false;
    }
    index = std::clamp(index, 0, m_count - 1);
    if (index == m_index) {
        return false;
    }
    m_index = index;
    ensureVisible();
    return true;
}

std::optional<int> SelectableList::itemAt(const ListGeometry& geometry, float x, float y) const {
    const render::RectF& c = geometry.content;
    if (x < c.x || y < c.y || x >= c.x + c.width || y >= c.y + c.height || geometry.rowHeight <= 0.0f) {
        return std::nullopt;
    }
    const int row = static_cast<int>((y - c.y) / geometry.rowHeight);
    if (row >= m_visibleRows) {
        return std::nullopt;
    }
    const float columnWidth = c.width / static_cast<float>(m_columns);
    const int column = std::min(m_columns - 1, static_cast<int>((x - c.x) / columnWidth));
    const int index = (m_top + row) * m_columns + column;
    if (index >= m_count) {
        return std::nullopt;
    }
    return index;
}

std::optional<render::RectF> SelectableList::itemRect(const ListGeometry& geometry, int index) const {
    if (index < 0 || index >= m_count) {
        return std::nullopt;
    }
    const int row = index / m_columns - m_top;
    if (row < 0 || row >= m_visibleRows) {
        return std::nullopt;
    }
    const int column = index % m_columns;
    const render::RectF& c = geometry.content;
    const float columnWidth = c.width / static_cast<float>(m_columns);
    const float left = std::round(c.x + columnWidth * static_cast<float>(column));
    const float right = std::round(c.x + columnWidth * static_cast<float>(column + 1));
    const float top = std::round(c.y + geometry.rowHeight * static_cast<float>(row));
    return render::RectF{left, top, right - left, std::round(geometry.rowHeight)};
}

ListResult SelectableList::update(const input::Input& in, const ListGeometry& geometry, bool keys) {
    ListResult result;
    if (!keys) {
        m_touch.reset();
        m_tapSelected = -1; // вернулись к списку — выделять заново
        return result;
    }
    // Скрытый курсор: первая клавиша направления или «действие» только показывает его.
    if (m_cursorHidden && (in.isTriggered(Action::Up) || in.isTriggered(Action::Down) || in.isTriggered(Action::Left) ||
                           in.isTriggered(Action::Right) || in.isTriggered(Action::Ok))) {
        m_cursorHidden = false;
        ensureVisible();
        result.moved = true;
        if (in.isTriggered(Action::Cancel)) {
            result.event = ListEvent::Cancel;
        }
        return result;
    }

    // --- клавиши, крестовина, стик ---
    if (m_count > 0) {
        const int before = m_index;
        if (in.isRepeated(Action::Down)) {
            const int next = m_index + m_columns;
            if (next < m_count) {
                moveTo(next);
            } else if (m_index / m_columns < rows() - 1) {
                moveTo(m_count - 1); // под курсором пусто в неполной последней строке
            } else if (in.isTriggered(Action::Down)) {
                moveTo(m_index % m_columns); // с последней строки — на первую
            }
        } else if (in.isRepeated(Action::Up)) {
            const int previous = m_index - m_columns;
            if (previous >= 0) {
                moveTo(previous);
            } else if (in.isTriggered(Action::Up)) {
                // С первой строки — на последнюю (в той же колонке, если она там есть).
                const int column = m_index % m_columns;
                const int lastRow = rows() - 1;
                moveTo(std::min(m_count - 1, lastRow * m_columns + column));
            }
        }
        if (m_columns > 1) {
            if (in.isRepeated(Action::Right) && m_index % m_columns < m_columns - 1 && m_index + 1 < m_count) {
                moveTo(m_index + 1);
            } else if (in.isRepeated(Action::Left) && m_index % m_columns > 0) {
                moveTo(m_index - 1);
            }
        }
        result.moved = m_index != before;
        if (result.moved) {
            m_tapSelected = -1;
        }
    }
    if (in.isTriggered(Action::PageDown)) {
        result.event = ListEvent::PageDown;
    } else if (in.isTriggered(Action::PageUp)) {
        result.event = ListEvent::PageUp;
    }
    if (in.isTriggered(Action::Ok) && m_count > 0) {
        result.event = ListEvent::Ok;
    } else if (in.isTriggered(Action::Cancel)) {
        result.event = ListEvent::Cancel;
    }

    // --- указатель ---
    const input::PointerState& pointer = in.pointer();
    const float x = pointer.x - geometry.outputX;
    const float y = pointer.y - geometry.outputY;
    const render::RectF& c = geometry.content;
    const bool inside = x >= c.x && y >= c.y && x < c.x + c.width && y < c.y + c.height;

    // Колесо: строка за щелчок.
    if (pointer.wheel != 0.0f && inside) {
        m_wheel += pointer.wheel;
        const int rowsToScroll = static_cast<int>(m_wheel);
        if (rowsToScroll != 0) {
            m_wheel -= static_cast<float>(rowsToScroll);
            const int top = m_top;
            setTopRow(m_top - rowsToScroll);
            result.scrolled = m_top != top;
            // Курсор остаётся среди видимых строк.
            if (m_index >= 0) {
                const int row = m_index / m_columns;
                const int column = m_index % m_columns;
                if (row < m_top) {
                    result.moved = moveTo(m_top * m_columns + column) || result.moved;
                } else if (row >= m_top + m_visibleRows) {
                    result.moved = moveTo((m_top + m_visibleRows - 1) * m_columns + column) || result.moved;
                }
            }
        }
    }

    // Наведение мышью: только если мышь сдвинулась, пока список на экране (иначе курсор прыгал бы
    // под неподвижную мышь при открытии окна).
    if (!m_mouseKnown) {
        m_mouseKnown = true;
        m_lastMouseX = pointer.x;
        m_lastMouseY = pointer.y;
    } else if (pointer.device == input::Device::Mouse && !pointer.pressed &&
               (pointer.x != m_lastMouseX || pointer.y != m_lastMouseY)) {
        m_lastMouseX = pointer.x;
        m_lastMouseY = pointer.y;
        if (const std::optional<int> hovered = itemAt(geometry, x, y)) {
            result.moved = moveTo(*hovered) || result.moved;
            m_tapSelected = *hovered; // для мыши наведение — это выделение: щелчок сразу выбирает
            m_cursorHidden = false;
        }
    }

    // Нажатие: тап или начало свайпа.
    if (pointer.triggered) {
        m_touch.reset();
        if (inside) {
            m_touch = Touch{y, m_top, itemAt(geometry, x, y), false};
        }
    }
    if (m_touch && pointer.pressed && !pointer.released) {
        const float dy = y - m_touch->startY;
        if (!m_touch->dragging && std::abs(dy) >= geometry.dragThreshold) {
            m_touch->dragging = true;
        }
        if (m_touch->dragging && geometry.rowHeight > 0.0f) {
            // Палец тянет список: вниз — к началу.
            const int top = m_top;
            setTopRow(m_touch->startTop - static_cast<int>(std::lround(dy / geometry.rowHeight)));
            result.scrolled = result.scrolled || m_top != top;
        }
    }
    if (m_touch && pointer.released) {
        const Touch touch = *m_touch;
        m_touch.reset();
        if (!touch.dragging && touch.item) {
            if (const std::optional<int> item = itemAt(geometry, x, y); item && *item == *touch.item) {
                const bool wasHidden = m_cursorHidden;
                m_cursorHidden = false;
                result.tapped = true;
                result.moved = moveTo(*item) || result.moved || wasHidden;
                if (m_tapToConfirm && m_tapSelected != *item) {
                    m_tapSelected = *item; // первый тап — только выделить
                } else {
                    m_tapSelected = *item; // остаётся выделенным: следующий тап по нему — снова Ok
                    result.event = ListEvent::Ok;
                    result.touch = true;
                }
            }
        }
    }
    return result;
}

} // namespace rccfrg::ui
