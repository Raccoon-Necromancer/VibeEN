#include <rccfrg/data/character_sheet.hpp>
#include <rccfrg/data/database.hpp>
#include <rccfrg/data/event.hpp>
#include <rccfrg/data/map.hpp>
#include <rccfrg/data/plugin.hpp>
#include <rccfrg/data/project.hpp>
#include <rccfrg/data/strings.hpp>
#include <rccfrg/data/tileset.hpp>
#include <rccfrg/data/window_skin.hpp>

#include <doctest/doctest.h>

#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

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

TEST_CASE("Файл проекта: значок и настройки сборки (M6d)") {
    const auto withBuild = [](std::string_view build) {
        std::string text(kProject);
        text.insert(text.rfind('}'),
                    std::string(",\n  \"icon\": \"assets/system/icon.png\", \"build\": ") + std::string(build));
        return parseProject(bytes(text), "game.rccfrg");
    };
    {
        const auto result = parseProject(bytes(kProject), "game.rccfrg");
        REQUIRE(result.ok());
        CHECK(result.value->icon.empty());
        CHECK(result.value->build.version == "1.0.0");
        CHECK(result.value->build.versionCode == 1);
        CHECK_FALSE(result.value->build.allFiles);
        CHECK(result.value->appId() == "dev.raccoonforge.game.game");
    }
    const auto full = withBuild(R"({ "version": "2.1", "author": "Енот", "appId": "com.example.meadow",
                                     "versionCode": 7, "files": "all", "include": ["assets/extra/", "assets/a.png"] })");
    REQUIRE_MESSAGE(full.ok(), full.error);
    CHECK(full.value->icon == "assets/system/icon.png");
    CHECK(full.value->build.version == "2.1");
    CHECK(full.value->build.author == "Енот");
    CHECK(full.value->appId() == "com.example.meadow");
    CHECK(full.value->build.versionCode == 7);
    CHECK(full.value->build.allFiles);
    CHECK(full.value->build.include == std::vector<std::string>{"assets/extra/", "assets/a.png"});

    CHECK(contains(withBuild(R"({ "version": "один" })").error, "«build.version»"));
    CHECK(contains(withBuild(R"({ "appId": "meadow" })").error, "«build.appId»"));
    CHECK(contains(withBuild(R"({ "appId": "com.1game" })").error, "«build.appId»"));
    CHECK(contains(withBuild(R"({ "versionCode": 0 })").error, "«build.versionCode»"));
    CHECK(contains(withBuild(R"({ "files": "some" })").error, "«build.files»"));
    CHECK(contains(withBuild(R"({ "include": ["../secret"] })").error, "«build.include[0]»"));

    // Версия игры: окно «Собрать игру…» проверяет её тем же правилом, что и parseProject (M7a). Окно
    // пропускало "1.0.70000" (части до 999999, как у плагинов), и game.rccfrg переставал разбираться.
    for (const std::string_view version : {"1", "2.1", "1.0.0", "0.0.0", "65535.65535.65535", "1.0.65536", "1.0.70000",
                                           "70000", "999999.0.1", "1.0.0.0", "1.x", "-1", ""}) {
        CAPTURE(version);
        CHECK(validGameVersion(version) == withBuild(R"({ "version": ")" + std::string(version) + "\" }").ok());
    }
    CHECK(validGameVersion("65535.65535.65535"));
    CHECK_FALSE(validGameVersion("1.0.70000"));
    CHECK(contains(withBuild(R"({ "version": "1.0.70000" })").error, "до 65535"));

    CHECK(defaultAppId("meadow-demo") == "dev.raccoonforge.game.meadow_demo");
    CHECK(defaultAppId("1st") == "dev.raccoonforge.game.g1st");
    CHECK(defaultAppId("") == "dev.raccoonforge.game.game");
    CHECK(validAppId("dev.raccoonforge.game.meadow_demo"));
    CHECK_FALSE(validAppId("game"));
    CHECK_FALSE(validAppId("com..game"));
    CHECK_FALSE(validAppId("com.game-x"));
    CHECK_FALSE(validAppId("com._game"));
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

TEST_CASE("Карта версии 1: событие без страниц — одна страница без команд") {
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
    REQUIRE(map.events[0].pages.size() == 1);
    const EventPage& page = map.events[0].pages[0];
    CHECK(page.graphic.direction == Direction::Up);
    CHECK(page.graphic.sheet == "villager");
    CHECK(page.priority == EventPriority::Same);
    CHECK(page.trigger == EventTrigger::Action);
    CHECK(page.conditions.empty());
    CHECK(page.commands.empty());
    REQUIRE(map.events[1].pages.size() == 1);
    CHECK(map.events[1].pages[0].through);
    CHECK(map.events[1].pages[0].priority == EventPriority::Below);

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

namespace {

// Карта версии 2 с одним событием; events — содержимое массива "events".
std::string mapV2(std::string_view events) {
    return std::string(R"({ "format": "rccfrg.map", "version": 2, "id": "m", "width": 4, "height": 4,
        "tileset": "field", "layers": [ { "name": "ground", "tiles": [0,0,0,0, 0,0,0,0, 0,0,0,0, 0,0,0,0] } ],
        "events": [ )") +
           std::string(events) + " ] }";
}

constexpr std::string_view kGardener = R"({ "id": 1, "name": "Огородница", "x": 1, "y": 2, "pages": [
  { "graphic": { "sheet": "villager", "direction": "left" },
    "commands": [
      { "cmd": "comment", "text": "первый разговор" },
      { "cmd": "text", "speaker": "str:npc.gardener", "text": "str:gardener.hello" },
      { "cmd": "choice", "options": ["str:yes", "str:no"], "cancel": 1,
        "branches": [ [ { "cmd": "set-var", "id": 1, "op": "=", "value": 1 },
                        { "cmd": "if", "cond": { "switch": { "id": 2, "value": false } },
                          "then": [ { "cmd": "set-switch", "id": 2 } ] } ],
                      [ { "cmd": "text", "text": "str:gardener.sad" }, { "cmd": "wait", "frames": 30 } ] ] },
      { "cmd": "self-switch", "id": "A" } ] },
  { "conditions": { "switch": 3, "variable": { "id": 2, "op": ">=", "value": 1 }, "selfSwitch": "A" },
    "trigger": "touch", "priority": "below", "through": true, "directionFix": true,
    "movement": { "type": "random", "speed": 4, "frequency": 2 },
    "commands": [ { "cmd": "if", "cond": { "variable": { "id": 1, "op": "==", "value": 1 } },
                    "then": [ { "cmd": "text", "text": "a" } ], "else": [ { "cmd": "text", "text": "b" } ] } ] } ] })";

} // namespace

