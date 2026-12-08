#include <rccfrg/gameplay/map_world.hpp>

#include <doctest/doctest.h>

#include <vector>

using namespace rccfrg;
using data::Direction;
using gameplay::CharacterGraphic;
using gameplay::CharacterSheet;
using gameplay::MapWorld;
using gameplay::StepIntent;

namespace {

// Порядок отрисовки обычным массивом (сам список — в кадровой арене).
std::vector<scene::Entity> drawOrder(const MapWorld& world, double alpha, const render::RectF* area = nullptr) {
    std::vector<scene::Entity> order;
    for (const MapWorld::CharacterDraw& draw : world.charactersInDrawOrder(alpha, area)) {
        order.push_back(draw.entity);
    }
    return order;
}

// Карта 6×4, тайл 48. 0 — трава, 1 — стена (ячейки (0, 0) и (1, 0) тайлсета 1 тайлмапа "t").
//   . . . . . .
//   . . # . . .
//   . . . . . .
//   . . . . . .
data::TilemapDatabase makeTilemaps() {
    data::TilemapDef tilemap;
    tilemap.id = "t";
    tilemap.images.push_back({"assets/tilesets/t.png", 0, 0});
    data::TilesetDef& tileset = tilemap.tilesets.emplace_back();
    tileset.id = 1;
    tileset.resize(2, 1);
    *tileset.at(0, 0) = {true, {0, 0, 0}, {}};
    *tileset.at(1, 0) = {true, {0, 1, 0}, {}};
    tileset.at(1, 0)->props.passage = data::Passage::Blocked;
    data::TilemapDatabase tilemaps;
    tilemaps.tilemaps.push_back(std::move(tilemap));
    return tilemaps;
}

data::MapDef makeMap() {
    data::MapDef map;
    map.id = "m";
    map.width = 6;
    map.height = 4;
    map.tilemaps = {"t"};
    data::TileLayerDef& ground = map.layers.emplace_back();
    ground.name = "ground";
    ground.tilesets = {{"t", 1}};
    ground.tiles.assign(24, data::tileCode(0, 0, 0));
    ground.tiles[1 * 6 + 2] = data::tileCode(0, 1, 0);
    return map;
}

CharacterSheet makeSheet() {
    CharacterSheet sheet;
    sheet.def.frameWidth = 48;
    sheet.def.frameHeight = 64;
    sheet.def.directions = {Direction::Down, Direction::Left, Direction::Right, Direction::Up};
    sheet.def.clips["idle"] = {{0}, 1, data::LoopMode::Loop, {}};
    sheet.def.clips["walk"] = {{1, 2, 3, 0}, 6, data::LoopMode::Loop, {}};
    return sheet;
}

struct Fixture {
    CharacterSheet sheet = makeSheet();
    MapWorld world{makeMap(), makeTilemaps()};
    scene::Entity hero = world.spawnCharacter({1, 2, Direction::Down, &sheet, data::EventPriority::Same, false, 0});

    // Один логический шаг, как в MapScene::update.
    void tick(std::optional<StepIntent> intent = std::nullopt, bool dash = false) {
        world.beginStep();
        world.advanceMovement();
        if (intent && !world.isMoving(hero)) {
            world.tryStep(hero, *intent, dash);
        }
        world.updateAnimations();
    }

    [[nodiscard]] const scene::Motion& motion() const { return world.registry().get<scene::Motion>(hero); }
    [[nodiscard]] const scene::GridPosition& grid() const { return world.registry().get<scene::GridPosition>(hero); }
};

StepIntent go(Direction direction) {
    return {direction, std::nullopt};
}

} // namespace

TEST_CASE("Шаг на клетку занимает 12 логических шагов, клетка занята сразу") {
    Fixture f;
    f.tick(go(Direction::Right)); // шаг начат, положение ещё прежнее
    CHECK(f.world.isMoving(f.hero));
    CHECK(f.grid().x == 2);
    CHECK(f.world.collision().bodiesAt({2, 2}).size() == 1);
    CHECK(f.world.collision().bodiesAt({1, 2}).empty());
    CHECK(f.motion().x == doctest::Approx(48.0f));

    for (int i = 1; i < gameplay::kWalkStepTicks; ++i) {
        f.tick();
        CHECK(f.motion().x == doctest::Approx(48.0f + 4.0f * static_cast<float>(i)));
    }
    f.tick();
    CHECK_FALSE(f.world.isMoving(f.hero));
    CHECK(f.motion().x == doctest::Approx(96.0f));
}

TEST_CASE("Непрерывная ходьба без остановок на клетках") {
    Fixture f;
    std::vector<float> positions;
    for (int i = 0; i < 3 * gameplay::kWalkStepTicks + 1; ++i) {
        f.tick(go(Direction::Right));
        positions.push_back(f.motion().x);
    }
    // После первого (стартового) шага положение растёт ровно на 4 лп за шаг.
    for (std::size_t i = 2; i < positions.size(); ++i) {
        CAPTURE(i);
        CHECK(positions[i] - positions[i - 1] == doctest::Approx(4.0f));
    }
    // Три шага пройдены, четвёртый только что начат: клетка назначения уже занята.
    CHECK(f.motion().x == doctest::Approx(4.0f * 48.0f));
    CHECK(f.grid().x == 5);
}

