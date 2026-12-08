#include <rccfrg/ai/pathfinding.hpp>

#include <rccfrg/core/frame_arena.hpp>

#include <algorithm>
#include <cstdint>
#include <memory_resource>
#include <queue>
#include <unordered_map>

namespace rccfrg::ai {

namespace {

using physics::Cell;
using physics::Direction;

constexpr Direction kDirections[] = {Direction::Down, Direction::Left, Direction::Right, Direction::Up};

struct Node {
    Cell cell;
    int cost = 0; // шагов от старта
    int score = 0; // cost + оценка до цели
    std::uint32_t order = 0; // для устойчивого порядка при равных оценках
};

struct NodeOrder {
    bool operator()(const Node& a, const Node& b) const noexcept {
        if (a.score != b.score) {
            return a.score > b.score;
        }
        return a.order > b.order;
    }
};

struct Visit {
    int cost = 0;
    Cell parent;
    Direction step = Direction::Down;
    bool start = false;
};

} // namespace

Path findPath(const physics::CollisionWorld& world, physics::BodyId body, Cell from, Cell goal,
              const PathOptions& options) {
    const physics::PassabilityGrid& grid = world.grid();
    const int width = grid.width();
    const auto key = [width](Cell cell) { return cell.y * width + cell.x; };
    // Зацикленная карта (M13c): клетки — по модулю, расстояние — кратчайшее, через край.
    from = grid.wrap(from);
    goal = grid.wrap(goal);
    const auto distance = [&grid](Cell a, Cell b) { return grid.distance(a, b); };

    // Открытый список и посещённые клетки — в кадровой арене потока (M12d), после поиска она откатывается.
    const core::FrameArenaScope scratch;
    std::pmr::memory_resource* memory = &core::frameArena();
    std::priority_queue<Node, std::pmr::vector<Node>, NodeOrder> open{NodeOrder{}, std::pmr::vector<Node>(memory)};
    std::pmr::unordered_map<int, Visit> visits(memory);
    visits.reserve(static_cast<std::size_t>(std::clamp(options.maxNodes, 16, 4096)));
    std::uint32_t order = 0;
    visits[key(from)] = {0, from, Direction::Down, true};
    open.push({from, 0, distance(from, goal), order++});

    const auto done = [&](Cell cell) { return options.stopNextToGoal ? distance(cell, goal) <= 1 : cell == goal; };

    Cell best = from;
    int bestDistance = distance(from, goal);
    bool reached = done(from);
    int expanded = 0;
    while (!open.empty() && !reached && expanded < options.maxNodes) {
        const Node node = open.top();
        open.pop();
        if (node.cost > visits[key(node.cell)].cost) {
            continue; // устаревшая запись
        }
        ++expanded;
        for (const Direction direction : kDirections) {
            const Cell next = grid.next(node.cell, direction);
            if (!world.canMoveFrom(body, node.cell, direction).ok) {
                continue;
            }
            const int cost = node.cost + 1;
            const auto it = visits.find(key(next));
            if (it != visits.end() && it->second.cost <= cost) {
                continue;
            }
            visits[key(next)] = {cost, node.cell, direction, false};
            const int left = distance(next, goal);
            if (left < bestDistance || (left == bestDistance && cost < visits[key(best)].cost)) {
                best = next;
                bestDistance = left;
            }
            if (done(next)) {
                best = next;
                reached = true;
                break;
            }
            open.push({next, cost, cost + left, order++});
        }
    }

    Path path;
    path.end = best;
    path.reachesGoal = reached;
    for (Cell cell = best; !visits[key(cell)].start;) {
        const Visit& visit = visits[key(cell)];
        path.steps.push_back(visit.step);
        cell = visit.parent;
    }
    std::reverse(path.steps.begin(), path.steps.end());
    return path;
}

} // namespace rccfrg::ai