TEST_CASE("Карта версии 2: страницы событий и дерево команд") {
    const auto result = parseMap(bytes(mapV2(kGardener)), "m.json");
    REQUIRE_MESSAGE(result.ok(), result.error);
    REQUIRE(result.value->events.size() == 1);
    const MapEventDef& event = result.value->events[0];
    CHECK(event.name == "Огородница");
    REQUIRE(event.pages.size() == 2);

    const EventPage& first = event.pages[0];
    CHECK(first.conditions.empty());
    CHECK(first.graphic.sheet == "villager");
    CHECK(first.graphic.direction == Direction::Left);
    CHECK(first.trigger == EventTrigger::Action);
    CHECK(first.priority == EventPriority::Same);
    REQUIRE(first.commands.size() == 4);
    CHECK(std::get<CommentCommand>(first.commands[0].body).text == "первый разговор");
    const auto& text = std::get<TextCommand>(first.commands[1].body);
    CHECK(text.speaker == "str:npc.gardener");
    CHECK(text.text == "str:gardener.hello");
    const auto& choice = std::get<ChoiceCommand>(first.commands[2].body);
    CHECK(choice.options == std::vector<std::string>{"str:yes", "str:no"});
    CHECK(choice.cancel == 1);
    REQUIRE(choice.branches.size() == 2);
    REQUIRE(choice.branches[0].size() == 2);
    const auto& setVar = std::get<SetVariableCommand>(choice.branches[0][0].body);
    CHECK(setVar.id == 1);
    CHECK(setVar.op == AssignOp::Set);
    CHECK(setVar.value == 1);
    const auto& nestedIf = std::get<IfCommand>(choice.branches[0][1].body);
    REQUIRE(nestedIf.condition.switchCheck.has_value());
    CHECK(nestedIf.condition.switchCheck->id == 2);
    CHECK_FALSE(nestedIf.condition.switchCheck->value);
    REQUIRE(nestedIf.thenBranch.size() == 1);
    CHECK(std::get<SetSwitchCommand>(nestedIf.thenBranch[0].body).value);
    CHECK(nestedIf.elseBranch.empty());
    CHECK(std::get<WaitCommand>(choice.branches[1][1].body).frames == 30);
    CHECK(std::get<SelfSwitchCommand>(first.commands[3].body).letter == 'A');

    const EventPage& second = event.pages[1];
    REQUIRE(second.conditions.switchCheck.has_value());
    CHECK(second.conditions.switchCheck->id == 3);
    REQUIRE(second.conditions.variable.has_value());
    CHECK(second.conditions.variable->op == CompareOp::GreaterEqual);
    REQUIRE(second.conditions.selfSwitch.has_value());
    CHECK(second.conditions.selfSwitch->letter == 'A');
    CHECK(second.trigger == EventTrigger::Touch);
    CHECK(second.priority == EventPriority::Below);
    CHECK(second.through);
    CHECK(second.directionFix);
    CHECK(second.movement.type == MovementType::Random);
    CHECK(second.movement.speed == 4);
    CHECK(second.movement.frequency == 2);
    const auto& ifCommand = std::get<IfCommand>(second.commands[0].body);
    CHECK(ifCommand.condition.variable->op == CompareOp::Equal);
    CHECK(std::get<TextCommand>(ifCommand.elseBranch[0].body).text == "b");
}

TEST_CASE("Карта версии 2: ошибки в командах с путём до поля") {
    const auto errorFor = [](std::string_view from, std::string_view to) {
        std::string events(kGardener);
        const std::size_t at = events.find(from);
        REQUIRE_MESSAGE(at != std::string::npos, std::string(from)); // string_view doctest на MSVC не печатает
        events.replace(at, from.size(), to);
        const auto result = parseMap(bytes(mapV2(events)), "m.json");
        CHECK_FALSE(result.ok());
        return result.error;
    };

    SUBCASE("неизвестная команда") {
        const std::string error = errorFor(R"("cmd": "wait")", R"("cmd": "dance")");
        CHECK(contains(error, "m.json: поле «events[0].pages[0].commands[2].branches[1][1].cmd»"));
        CHECK(contains(error, "неизвестная команда \"dance\""));
    }
    SUBCASE("неверный тип внутри ветви") {
        const std::string error = errorFor(R"("value": 1 },
                        { "cmd": "if")",
                                           R"("value": "один" },
                        { "cmd": "if")");
        CHECK(contains(error, "«events[0].pages[0].commands[2].branches[0][0].value»: ожидалось целое число"));
    }
    SUBCASE("ветвей меньше, чем вариантов") {
        const std::string error = errorFor(R"(["str:yes", "str:no"])", R"(["str:yes", "str:no", "str:maybe"])");
        CHECK(contains(error, "«events[0].pages[0].commands[2].branches»: ветвей должно быть столько же"));
    }
    SUBCASE("отмена указывает за пределы вариантов") {
        CHECK(contains(errorFor(R"("cancel": 1)", R"("cancel": 2)"), "«events[0].pages[0].commands[2].cancel»"));
    }
    SUBCASE("неверная операция и буква") {
        CHECK(contains(errorFor(R"("op": ">=")", R"("op": "=>")"), "«events[0].pages[1].conditions.variable.op»"));
        CHECK(contains(errorFor(R"("selfSwitch": "A")", R"("selfSwitch": "E")"),
                       "«events[0].pages[1].conditions.selfSwitch»"));
    }
    SUBCASE("пустое условие if и неверный триггер") {
        CHECK(contains(errorFor(R"("cond": { "switch": { "id": 2, "value": false } })", R"("cond": {})"),
                       "«events[0].pages[0].commands[2].branches[0][1].cond»: условие пустое"));
        CHECK(contains(errorFor(R"("trigger": "touch")", R"("trigger": "push")"), "«events[0].pages[1].trigger»"));
    }
    SUBCASE("ID переключателя вне диапазона, нет страниц") {
        CHECK(contains(errorFor(R"("switch": 3)", R"("switch": 0)"), "«events[0].pages[1].conditions.switch»"));
        const auto empty = parseMap(bytes(mapV2(R"({ "id": 1, "x": 0, "y": 0, "pages": [] })")), "m.json");
        CHECK(contains(empty.error, "«events[0].pages»: у события должна быть хотя бы одна страница"));
    }
    SUBCASE("версия 3 не поддерживается") {
        std::string text = mapV2("");
        text.replace(text.find(R"("version": 2)"), 12, R"("version": 3)");
        CHECK(contains(parseMap(bytes(text), "m.json").error, "поддерживается до 2"));
    }
}

TEST_CASE("Графика страницы — тайл тайлсета карты") {
    const auto result = parseMap(bytes(mapV2(R"({ "id": 1, "x": 0, "y": 0, "pages": [
        { "graphic": { "tile": 2 } }, { "graphic": { "sheet": "villager" } }, {} ] })")),
                                 "m");
    REQUIRE_MESSAGE(result.ok(), result.error);
    const MapEventDef& event = result.value->events[0];
    CHECK(event.pages[0].graphic.tile == 2);
    CHECK(event.pages[0].graphic.sheet.empty());
    CHECK_FALSE(event.pages[0].graphic.empty());
    CHECK(event.pages[1].graphic.tile == -1);
    CHECK(event.pages[2].graphic.empty());

    const auto tilesets = parseTilesets(bytes(kTilesets), "t");
    REQUIRE(tilesets.ok());
    const TilesetDef& field = *tilesets.value->find("field");
    CHECK(validateMapTiles(*result.value, field).empty());

    // Тайла нет в тайлсете — ошибка называет событие и страницу.
    const auto big =
        parseMap(bytes(mapV2(R"({ "id": 3, "x": 0, "y": 0, "pages": [ {}, { "graphic": { "tile": 99 } } ] })")), "m");
    REQUIRE(big.ok());
    CHECK(contains(validateMapTiles(*big.value, field), "событие 3, страница 2: тайла 99 нет"));

    // Лист и тайл сразу — ошибка разбора.
    const auto both = parseMap(bytes(mapV2(R"({ "id": 1, "x": 0, "y": 0, "pages": [
        { "graphic": { "sheet": "villager", "tile": 1 } } ] })")),
                               "m");
    CHECK(contains(both.error, "«events[0].pages[0].graphic»: графика страницы — лист персонажа"));
    const auto negative =
        parseMap(bytes(mapV2(R"({ "id": 1, "x": 0, "y": 0, "pages": [ { "graphic": { "tile": -1 } } ] })")), "m");
    CHECK(contains(negative.error, "«events[0].pages[0].graphic.tile»"));
}

