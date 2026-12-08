#pragma once

#include <rccfrg/data/direction.hpp>

#include <cstddef>
#include <cstdint>
#include <vector>

namespace rccfrg::data {
struct MapDef;
class MapTileTable;
} // namespace rccfrg::data

namespace rccfrg::physics {

using data::Direction;

struct Cell {
    int x = 0;
    int y = 0;

    friend bool operator==(const Cell&, const Cell&) = default;
};

[[nodiscard]] constexpr Cell neighbor(Cell cell, Direction direction) noexcept {
    return {cell.x + data::directionDx(direction), cell.y + data::directionDy(direction)};
}

// Проходимость клеток карты по свойствам тайлов (docs/architecture/03-physics.md, 3.1). Свойства клетки —
// свойства её тайла палитры, автотайла или анитайла по таблице тайлов карты (data/tile_table.hpp, M11a).
//
// Решает верхний непустой тайл, не помеченный «над персонажем»: стена закрывает клетку со всех
// сторон, проходимый тайл может закрывать отдельные стороны. Клетка, где решающего тайла нет
// (пустота), непроходима.
//
// Зацикленная карта (M13c): по зацикленной оси за краем — клетка с другой стороны карты. Соседа клетки даёт next,
// кратчайший сдвиг между клетками (он может идти через край) — offset; сами клетки всегда в пределах карты.
class PassabilityGrid {
public:
    PassabilityGrid() = default;
    PassabilityGrid(int width, int height); // все клетки проходимы — для тестов и генераторов

    [[nodiscard]] static PassabilityGrid build(const data::MapDef& map, const data::MapTileTable& table);

    [[nodiscard]] int width() const noexcept { return m_width; }
    [[nodiscard]] int height() const noexcept { return m_height; }
    [[nodiscard]] bool contains(Cell cell) const noexcept {
        return cell.x >= 0 && cell.y >= 0 && cell.x < m_width && cell.y < m_height;
    }

    // Зацикливание по осям (карта версии 4, "loop").
    void setLoop(bool x, bool y) noexcept {
        m_loopX = x;
        m_loopY = y;
    }
    [[nodiscard]] bool loopX() const noexcept { return m_loopX; }
    [[nodiscard]] bool loopY() const noexcept { return m_loopY; }
    // Клетка по модулю размера карты по зацикленным осям; по незацикленной — как есть (за краем — за краем).
    [[nodiscard]] Cell wrap(Cell cell) const noexcept;
    // Соседняя клетка по направлению — с переводом через край зацикленной оси.
    [[nodiscard]] Cell next(Cell cell, Direction direction) const noexcept { return wrap(neighbor(cell, direction)); }
    // Кратчайший сдвиг из from в to: по зацикленной оси — через край, если так ближе (при равенстве — без края).
    [[nodiscard]] Cell offset(Cell from, Cell to) const noexcept;
    // Расстояние в шагах по 4 направлениям (манхэттенское) — по кратчайшему сдвигу.
    [[nodiscard]] int distance(Cell from, Cell to) const noexcept;

    // Закрытые стороны клетки. За краем карты закрыто всё.
    [[nodiscard]] data::SideMask blockedSides(Cell cell) const noexcept;
    [[nodiscard]] int terrainTag(Cell cell) const noexcept;

    // Можно ли шагнуть из from в соседнюю клетку по направлению: из from можно выйти
    // в эту сторону, а в соседнюю — войти с противоположной.
    [[nodiscard]] bool canStep(Cell from, Direction direction) const noexcept;

    void setCell(Cell cell, data::SideMask blockedSides, int terrainTag = 0);
    // Пересчитать клетку после смены тайла (например, событием).
    void rebuildCell(const data::MapDef& map, const data::MapTileTable& table, Cell cell);

private:
    struct CellInfo {
        data::SideMask blocked = 0;
        int terrainTag = 0;
    };