TEST_CASE("Бег: 6 логических шагов на клетку, ноги вдвое быстрее") {
    Fixture f;
    f.tick(go(Direction::Right), true);
    for (int i = 0; i < gameplay::kDashStepTicks; ++i) {
        f.tick();
    }
    CHECK_FALSE(f.world.isMoving(f.hero));
    CHECK(f.motion().x == doctest::Approx(96.0f));
}

TEST_CASE("Стена: только поворот") {
    Fixture f;
    f.tick(go(Direction::Right)); // (1,2) → (2,2)
    for (int i = 0; i < gameplay::kWalkStepTicks; ++i) {
        f.tick();
    }
    f.tick(go(Direction::Up)); // над (2,2) стена (2,1)
    CHECK_FALSE(f.world.isMoving(f.hero));
    CHECK(f.grid().direction == Direction::Up);
    CHECK(f.grid().y == 2);
}

TEST_CASE("Другой персонаж не пускает, а «сквозь» — пускает") {
    Fixture f;
    const scene::Entity npc =
        f.world.spawnCharacter({2, 2, Direction::Left, &f.sheet, data::EventPriority::Same, false, 1});
    f.tick(go(Direction::Right));
    CHECK_FALSE(f.world.isMoving(f.hero));
    CHECK(f.grid().direction == Direction::Right);

    const auto body = f.world.registry().get<gameplay::Body>(npc).id;
    f.world.collision().setThrough(body, true);
    f.tick(go(Direction::Right));
    CHECK(f.world.isMoving(f.hero));
}

TEST_CASE("Диагональ: запасная ось, если основная закрыта") {
    Fixture f;
    // Герой в (1,2) смотрит вниз; «вправо-вверх»: основная ось — горизонталь (перпендикулярно взгляду).
    std::optional<StepIntent> intent = gameplay::intentFromVector(0.7f, -0.7f, Direction::Down);
    REQUIRE(intent);
    CHECK(*intent == StepIntent{Direction::Right, Direction::Up});

    // Из (2,2) вверх — стена: «вверх-вправо» с основной осью «вверх» уходит вправо.
    f.tick(go(Direction::Right));
    for (int i = 0; i < gameplay::kWalkStepTicks; ++i) {
        f.tick();
    }
    f.tick(StepIntent{Direction::Up, Direction::Right});
    CHECK(f.world.isMoving(f.hero));
    CHECK(f.grid().x == 3);
    CHECK(f.grid().direction == Direction::Right);
}

TEST_CASE("Намерение из вектора ввода") {
    CHECK_FALSE(gameplay::intentFromVector(0.1f, -0.2f, Direction::Down));
    CHECK(*gameplay::intentFromVector(1.0f, 0.0f, Direction::Down) == StepIntent{Direction::Right, std::nullopt});
    CHECK(*gameplay::intentFromVector(-0.4f, 0.9f, Direction::Left) == StepIntent{Direction::Down, std::nullopt});
    // Диагональ при взгляде вбок — сначала вертикаль.
    CHECK(*gameplay::intentFromVector(-0.7f, 0.7f, Direction::Right) == StepIntent{Direction::Down, Direction::Left});
    // Указатель в пределах полуклетки от героя — стоим.
    CHECK_FALSE(gameplay::intentFromVector(0.3f, 0.4f, Direction::Down, 0.5f));
}

TEST_CASE("Интерполяция между логическими шагами") {
    Fixture f;
    f.tick(go(Direction::Down));
    f.tick();
    f.tick();
    const scene::Motion& motion = f.motion();
    CHECK(motion.previousY == doctest::Approx(96.0f + 4.0f));
    CHECK(motion.y == doctest::Approx(96.0f + 8.0f));
    CHECK(motion.interpolatedY(0.5) == doctest::Approx(96.0f + 6.0f));
}

TEST_CASE("Анимация: ходьба во время шага, ожидание на месте") {
    Fixture f;
    const auto& graphic = f.world.registry().get<CharacterGraphic>(f.hero);
    CHECK(graphic.clip.frame() == 0);
    f.tick(go(Direction::Right));
    CHECK(graphic.clip.clip() == f.sheet.def.clip("walk"));
    CHECK(graphic.clip.frame() == 1);
    for (int i = 0; i < 6; ++i) {
        f.tick(go(Direction::Right));
    }
    CHECK(graphic.clip.frame() == 2);
    for (int i = 0; i < 20; ++i) {
        f.tick();
    }
    CHECK(graphic.clip.clip() == f.sheet.def.clip("idle"));
    CHECK(graphic.clip.frame() == 0);
}