TEST_CASE("Сравнение и присваивание переменных") {
    CHECK(compare(1, CompareOp::Equal, 1));
    CHECK(compare(1, CompareOp::NotEqual, 2));
    CHECK(compare(1, CompareOp::Less, 2));
    CHECK(compare(2, CompareOp::LessEqual, 2));
    CHECK(compare(3, CompareOp::Greater, 2));
    CHECK_FALSE(compare(1, CompareOp::GreaterEqual, 2));
    CHECK(assign(5, AssignOp::Set, 2) == 2);
    CHECK(assign(5, AssignOp::Add, 2) == 7);
    CHECK(assign(5, AssignOp::Subtract, 2) == 3);
    CHECK(assign(5, AssignOp::Multiply, 2) == 10);
    CHECK(assign(5, AssignOp::Divide, 2) == 2);
    CHECK(assign(5, AssignOp::Modulo, 2) == 1);
    CHECK(assign(5, AssignOp::Divide, 0) == 5);
    CHECK(assign(2'000'000'000, AssignOp::Add, 2'000'000'000) == 2'147'483'647);
}

TEST_CASE("Дерево карт") {
    const auto result = parseMapIndex(bytes(R"({"format": "rccfrg.map-index", "version": 1,
        "maps": [{"id": "meadow", "file": "meadow.json"}, {"id": "house", "file": "house.json", "parent": "meadow"}]})"),
                                      "index.json");
    REQUIRE_MESSAGE(result.ok(), result.error);
    REQUIRE(result.value->find("house") != nullptr);
    CHECK(result.value->find("house")->parent == "meadow");

    const auto broken = parseMapIndex(
        bytes(
            R"({"format": "rccfrg.map-index", "version": 1, "maps": [{"id": "a", "file": "a.json", "parent": "b"}]})"),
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

TEST_CASE("Лист персонажа (M9): кадр размером с клетку без опоры, своя опора, крупный кадр") {
    const auto sheet = [](std::string_view frame, std::string_view extra = {}) {
        return parseCharacterSheet(bytes(std::string(R"({"format": "rccfrg.character", "version": 1, "frame": )") +
                                         std::string(frame) + std::string(extra) +
                                         R"(, "clips": {"idle": {"frames": [0]}}})"),
                                   "x.meta.json");
    };
    // Без опоры — середина нижнего края кадра: кадр 48×48 стоит на клетке 48 целиком.
    const auto cell = sheet(R"({"width": 48, "height": 48})");
    REQUIRE_MESSAGE(cell.ok(), cell.error);
    CHECK(cell.value->anchorX == 24);
    CHECK(cell.value->anchorY == 48);
    // Своя опора — необязательная (решение 2 плана M9).
    const auto own = sheet(R"({"width": 96, "height": 96})", R"(, "anchor": {"x": 40, "y": 90})");
    REQUIRE_MESSAGE(own.ok(), own.error);
    CHECK(own.value->anchorX == 40);
    CHECK(own.value->anchorY == 90);
    CHECK(contains(sheet(R"({"width": 48, "height": 48})", R"(, "anchor": {"x": 49, "y": 0})").error, "«anchor.x»"));
    // Картинка 2048×2048 одним кадром (раньше кадр — до 1024); больше kMaxFrameSide — ошибка.
    const auto whole = sheet(R"({"width": 2048, "height": 2048})");
    REQUIRE_MESSAGE(whole.ok(), whole.error);
    CHECK(whole.value->frameWidth == 2048);
    CHECK(sheet(R"({"width": 4096, "height": 1})").ok());
    CHECK(contains(sheet(R"({"width": 4097, "height": 48})").error, "«frame.width»"));
}

TEST_CASE("Цвет \"#rrggbb\" и \"#rrggbbaa\"") {
    CHECK(parseHexColor("#ffcc00") == Rgba8{255, 204, 0, 255});
    CHECK(parseHexColor("#FFCC0080") == Rgba8{255, 204, 0, 128});
    CHECK_FALSE(parseHexColor("ffcc00").has_value());
    CHECK_FALSE(parseHexColor("#ffcc0").has_value());
    CHECK_FALSE(parseHexColor("#ggcc00").has_value());
}

TEST_CASE("Скин окна") {
    constexpr std::string_view kSkin = R"({ "format": "rccfrg.window-skin", "version": 1,
      "image": "assets/system/window.png", "scale": 2,
      "frame": { "x": 0, "y": 0, "width": 96, "height": 96, "border": [24, 20, 24, 28] },
      "cursor": { "x": 100, "y": 0, "width": 48, "height": 48, "border": [12, 12, 12, 12] },
      "nextArrow": { "x": 100, "y": 52, "width": 32, "height": 24 },
      "padding": { "x": 24, "y": 16 },
      "colors": { "text": "#f4f1e8", "accent": "#ffd75e" } })";
    const auto result = parseWindowSkin(bytes(kSkin), "window.meta.json");
    REQUIRE_MESSAGE(result.ok(), result.error);
    const WindowSkinDef& skin = *result.value;
    CHECK(skin.image == "assets/system/window.png");
    CHECK(skin.scale == 2);
    CHECK(skin.frame.rect.width == 96);
    CHECK(skin.frame.top == 20);
    CHECK(skin.frame.bottom == 28);
    CHECK(skin.cursor.rect.x == 100);
    CHECK(skin.nextArrow.height == 24);
    CHECK(skin.paddingX == 24);
    CHECK(skin.color("accent", {}) == Rgba8{255, 215, 94, 255});
    CHECK(skin.color("нет", Rgba8{1, 2, 3, 4}) == Rgba8{1, 2, 3, 4});

    std::string wideBorder(kSkin);
    wideBorder.replace(wideBorder.find("[24, 20, 24, 28]"), 16, "[50, 20, 50, 28]");
    CHECK(contains(parseWindowSkin(bytes(wideBorder), "w").error, "«frame.border»: края шире"));

    std::string badColor(kSkin);
    badColor.replace(badColor.find("#ffd75e"), 7, "yellow!");
    CHECK(contains(parseWindowSkin(bytes(badColor), "w").error, "«colors.accent»"));
}

