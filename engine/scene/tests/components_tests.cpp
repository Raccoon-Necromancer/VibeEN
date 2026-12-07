#include <rccfrg/data/reflect_json.hpp>
#include <rccfrg/scene/components.hpp>

#include <doctest/doctest.h>

#include <nlohmann/json.hpp>

using namespace rccfrg;

TEST_CASE("Компоненты сцены по описанию: JSON туда и обратно, инспектор сущности (M12e)") {
    const scene::GridPosition position{3, 4, data::Direction::Left};
    const nlohmann::json json = data::toJson(position);
    CHECK(json == nlohmann::json{{"x", 3}, {"y", 4}, {"direction", "left"}});
    const auto back = data::fromJson<scene::GridPosition>(json, "mem");
    REQUIRE(back.ok());
    CHECK(back.value->x == 3);
    CHECK(back.value->direction == data::Direction::Left);
    CHECK(
        data::fromJson<scene::GridPosition>(nlohmann::json{{"direction", "north"}}, "mem").error.find("«direction»") !=
        std::string::npos);

    const scene::Motion motion{1.25f, 2.0f, 0.0f, 0.0f};
    CHECK(data::toJson(motion)["x"] == 1.25);

    scene::World world;
    const scene::Entity hero = world.create();
    world.emplace<scene::StableId>(hero, 7u);
    world.emplace<scene::GridPosition>(hero, position);
    world.emplace<scene::Motion>(hero, motion);
    const std::vector<scene::ComponentView> views = scene::inspectEntity(world, hero);
    REQUIRE(views.size() == 3);
    CHECK(scene::describeComponent(views[0]) == "StableId: value 7");
    CHECK(scene::describeComponent(views[1]) == "GridPosition: x 3 y 4 direction left");
    CHECK(scene::describeComponent(views[2]) == "Motion: x 1.25 y 2 previousX 0 previousY 0");

    const scene::Entity bare = world.create();
    world.emplace<scene::GridPosition>(bare);
    CHECK(scene::inspectEntity(world, bare).size() == 1);
    CHECK(scene::inspectEntity(world, scene::kNoEntity).empty());

    // Кто на клетке: герой (3, 4) себя не находит, bare — на (0, 0).
    CHECK(scene::entityAt(world, 3, 4, hero) == scene::kNoEntity);
    CHECK(scene::entityAt(world, 3, 4) == hero);
    CHECK(scene::entityAt(world, 0, 0, hero) == bare);
    CHECK(scene::entityAt(world, 5, 5) == scene::kNoEntity);
}
