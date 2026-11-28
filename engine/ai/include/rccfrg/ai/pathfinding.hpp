#pragma once

#include <rccfrg/physics/collision.hpp>

#include <vector>

namespace rccfrg::ai {

struct PathOptions {
    // Сколько клеток можно раскрыть, не больше: предохранитель на больших картах.
    int maxNodes = 4096;
    // Цель может быть занята (житель): путь ведёт к соседней с ней клетке и останавливается.
    bool stopNextToGoal = false;
};

struct Path {
    std::vector<physics::Direction> steps; // от старта
    physics::Cell end;                     // куда путь приводит
    bool reachesGoal = false;              // в цель (или рядом с ней при stopNextToGoal)
};

// Путь для тела body из клетки from в клетку goal по 4 направлениям (A*, манхэттенское расстояние).
// Учитывает стороны клеток и другие тела так же, как CollisionWorld::canMove.
// Если цель недостижима, путь ведёт к ближайшей к ней достижимой клетке (reachesGoal == false);
// если ближе стартовой клетки ничего нет — путь пустой.
[[nodiscard]] Path findPath(const physics::CollisionWorld& world, physics::BodyId body, physics::Cell from,
                            physics::Cell goal, const PathOptions& options = {});

} // namespace rccfrg::ai