namespace {

// Карта версии 2 с одним событием, у страницы которого заданы команды и движение.
std::string mapWithPage(std::string_view page) {
    return mapV2(std::string(R"({ "id": 1, "x": 0, "y": 0, "pages": [ )") + std::string(page) + " ] }");
}

} // namespace

TEST_CASE("Команды M2b: перенос, маршрут, общие события, цикл, звук") {
    const auto result = parseMap(bytes(mapWithPage(R"({
      "movement": { "type": "route", "speed": 2, "route": [ { "move": "left" }, { "wait": 30 }, { "turn": "toward-player" } ] },
      "commands": [
        { "cmd": "transfer", "map": "house", "x": 5, "y": 8, "direction": "up", "fade": false },
        { "cmd": "transfer", "map": "meadow", "x": 1, "y": 2 },
        { "cmd": "move-route", "target": "player", "route": [ { "move": "forward" }, { "speed": 5 }, { "through": true } ],
          "skip": false, "wait": false },
        { "cmd": "move-route", "target": 3, "route": [ { "move": "random" } ], "repeat": true },
        { "cmd": "call-common", "id": 2 },
        { "cmd": "loop", "commands": [ { "cmd": "wait", "frames": 5 },
            { "cmd": "if", "cond": { "switch": 1 }, "then": [ { "cmd": "break" } ] } ] },
        { "cmd": "play-music", "file": "assets/audio/music/house.ogg", "volume": 80, "fade": 30 },
        { "cmd": "play-music" },
        { "cmd": "play-sound", "file": "assets/audio/sounds/ok.ogg", "pitch": 120 } ] })")),
                                 "m.json");
    REQUIRE_MESSAGE(result.ok(), result.error);
    const EventPage& page = result.value->events[0].pages[0];
    CHECK(page.movement.type == MovementType::Route);
    CHECK(page.movement.speed == 2);
    CHECK(page.movement.route.repeat); // у движения страницы маршрут по умолчанию повторяется
    REQUIRE(page.movement.route.steps.size() == 3);
    CHECK(page.movement.route.steps[1].kind == RouteStepKind::Wait);
    CHECK(page.movement.route.steps[1].value == 30);
    CHECK(page.movement.route.steps[2].direction == RouteDirection::TowardPlayer);

    const CommandList& c = page.commands;
    REQUIRE(c.size() == 9);
    const auto& transfer = std::get<TransferCommand>(c[0].body);
    CHECK(transfer.map == "house");
    CHECK(transfer.direction == Direction::Up);
    CHECK_FALSE(transfer.fade);
    CHECK_FALSE(std::get<TransferCommand>(c[1].body).direction.has_value());
    CHECK(std::get<TransferCommand>(c[1].body).fade);
    const auto& playerRoute = std::get<MoveRouteCommand>(c[2].body);
    CHECK(playerRoute.target == kRoutePlayer);
    CHECK_FALSE(playerRoute.wait);
    CHECK_FALSE(playerRoute.route.skip);
    CHECK_FALSE(playerRoute.route.repeat);
    CHECK(playerRoute.route.steps[0].direction == RouteDirection::Forward);
    CHECK(playerRoute.route.steps[1].value == 5);
    CHECK(playerRoute.route.steps[2].value == 1);
    CHECK(std::get<MoveRouteCommand>(c[3].body).target == 3);
    CHECK(std::get<MoveRouteCommand>(c[3].body).route.repeat);
    CHECK(std::get<CallCommonCommand>(c[4].body).id == 2);
    const auto& loop = std::get<LoopCommand>(c[5].body);
    REQUIRE(loop.body.size() == 2);
    CHECK(std::holds_alternative<BreakCommand>(std::get<IfCommand>(loop.body[1].body).thenBranch[0].body));
    CHECK(std::get<PlayMusicCommand>(c[6].body).volume == 80);
    CHECK(std::get<PlayMusicCommand>(c[6].body).fadeFrames == 30);
    CHECK(std::get<PlayMusicCommand>(c[7].body).file.empty());
    CHECK(std::get<PlaySoundCommand>(c[8].body).pitch == 120);
}

