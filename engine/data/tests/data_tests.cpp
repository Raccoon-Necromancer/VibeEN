#include <rccfrg/data/character_sheet.hpp>
#include <rccfrg/data/map.hpp>
#include <rccfrg/data/project.hpp>
#include <rccfrg/data/strings.hpp>
#include <rccfrg/data/tileset.hpp>

#include <doctest/doctest.h>

#include <span>
#include <string>
#include <string_view>

using namespace rccfrg::data;

namespace {

std::span<const std::uint8_t> bytes(std::string_view text) {
    return {reinterpret_cast<const std::uint8_t*>(text.data()), text.size()};
}

bool contains(const std::string& text, std::string_view part) {
    return text.find(part) != std::string::npos;
}

constexpr std::string_view kProject = R"({
  "format": "rccfrg.project", "version": 1,
  "title": "str:game.title", "tileSize": 48, "filter": "pixel-art",
  "start": { "map": "meadow", "x": 3, "y": 4, "direction": "left" },
  "player": { "sheet": "hero" },
  "font": "assets/fonts/main.ttf"
})";

constexpr std::string_view kTilesets = R"({
  "format": "rccfrg.tilesets", "version": 1,
  "tilesets": [ { "id": "field", "image": "assets/tilesets/field.png", "tileSize": 48, "columns": 4, "rows": 2,
                  "margin": 1, "spacing": 2,
                  "tiles": { "1": { "passage": "blocked" },
                             "2": { "passage": "above" },
                             "3": { "blockedSides": ["down", "right"], "terrainTag": 5 },
                             "4": { "animation": { "frames": 3, "frameTime": 20 } } } } ]
})";

constexpr std::string_view kMap = R"({
  "format": "rccfrg.map", "version": 1, "id": "meadow", "name": "str:map.meadow",
  "width": 3, "height": 2, "tileset": "field",
  "layers": [ { "name": "ground", "tiles": [0, 0, 0, 0, 1, 0] },
              { "name": "decor",  "tiles": [-1, 2, -1, -1, -1, 3] } ],
  "events": [ { "id": 1, "name": "Житель", "x": 2, "y": 0, "direction": "up", "sheet": "villager" },
              { "id": 2, "x": 0, "y": 1, "through": true, "priority": "below" } ]
})";

} // namespace

TEST_CASE("Файл проекта разбирается целиком") {
    const LoadResult<ProjectDef> result = parseProject(bytes(kProject), "game.rccfrg");
    REQUIRE_MESSAGE(result.ok(), result.error);
    const ProjectDef& project = *result.value;
    CHECK(project.title == "str:game.title");
    CHECK(project.language == "ru");
    CHECK(project.tileSize == 48);
    CHECK(project.filter == FilterMode::PixelArt);
    CHECK(project.startMap == "meadow");
    CHECK(project.startX == 3);
    CHECK(project.startY == 4);
    CHECK(project.startDirection == Direction::Left);
    CHECK(project.playerSheet == "hero");
    CHECK(project.font == "assets/fonts/main.ttf");
}

TEST_CASE("Файл проекта: шрифт необязателен, но не может быть пустым") {
    std::string text(kProject);
    const std::string fontLine = R"(,
  "font": "assets/fonts/main.ttf")";
    text.replace(text.find(fontLine), fontLine.size(), "");
    const auto withoutFont = parseProject(bytes(text), "game.rccfrg");
    REQUIRE_MESSAGE(withoutFont.ok(), withoutFont.error);
    CHECK(withoutFont.value->font.empty());

    std::string empty(kProject);
    empty.replace(empty.find("assets/fonts/main.ttf"), 21, "");
    CHECK(contains(parseProject(bytes(empty), "game.rccfrg").error, "«font»"));
}

TEST_CASE("Ошибки в файле проекта: имя файла и поле в сообщении") {
    SUBCASE("не JSON") {
        const auto result = parseProject(bytes("{ нет"), "game.rccfrg");
        CHECK_FALSE(result.ok());
        CHECK(contains(result.error, "game.rccfrg: не удалось разобрать JSON"));
    }
    SUBCASE("другой формат") {
        const auto result = parseProject(bytes(R"({"format": "rccfrg.map", "version": 1})"), "game.rccfrg");
        CHECK(contains(result.error, "«format»"));
    }
    SUBCASE("версия новее поддерживаемой") {
        const auto result = parseProject(bytes(R"({"format": "rccfrg.project", "version": 99})"), "game.rccfrg");
        CHECK(contains(result.error, "«version»"));
        CHECK(contains(result.error, "более новой версией"));
    }
    SUBCASE("нет обязательного поля") {
        std::string text(kProject);
        text.replace(text.find(R"("x": 3, )"), 8, "");
        const auto result = parseProject(bytes(text), "game.rccfrg");
        CHECK(contains(result.error, "«start.x»: обязательное поле отсутствует"));
    }
    SUBCASE("неверный тип и неверное направление") {
        std::string text(kProject);
        text.replace(text.find(R"("left")"), 6, R"("north")");
        CHECK(contains(parseProject(bytes(text), "p").error, "«start.direction»"));

        std::string sizeText(kProject);
        sizeText.replace(sizeText.find("48"), 2, R"("48")");
        CHECK(contains(parseProject(bytes(sizeText), "p").error, "«tileSize»: ожидалось целое число"));
    }
}

