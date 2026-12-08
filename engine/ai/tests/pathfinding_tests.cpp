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

TEST_CASE("A*: на зацикленной карте кратчайший путь идёт через край (M13c)") {
    TestWorld t({
        "..#..",
        "..#..",
        "..#..",
    });
    // Без зацикливания стена в середине непроходима: к правому краю не попасть.
    const ai::Path blocked = ai::findPath(t.world, t.hero, {0, 1}, {4, 1});
    CHECK_FALSE(blocked.reachesGoal);

    t.world.grid().setLoop(true, false);
    const ai::Path around = ai::findPath(t.world, t.hero, {0, 1}, {4, 1});
    CHECK(around.reachesGoal);
    REQUIRE(around.steps.size() == 1); // один шаг влево — через край
    CHECK(around.steps[0] == Direction::Left);
    CHECK(around.end == Cell{4, 1});
    CHECK(t.world.grid().wrap(walk({0, 1}, around.steps)) == Cell{4, 1});

    // По вертикали карта не зациклена: вверх через край пути нет.
    const ai::Path up = ai::findPath(t.world, t.hero, {0, 0}, {0, 2});
    CHECK(up.reachesGoal);
    CHECK(up.steps.size() == 2);
    CHECK(up.steps[0] == Direction::Down);
}

TEST_CASE("Зацикленная сетка: клетки по модулю, кратчайший сдвиг и расстояние (M13c)") {
    physics::PassabilityGrid grid(10, 6);
    CHECK(grid.wrap({-1, 7}) == Cell{-1, 7}); // без зацикливания — как есть
    CHECK(grid.offset({1, 1}, {9, 5}) == Cell{8, 4});
    grid.setLoop(true, true);
    CHECK(grid.wrap({-1, 7}) == Cell{9, 1});
    CHECK(grid.wrap({-21, -13}) == Cell{9, 5});
    CHECK(grid.next({9, 0}, Direction::Right) == Cell{0, 0});
    CHECK(grid.next({0, 0}, Direction::Up) == Cell{0, 5});
    CHECK(grid.offset({1, 1}, {9, 5}) == Cell{-2, -2}); // через левый и верхний край ближе
    CHECK(grid.offset({0, 0}, {5, 3}) == Cell{5, 3}); // ровно половина — без края
    CHECK(grid.distance({1, 1}, {9, 5}) == 4);
    CHECK(grid.contains({9, 5}));
    CHECK_FALSE(grid.contains({10, 5}));
    // Шаг через край проходим, если обе стороны открыты.
    CHECK(grid.canStep({9, 2}, Direction::Right));
    grid.setCell({0, 2}, data::sideBit(Direction::Left));
    CHECK_FALSE(grid.canStep({9, 2}, Direction::Right));
}