TEST_CASE("Команды M2b: ошибки") {
    const auto errorOf = [](std::string_view page) { return parseMap(bytes(mapWithPage(page)), "m.json").error; };
    CHECK(contains(errorOf(R"({ "commands": [ { "cmd": "break" } ] })"),
                   "«events[0].pages[0].commands[0]»: \"break\" вне цикла"));
    CHECK(contains(errorOf(R"({ "commands": [ { "cmd": "loop", "commands": [] } ] })"), "пустой цикл"));
    CHECK(
        contains(errorOf(R"({ "commands": [ { "cmd": "move-route", "route": [ { "move": "left", "wait": 3 } ] } ] })"),
                 "«events[0].pages[0].commands[0].route[0]»: шаг маршрута — объект с одним полем"));
    CHECK(contains(errorOf(R"({ "commands": [ { "cmd": "move-route", "route": [ { "move": "north" } ] } ] })"),
                   "«events[0].pages[0].commands[0].route[0].move»"));
    CHECK(contains(
        errorOf(R"({ "commands": [ { "cmd": "move-route", "target": "hero", "route": [ { "wait": 1 } ] } ] })"),
        "«events[0].pages[0].commands[0].target»"));
    CHECK(contains(errorOf(R"({ "movement": { "type": "route", "route": [ { "turn": "left" } ] } })"),
                   "нужен хотя бы один шаг"));
    CHECK(contains(errorOf(R"({ "commands": [ { "cmd": "play-sound", "file": "a.ogg", "volume": 150 } ] })"),
                   "«events[0].pages[0].commands[0].volume»"));
    CHECK(contains(errorOf(R"({ "commands": [ { "cmd": "transfer", "x": 1, "y": 1 } ] })"),
                   "«events[0].pages[0].commands[0].map»"));
}

TEST_CASE("Общее событие и список общих событий") {
    const auto event = parseCommonEvent(bytes(R"({ "format": "rccfrg.common-event", "version": 1, "id": 3,
        "name": "Часы", "trigger": "parallel", "switch": 7,
        "commands": [ { "cmd": "set-var", "id": 4, "op": "+=", "value": 1 }, { "cmd": "wait", "frames": 60 } ] })"),
                                        "3.json");
    REQUIRE_MESSAGE(event.ok(), event.error);
    CHECK(event.value->id == 3);
    CHECK(event.value->trigger == CommonTrigger::Parallel);
    CHECK(event.value->switchId == 7);
    CHECK(event.value->commands.size() == 2);

    const auto noSwitch = parseCommonEvent(
        bytes(R"({ "format": "rccfrg.common-event", "version": 1, "id": 1, "trigger": "autorun", "commands": [] })"),
        "1.json");
    CHECK(contains(noSwitch.error, "1.json: поле «switch»"));

    const auto index = parseCommonEventIndex(
        bytes(R"({ "format": "rccfrg.common-events", "version": 1, "events": [1, 3] })"), "index.json");
    REQUIRE(index.ok());
    CHECK(*index.value == std::vector<int>{1, 3});
    const auto duplicate = parseCommonEventIndex(
        bytes(R"({ "format": "rccfrg.common-events", "version": 1, "events": [1, 1] })"), "index.json");
    CHECK(contains(duplicate.error, "«events[1]»"));
}

TEST_CASE("Скорость и частота движения") {
    CHECK(stepTicksForSpeed(4) == 12);
    CHECK(stepTicksForSpeed(1) > stepTicksForSpeed(2));
    CHECK(stepTicksForSpeed(6) < stepTicksForSpeed(5));
    CHECK(stepTicksForSpeed(99) == stepTicksForSpeed(6));
    CHECK(idleTicksForFrequency(5) == 0);
    CHECK(idleTicksForFrequency(1) > idleTicksForFrequency(3));
}

TEST_CASE("Музыка карты") {
    std::string text = mapV2("");
    const std::string_view tileset = R"("tileset": "field")";
    text.replace(text.find(tileset), tileset.size(), R"("tileset": "field", "music": "assets/audio/music/meadow.ogg")");
    const auto map = parseMap(bytes(text), "m.json");
    REQUIRE_MESSAGE(map.ok(), map.error);
    CHECK(map.value->music == "assets/audio/music/meadow.ogg");
}

TEST_CASE("Плагины: поле проекта и plugin.json") {
    std::string text(kProject);
    const std::string_view font = R"("font": "assets/fonts/main.ttf")";
    text.replace(text.find(font), font.size(), R"("font": "assets/fonts/main.ttf", "plugins": ["chatter", "steps_2"])");
    const auto project = parseProject(bytes(text), "game.rccfrg");
    REQUIRE_MESSAGE(project.ok(), project.error);
    CHECK(project.value->enabledPlugins() == std::vector<std::string>{"chatter", "steps_2"});

    std::string bad = text;
    bad.replace(bad.find("steps_2"), 7, "../evil");
    CHECK(contains(parseProject(bytes(bad), "game.rccfrg").error, "«plugins[1]»"));
    std::string twice = text;
    twice.replace(twice.find("steps_2"), 7, "chatter");
    CHECK(contains(parseProject(bytes(twice), "game.rccfrg").error, "уже есть"));

    const auto plugin = parsePlugin(
        bytes(R"({ "format": "rccfrg.plugin", "version": 1, "id": "chatter", "name": "Болтовня" })"), "plugin.json");
    REQUIRE_MESSAGE(plugin.ok(), plugin.error);
    CHECK(plugin.value->name == "Болтовня");
    CHECK(plugin.value->main == "main.js");
    const auto escape = parsePlugin(
        bytes(R"({ "format": "rccfrg.plugin", "version": 1, "id": "x", "main": "../game.js" })"), "plugin.json");
    CHECK(contains(escape.error, "«main»"));
}

TEST_CASE("Команды plugin и script") {
    const auto result = parseMap(bytes(mapWithPage(R"json({ "commands": [
        { "cmd": "plugin", "id": "chatter.phrase", "args": { "mood": "happy", "n": [1, 2] }, "speaker": "str:npc" },
        { "cmd": "plugin", "id": "chatter.ping" },
        { "cmd": "script", "code": "rccfrg.state.setVariable(6, 1)" } ] })json")),
                                 "m.json");
    REQUIRE_MESSAGE(result.ok(), result.error);
    const CommandList& c = result.value->events[0].pages[0].commands;
    const auto& plugin = std::get<PluginCommand>(c[0].body);
    CHECK(plugin.id == "chatter.phrase");
    CHECK(plugin.argsJson == R"({"mood":"happy","n":[1,2]})");
    CHECK(plugin.speaker == "str:npc");
    CHECK(std::get<PluginCommand>(c[1].body).argsJson == "null");
    CHECK(std::get<ScriptCommand>(c[2].body).code == "rccfrg.state.setVariable(6, 1)");

    const auto empty = parseMap(bytes(mapWithPage(R"({ "commands": [ { "cmd": "script", "code": "" } ] })")), "m.json");
    CHECK(contains(empty.error, "«events[0].pages[0].commands[0].code»"));
}

