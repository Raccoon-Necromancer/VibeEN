#include <rccfrg/core/memory.hpp>
#include <rccfrg/data/map.hpp>
#include <rccfrg/data/tile_table.hpp>
#include <rccfrg/data/tilemap.hpp>
#include <rccfrg/physics/collision.hpp>

#include <doctest/doctest.h>

#include <initializer_list>
#include <string>
#include <vector>

using namespace rccfrg;
using data::Direction;
using physics::BlockReason;
using physics::Cell;
using physics::CollisionWorld;
using physics::PassabilityGrid;

namespace {

// Тайлмап "test": тайлсет 1 — ячейки строки 0: 0 трава, 1 стена, 2 крона «над персонажем», 3 забор по
// нижнему краю, 4 тег местности; автотайл 1 — вода (непроходима, тег 3); анитайл 1 — огонь (стена).
data::TilemapDatabase makeTilemaps() {
    data::TilemapDef tilemap;
    tilemap.id = "test";
    tilemap.images.push_back({"assets/tilesets/test.png", 0, 0});
    data::TilesetDef& tileset = tilemap.tilesets.emplace_back();
    tileset.id = 1;
    tileset.resize(5, 1);
    for (int column = 0; column < 5; ++column) {
        *tileset.at(column, 0) = {true, {0, column, 0}, {}};
    }
    tileset.at(1, 0)->props.passage = data::Passage::Blocked;
    tileset.at(2, 0)->props.passage = data::Passage::Above;
    tileset.at(3, 0)->props.blockedSides = data::sideBit(Direction::Down);
    tileset.at(4, 0)->props.terrainTag = 7;
    data::AutotileDef& water = tilemap.autotiles.emplace_back();
    water.id = 1;
    water.src = {0, 0, 1};
    water.props.passage = data::Passage::Blocked;
    water.props.terrainTag = 3;
    data::AnitileDef& fire = tilemap.anitiles.emplace_back();
    fire.id = 1;
    fire.frames = {{0, 0, 4}, {0, 1, 4}};
    fire.props.passage = data::Passage::Blocked;
    data::TilemapDatabase tilemaps;
    tilemaps.tilemaps.push_back(std::move(tilemap));
    return tilemaps;
}

// Слой с назначениями тайлсета 1, автотайла 1 и анитайла 1 тайлмапа "test": коды тайлов строки 0 — номера
// ячеек 0–4.
data::TileLayerDef layer(std::string name, std::initializer_list<int> tiles) {
    data::TileLayerDef result;
    result.name = std::move(name);
    result.tilesets = {{"test", 1}};
    result.autotiles = {{"test", 1}};
    result.anitiles = {{"test", 1}};
    result.tiles = tiles;
    return result;
}

// Карта 4×3 из двух слоёв. Буквами — нижний слой, цифрами в комментариях — верхний.
data::MapDef makeMap() {
    data::MapDef map;
    map.id = "test";
    map.width = 4;
    map.height = 3;
    map.tilemaps = {"test"};
    map.layers.push_back(layer("ground", {0, 0, 1, 0, //
                                          0, 1, 0, 4, //
                                          -1, 0, 0, 0}));
    map.layers.push_back(layer("decor", {-1, 2, -1, -1, //
                                         -1, 2, -1, 3, //
                                         -1, -1, 0, -1}));
    return map;
}

PassabilityGrid build(const data::MapDef& map) {
    const data::TilemapDatabase tilemaps = makeTilemaps();
    return PassabilityGrid::build(map, data::MapTileTable(map, tilemaps, data::MapTileTable::Scope::Used));
}

} // namespace

TEST_CASE("Проходимость: решает верхний тайл не «над персонажем»") {
    const PassabilityGrid grid = build(makeMap());

    CHECK(grid.blockedSides({0, 0}) == 0);
    CHECK(grid.blockedSides({2, 0}) == physics::kAllSides); // стена
    CHECK(grid.blockedSides({1, 0}) == 0); // крона над травой — решает трава
    CHECK(grid.blockedSides({1, 1}) == physics::kAllSides); // крона над стеной — решает стена
    CHECK(grid.blockedSides({0, 2}) == physics::kAllSides); // пустота
    CHECK(grid.blockedSides({3, 1}) == data::sideBit(Direction::Down)); // забор поверх тега местности
    CHECK(grid.terrainTag({3, 1}) == 0); // решает забор, у него тега нет
    CHECK(grid.blockedSides({-1, 0}) == physics::kAllSides); // за краем
}

TEST_CASE("Шаг между клетками") {
    const PassabilityGrid grid = build(makeMap());

    CHECK(grid.canStep({0, 0}, Direction::Right));
    CHECK_FALSE(grid.canStep({1, 0}, Direction::Right)); // в стену
    CHECK_FALSE(grid.canStep({0, 0}, Direction::Up)); // за край
    CHECK_FALSE(grid.canStep({0, 1}, Direction::Down)); // в пустоту

    // Забор по нижнему краю клетки (3, 1): вниз из неё нельзя, снизу в неё — тоже.
    CHECK_FALSE(grid.canStep({3, 1}, Direction::Down));
    CHECK_FALSE(grid.canStep({3, 2}, Direction::Up));
    CHECK(grid.canStep({3, 0}, Direction::Down));
    CHECK(grid.canStep({3, 1}, Direction::Up));
}