TEST_CASE("Порядок отрисовки: по приоритету, затем по Y") {
    Fixture f; // герой в (1,2)
    const scene::Entity front =
        f.world.spawnCharacter({4, 3, Direction::Down, &f.sheet, data::EventPriority::Same, false, 5});
    const scene::Entity back =
        f.world.spawnCharacter({4, 0, Direction::Down, &f.sheet, data::EventPriority::Same, false, 6});
    const scene::Entity rug =
        f.world.spawnCharacter({0, 3, Direction::Down, &f.sheet, data::EventPriority::Below, false, 7});
    const scene::Entity bird =
        f.world.spawnCharacter({0, 0, Direction::Down, &f.sheet, data::EventPriority::Above, false, 8});
    const std::vector<scene::Entity> order = drawOrder(f.world, 0.0);
    CHECK(order == std::vector<scene::Entity>{rug, back, f.hero, front, bird});

    // Графика-тайл (табличка) рисуется, как персонаж; без листа и тайла — невидим.
    f.world.reconfigureCharacter(rug, nullptr, data::EventPriority::Below, false, 3);
    CHECK(f.world.registry().get<CharacterGraphic>(rug).tile == 3);
    CHECK(drawOrder(f.world, 0.0) == std::vector<scene::Entity>{rug, back, f.hero, front, bird});
    f.world.reconfigureCharacter(rug, nullptr, data::EventPriority::Below, false);
    CHECK(drawOrder(f.world, 0.0) == std::vector<scene::Entity>{back, f.hero, front, bird});
    // Лист важнее тайла.
    f.world.reconfigureCharacter(rug, &f.sheet, data::EventPriority::Below, false, 3);
    CHECK(f.world.registry().get<CharacterGraphic>(rug).tile == -1);

    // С областью (M7b) — только персонажи, чья клетка её задевает; порядок тот же. Клетки — по 48 пикселей.
    const render::RectF left{0.0f, 0.0f, 100.0f, 200.0f}; // клетки x 0…2
    CHECK(drawOrder(f.world, 0.0, &left) == std::vector<scene::Entity>{rug, f.hero, bird});
    const render::RectF edge{4.0f * 48.0f, 3.0f * 48.0f, 1.0f, 1.0f}; // угол клетки (4,3)
    CHECK(drawOrder(f.world, 0.0, &edge) == std::vector<scene::Entity>{front});
    const render::RectF touching{0.0f, 0.0f, 4.0f * 48.0f, 48.0f}; // правый край касается клетки (4,0)
    CHECK(drawOrder(f.world, 0.0, &touching) == std::vector<scene::Entity>{bird});
}

TEST_CASE("Зацикленная карта: шаг через край, положение — снова на карте, интерполяция без перелёта (M13c)") {
    CharacterSheet sheet = makeSheet();
    data::MapDef map = makeMap();
    map.loop = data::MapLoop::Horizontal;
    MapWorld world{std::move(map), makeTilemaps()};
    const scene::Entity hero =
        world.spawnCharacter({0, 2, Direction::Left, &sheet, data::EventPriority::Same, false, 0});
    const auto tick = [&](std::optional<Direction> direction) {
        world.beginStep();
        world.advanceMovement();
        if (direction && !world.isMoving(hero)) {
            world.tryStep(hero, *direction, false);
        }
        world.updateAnimations();
    };
    const auto& motion = world.registry().get<scene::Motion>(hero);
    const auto& grid = world.registry().get<scene::GridPosition>(hero);

    tick(Direction::Left);
    REQUIRE(world.isMoving(hero));
    CHECK(grid.x == 5); // клетка за левым краем — справа
    CHECK(world.collision().bodiesAt({5, 2}).size() == 1);
    for (int i = 1; i < gameplay::kWalkStepTicks; ++i) {
        tick(std::nullopt);
        CHECK(motion.x == doctest::Approx(-4.0f * static_cast<float>(i))); // шаг идёт за край
    }
    tick(std::nullopt);
    CHECK_FALSE(world.isMoving(hero));
    CHECK(motion.x == doctest::Approx(5.0f * 48.0f)); // конец шага — на карте
    // Прошлое положение сдвинуто так же: между шагами персонаж не летит через всю карту.
    CHECK(motion.interpolatedX(0.5) == doctest::Approx(5.0f * 48.0f + 2.0f));
    CHECK(motion.interpolatedX(0.0) == doctest::Approx(5.0f * 48.0f + 4.0f));

    // Вверх карта не зациклена: край закрыт.
    world.teleport(hero, 3, 0, Direction::Down);
    tick(Direction::Up);
    CHECK_FALSE(world.isMoving(hero));
    CHECK(grid.y == 0);
    CHECK(grid.direction == Direction::Up);

    CHECK(gameplay::wrapShift(-1.0f, 288.0f) == doctest::Approx(288.0f));
    CHECK(gameplay::wrapShift(288.0f, 288.0f) == doctest::Approx(-288.0f));
    CHECK(gameplay::wrapShift(100.0f, 288.0f) == doctest::Approx(0.0f));
}