    [[nodiscard]] std::size_t index(Cell cell) const noexcept {
        return static_cast<std::size_t>(cell.y) * static_cast<std::size_t>(m_width) + static_cast<std::size_t>(cell.x);
    }

    int m_width = 0;
    int m_height = 0;
    bool m_loopX = false;
    bool m_loopY = false;
    std::vector<CellInfo> m_cells;
};

inline constexpr data::SideMask kAllSides = 0x0f;

using BodyId = std::uint32_t;
inline constexpr BodyId kNoBody = 0;

struct BodyDesc {
    Cell cell;
    // На уровне персонажей: мешает другим и упирается в них сам.
    // Тела «ниже» и «выше персонажей» с другими телами не сталкиваются.
    bool solid = true;
    // «Сквозь»: проходит через стены и тела, и тела проходят через него.
    bool through = false;
};

enum class BlockReason : std::uint8_t { None, MapEdge, Tile, Body };

struct MoveCheck {
    bool ok = false;
    BlockReason reason = BlockReason::None;
    BodyId blocker = kNoBody; // кто мешает, если reason == Body
};

// Мир столкновений карты: проходимость тайлов и тела в клетках (игрок, события).
// Физика только отвечает, можно ли шагнуть; что делать после касания, решает Логика.
class CollisionWorld {
public:
    CollisionWorld() = default;
    explicit CollisionWorld(PassabilityGrid grid);

    [[nodiscard]] const PassabilityGrid& grid() const noexcept { return m_grid; }
    [[nodiscard]] PassabilityGrid& grid() noexcept { return m_grid; }

    BodyId addBody(const BodyDesc& desc);
    void removeBody(BodyId body);
    // Перенести тело в клетку. В начале шага по клетке, а не в конце: так двое не займут
    // одну клетку, начав шаг одновременно.
    void moveBody(BodyId body, Cell cell);
    void setThrough(BodyId body, bool through);

    [[nodiscard]] bool exists(BodyId body) const noexcept;
    [[nodiscard]] Cell cellOf(BodyId body) const noexcept;

    [[nodiscard]] MoveCheck canMove(BodyId body, Direction direction) const;
    // То же, как если бы тело стояло в клетке from (для поиска пути).
    [[nodiscard]] MoveCheck canMoveFrom(BodyId body, Cell from, Direction direction) const;
    // Тела в клетке.
    [[nodiscard]] std::vector<BodyId> bodiesAt(Cell cell) const;
    // Первое тело в клетке, которое помешает телу exclude (kNoBody — никто).
    [[nodiscard]] BodyId blockerAt(Cell cell, BodyId exclude) const;

private:
    struct Body {
        BodyDesc desc;
        bool alive = false;
        BodyId next = kNoBody; // следующее тело в той же клетке
    };

    [[nodiscard]] const Body* find(BodyId body) const noexcept;
    [[nodiscard]] std::size_t cellKey(Cell cell) const noexcept {
        return static_cast<std::size_t>(cell.y) * static_cast<std::size_t>(m_grid.width()) +
               static_cast<std::size_t>(cell.x);
    }
    // Первое тело в клетке (kNoBody — пусто); клетка — внутри карты.
    [[nodiscard]] BodyId firstAt(Cell cell) const noexcept {
        const std::size_t key = cellKey(cell);
        return key < m_firstInCell.size() ? m_firstInCell[key] : kNoBody;
    }
    void link(BodyId body, Cell cell);
    void unlink(BodyId body, Cell cell);

    PassabilityGrid m_grid;
    std::vector<Body> m_bodies; // индекс = id - 1
    // Тела клетки — список через Body::next в порядке появления в клетке. Шаг тела не выделяет память (M12d):
    // раньше клетка была записью словаря со своим массивом — два выделения на каждый шаг персонажа.
    std::vector<BodyId> m_firstInCell; // клетка → первое тело
};

} // namespace rccfrg::physics