TEST_CASE("Пересчёт клетки после смены тайла") {
    data::MapDef map = makeMap();
    const data::TilemapDatabase tilemaps = makeTilemaps();
    // Таблица — по назначениям (Assigned): тайл 4 в ней есть, хотя в (2, 0) его ещё нет.
    const data::MapTileTable table(map, tilemaps, data::MapTileTable::Scope::Assigned);
    PassabilityGrid grid = PassabilityGrid::build(map, table);
    map.layers[0].tiles[2] = 4; // стену в (2, 0) заменили на проходимый тайл
    grid.rebuildCell(map, table, {2, 0});
    CHECK(grid.blockedSides({2, 0}) == 0);
    CHECK(grid.terrainTag({2, 0}) == 7);
}

TEST_CASE("Автотайл и анитайл: проходимость и тег — свои, мост поверх воды проходим") {
    const int water = data::autotileCode(0);
    const int fire = data::anitileCode(0);
    data::MapDef map;
    map.width = 4;
    map.height = 1;
    map.tilemaps = {"test"};
    map.layers.push_back(layer("ground", {water, water, water, 0}));
    map.layers.push_back(layer("decor", {-1, 4, -1, fire}));
    const PassabilityGrid grid = build(map);
    CHECK(grid.blockedSides({0, 0}) == physics::kAllSides);
    CHECK(grid.terrainTag({0, 0}) == 3);
    CHECK(grid.blockedSides({1, 0}) == 0); // мост на верхнем слое
    CHECK(grid.terrainTag({1, 0}) == 7);
    CHECK(grid.blockedSides({3, 0}) == physics::kAllSides); // огонь в камине
}

TEST_CASE("Назначения нет в тайлмапах — клетка пуста и непроходима") {
    data::MapDef map = makeMap();
    map.layers[0].tilesets = {{"test", 2}};
    map.layers[1].tilesets = {{"test", 2}};
    const PassabilityGrid grid = build(map);
    CHECK(grid.blockedSides({0, 0}) == physics::kAllSides);
}

TEST_CASE("Тела: персонажи не проходят друг через друга") {
    CollisionWorld world(PassabilityGrid(5, 5));
    const auto hero = world.addBody({{1, 1}, true, false});
    const auto npc = world.addBody({{2, 1}, true, false});
    const auto rug = world.addBody({{1, 2}, false, false}); // ниже персонажей
    const auto ghost = world.addBody({{1, 0}, true, true}); // «сквозь»

    const physics::MoveCheck blocked = world.canMove(hero, Direction::Right);
    CHECK_FALSE(blocked.ok);
    CHECK(blocked.reason == BlockReason::Body);
    CHECK(blocked.blocker == npc);

    CHECK(world.canMove(hero, Direction::Down).ok); // на коврик можно
    CHECK(world.canMove(hero, Direction::Up).ok); // через «сквозь» можно
    CHECK(world.canMove(ghost, Direction::Down).ok); // «сквозь» проходит через героя
    CHECK(world.canMove(rug, Direction::Up).ok); // нетвёрдое тело не упирается в героя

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

TEST_CASE("Тела: несколько в клетке — в порядке появления; шаг не выделяет память (M12d)") {
    CollisionWorld world(PassabilityGrid(4, 4));
    const auto a = world.addBody({{1, 1}, false, false});
    const auto b = world.addBody({{1, 1}, false, false});
    const auto c = world.addBody({{1, 1}, true, false});
    const auto hero = world.addBody({{0, 1}, true, false});
    CHECK(world.bodiesAt({1, 1}) == std::vector<physics::BodyId>{a, b, c});
    CHECK(world.blockerAt({1, 1}, hero) == c); // первое твёрдое

    world.moveBody(b, {2, 1}); // из середины списка
    CHECK(world.bodiesAt({1, 1}) == std::vector<physics::BodyId>{a, c});
    world.moveBody(b, {1, 1}); // вернулось — в конец
    CHECK(world.bodiesAt({1, 1}) == std::vector<physics::BodyId>{a, c, b});
    world.removeBody(a); // из начала
    CHECK(world.bodiesAt({1, 1}) == std::vector<physics::BodyId>{c, b});
    world.removeBody(b); // из конца
    CHECK(world.bodiesAt({1, 1}) == std::vector<physics::BodyId>{c});
    world.moveBody(c, {5, 5}); // за картой: ни в одной клетке
    CHECK(world.bodiesAt({1, 1}).empty());
    world.moveBody(c, {3, 3});
    CHECK(world.bodiesAt({3, 3}) == std::vector<physics::BodyId>{c});

    // Раньше клетка была записью словаря со своим массивом — два выделения на шаг.
    const bool counting = core::allocationCounting(); // первый вызов сам проверяет счётчик выделением
    const std::uint64_t before = core::threadAllocations();
    for (int step = 0; step < 100; ++step) {
        world.moveBody(hero, {step % 4, 0});
        (void)world.canMove(hero, Direction::Down);
    }
    if (counting) {
        CHECK(core::threadAllocations() == before);
    }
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