TEST_CASE("Пути внутри проекта") {
    const ProjectPaths paths = ProjectPaths::fromProjectFile("games/demo/game.rccfrg");
    CHECK(paths.root() == "games/demo/");
    CHECK(paths.map("meadow.json") == "games/demo/data/maps/meadow.json");
    CHECK(paths.strings("ru") == "games/demo/data/strings/ru.json");
    CHECK(paths.characterImage("hero") == "games/demo/assets/characters/hero.png");
    CHECK(paths.characterMeta("hero") == "games/demo/assets/characters/hero.meta.json");
    CHECK(ProjectPaths::fromProjectFile("game.rccfrg").tilesets() == "data/database/tilesets.json");
    CHECK(ProjectPaths("C:\\Games\\Demo").resolve("x") == "C:\\Games\\Demo/x");
}

TEST_CASE("Тайлсет: проходимость, стороны, анимация") {
    const auto result = parseTilesets(bytes(kTilesets), "tilesets.json");
    REQUIRE_MESSAGE(result.ok(), result.error);
    const TilesetDef* tileset = result.value->find("field");
    REQUIRE(tileset != nullptr);
    CHECK(tileset->tileCount() == 8);
    CHECK(tileset->margin == 1);
    CHECK(tileset->spacing == 2);
    CHECK(tileset->name == "field");
    CHECK(tileset->props(0).passage == Passage::Passable);
    CHECK(tileset->props(1).passage == Passage::Blocked);
    CHECK(tileset->props(2).passage == Passage::Above);
    CHECK(tileset->props(3).blockedSides == (sideBit(Direction::Down) | sideBit(Direction::Right)));
    CHECK(tileset->props(3).terrainTag == 5);
    CHECK(tileset->props(4).animation.frames == 3);
    CHECK(tileset->props(4).animation.frameTime == 20);
    CHECK(result.value->find("forest") == nullptr);
}

TEST_CASE("Тайлсет: ошибки") {
    std::string outOfRange(kTilesets);
    outOfRange.replace(outOfRange.find(R"("1": {)"), 6, R"("9": {)");
    CHECK(contains(parseTilesets(bytes(outOfRange), "t").error, "«tilesets[0].tiles.9»"));

    std::string badAnimation(kTilesets);
    badAnimation.replace(badAnimation.find(R"("frames": 3)"), 11, R"("frames": 5)");
    CHECK(contains(parseTilesets(bytes(badAnimation), "t").error, "выходят за пределы"));

    std::string badPassage(kTilesets);
    badPassage.replace(badPassage.find(R"("blocked")"), 9, R"("wall")");
    CHECK(contains(parseTilesets(bytes(badPassage), "t").error, "«tilesets[0].tiles.1.passage»"));
}

TEST_CASE("Карта: слои и события") {
    const auto result = parseMap(bytes(kMap), "meadow.json");
    REQUIRE_MESSAGE(result.ok(), result.error);
    const MapDef& map = *result.value;
    CHECK(map.id == "meadow");
    CHECK(map.width == 3);
    CHECK(map.height == 2);
    REQUIRE(map.layers.size() == 2);
    CHECK(map.tileAt(0, 1, 1) == 1);
    CHECK(map.tileAt(1, 0, 0) == kNoTile);
    CHECK(map.tileAt(1, 1, 0) == 2);
    CHECK(map.tileAt(0, 3, 0) == kNoTile); // за краем
    CHECK(map.tileAt(5, 0, 0) == kNoTile); // нет слоя
    REQUIRE(map.events.size() == 2);
    CHECK(map.events[0].name == "Житель");
    CHECK(map.events[0].direction == Direction::Up);
    CHECK(map.events[0].sheet == "villager");
    CHECK(map.events[0].priority == EventPriority::Same);
    CHECK(map.events[1].through);
    CHECK(map.events[1].priority == EventPriority::Below);

    const auto tilesets = parseTilesets(bytes(kTilesets), "t");
    REQUIRE(tilesets.ok());
    CHECK(validateMapTiles(map, *tilesets.value->find("field")).empty());
}