namespace {

// Маленькая база данных для команд партии: персонажи 1–2, предмет 3, снаряжение 1, имена.
Database partyDatabase() {
    Database db;
    db.actors.resize(2);
    db.actors[0].id = 1;
    db.actors[1].id = 2;
    db.items.resize(1);
    db.items[0].id = 3;
    db.weapons.resize(1);
    db.weapons[0].id = 1;
    db.names.variables = {{1, "garden_answer"}};
    db.names.switches = {{4, "clock"}};
    return db;
}

} // namespace

TEST_CASE("Команды партии, инвентаря и золота") {
    const Database db = partyDatabase();
    const auto result = parseMap(bytes(mapWithPage(R"({
      "directionFix": false,
      "conditions": { "item": 3, "weapon": { "id": 1, "count": 2, "includeEquipped": false },
                      "gold": { "op": "<", "value": 50 }, "actor": { "id": 2, "inParty": false } },
      "commands": [
        { "cmd": "change-gold", "amount": 25 },
        { "cmd": "change-gold", "op": "-", "amount": 5 },
        { "cmd": "change-items", "item": 3, "amount": 2 },
        { "cmd": "change-items", "weapon": 1, "op": "-" },
        { "cmd": "change-party", "actor": 2 },
        { "cmd": "change-party", "actor": 1, "op": "remove", "initialize": true },
        { "cmd": "change-exp", "actor": "party", "amount": 30 },
        { "cmd": "change-level", "actor": 2, "op": "-" },
        { "cmd": "recover-all" },
        { "cmd": "if", "cond": { "gold": 10 }, "then": [] },
        { "cmd": "set-var", "id": "garden_answer", "value": 1 },
        { "cmd": "set-switch", "id": "clock" },
        { "cmd": "if", "cond": { "switch": "clock", "variable": { "id": "garden_answer", "value": 1 } } }
      ] })")),
                                 "m.json", &db);
    REQUIRE_MESSAGE(result.ok(), result.error);
    const EventPage& page = result.value->events.at(0).pages.at(0);

    CHECK_FALSE(page.directionFix);
    REQUIRE(page.conditions.item(ItemKind::Item));
    CHECK(page.conditions.item(ItemKind::Item)->id == 3);
    CHECK(page.conditions.item(ItemKind::Item)->count == 1);
    REQUIRE(page.conditions.item(ItemKind::Weapon));
    CHECK(page.conditions.item(ItemKind::Weapon)->kind == ItemKind::Weapon);
    CHECK(page.conditions.item(ItemKind::Weapon)->count == 2);
    CHECK_FALSE(page.conditions.item(ItemKind::Weapon)->includeEquipped);
    CHECK_FALSE(page.conditions.item(ItemKind::Armor));
    REQUIRE(page.conditions.gold);
    CHECK(page.conditions.gold->op == CompareOp::Less);
    CHECK(page.conditions.gold->value == 50);
    REQUIRE(page.conditions.actor);
    CHECK(page.conditions.actor->id == 2);
    CHECK_FALSE(page.conditions.actor->inParty);

    const CommandList& c = page.commands;
    REQUIRE(c.size() == 13);
    CHECK(std::get<ChangeGoldCommand>(c[0].body).delta == 25);
    CHECK(std::get<ChangeGoldCommand>(c[1].body).delta == -5);
    const auto& items = std::get<ChangeItemsCommand>(c[2].body);
    CHECK(items.kind == ItemKind::Item);
    CHECK(items.id == 3);
    CHECK(items.delta == 2);
    const auto& sword = std::get<ChangeItemsCommand>(c[3].body);
    CHECK(sword.kind == ItemKind::Weapon);
    CHECK(sword.delta == -1);
    const auto& join = std::get<ChangePartyCommand>(c[4].body);
    CHECK(join.actor == 2);
    CHECK(join.add);
    CHECK_FALSE(join.initialize);
    const auto& leave = std::get<ChangePartyCommand>(c[5].body);
    CHECK_FALSE(leave.add);
    CHECK(leave.initialize);
    CHECK(std::get<ChangeExpCommand>(c[6].body).actor == kWholeParty);
    CHECK(std::get<ChangeExpCommand>(c[6].body).delta == 30);
    CHECK(std::get<ChangeLevelCommand>(c[7].body).actor == 2);
    CHECK(std::get<ChangeLevelCommand>(c[7].body).delta == -1);
    CHECK(std::get<RecoverAllCommand>(c[8].body).actor == kWholeParty);
    CHECK(std::get<IfCommand>(c[9].body).condition.gold->op == CompareOp::GreaterEqual);
    CHECK(std::get<SetVariableCommand>(c[10].body).id == 1);
    CHECK(std::get<SetSwitchCommand>(c[11].body).id == 4);
    const Condition& named = std::get<IfCommand>(c[12].body).condition;
    CHECK(named.switchCheck->id == 4);
    CHECK(named.variable->id == 1);
}

