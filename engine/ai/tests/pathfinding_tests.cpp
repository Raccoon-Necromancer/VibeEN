#include <rccfrg/ai/pathfinding.hpp>

#include <doctest/doctest.h>

#include <string>
#include <vector>

using namespace rccfrg;
using physics::Cell;
using physics::Direction;

namespace {

// Карта из строк: '#' — стена, '.' — проход, 'N' — житель (тело на уровне персонажей).
struct TestWorld {
    physics::CollisionWorld world;
    physics::BodyId hero = physics::kNoBody;

    explicit TestWorld(const std::vector<std::string>& rows) {
        physics::PassabilityGrid grid(static_cast<int>(rows[0].size()), static_cast<int>(rows.size()));
        std::vector<Cell> npcs;
        for (int y = 0; y < static_cast<int>(rows.size()); ++y) {
            for (int x = 0; x < static_cast<int>(rows[0].size()); ++x) {
                const char c = rows[static_cast<std::size_t>(y)][static_cast<std::size_t>(x)];
                if (c == '#') {
                    grid.setCell({x, y}, physics::kAllSides);
                } else if (c == 'N') {
                    npcs.push_back({x, y});
                }
            }
        }
        world = physics::CollisionWorld(std::move(grid));
        hero = world.addBody({{0, 0}, true, false});
        for (const Cell cell : npcs) {
            (void)world.addBody({cell, true, false});
        }
    }
};

Cell walk(Cell from, const std::vector<Direction>& steps) {
    for (const Direction step : steps) {
        from = physics::neighbor(from, step);
    }
    return from;
}

} // namespace

TEST_CASE("A*: кратчайший путь в обход стены") {
    TestWorld t({
        ".....",
        ".###.",
        ".#...",
        ".#.#.",
        "...#.",
    });
    const ai::Path path = ai::findPath(t.world, t.hero, {0, 0}, {2, 2});
    CHECK(path.reachesGoal);
    CHECK(path.end == Cell{2, 2});
    CHECK(path.steps.size() == 8); // вдоль верхнего ряда и вниз по правому краю
    CHECK(walk({0, 0}, path.steps) == Cell{2, 2});
}

TEST_CASE("A*: жители мешают, путь к занятой клетке ведёт к соседней") {
    TestWorld t({
        "...",
        "N..",
        ".N.",
        "...",
    });
    const ai::Path around = ai::findPath(t.world, t.hero, {0, 0}, {0, 2});
    CHECK(around.reachesGoal);
    CHECK(around.steps.size() == 8); // через нижний ряд, обходя обоих жителей
    CHECK(walk({0, 0}, around.steps) == Cell{0, 2});

    const ai::Path blocked = ai::findPath(t.world, t.hero, {0, 0}, {1, 2});
    CHECK_FALSE(blocked.reachesGoal);

    ai::PathOptions options;
    options.stopNextToGoal = true;
    const ai::Path toNpc = ai::findPath(t.world, t.hero, {0, 0}, {1, 2}, options);
    CHECK(toNpc.reachesGoal);
    CHECK(toNpc.end == Cell{1, 1});
    CHECK(toNpc.steps.size() == 2);
}

TEST_CASE("A*: недостижимая цель — к ближайшей достижимой клетке") {
    TestWorld t({
        "...#.",
        "...#.",
        "...#.",
    });
    const ai::Path path = ai::findPath(t.world, t.hero, {0, 0}, {4, 1});
    CHECK_FALSE(path.reachesGoal);
    CHECK(path.end == Cell{2, 1});
    CHECK(walk({0, 0}, path.steps) == Cell{2, 1});

    const ai::Path here = ai::findPath(t.world, t.hero, {0, 0}, {0, 0});
    CHECK(here.reachesGoal);
    CHECK(here.steps.empty());
}

TEST_CASE("A*: предел раскрытых клеток") {
    TestWorld t(std::vector<std::string>(40, std::string(40, '.')));
    ai::PathOptions options;
    options.maxNodes = 10;
    const ai::Path path = ai::findPath(t.world, t.hero, {0, 0}, {39, 39}, options);
    CHECK_FALSE(path.reachesGoal);
    CHECK_FALSE(path.steps.empty()); // хотя бы приблизиться
}