TEST_CASE("Карта: ошибки") {
    std::string shortLayer(kMap);
    shortLayer.replace(shortLayer.find("[0, 0, 0, 0, 1, 0]"), 18, "[0, 0, 0]");
    const auto shortResult = parseMap(bytes(shortLayer), "m");
    CHECK(contains(shortResult.error, "«layers[0].tiles»: ожидалось 6 чисел"));

    std::string outside(kMap);
    outside.replace(outside.find(R"("x": 2)"), 6, R"("x": 7)");
    CHECK(contains(parseMap(bytes(outside), "m").error, "«events[0].x»"));

    std::string duplicate(kMap);
    duplicate.replace(duplicate.find(R"("id": 2)"), 7, R"("id": 1)");
    CHECK(contains(parseMap(bytes(duplicate), "m").error, "уже есть"));

    std::string bigTile(kMap);
    bigTile.replace(bigTile.find("[0, 0, 0, 0, 1, 0]"), 18, "[0, 0, 0, 0, 8, 0]");
    const auto map = parseMap(bytes(bigTile), "m");
    REQUIRE(map.ok());
    const auto tilesets = parseTilesets(bytes(kTilesets), "t");
    const std::string error = validateMapTiles(*map.value, *tilesets.value->find("field"));
    CHECK(contains(error, "клетка (1, 1): тайла 8 нет"));
}

TEST_CASE("Дерево карт") {
    const auto result = parseMapIndex(bytes(R"({"format": "rccfrg.map-index", "version": 1,
        "maps": [{"id": "meadow", "file": "meadow.json"}, {"id": "house", "file": "house.json", "parent": "meadow"}]})"),
                                      "index.json");
    REQUIRE_MESSAGE(result.ok(), result.error);
    REQUIRE(result.value->find("house") != nullptr);
    CHECK(result.value->find("house")->parent == "meadow");

    const auto broken = parseMapIndex(
        bytes(R"({"format": "rccfrg.map-index", "version": 1, "maps": [{"id": "a", "file": "a.json", "parent": "b"}]})"),
        "index.json");
    CHECK(contains(broken.error, "«maps[0].parent»"));
}

TEST_CASE("Таблица строк и ключи \"str:\"") {
    const auto result = parseStrings(
        bytes(R"({"format": "rccfrg.strings", "version": 1, "language": "ru", "strings": {"map.meadow": "Луг"}})"),
        "ru.json");
    REQUIRE_MESSAGE(result.ok(), result.error);
    const StringTable& strings = *result.value;
    CHECK(strings.language() == "ru");
    CHECK(strings.text("str:map.meadow") == "Луг");
    CHECK(strings.text("str:map.unknown") == "str:map.unknown");
    CHECK(strings.text("Просто текст") == "Просто текст");
}

TEST_CASE("Лист персонажа") {
    const auto result = parseCharacterSheet(bytes(R"({
      "format": "rccfrg.character", "version": 1,
      "frame": { "width": 48, "height": 64 },
      "directions": ["down", "left", "right", "up"],
      "clips": { "idle": { "frames": [0], "loop": true },
                 "walk": { "frames": [0, 1, 2, 3], "frameTime": 8, "events": { "1": "footstep", "3": "footstep" } },
                 "wave": { "frames": [4, 5, 6], "loop": "pingpong" },
                 "fall": { "frames": [7, 8], "loop": false } } })"),
                                            "hero.meta.json");
    REQUIRE_MESSAGE(result.ok(), result.error);
    const CharacterSheetDef& sheet = *result.value;
    CHECK(sheet.frameWidth == 48);
    CHECK(sheet.frameHeight == 64);
    CHECK(sheet.anchorX == 24);
    CHECK(sheet.anchorY == 64);
    CHECK(sheet.rowFor(Direction::Right) == 2);
    REQUIRE(sheet.clip("walk") != nullptr);
    CHECK(sheet.clip("walk")->frameTime == 8);
    CHECK(sheet.clip("walk")->loop == LoopMode::Loop);
    CHECK(sheet.clip("walk")->events.at(3) == "footstep");
    CHECK(sheet.clip("wave")->loop == LoopMode::PingPong);
    CHECK(sheet.clip("fall")->loop == LoopMode::Once);
    CHECK(sheet.clip("run") == nullptr);

    const auto badEvent = parseCharacterSheet(bytes(R"({"format": "rccfrg.character", "version": 1,
        "frame": {"width": 8, "height": 8}, "clips": {"idle": {"frames": [0], "events": {"4": "x"}}}})"),
                                              "x.meta.json");
    CHECK(contains(badEvent.error, "«clips.idle.events.4»"));
}