TEST_CASE("Магазин и меню") {
    const Database db = partyDatabase();
    const auto result = parseMap(bytes(mapWithPage(R"({ "commands": [
        { "cmd": "shop", "goods": [ { "item": 3 }, { "weapon": 1, "price": 15 } ], "purchaseOnly": true },
        { "cmd": "shop", "goods": [ { "item": 3, "price": 0 } ] },
        { "cmd": "open-menu" },
        { "cmd": "menu-access", "enabled": false }
      ] })")),
                                 "m.json", &db);
    REQUIRE_MESSAGE(result.ok(), result.error);
    const CommandList& c = result.value->events.at(0).pages.at(0).commands;
    REQUIRE(c.size() == 4);
    const auto& shop = std::get<ShopCommand>(c[0].body);
    CHECK(shop.purchaseOnly);
    REQUIRE(shop.goods.size() == 2);
    CHECK(shop.goods[0] == ShopGood{ItemKind::Item, 3, -1});
    CHECK(shop.goods[1] == ShopGood{ItemKind::Weapon, 1, 15});
    const auto& free = std::get<ShopCommand>(c[1].body);
    CHECK_FALSE(free.purchaseOnly);
    CHECK(free.goods.at(0).price == 0);
    CHECK(std::holds_alternative<OpenMenuCommand>(c[2].body));
    CHECK_FALSE(std::get<MenuAccessCommand>(c[3].body).enabled);

    const auto errorOf = [&db](std::string_view commands) {
        return parseMap(bytes(mapWithPage(std::string(R"({ "commands": )") + std::string(commands) + " }")), "m.json",
                        &db)
            .error;
    };
    CHECK(contains(errorOf(R"([ { "cmd": "shop", "goods": [] } ])"), "commands[0].goods»: в магазине нет"));
    CHECK(contains(errorOf(R"([ { "cmd": "shop", "goods": [ { "item": 9 } ] } ])"),
                   "commands[0].goods[0].item»: предмета 9 нет"));
    CHECK(contains(errorOf(R"([ { "cmd": "shop", "goods": [ { "price": 5 } ] } ])"), "нужно одно из полей"));
    CHECK(contains(errorOf(R"([ { "cmd": "shop", "goods": [ { "item": 3, "price": -2 } ] } ])"), "goods[0].price»"));
    CHECK(contains(errorOf(R"([ { "cmd": "menu-access" } ])"), "commands[0].enabled»: обязательное"));
}

TEST_CASE("Команды партии: ошибки ссылок и имён") {
    const Database db = partyDatabase();
    const auto errorOf = [&db](std::string_view commands) {
        return parseMap(bytes(mapWithPage(std::string(R"({ "commands": )") + std::string(commands) + " }")), "m.json",
                        &db)
            .error;
    };
    CHECK(contains(errorOf(R"([ { "cmd": "change-items", "item": 9 } ])"),
                   "«events[0].pages[0].commands[0].item»: предмета 9 нет"));
    CHECK(contains(errorOf(R"([ { "cmd": "change-items", "weapon": 4 } ])"),
                   "оружия 4 нет в data/database/weapons.json"));
    CHECK(contains(errorOf(R"([ { "cmd": "change-items", "armor": 1 } ])"),
                   "экипировки 1 нет в data/database/armors.json"));
    CHECK(contains(errorOf(R"([ { "cmd": "change-items" } ])"), "нужно одно из полей"));
    CHECK(contains(errorOf(R"([ { "cmd": "change-items", "item": 3, "weapon": 1 } ])"), "их несколько"));
    // Снаряжение до M5d — одним полем "equipment": ошибка с подсказкой.
    CHECK(contains(errorOf(R"([ { "cmd": "change-items", "equipment": 1 } ])"),
                   "commands[0].equipment»: снаряжение разделено на три вида"));
    CHECK(contains(errorOf(R"([ { "cmd": "if", "cond": { "equipment": 1 } } ])"), "снаряжение разделено"));
    CHECK(contains(errorOf(R"([ { "cmd": "change-party", "actor": 7 } ])"), "«events[0].pages[0].commands[0].actor»: "
                                                                            "персонажа 7 нет"));
    CHECK(contains(errorOf(R"([ { "cmd": "change-party", "actor": 1, "op": "kick" } ])"), "\"add\" или \"remove\""));
    CHECK(contains(errorOf(R"([ { "cmd": "change-gold", "op": "*", "amount": 1 } ])"), "\"+\" или \"-\""));
    CHECK(contains(errorOf(R"([ { "cmd": "change-gold" } ])"), "commands[0].amount»: обязательное"));
    CHECK(contains(errorOf(R"([ { "cmd": "change-exp", "amount": 1 } ])"), "commands[0].actor»"));
    CHECK(contains(errorOf(R"([ { "cmd": "change-exp", "actor": "all", "amount": 1 } ])"), "\"party\""));
    CHECK(
        contains(errorOf(R"([ { "cmd": "set-var", "id": "nope", "value": 1 } ])"), "переменной с именем \"nope\" нет"));
    CHECK(contains(errorOf(R"([ { "cmd": "if", "cond": { "switch": "garden_answer" } } ])"),
                   "переключателя с именем \"garden_answer\" нет"));
    CHECK(contains(errorOf(R"([ { "cmd": "if", "cond": { "actor": 5 } } ])"), "cond.actor»: персонажа 5 нет"));

    // Без базы данных ссылки не проверяются, а имена не раскрываются.
    const auto noDb = [](std::string_view commands) {
        return parseMap(bytes(mapWithPage(std::string(R"({ "commands": )") + std::string(commands) + " }")), "m.json");
    };
    CHECK(noDb(R"([ { "cmd": "change-items", "item": 9 } ])").ok());
    CHECK(contains(noDb(R"([ { "cmd": "set-switch", "id": "clock" } ])").error, "только с базой данных"));
}

TEST_CASE("Команда battle") {
    Database db = partyDatabase();
    db.troops.resize(1);
    db.troops[0].id = 2;
    const auto result = parseMap(bytes(mapWithPage(R"({ "commands": [
        { "cmd": "battle", "troop": 2, "canLose": true,
          "win": [ { "cmd": "self-switch", "id": "A", "value": true } ],
          "escape": [ { "cmd": "comment", "text": "сбежали" } ],
          "lose": [ { "cmd": "recover-all" }, { "cmd": "comment" } ] },
        { "cmd": "battle", "troop": 2, "canEscape": false }
      ] })")),
                                 "m.json", &db);
    REQUIRE_MESSAGE(result.ok(), result.error);
    const CommandList& c = result.value->events.at(0).pages.at(0).commands;
    REQUIRE(c.size() == 2);
    const auto& battle = std::get<BattleCommand>(c[0].body);
    CHECK(battle.troop == 2);
    CHECK(battle.canEscape);
    CHECK(battle.canLose);
    CHECK(battle.win.size() == 1);
    CHECK(battle.escape.size() == 1);
    CHECK(battle.lose.size() == 2);
    const auto& plain = std::get<BattleCommand>(c[1].body);
    CHECK_FALSE(plain.canEscape);
    CHECK_FALSE(plain.canLose);
    CHECK(plain.win.empty());

    const auto errorOf = [&db](std::string_view commands) {
        return parseMap(bytes(mapWithPage(std::string(R"({ "commands": )") + std::string(commands) + " }")), "m.json",
                        &db)
            .error;
    };
    CHECK(contains(errorOf(R"([ { "cmd": "battle" } ])"), "commands[0].troop»: обязательное"));
    CHECK(contains(errorOf(R"([ { "cmd": "battle", "troop": 5 } ])"),
                   "commands[0].troop»: группы врагов 5 нет в data/database/troops.json"));
    CHECK(contains(errorOf(R"([ { "cmd": "battle", "troop": 2, "lose": [] } ])"),
                   "commands[0].lose»: ветвь поражения без \"canLose\""));
    CHECK(contains(errorOf(R"([ { "cmd": "battle", "troop": 2, "canEscape": false, "escape": [] } ])"),
                   "commands[0].escape»: ветвь побега"));
    CHECK(contains(errorOf(R"([ { "cmd": "battle", "troop": 2, "win": [ { "cmd": "nope" } ] } ])"),
                   "commands[0].win[0].cmd»: неизвестная команда"));
}

