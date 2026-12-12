#include <rccfrg/physics/collision.hpp>

#include <rccfrg/data/map.hpp>
#include <rccfrg/data/tile_table.hpp>

#include <algorithm>
#include <utility>

namespace rccfrg::physics {

PassabilityGrid::PassabilityGrid(int width, int height)
    : m_width(std::max(width, 0)), m_height(std::max(height, 0)),
      m_cells(static_cast<std::size_t>(m_width) * static_cast<std::size_t>(m_height)) {}

namespace {

// Остаток от деления, всегда в [0, size).
int wrapAxis(int value, int size) noexcept {
    const int rest = value % size;
    return rest < 0 ? rest + size : rest;
}

// Кратчайший сдвиг по зацикленной оси размера size: в пределах (−size/2, size/2].
int shortestDelta(int delta, int size) noexcept {
    int wrapped = wrapAxis(delta, size);
    if (wrapped * 2 > size) {
        wrapped -= size;
    }
    return wrapped;
}

} // namespace

Cell PassabilityGrid::wrap(Cell cell) const noexcept {
    if (m_loopX && m_width > 0) {
        cell.x = wrapAxis(cell.x, m_width);
    }
    if (m_loopY && m_height > 0) {
        cell.y = wrapAxis(cell.y, m_height);
    }
    return cell;
}

Cell PassabilityGrid::offset(Cell from, Cell to) const noexcept {
    Cell delta{to.x - from.x, to.y - from.y};
    if (m_loopX && m_width > 0) {
        delta.x = shortestDelta(delta.x, m_width);
    }
    if (m_loopY && m_height > 0) {
        delta.y = shortestDelta(delta.y, m_height);
    }
    return delta;
}

int PassabilityGrid::distance(Cell from, Cell to) const noexcept {
    const Cell delta = offset(from, to);
    return (delta.x < 0 ? -delta.x : delta.x) + (delta.y < 0 ? -delta.y : delta.y);
}

PassabilityGrid PassabilityGrid::build(const data::MapDef& map, const data::MapTileTable& table) {
    PassabilityGrid grid(map.width, map.height);
    grid.setLoop(map.loopsX(), map.loopsY());
    for (int y = 0; y < map.height; ++y) {
        for (int x = 0; x < map.width; ++x) {
            grid.rebuildCell(map, table, {x, y});
        }
    }
    return grid;
}

void PassabilityGrid::rebuildCell(const data::MapDef& map, const data::MapTileTable& table, Cell cell) {
    if (!contains(cell)) {
        return;
    }
    CellInfo info{kAllSides, 0}; // пустота
    for (std::size_t layer = map.layers.size(); layer-- > 0;) {
        const data::TableTile* tile = table.tile(layer, map.tileAt(layer, cell.x, cell.y));
        if (tile == nullptr) {
            continue;
        }
        const data::TileProps& props = tile->props;
        if (props.passage == data::Passage::Above) {
            continue;
        }
        info.blocked = props.passage == data::Passage::Blocked ? kAllSides : props.blockedSides;
        info.terrainTag = props.terrainTag;
        break;
    }
    m_cells[index(cell)] = info;
}

data::SideMask PassabilityGrid::blockedSides(Cell cell) const noexcept {
    return contains(cell) ? m_cells[index(cell)].blocked : kAllSides;
}

int PassabilityGrid::terrainTag(Cell cell) const noexcept {
    return contains(cell) ? m_cells[index(cell)].terrainTag : 0;
}

bool PassabilityGrid::canStep(Cell from, Direction direction) const noexcept {
    const Cell to = next(from, direction);
    if (!contains(from) || !contains(to)) {
        return false;
    }
    return (blockedSides(from) & data::sideBit(direction)) == 0 &&
           (blockedSides(to) & data::sideBit(data::opposite(direction))) == 0;
}

void PassabilityGrid::setCell(Cell cell, data::SideMask blocked, int terrainTag) {
    if (contains(cell)) {
        m_cells[index(cell)] = {blocked, terrainTag};
    }
}

CollisionWorld::CollisionWorld(PassabilityGrid grid) : m_grid(std::move(grid)) {}

BodyId CollisionWorld::addBody(const BodyDesc& desc) {
    m_bodies.push_back({desc, true});
    const auto id = static_cast<BodyId>(m_bodies.size());
    link(id, desc.cell);
    return id;
}

void CollisionWorld::removeBody(BodyId body) {
    if (!exists(body)) {
        return;
    }
    Body& entry = m_bodies[body - 1];
    unlink(body, entry.desc.cell);
    entry.alive = false;
}

void CollisionWorld::moveBody(BodyId body, Cell cell) {
    if (!exists(body)) {
        return;
    }
    Body& entry = m_bodies[body - 1];
    unlink(body, entry.desc.cell);
    entry.desc.cell = cell;
    link(body, cell);
}

void CollisionWorld::setThrough(BodyId body, bool through) {
    if (exists(body)) {
        m_bodies[body - 1].desc.through = through;
    }
}

bool CollisionWorld::exists(BodyId body) const noexcept {
    return find(body) != nullptr;
}

Cell CollisionWorld::cellOf(BodyId body) const noexcept {
    const Body* entry = find(body);
    return entry != nullptr ? entry->desc.cell : Cell{};
}

MoveCheck CollisionWorld::canMove(BodyId body, Direction direction) const {
    const Body* entry = find(body);
    if (entry == nullptr) {
        return {false, BlockReason::None, kNoBody};
    }
    return canMoveFrom(body, entry->desc.cell, direction);
}

MoveCheck CollisionWorld::canMoveFrom(BodyId body, Cell from, Direction direction) const {
    const Body* entry = find(body);
    if (entry == nullptr) {
        return {false, BlockReason::None, kNoBody};
    }
    const Cell to = m_grid.next(from, direction);
    if (!m_grid.contains(to)) {
        return {false, BlockReason::MapEdge, kNoBody};
    }
    if (entry->desc.through) {
        return {true, BlockReason::None, kNoBody};
    }
    if (!m_grid.canStep(from, direction)) {
        return {false, BlockReason::Tile, kNoBody};
    }
    if (entry->desc.solid) {
        if (const BodyId blocker = blockerAt(to, body); blocker != kNoBody) {
            return {false, BlockReason::Body, blocker};
        }
    }
    return {true, BlockReason::None, kNoBody};
}

std::vector<BodyId> CollisionWorld::bodiesAt(Cell cell) const {
    std::vector<BodyId> bodies;
    if (!m_grid.contains(cell)) {
        return bodies;
    }
    for (BodyId other = firstAt(cell); other != kNoBody; other = m_bodies[other - 1].next) {
        bodies.push_back(other);
    }
    return bodies;
}

BodyId CollisionWorld::blockerAt(Cell cell, BodyId exclude) const {
    if (!m_grid.contains(cell)) {
        return kNoBody;
    }
    for (BodyId other = firstAt(cell); other != kNoBody; other = m_bodies[other - 1].next) {
        const Body& entry = m_bodies[other - 1];
        if (other != exclude && entry.desc.solid && !entry.desc.through) {
            return other;
        }
    }
    return kNoBody;
}

const CollisionWorld::Body* CollisionWorld::find(BodyId body) const noexcept {
    if (body == kNoBody || body > m_bodies.size()) {
        return nullptr;
    }
    const Body& entry = m_bodies[body - 1];
    return entry.alive ? &entry : nullptr;
}

void CollisionWorld::link(BodyId body, Cell cell) {
    m_bodies[body - 1].next = kNoBody;
    if (!m_grid.contains(cell)) {
        return;
    }
    const std::size_t cells = static_cast<std::size_t>(m_grid.width()) * static_cast<std::size_t>(m_grid.height());
    if (m_firstInCell.size() != cells) {
        m_firstInCell.resize(cells, kNoBody); // первое тело на карте (размер карты не меняется)
    }
    // В конец списка клетки: тела идут в порядке появления в клетке, как раньше.
    BodyId* slot = &m_firstInCell[cellKey(cell)];
    while (*slot != kNoBody) {
        slot = &m_bodies[*slot - 1].next;
    }
    *slot = body;
}

void CollisionWorld::unlink(BodyId body, Cell cell) {
    if (!m_grid.contains(cell) || cellKey(cell) >= m_firstInCell.size()) {
        return;
    }
    for (BodyId* slot = &m_firstInCell[cellKey(cell)]; *slot != kNoBody; slot = &m_bodies[*slot - 1].next) {
        if (*slot == body) {
            *slot = m_bodies[body - 1].next;
            m_bodies[body - 1].next = kNoBody;
            return;
        }
    }
}

} // namespace rccfrg::physics
