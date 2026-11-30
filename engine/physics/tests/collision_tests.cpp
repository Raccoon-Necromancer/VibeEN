#include <rccfrg/data/map.hpp>
#include <rccfrg/data/tileset.hpp>
#include <rccfrg/physics/collision.hpp>

#include <doctest/doctest.h>

using namespace rccfrg;
using data::Direction;
using physics::BlockReason;
using physics::Cell;
using physics::CollisionWorld;
using physics::PassabilityGrid;

namespace {

// Тайлы: 0 трава, 1 стена, 2 крона «над персонажем», 3 забор по нижнему краю, 4 тег местности.
data::TilesetDef makeTileset() {
    data::TilesetDef tileset;
    tileset.id = "test";
    tileset.columns = 5;
    tileset.rows = 1;
    tileset.tiles[1].passage = data::Passage::Blocked;
    tileset.tiles[2].passage = data::Passage::Above;
    tileset.tiles[3].blockedSides = data::sideBit(Direction::Down);
    tileset.tiles[4].terrainTag = 7;
    return tileset;
}

// Карта 4×3 из двух слоёв. Буквами — нижний слой, цифрами в комментариях — верхний.
data::MapDef makeMap() {
    data::MapDef map;
    map.id = "test";
    map.width = 4;
    map.height = 3;
    map.layers.push_back({"ground", {0, 0, 1, 0,   //
                                     0, 1, 0, 4,   //
                                     -1, 0, 0, 0}});
    map.layers.push_back({"decor", {-1, 2, -1, -1, //
                                    -1, 2, -1, 3,  //
                                    -1, -1, 0, -1}});
    return map;
}

} // namespace

TEST_CASE("Проходимость: решает верхний тайл не «над персонажем»") {
    const data::TilesetDef tileset = makeTileset();
    const PassabilityGrid grid = PassabilityGrid::build(makeMap(), tileset);

    CHECK(grid.blockedSides({0, 0}) == 0);
    CHECK(grid.blockedSides({2, 0}) == physics::kAllSides);  // стена
    CHECK(grid.blockedSides({1, 0}) == 0);                   // крона над травой — решает трава
    CHECK(grid.blockedSides({1, 1}) == physics::kAllSides);  // крона над стеной — решает стена
    CHECK(grid.blockedSides({0, 2}) == physics::kAllSides);  // пустота
    CHECK(grid.blockedSides({3, 1}) == data::sideBit(Direction::Down)); // забор поверх тега местности
    CHECK(grid.terrainTag({3, 1}) == 0);                     // решает забор, у него тега нет
    CHECK(grid.blockedSides({-1, 0}) == physics::kAllSides); // за краем
}

TEST_CASE("Шаг между клетками") {
    const PassabilityGrid grid = PassabilityGrid::build(makeMap(), makeTileset());

    CHECK(grid.canStep({0, 0}, Direction::Right));
    CHECK_FALSE(grid.canStep({1, 0}, Direction::Right)); // в стену
    CHECK_FALSE(grid.canStep({0, 0}, Direction::Up));    // за край
    CHECK_FALSE(grid.canStep({0, 1}, Direction::Down));  // в пустоту

    // Забор по нижнему краю клетки (3, 1): вниз из неё нельзя, снизу в неё — тоже.
    CHECK_FALSE(grid.canStep({3, 1}, Direction::Down));
    CHECK_FALSE(grid.canStep({3, 2}, Direction::Up));
    CHECK(grid.canStep({3, 0}, Direction::Down));
    CHECK(grid.canStep({3, 1}, Direction::Up));
}

TEST_CASE("Пересчёт клетки после смены тайла") {
    data::MapDef map = makeMap();
    const data::TilesetDef tileset = makeTileset();
    PassabilityGrid grid = PassabilityGrid::build(map, tileset);
    map.layers[0].tiles[2] = 4; // стену в (2, 0) заменили на проходимый тайл
    grid.rebuildCell(map, tileset, {2, 0});
    CHECK(grid.blockedSides({2, 0}) == 0);
    CHECK(grid.terrainTag({2, 0}) == 7);
}

TEST_CASE("Клетка набора автотайлов: проходимость и тег — от тайла набора, мост поверх воды проходим") {
    data::TilesetDef tileset = makeTileset();
    tileset.columns = 4;
    tileset.rows = 3;
    tileset.autotiles.push_back({1, "Вода", 0, data::AutotileLayout::Quarters, 1, 20});
    tileset.tiles[0].passage = data::Passage::Blocked; // тайл набора — вода непроходима
    tileset.tiles[0].terrainTag = 3;
    tileset.tiles[4] = {}; // мост
    const int water = data::autotileCode(1);
    data::MapDef map;
    map.width = 3;
    map.height = 1;
    map.layers.push_back({"ground", {water, water, water}});
    map.layers.push_back({"decor", {-1, 4, -1}});
    const PassabilityGrid grid = PassabilityGrid::build(map, tileset);
    CHECK(grid.blockedSides({0, 0}) == physics::kAllSides);
    CHECK(grid.terrainTag({0, 0}) == 3);
    CHECK(grid.blockedSides({1, 0}) == 0); // мост на верхнем слое
}

TEST_CASE("Тела: персонажи не проходят друг через друга") {
    CollisionWorld world(PassabilityGrid(5, 5));
    const auto hero = world.addBody({{1, 1}, true, false});
    const auto npc = world.addBody({{2, 1}, true, false});
    const auto rug = world.addBody({{1, 2}, false, false});   // ниже персонажей
    const auto ghost = world.addBody({{1, 0}, true, true});   // «сквозь»

    const physics::MoveCheck blocked = world.canMove(hero, Direction::Right);
    CHECK_FALSE(blocked.ok);
    CHECK(blocked.reason == BlockReason::Body);
    CHECK(blocked.blocker == npc);

    CHECK(world.canMove(hero, Direction::Down).ok); // на коврик можно
    CHECK(world.canMove(hero, Direction::Up).ok);   // через «сквозь» можно
    CHECK(world.canMove(ghost, Direction::Down).ok); // «сквозь» проходит через героя
    CHECK(world.canMove(rug, Direction::Up).ok);     // нетвёрдое тело не упирается в героя

    CHECK(world.canMove(hero, Direction::Left).ok);
    world.moveBody(npc, {0, 1});
    CHECK(world.cellOf(npc) == Cell{0, 1});
    CHECK(world.canMove(hero, Direction::Right).ok);
    CHECK(world.canMove(hero, Direction::Left).blocker == npc);

    world.setThrough(npc, true);
    CHECK(world.canMove(hero, Direction::Left).ok);

    world.removeBody(npc);
    CHECK_FALSE(world.exists(npc));
    CHECK(world.bodiesAt({0, 1}).empty());
    CHECK(world.bodiesAt({1, 1}).size() == 1);
}

TEST_CASE("Тела: стены, край карты и «сквозь стены»") {
    PassabilityGrid grid(3, 1);
    grid.setCell({1, 0}, physics::kAllSides);
    CollisionWorld world(grid);
    const auto hero = world.addBody({{0, 0}, true, false});

    CHECK(world.canMove(hero, Direction::Right).reason == BlockReason::Tile);
    CHECK(world.canMove(hero, Direction::Left).reason == BlockReason::MapEdge);

    world.setThrough(hero, true);
    CHECK(world.canMove(hero, Direction::Right).ok);
    CHECK(world.canMove(hero, Direction::Left).reason == BlockReason::MapEdge); // с карты не уйти
}