TEST_CASE("Команды change-hp, change-state, enemy-escape") {
    Database db = partyDatabase();
    db.states.resize(1);
    db.states[0].id = 2;
    const auto result = parseMap(bytes(mapWithPage(R"({ "commands": [
        { "cmd": "change-hp", "actor": "party", "op": "-", "amount": 15, "canKnockOut": true },
        { "cmd": "change-hp", "enemy": 1, "amount": 40 },
        { "cmd": "change-state", "actor": 2, "op": "remove", "state": 2 },
        { "cmd": "change-state", "enemy": "all", "state": 2 },
        { "cmd": "enemy-escape", "enemy": 0 },
        { "cmd": "enemy-escape" } ] })")),
                                 "m.json", &db);
    REQUIRE_MESSAGE(result.ok(), result.error);
    const CommandList& c = result.value->events.at(0).pages.at(0).commands;
    REQUIRE(c.size() == 6);
    const auto& hp = std::get<ChangeHpCommand>(c[0].body);
    CHECK_FALSE(hp.target.enemy);
    CHECK(hp.target.id == kWholeParty);
    CHECK(hp.delta == -15);
    CHECK(hp.canKnockOut);
    const auto& enemyHp = std::get<ChangeHpCommand>(c[1].body);
    CHECK(enemyHp.target.enemy);
    CHECK(enemyHp.target.id == 1);
    CHECK(enemyHp.delta == 40);
    CHECK_FALSE(enemyHp.canKnockOut);
    const auto& remove = std::get<ChangeStateCommand>(c[2].body);
    CHECK_FALSE(remove.add);
    CHECK(remove.target.id == 2);
    CHECK(remove.state == 2);
    CHECK(std::get<ChangeStateCommand>(c[3].body).target.id == kAllEnemies);
    CHECK(std::get<EnemyEscapeCommand>(c[4].body).enemy == 0);
    CHECK(std::get<EnemyEscapeCommand>(c[5].body).enemy == kAllEnemies);

    const auto errorOf = [&db](std::string_view commands) {
        return parseMap(bytes(mapWithPage(std::string(R"({ "commands": )") + std::string(commands) + " }")), "m.json",
                        &db)
            .error;
    };
    CHECK(contains(errorOf(R"([ { "cmd": "change-hp", "amount": 1 } ])"), "нужно одно из полей: \"actor\""));
    CHECK(contains(errorOf(R"([ { "cmd": "change-hp", "enemy": "boss", "amount": 1 } ])"), "commands[0].enemy»"));
    CHECK(contains(errorOf(R"([ { "cmd": "change-state", "actor": 1, "state": 9 } ])"),
                   "commands[0].state»: состояния 9 нет в data/database/states.json"));
    CHECK(contains(errorOf(R"([ { "cmd": "change-state", "actor": 1, "op": "toggle", "state": 2 } ])"),
                   "\"add\" или \"remove\""));
}

TEST_CASE("Регионы и случайные встречи на карте") {
    Database db = partyDatabase();
    db.troops.resize(2);
    db.troops[0].id = 3;
    db.troops[1].id = 4;
    const std::string map = R"({ "format": "rccfrg.map", "version": 2, "id": "m", "width": 3, "height": 2,
        "tileset": "field", "layers": [ { "name": "ground", "tiles": [0,0,0, 0,0,0] } ],
        "regions": [0, 1, 1, 0, 2, 255],
        "encounters": { "steps": 25, "troops": [ { "troop": 3, "weight": 20, "regions": [1, 2] }, { "troop": 4 } ] } })";
    const auto result = parseMap(bytes(map), "m.json", &db);
    REQUIRE_MESSAGE(result.ok(), result.error);
    const MapDef& def = *result.value;
    CHECK(def.regionAt(0, 0) == 0);
    CHECK(def.regionAt(1, 0) == 1);
    CHECK(def.regionAt(1, 1) == 2);
    CHECK(def.regionAt(2, 1) == 255);
    CHECK(def.regionAt(5, 5) == 0);
    CHECK(def.encounterSteps == 25);
    REQUIRE(def.encounters.size() == 2);
    CHECK(def.encounters[0].troop == 3);
    CHECK(def.encounters[0].weight == 20);
    CHECK(def.encounters[0].regions == std::vector<int>{1, 2});
    CHECK(def.encounters[1].weight == 10);
    CHECK(def.encounters[1].regions.empty());

    const auto errorOf = [&db](std::string_view extra) {
        return parseMap(bytes(std::string(R"({ "format": "rccfrg.map", "version": 2, "id": "m", "width": 3, "height": 2,
            "tileset": "field", "layers": [ { "name": "ground", "tiles": [0,0,0, 0,0,0] } ], )") +
                              std::string(extra) + " }"),
                        "m.json", &db)
            .error;
    };
    CHECK(contains(errorOf(R"("regions": [0, 1])"), "«regions»: ожидалось 6 чисел"));
    CHECK(contains(errorOf(R"("regions": [0, 1, 1, 0, 2, 256])"), "«regions[5]»"));
    CHECK(contains(errorOf(R"("encounters": { "troops": [ { "troop": 9 } ] })"),
                   "«encounters.troops[0].troop»: группы врагов 9 нет"));
    CHECK(contains(errorOf(R"("encounters": { "troops": [ { "troop": 3, "regions": [0] } ] })"),
                   "«encounters.troops[0].regions[0]»"));
}
