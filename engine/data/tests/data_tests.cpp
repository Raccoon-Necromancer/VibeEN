#include <rccfrg/data/character_sheet.hpp>
#include <rccfrg/data/database.hpp>
#include <rccfrg/data/event.hpp>
#include <rccfrg/data/map.hpp>
#include <rccfrg/data/plugin.hpp>
#include <rccfrg/data/project.hpp>
#include <rccfrg/data/reflect_json.hpp>
#include <rccfrg/data/sound_meta.hpp>
#include <rccfrg/data/strings.hpp>
#include <rccfrg/data/tile_table.hpp>
#include <rccfrg/data/tilemap.hpp>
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

// Тайлмап: тайлсет 4×2 (ячейки строки 0 — проходимая, стена, «над героем», закрытые стороны; строка 1 —
// пустая) и анитайл 1 из трёх кадров.
constexpr std::string_view kTilemap = R"({
  "format": "rccfrg.tilemap", "version": 1, "id": "field",
  "images": [ { "path": "assets/tilesets/field.png", "margin": 1, "spacing": 2 } ],
  "tilesets": [ { "id": 1, "name": "Луг", "columns": 4, "rows": 2,
                  "cells": [ { "at": [0, 0], "src": [0, 0, 0] },
                             { "at": [1, 0], "src": [0, 1, 0], "passage": "blocked" },
                             { "at": [2, 0], "src": [0, 2, 0], "passage": "above" },
                             { "at": [3, 0], "src": [0, 3, 0], "blockedSides": ["down", "right"], "terrainTag": 5 } ] } ],
  "anitiles": { "columns": 8, "rows": 1,
                "items": [ { "id": 1, "at": [0, 0], "name": "Вода", "frameTime": 20,
                             "frames": [ [0, 0, 1], [0, 1, 1], [0, 2, 1] ] } ] }
})";

constexpr std::string_view kMap = R"({
  "format": "rccfrg.map", "version": 3, "id": "meadow", "name": "str:map.meadow",
  "width": 3, "height": 2, "tilemaps": ["field"],
  "layers": [ { "name": "ground", "tilesets": [ { "tilemap": "field", "tileset": 1 } ], "tiles": [0, 0, 0, 0, 1, 0] },
              { "name": "decor", "tilesets": [ { "tilemap": "field", "tileset": 1 } ],
                "anitiles": [ { "tilemap": "field", "anitile": 1 } ], "tiles": [-1, 2, -1, 65552, -1, 3] } ],
  "events": [ { "id": 1, "name": "Житель", "x": 2, "y": 0,
                "pages": [ { "graphic": { "sheet": "villager", "direction": "up" } } ] },
              { "id": 2, "x": 0, "y": 1, "pages": [ { "through": true, "priority": "below" } ] } ]
})";

TilemapDatabase fieldTilemaps() {
    auto parsed = parseTilemap(bytes(kTilemap), "field.json");
    REQUIRE_MESSAGE(parsed.ok(), parsed.error);
    TilemapDatabase tilemaps;
    tilemaps.tilemaps.push_back(std::move(*parsed.value));
    return tilemaps;
}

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

TEST_CASE("Файл проекта: свой лист значков подсказок кнопок (M16e)") {
    const auto withPrompts = [](std::string_view prompts) {
        std::string text(kProject);
        text.insert(text.rfind('}'), std::string(",\n  \"buttonPrompts\": ") + std::string(prompts));
        return parseProject(bytes(text), "game.rccfrg");
    };
    {
        const auto plain = parseProject(bytes(kProject), "game.rccfrg");
        REQUIRE(plain.ok());
        CHECK(plain.value->buttonPrompts.image.empty());
        CHECK(plain.value->buttonPrompts.cell == kDefaultPromptCell);
    }
    const auto full = withPrompts(R"({ "image": "assets/system/prompts.png", "cell": 48 })");
    REQUIRE_MESSAGE(full.ok(), full.error);
    CHECK(full.value->buttonPrompts.image == "assets/system/prompts.png");
    CHECK(full.value->buttonPrompts.cell == 48);
    const auto noCell = withPrompts(R"({ "image": "assets/system/prompts.png" })");
    REQUIRE_MESSAGE(noCell.ok(), noCell.error);
    CHECK(noCell.value->buttonPrompts.cell == kDefaultPromptCell);
    CHECK(contains(withPrompts(R"({ "cell": 48 })").error, "«buttonPrompts.image»"));
    CHECK(contains(withPrompts(R"({ "image": "a.png", "cell": 8 })").error, "«buttonPrompts.cell»"));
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
    CHECK(ProjectPaths::fromProjectFile("game.rccfrg").tilemap("field") == "data/tilemaps/field.json");
    CHECK(ProjectPaths::fromProjectFile("game.rccfrg").legacyTilesets() == "data/database/tilesets.json");
    CHECK(ProjectPaths("C:\\Games\\Demo").resolve("x") == "C:\\Games\\Demo/x");
}

TEST_CASE("Тайлмап: ячейки палитры, свойства, анитайл") {
    const auto result = parseTilemap(bytes(kTilemap), "field.json");
    REQUIRE_MESSAGE(result.ok(), result.error);
    const TilemapDef& tilemap = *result.value;
    CHECK(tilemap.name == "field");
    REQUIRE(tilemap.images.size() == 1);
    CHECK(tilemap.images[0].margin == 1);
    CHECK(tilemap.images[0].spacing == 2);
    const TilesetDef* tileset = tilemap.tileset(1);
    REQUIRE(tileset != nullptr);
    CHECK(tileset->name == "Луг");
    REQUIRE(tileset->cell(0, 0) != nullptr);
    CHECK(tileset->cell(0, 0)->props.passage == Passage::Passable);
    CHECK(tileset->cell(1, 0)->props.passage == Passage::Blocked);
    CHECK(tileset->cell(2, 0)->props.passage == Passage::Above);
    CHECK(tileset->cell(3, 0)->props.blockedSides == (sideBit(Direction::Down) | sideBit(Direction::Right)));
    CHECK(tileset->cell(3, 0)->props.terrainTag == 5);
    CHECK(tileset->cell(3, 0)->src == ImageCell{0, 3, 0});
    CHECK(tileset->cell(0, 1) == nullptr); // пустая
    CHECK(tileset->cell(4, 0) == nullptr); // за краем
    const AnitileDef* water = tilemap.anitile(1);
    REQUIRE(water != nullptr);
    CHECK(water->frames.size() == 3);
    CHECK(water->frameTime == 20);
    CHECK(tilemap.tileset(2) == nullptr);
    CHECK(tilemap.anitile(2) == nullptr);
    // Поле и промежуток: ячейка (1, 0) — с 1 + 50 пикселя, в картинке 150×100 — 2×2 ячейки.
    CHECK(masterCellX(tilemap.images[0], 1) == 51);
    CHECK(masterColumns(tilemap.images[0], 150) == 3);
    CHECK(masterRows(tilemap.images[0], 100) == 2);
}

TEST_CASE("Тайлмап: ошибки") {
    const auto check = [](std::string_view from, std::string_view to, std::string_view part) {
        std::string text(kTilemap);
        const std::size_t at = text.find(from);
        REQUIRE_MESSAGE(at != std::string::npos, std::string(from));
        text.replace(at, from.size(), to);
        const std::string error = parseTilemap(bytes(text), "t").error;
        INFO(error);
        CHECK(contains(error, part));
    };
    check(R"("at": [1, 0])", R"("at": [0, 0])", "«tilesets[0].cells[1].at»: ячейка палитры (0, 0) уже занята");
    check(R"("at": [1, 0])", R"("at": [4, 0])", "«tilesets[0].cells[1].at");
    check(R"("passage": "blocked")", R"("passage": "wall")", "«tilesets[0].cells[1].passage»");
    check(R"("src": [0, 1, 0])", R"("src": [1, 1, 0])", "«tilesets[0].cells[1].src");
    check(R"("frames": [ [0, 0, 1], [0, 1, 1], [0, 2, 1] ])", R"("frames": [])", "«anitiles.items[0].frames»");
    // ID тайлмапа — имя файла: проверяет список тайлмапов.
    const auto index = parseTilemapIndex(
        bytes(R"({ "format": "rccfrg.tilemap-index", "version": 1, "tilemaps": ["field", "поле"] })"), "index.json");
    CHECK(contains(index.error, "«tilemaps[1]»"));
    const auto twice = parseTilemapIndex(
        bytes(R"({ "format": "rccfrg.tilemap-index", "version": 1, "tilemaps": ["field", "field"] })"), "index.json");
    CHECK(contains(twice.error, "«tilemaps[1]»"));
}

TEST_CASE("Карта версии 3: тайлмапы, назначения слоёв, коды клеток") {
    const auto result = parseMap(bytes(kMap), "meadow.json");
    REQUIRE_MESSAGE(result.ok(), result.error);
    const MapDef& map = *result.value;
    CHECK(map.id == "meadow");
    CHECK(map.width == 3);
    CHECK(map.height == 2);
    REQUIRE(map.layers.size() == 2);
    CHECK(map.tilemaps == std::vector<std::string>{"field"});
    CHECK(map.tileAt(0, 1, 1) == tileCode(0, 1, 0));
    CHECK(map.tileAt(1, 0, 0) == kNoTile);
    CHECK(map.tileAt(1, 1, 0) == tileCode(0, 2, 0));
    CHECK(map.tileAt(1, 0, 1) == anitileCode(0));
    CHECK(cellKind(map.tileAt(1, 0, 1)) == CellKind::Anitile);
    REQUIRE(map.layers[1].anitiles.size() == 1);
    CHECK(map.layers[1].anitiles[0] == LayerSlot{"field", 1});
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

    CHECK(validateMapTiles(map, fieldTilemaps()).empty());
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

    // Код клетки ссылается на назначение, которого у слоя нет, — ошибка разбора.
    std::string noSlot(kMap);
    noSlot.replace(noSlot.find("[0, 0, 0, 0, 1, 0]"), 18, "[0, 0, 0, 0, 65536, 0]");
    CHECK(contains(parseMap(bytes(noSlot), "m").error, "«layers[0].tiles[4]»: клетка (1, 1): код 65536"));
    // Тайлмапа нет в списке карты.
    std::string otherTilemap(kMap);
    otherTilemap.replace(otherTilemap.find(R"("tilemap": "field", "tileset": 1 } ], "tiles": [0)"), 18,
                         R"("tilemap": "house")");
    CHECK(contains(parseMap(bytes(otherTilemap), "m").error, "«layers[0].tilesets[0].tilemap»"));
    // Старая версия — сообщение о переводе в редакторе.
    std::string legacy(kMap);
    legacy.replace(legacy.find(R"("version": 3)"), 12, R"("version": 2)");
    CHECK(contains(parseMap(bytes(legacy), "m").error, "проект старого формата"));
    CHECK(isLegacyMapDocument(bytes(legacy)));
    CHECK_FALSE(isLegacyMapDocument(bytes(kMap)));

    // Пустая ячейка палитры — ошибка сверки с тайлмапами.
    std::string emptyCell(kMap);
    emptyCell.replace(emptyCell.find("[0, 0, 0, 0, 1, 0]"), 18, "[0, 0, 0, 0, 64, 0]");
    const auto map = parseMap(bytes(emptyCell), "m");
    REQUIRE_MESSAGE(map.ok(), map.error);
    CHECK(contains(validateMapTiles(*map.value, fieldTilemaps()), "клетка (1, 1): ячейка (0, 1) тайлсета 1"));
    CHECK(contains(validateMapTiles(*map.value, TilemapDatabase{}), "тайлмапа \"field\" нет"));
}

namespace {

// Карта версии 3 с одним событием; events — содержимое массива "events".
std::string mapV3(std::string_view events) {
    return std::string(R"({ "format": "rccfrg.map", "version": 3, "id": "m", "width": 4, "height": 4,
        "tilemaps": ["field"], "layers": [ { "name": "ground", "tilesets": [ { "tilemap": "field", "tileset": 1 } ],
                                             "tiles": [0,0,0,0, 0,0,0,0, 0,0,0,0, 0,0,0,0] } ],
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

TEST_CASE("Карта: страницы событий и дерево команд") {
    const auto result = parseMap(bytes(mapV3(kGardener)), "m.json");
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

TEST_CASE("Карта: ошибки в командах с путём до поля") {
    const auto errorFor = [](std::string_view from, std::string_view to) {
        std::string events(kGardener);
        const std::size_t at = events.find(from);
        REQUIRE_MESSAGE(at != std::string::npos, std::string(from)); // string_view doctest на MSVC не печатает
        events.replace(at, from.size(), to);
        const auto result = parseMap(bytes(mapV3(events)), "m.json");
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
        const auto empty = parseMap(bytes(mapV3(R"({ "id": 1, "x": 0, "y": 0, "pages": [] })")), "m.json");
        CHECK(contains(empty.error, "«events[0].pages»: у события должна быть хотя бы одна страница"));
    }
    SUBCASE("версия 6 не поддерживается") {
        std::string text = mapV3("");
        text.replace(text.find(R"("version": 3)"), 12, R"("version": 6)");
        CHECK(contains(parseMap(bytes(text), "m.json").error, "поддерживается до 5"));
    }
}

TEST_CASE("Графика страницы — тайл тайлсета или анитайл тайлмапа карты") {
    const auto result = parseMap(bytes(mapV3(R"({ "id": 1, "x": 0, "y": 0, "pages": [
        { "graphic": { "tile": { "tilemap": "field", "tileset": 1, "at": [2, 0] } } },
        { "graphic": { "tile": { "tilemap": "field", "anitile": 1 } } },
        { "graphic": { "sheet": "villager" } }, {} ] })")),
                                 "m");
    REQUIRE_MESSAGE(result.ok(), result.error);
    const MapEventDef& event = result.value->events[0];
    CHECK(event.pages[0].graphic.tile == EventTileRef{"field", 1, 2, 0, 0});
    CHECK(event.pages[0].graphic.sheet.empty());
    CHECK_FALSE(event.pages[0].graphic.empty());
    CHECK(event.pages[1].graphic.tile == EventTileRef{"field", 0, 0, 0, 1});
    CHECK(event.pages[2].graphic.tile.empty());
    CHECK(event.pages[3].graphic.empty());
    const TilemapDatabase tilemaps = fieldTilemaps();
    CHECK(validateMapTiles(*result.value, tilemaps).empty());
    // Тайлы событий — в таблице карты (и Used: нужны для отрисовки).
    const MapTileTable table(*result.value, tilemaps, MapTileTable::Scope::Used);
    const TableTile* above = table.tile(table.eventTile(event.pages[0].graphic.tile));
    REQUIRE(above != nullptr);
    CHECK(above->props.passage == Passage::Above);
    const TableTile* water = table.tile(table.eventTile(event.pages[1].graphic.tile));
    REQUIRE(water != nullptr);
    CHECK(water->kind == CellKind::Anitile);
    CHECK(water->frames == 3);

    // Пустая ячейка или нет анитайла — ошибка называет событие и страницу.
    const auto missing = parseMap(bytes(mapV3(R"({ "id": 3, "x": 0, "y": 0, "pages": [ {},
        { "graphic": { "tile": { "tilemap": "field", "tileset": 1, "at": [0, 1] } } } ] })")),
                                  "m");
    REQUIRE_MESSAGE(missing.ok(), missing.error);
    CHECK(contains(validateMapTiles(*missing.value, tilemaps), "событие 3, страница 2: тайла нет в тайлмапе"));
    const auto noAnitile = parseMap(
        bytes(mapV3(
            R"({ "id": 3, "x": 0, "y": 0, "pages": [ { "graphic": { "tile": { "tilemap": "field", "anitile": 9 } } } ] })")),
        "m");
    REQUIRE(noAnitile.ok());
    CHECK(contains(validateMapTiles(*noAnitile.value, tilemaps), "событие 3, страница 1"));

    // Лист и тайл сразу, тайл и анитайл сразу, тайлмап не из списка карты — ошибки разбора.
    const auto both = parseMap(bytes(mapV3(R"({ "id": 1, "x": 0, "y": 0, "pages": [
        { "graphic": { "sheet": "villager", "tile": { "tilemap": "field", "anitile": 1 } } } ] })")),
                               "m");
    CHECK(contains(both.error, "«events[0].pages[0].graphic»: графика страницы — лист персонажа"));
    const auto kinds = parseMap(bytes(mapV3(R"({ "id": 1, "x": 0, "y": 0, "pages": [
        { "graphic": { "tile": { "tilemap": "field", "anitile": 1, "tileset": 1 } } } ] })")),
                                "m");
    CHECK(contains(kinds.error, "«events[0].pages[0].graphic.tile»"));
    const auto foreign = parseMap(bytes(mapV3(R"({ "id": 1, "x": 0, "y": 0, "pages": [
        { "graphic": { "tile": { "tilemap": "house", "anitile": 1 } } } ] })")),
                                  "m");
    CHECK(contains(foreign.error, "«events[0].pages[0].graphic.tile»: тайлмапа \"house\" нет"));
    const auto number =
        parseMap(bytes(mapV3(R"({ "id": 1, "x": 0, "y": 0, "pages": [ { "graphic": { "tile": 2 } } ] })")), "m");
    CHECK(contains(number.error, "«events[0].pages[0].graphic.tile»"));
}

TEST_CASE("Таблица тайлов карты: тайлы, анитайл, ячейки без повторов") {
    const auto map = parseMap(bytes(kMap), "meadow.json");
    REQUIRE_MESSAGE(map.ok(), map.error);
    const TilemapDatabase tilemaps = fieldTilemaps();
    const MapTileTable used(*map.value, tilemaps, MapTileTable::Scope::Used);
    // Нарисованы тайлы (0, 0), (1, 0), (2, 0), (3, 0) и анитайл; ячейки: 4 тайла + 3 кадра.
    CHECK(used.tiles().size() == 5);
    CHECK(used.cells().size() == 7);
    REQUIRE(used.images().size() == 1);
    CHECK(used.images()[0].path == "assets/tilesets/field.png");
    const TableTile* wall = used.tile(0, tileCode(0, 1, 0));
    REQUIRE(wall != nullptr);
    CHECK(wall->kind == CellKind::Tile);
    CHECK(wall->props.passage == Passage::Blocked);
    CHECK(used.cells()[static_cast<std::size_t>(wall->frameCell(0))] == ImageCell{0, 1, 0});
    CHECK(used.tileOf(0, tileCode(0, 2, 0)) == -1); // на ground не нарисован
    const TableTile* water = used.tile(1, anitileCode(0));
    REQUIRE(water != nullptr);
    CHECK(water->kind == CellKind::Anitile);
    CHECK(water->frames == 3);
    CHECK(water->frameAt(0) == 0);
    CHECK(water->frameAt(20) == 1);
    CHECK(water->frameAt(60) == 0);
    CHECK(used.cells()[static_cast<std::size_t>(water->frameCell(2))] == ImageCell{0, 2, 1});
    CHECK(used.tileOf(0, kNoTile) == -1);
    CHECK(used.tileOf(0, anitileCode(0)) == -1); // у слоя ground нет анитайлов
    CHECK(used.eventTile(EventTileRef{}) == -1);
    // Один и тот же тайл на двух слоях — один тайл таблицы.
    const MapTileTable all(*map.value, tilemaps, MapTileTable::Scope::Assigned);
    CHECK(all.tileOf(0, tileCode(0, 2, 0)) >= 0);
    CHECK(all.tileOf(0, tileCode(0, 2, 0)) == all.tileOf(1, tileCode(0, 2, 0)));

    // Assigned — всё назначенное: все заполненные ячейки тайлсета, даже не нарисованные.
    std::string sparse(kMap);
    sparse.replace(sparse.find("[0, 0, 0, 0, 1, 0]"), 18, "[0, 0, 0, 0, 0, 0]");
    const auto sparseMap = parseMap(bytes(sparse), "m");
    REQUIRE(sparseMap.ok());
    const MapTileTable usedOnly(*sparseMap.value, tilemaps, MapTileTable::Scope::Used);
    const MapTileTable assigned(*sparseMap.value, tilemaps, MapTileTable::Scope::Assigned);
    CHECK(usedOnly.tileOf(0, tileCode(0, 1, 0)) == -1);
    CHECK(assigned.tileOf(0, tileCode(0, 1, 0)) >= 0);
    CHECK(assigned.tileOf(0, tileCode(0, 0, 1)) == -1); // пустая ячейка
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

    // Обводка (M13b): без блока — по умолчанию, с блоком — как задано, толщина — от 0 до 4.
    CHECK(skin.outlineColor == Rgba8{0, 0, 0, 220});
    CHECK(skin.outlineWidth == doctest::Approx(1.0f));
    CHECK_FALSE(skin.outlineSpeaker);
    std::string outlined(kSkin);
    outlined.replace(outlined.rfind('}'), 1,
                     R"(, "outline": { "color": "#2a1c10e0", "width": 1.5, "speaker": true } })");
    const auto withOutline = parseWindowSkin(bytes(outlined), "w");
    REQUIRE_MESSAGE(withOutline.ok(), withOutline.error);
    CHECK(withOutline.value->outlineColor == Rgba8{0x2a, 0x1c, 0x10, 0xe0});
    CHECK(withOutline.value->outlineWidth == doctest::Approx(1.5f));
    CHECK(withOutline.value->outlineSpeaker);
    std::string thick(outlined);
    thick.replace(thick.find("1.5"), 3, "4.5");
    CHECK(contains(parseWindowSkin(bytes(thick), "w").error, "«outline.width»"));
}

namespace {

// Карта версии 2 с одним событием, у страницы которого заданы команды и движение.
std::string mapWithPage(std::string_view page) {
    return mapV3(std::string(R"({ "id": 1, "x": 0, "y": 0, "pages": [ )") + std::string(page) + " ] }");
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
    CHECK(transfer.transition == Transition::None); // прежнее "fade": false
    CHECK_FALSE(std::get<TransferCommand>(c[1].body).direction.has_value());
    CHECK(std::get<TransferCommand>(c[1].body).transition == Transition::Fade);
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

TEST_CASE("Команды звука M15a: фон, джингл, затухание, сохранить и вернуть музыку, высота и панорама") {
    const auto result = parseMap(bytes(mapWithPage(R"({ "commands": [
        { "cmd": "play-music", "file": "assets/audio/music/house.ogg", "pitch": 120, "pan": -40 },
        { "cmd": "play-sound", "file": "assets/audio/sounds/ok.ogg", "pan": 100 },
        { "cmd": "play-ambience", "track": 3, "file": "assets/audio/ambience/birds.ogg", "volume": 60, "pitch": 90,
          "pan": 20, "fade": 120 },
        { "cmd": "play-ambience" },
        { "cmd": "stop-ambience", "track": 2, "fade": 0 },
        { "cmd": "stop-ambience" },
        { "cmd": "play-jingle", "file": "assets/audio/jingles/find.ogg", "volume": 90, "duck": true, "wait": true },
        { "cmd": "fade-music", "fade": 90 },
        { "cmd": "save-music" },
        { "cmd": "restore-music" },
        { "cmd": "stop-sounds" } ] })")),
                                 "m.json");
    REQUIRE_MESSAGE(result.ok(), result.error);
    const CommandList& c = result.value->events[0].pages[0].commands;
    REQUIRE(c.size() == 11);
    const auto& music = std::get<PlayMusicCommand>(c[0].body);
    CHECK(music.pitch == 120);
    CHECK(music.pan == -40);
    CHECK(music.volume == 100);
    CHECK(std::get<PlaySoundCommand>(c[1].body).pan == 100);
    CHECK(std::get<PlaySoundCommand>(c[1].body).pitch == 100);
    const auto& ambience = std::get<PlayAmbienceCommand>(c[2].body);
    CHECK(ambience.track == 3);
    CHECK(ambience.sound == SoundSetting{"assets/audio/ambience/birds.ogg", 60, 90, 20});
    CHECK(ambience.fadeFrames == 120);
    CHECK(std::get<PlayAmbienceCommand>(c[3].body).track == 1);
    CHECK(std::get<PlayAmbienceCommand>(c[3].body).sound.file.empty()); // без файла — дорожка затихает
    CHECK(std::get<StopAmbienceCommand>(c[4].body).track == 2);
    CHECK(std::get<StopAmbienceCommand>(c[4].body).fadeFrames == 0);
    CHECK(std::get<StopAmbienceCommand>(c[5].body).track == 0); // все дорожки
    const auto& jingle = std::get<PlayJingleCommand>(c[6].body);
    CHECK(jingle.sound.file == "assets/audio/jingles/find.ogg");
    CHECK(jingle.sound.volume == 90);
    CHECK(jingle.duck);
    CHECK(jingle.wait);
    CHECK(std::get<FadeMusicCommand>(c[7].body).fadeFrames == 90);
    CHECK(std::holds_alternative<SaveMusicCommand>(c[8].body));
    CHECK(std::get<RestoreMusicCommand>(c[9].body).fadeFrames == 30);
    CHECK(std::holds_alternative<StopSoundsCommand>(c[10].body));
    CHECK(commandName(c[6]) == "play-jingle");
    CHECK(commandName(c[10]) == "stop-sounds");

    const auto errorOf = [](std::string_view page) { return parseMap(bytes(mapWithPage(page)), "m.json").error; };
    CHECK(contains(errorOf(R"({ "commands": [ { "cmd": "play-ambience", "track": 5 } ] })"),
                   "«events[0].pages[0].commands[0].track»"));
    CHECK(contains(errorOf(R"({ "commands": [ { "cmd": "play-music", "file": "a.ogg", "pitch": 200 } ] })"),
                   "«events[0].pages[0].commands[0].pitch»"));
    CHECK(contains(errorOf(R"({ "commands": [ { "cmd": "play-sound", "file": "a.ogg", "pan": -101 } ] })"),
                   "«events[0].pages[0].commands[0].pan»"));
    CHECK(contains(errorOf(R"({ "commands": [ { "cmd": "play-jingle", "volume": 50 } ] })"),
                   "«events[0].pages[0].commands[0].file»"));
}

TEST_CASE("Фон карты по умолчанию (M15a)") {
    std::string text = mapV3("");
    text.insert(text.find("\"layers\""), R"("ambience": [ { "file": "assets/audio/ambience/birds.ogg", "volume": 60 },
        { "file": "assets/audio/ambience/wind.ogg", "pan": -50 } ], )");
    const auto result = parseMap(bytes(text), "m.json");
    REQUIRE_MESSAGE(result.ok(), result.error);
    REQUIRE(result.value->ambience.has_value());
    REQUIRE(result.value->ambience->size() == 2);
    CHECK((*result.value->ambience)[0] == SoundSetting{"assets/audio/ambience/birds.ogg", 60, 100, 0});
    CHECK((*result.value->ambience)[1].pan == -50);
    // Нет поля — фон не меняется; [] — тишина.
    CHECK_FALSE(parseMap(bytes(mapV3("")), "m.json").value->ambience.has_value());
    std::string silent = mapV3("");
    silent.insert(silent.find("\"layers\""), R"("ambience": [], )");
    const auto quiet = parseMap(bytes(silent), "m.json");
    REQUIRE_MESSAGE(quiet.ok(), quiet.error);
    CHECK(quiet.value->ambience->empty());
    std::string five = mapV3("");
    five.insert(five.find("\"layers\""), R"("ambience": [ { "file": "a.ogg" }, { "file": "a.ogg" }, { "file": "a.ogg" },
        { "file": "a.ogg" }, { "file": "a.ogg" } ], )");
    CHECK(contains(parseMap(bytes(five), "m.json").error, "дорожек фона больше 4"));
    std::string noFile = mapV3("");
    noFile.insert(noFile.find("\"layers\""), R"("ambience": [ { "volume": 50 } ], )");
    CHECK(contains(parseMap(bytes(noFile), "m.json").error, "«ambience[0].file»"));
}

TEST_CASE("Команды M13a: экран, частицы, вид перехода, частицы страницы") {
    const auto result = parseMap(bytes(mapWithPage(R"({ "particles": 0,
      "commands": [
        { "cmd": "transfer", "map": "house", "x": 5, "y": 8, "transition": "dissolve" },
        { "cmd": "transfer", "map": "house", "x": 5, "y": 8, "transition": "none", "fade": true },
        { "cmd": "screen-tone", "red": -68, "green": -68, "gray": 120, "frames": 0, "wait": true },
        { "cmd": "screen-flash", "color": "#ffd060", "strength": 200 },
        { "cmd": "screen-effect", "effect": "wave", "strength": 6, "frames": 30 },
        { "cmd": "particles", "effect": 2, "target": "cell", "x": 4, "y": 7, "mode": "loop" },
        { "cmd": "particles", "target": "player", "mode": "stop" },
        { "cmd": "particles", "effect": 1 } ] })")),
                                 "m.json");
    REQUIRE_MESSAGE(result.ok(), result.error);
    const CommandList& c = result.value->events[0].pages[0].commands;
    REQUIRE(c.size() == 8);
    CHECK(std::get<TransferCommand>(c[0].body).transition == Transition::Dissolve);
    CHECK(std::get<TransferCommand>(c[1].body).transition == Transition::None); // "transition" важнее "fade"
    const auto& tone = std::get<ScreenToneCommand>(c[2].body);
    CHECK(tone.red == -68);
    CHECK(tone.blue == 0);
    CHECK(tone.gray == 120);
    CHECK(tone.frames == 0);
    CHECK(tone.wait);
    const auto& flash = std::get<ScreenFlashCommand>(c[3].body);
    CHECK(flash.red == 0xff);
    CHECK(flash.green == 0xd0);
    CHECK(flash.blue == 0x60);
    CHECK(flash.strength == 200);
    CHECK(flash.frames == 30);
    CHECK_FALSE(flash.wait);
    const auto& effect = std::get<ScreenEffectCommand>(c[4].body);
    CHECK(effect.effect == ScreenEffectKind::Wave);
    CHECK(effect.strength == 6);
    const auto& cell = std::get<ParticlesCommand>(c[5].body);
    CHECK(cell.effect == 2);
    CHECK(cell.target == kParticlesAtCell);
    CHECK(cell.x == 4);
    CHECK(cell.y == 7);
    CHECK(cell.mode == ParticlesMode::Loop);
    const auto& stop = std::get<ParticlesCommand>(c[6].body);
    CHECK(stop.effect == 0);
    CHECK(stop.target == kRoutePlayer);
    CHECK(stop.mode == ParticlesMode::Stop);
    CHECK(std::get<ParticlesCommand>(c[7].body).target == kRouteThisEvent);
    CHECK(std::get<ParticlesCommand>(c[7].body).mode == ParticlesMode::Once);

    const auto errorOf = [](std::string_view page) { return parseMap(bytes(mapWithPage(page)), "m.json").error; };
    CHECK(contains(
        errorOf(R"({ "commands": [ { "cmd": "transfer", "map": "a", "x": 1, "y": 1, "transition": "wipe" } ] })"),
        "«events[0].pages[0].commands[0].transition»"));
    CHECK(contains(errorOf(R"({ "commands": [ { "cmd": "screen-tone", "red": 300 } ] })"),
                   "«events[0].pages[0].commands[0].red»"));
    CHECK(contains(errorOf(R"({ "commands": [ { "cmd": "screen-flash", "color": "gold" } ] })"),
                   "«events[0].pages[0].commands[0].color»"));
    CHECK(contains(errorOf(R"({ "commands": [ { "cmd": "screen-effect", "effect": "zoom" } ] })"),
                   "«events[0].pages[0].commands[0].effect»"));
    CHECK(
        contains(errorOf(R"({ "commands": [ { "cmd": "particles" } ] })"), "«events[0].pages[0].commands[0].effect»"));
    CHECK(contains(errorOf(R"({ "commands": [ { "cmd": "particles", "effect": 1, "target": "cell", "x": 1 } ] })"),
                   "«events[0].pages[0].commands[0].y»"));
    CHECK(contains(errorOf(R"({ "commands": [ { "cmd": "particles", "effect": 1, "mode": "burst" } ] })"),
                   "«events[0].pages[0].commands[0].mode»"));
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
    std::string text = mapV3("");
    const std::string_view tilemaps = R"("tilemaps": ["field"])";
    text.replace(text.find(tilemaps), tilemaps.size(),
                 R"("tilemaps": ["field"], "music": "assets/audio/music/meadow.ogg")");
    const auto map = parseMap(bytes(text), "m.json");
    REQUIRE_MESSAGE(map.ok(), map.error);
    CHECK(map.value->music == "assets/audio/music/meadow.ogg");
}

TEST_CASE("Зацикливание карты (версия 4, M13c)") {
    std::string text = mapV3("");
    text.replace(text.find(R"("version": 3)"), 12, R"("version": 4)");
    const std::string_view tilemaps = R"("tilemaps": ["field"])";
    std::string looped = text;
    looped.replace(looped.find(tilemaps), tilemaps.size(), R"("tilemaps": ["field"], "loop": "both")");
    const auto map = parseMap(bytes(looped), "m.json");
    REQUIRE_MESSAGE(map.ok(), map.error);
    CHECK(map.value->loop == MapLoop::Both);
    CHECK(map.value->loopsX());
    CHECK(map.value->loopsY());
    // Нет поля — карта с краями.
    const auto plain = parseMap(bytes(text), "m.json");
    REQUIRE_MESSAGE(plain.ok(), plain.error);
    CHECK(plain.value->loop == MapLoop::None);
    CHECK_FALSE(plain.value->loopsX());
    CHECK(loopsX(MapLoop::Horizontal));
    CHECK_FALSE(loopsY(MapLoop::Horizontal));
    CHECK(loopsY(MapLoop::Vertical));

    std::string wrong = text;
    wrong.replace(wrong.find(tilemaps), tilemaps.size(), R"("tilemaps": ["field"], "loop": "diagonal")");
    CHECK(contains(parseMap(bytes(wrong), "m.json").error, "«loop»"));
}

TEST_CASE("Параллакс карты (версия 4, M13c)") {
    std::string text = mapV3("");
    text.replace(text.find(R"("version": 3)"), 12, R"("version": 4)");
    const std::string_view tilemaps = R"("tilemaps": ["field"])";
    const auto withParallax = [&](std::string_view layers) {
        std::string result = text;
        result.replace(result.find(tilemaps), tilemaps.size(),
                       std::string(R"("tilemaps": ["field"], "parallax": )") + std::string(layers));
        return parseMap(bytes(result), "m.json");
    };
    const auto map = withParallax(R"([
        { "image": "assets/parallax/sky.png", "scrollX": 0.2, "scrollY": 0.1, "repeatY": false },
        { "image": "assets/parallax/clouds.png", "place": "above", "scrollX": 1.2, "autoX": -12.5,
          "opacity": 170, "blend": "screen" } ])");
    REQUIRE_MESSAGE(map.ok(), map.error);
    REQUIRE(map.value->parallax.size() == 2);
    const ParallaxLayer& sky = map.value->parallax[0];
    CHECK(sky.image == "assets/parallax/sky.png");
    CHECK(sky.place == ParallaxPlace::Below);
    CHECK(sky.scrollX == doctest::Approx(0.2));
    CHECK(sky.scrollY == doctest::Approx(0.1));
    CHECK(sky.autoX == 0.0);
    CHECK(sky.repeatX);
    CHECK_FALSE(sky.repeatY);
    CHECK(sky.opacity == 255);
    CHECK(sky.blend == ParticleBlend::Normal);
    const ParallaxLayer& clouds = map.value->parallax[1];
    CHECK(clouds.place == ParallaxPlace::Above);
    CHECK(clouds.scrollY == doctest::Approx(0.5)); // нет поля — 0,5
    CHECK(clouds.autoX == doctest::Approx(-12.5));
    CHECK(clouds.opacity == 170);
    CHECK(clouds.blend == ParticleBlend::Screen);
    // Нет поля — без параллакса.
    const auto plain = parseMap(bytes(text), "m.json");
    REQUIRE_MESSAGE(plain.ok(), plain.error);
    CHECK(plain.value->parallax.empty());

    CHECK(contains(withParallax(R"([ { "scrollX": 0.5 } ])").error, "«parallax[0]»"));
    CHECK(contains(withParallax(R"([ { "image": "a.png", "scrollX": 9 } ])").error, "«parallax[0].scrollX»"));
    CHECK(contains(withParallax(R"([ { "image": "a.png", "place": "middle" } ])").error, "«parallax[0].place»"));
    CHECK(contains(withParallax(R"([ { "image": "a.png" }, { "image": "a.png" }, { "image": "a.png" },
                                    { "image": "a.png" }, { "image": "a.png" } ])")
                       .error,
                   "«parallax»"));
}

TEST_CASE("Погода: погода карты по умолчанию (версия 4) и команда «Погода»") {
    std::string text = mapV3("");
    text.replace(text.find(R"("version": 3)"), 12, R"("version": 4)");
    const std::string_view tilemaps = R"("tilemaps": ["field"])";
    text.replace(text.find(tilemaps), tilemaps.size(),
                 R"("tilemaps": ["field"], "weather": { "kind": "snow", "power": 3 })");
    const auto map = parseMap(bytes(text), "m.json");
    REQUIRE_MESSAGE(map.ok(), map.error);
    CHECK(map.value->weather == WeatherSetting{WeatherKind::Snow, 3, 0});
    // Версия 3 — без погоды.
    const auto old = parseMap(bytes(mapV3("")), "m.json");
    REQUIRE_MESSAGE(old.ok(), old.error);
    CHECK(old.value->weather.none());

    const auto result = parseMap(bytes(mapWithPage(R"({ "commands": [
        { "cmd": "weather", "kind": "storm", "power": 7, "frames": 300, "wait": true },
        { "cmd": "weather", "kind": "none", "frames": 0 },
        { "cmd": "weather", "kind": "effect", "effect": 4 } ] })")),
                                 "m.json");
    REQUIRE_MESSAGE(result.ok(), result.error);
    const CommandList& c = result.value->events[0].pages[0].commands;
    REQUIRE(c.size() == 3);
    const auto& storm = std::get<WeatherCommand>(c[0].body);
    CHECK(storm.weather == WeatherSetting{WeatherKind::Storm, 7, 0});
    CHECK(storm.frames == 300);
    CHECK(storm.wait);
    CHECK(std::get<WeatherCommand>(c[1].body).weather.none());
    CHECK(std::get<WeatherCommand>(c[1].body).frames == 0);
    const auto& effect = std::get<WeatherCommand>(c[2].body);
    CHECK(effect.weather.effect == 4);
    CHECK(effect.weather.power == kDefaultWeatherPower);
    CHECK(effect.frames == 60);

    const auto errorOf = [](std::string_view page) { return parseMap(bytes(mapWithPage(page)), "m.json").error; };
    CHECK(contains(errorOf(R"({ "commands": [ { "cmd": "weather", "kind": "hail" } ] })"),
                   "«events[0].pages[0].commands[0].kind»"));
    CHECK(contains(errorOf(R"({ "commands": [ { "cmd": "weather", "power": 3 } ] })"),
                   "«events[0].pages[0].commands[0].kind»"));
    CHECK(contains(errorOf(R"({ "commands": [ { "cmd": "weather", "kind": "rain", "power": 10 } ] })"),
                   "«events[0].pages[0].commands[0].power»"));
    CHECK(contains(errorOf(R"({ "commands": [ { "cmd": "weather", "kind": "effect" } ] })"),
                   "«events[0].pages[0].commands[0].effect»"));
    std::string badMap = text;
    badMap.replace(badMap.find(R"("snow")"), 6, R"("fog")");
    CHECK(contains(parseMap(bytes(badMap), "m.json").error, "«weather.kind»"));
}

TEST_CASE("Команды камеры: прокрутка карты, камера, масштаб, тряска, параллакс (M13c)") {
    const auto result = parseMap(bytes(mapWithPage(R"({ "commands": [
        { "cmd": "scroll-map", "direction": "left", "distance": 3, "speed": 5 },
        { "cmd": "scroll-map", "mode": "to", "x": 12, "y": 7, "wait": false },
        { "cmd": "scroll-map", "mode": "back" },
        { "cmd": "camera", "target": "stay" },
        { "cmd": "camera", "target": 4 },
        { "cmd": "camera-zoom", "zoom": 2.5, "frames": 30, "wait": true },
        { "cmd": "screen-shake", "power": 7, "speed": 3, "frames": 0 },
        { "cmd": "parallax", "layer": 2, "image": "assets/parallax/sky.png", "scrollX": 0.25, "autoY": -10 },
        { "cmd": "parallax", "layer": 4 } ] })")),
                                 "m.json");
    REQUIRE_MESSAGE(result.ok(), result.error);
    const CommandList& c = result.value->events[0].pages[0].commands;
    REQUIRE(c.size() == 9);
    const auto& by = std::get<ScrollMapCommand>(c[0].body);
    CHECK(by.mode == ScrollMode::By);
    CHECK(by.direction == Direction::Left);
    CHECK(by.distance == 3);
    CHECK(by.speed == 5);
    CHECK(by.wait); // по умолчанию ждёт
    const auto& to = std::get<ScrollMapCommand>(c[1].body);
    CHECK(to.mode == ScrollMode::To);
    CHECK(to.x == 12);
    CHECK(to.y == 7);
    CHECK_FALSE(to.wait);
    CHECK(std::get<ScrollMapCommand>(c[2].body).mode == ScrollMode::Back);
    CHECK(std::get<CameraCommand>(c[3].body).target == kCameraStay);
    CHECK(std::get<CameraCommand>(c[4].body).target == 4);
    const auto& zoom = std::get<CameraZoomCommand>(c[5].body);
    CHECK(zoom.zoom == doctest::Approx(2.5));
    CHECK(zoom.frames == 30);
    CHECK(zoom.wait);
    const auto& shake = std::get<ScreenShakeCommand>(c[6].body);
    CHECK(shake.power == 7);
    CHECK(shake.speed == 3);
    CHECK(shake.frames == 0);
    const auto& layer = std::get<ParallaxCommand>(c[7].body);
    CHECK(layer.layer == 2);
    CHECK(layer.image == "assets/parallax/sky.png");
    CHECK(layer.scrollX == doctest::Approx(0.25));
    CHECK(layer.scrollY == doctest::Approx(0.5));
    CHECK(layer.autoY == doctest::Approx(-10.0));
    CHECK(std::get<ParallaxCommand>(c[8].body).image.empty()); // слой скрыт

    const auto errorOf = [](std::string_view page) { return parseMap(bytes(mapWithPage(page)), "m.json").error; };
    const std::string at = "«events[0].pages[0].commands[0].";
    CHECK(contains(errorOf(R"({ "commands": [ { "cmd": "scroll-map", "distance": 3 } ] })"), at + "direction»"));
    CHECK(contains(errorOf(R"({ "commands": [ { "cmd": "scroll-map", "mode": "far" } ] })"), at + "mode»"));
    CHECK(contains(errorOf(R"({ "commands": [ { "cmd": "scroll-map", "mode": "to", "x": 1 } ] })"), at + "y»"));
    CHECK(
        contains(errorOf(R"({ "commands": [ { "cmd": "scroll-map", "mode": "back", "speed": 7 } ] })"), at + "speed»"));
    CHECK(contains(errorOf(R"({ "commands": [ { "cmd": "camera", "target": "hero" } ] })"), at + "target»"));
    CHECK(contains(errorOf(R"({ "commands": [ { "cmd": "camera" } ] })"), at + "target»"));
    CHECK(contains(errorOf(R"({ "commands": [ { "cmd": "camera-zoom", "zoom": 5 } ] })"), at + "zoom»"));
    CHECK(contains(errorOf(R"({ "commands": [ { "cmd": "screen-shake", "power": 0 } ] })"), at + "power»"));
    CHECK(contains(errorOf(R"({ "commands": [ { "cmd": "parallax", "layer": 5 } ] })"), at + "layer»"));
    CHECK(contains(errorOf(R"({ "commands": [ { "cmd": "parallax", "scrollY": -4.5 } ] })"), at + "scrollY»"));
}

TEST_CASE("Освещение карты, свет и тень страницы (версия 4, M13d); флажок тени слоя пропускается") {
    std::string text = mapV3(R"({ "id": 1, "x": 1, "y": 1, "pages": [
        { "graphic": { "sheet": "villager" }, "light": { "radius": 200, "color": "#ff8000", "flicker": 0.3 } },
        { "graphic": { "sheet": "villager" }, "shadow": false },
        { "graphic": { "tile": { "tilemap": "field", "tileset": 1, "at": [0, 0] } } },
        { "graphic": { "tile": { "tilemap": "field", "tileset": 1, "at": [0, 0] } }, "shadow": true } ] })");
    text.replace(text.find(R"("version": 3)"), 12, R"("version": 4)");
    const std::string_view tilemaps = R"("tilemaps": ["field"])";
    text.replace(text.find(tilemaps), tilemaps.size(),
                 R"("tilemaps": ["field"], "lighting": { "mode": "indoor", "ambient": "#806040", "shadow": 0.5 })");
    const std::string_view ground = R"("name": "ground")";
    text.replace(text.find(ground), ground.size(), R"("name": "ground", "shadow": true)");
    const auto map = parseMap(bytes(text), "m.json");
    REQUIRE_MESSAGE(map.ok(), map.error);
    CHECK(map.value->lighting.mode == LightingMode::Indoor);
    CHECK(map.value->lighting.ambient == "#806040");
    CHECK(map.value->lighting.shadow == doctest::Approx(0.5));
    CHECK(map.value->layers[0].shadowtiles.empty()); // "shadow" слоя версии 4 заменён тенетайлами
    const std::vector<EventPage>& pages = map.value->events[0].pages;
    REQUIRE(pages[0].light.has_value());
    CHECK(pages[0].light->radius == 200);
    CHECK(pages[0].light->color == "#ff8000");
    CHECK(pages[0].light->intensity == doctest::Approx(1.0));
    CHECK(pages[0].light->flicker == doctest::Approx(0.3));
    CHECK(pages[0].castsShadow()); // персонаж — по умолчанию да
    CHECK_FALSE(pages[1].castsShadow());
    CHECK_FALSE(pages[1].light.has_value());
    CHECK_FALSE(pages[2].castsShadow()); // тайл — по умолчанию нет
    CHECK(pages[3].castsShadow());

    // Без полей — без освещения и теней.
    const auto plain = parseMap(bytes(mapV3("")), "m.json");
    REQUIRE_MESSAGE(plain.ok(), plain.error);
    CHECK(plain.value->lighting.mode == LightingMode::None);

    std::string wrong = text;
    wrong.replace(wrong.find(R"("indoor")"), 8, R"("cave")");
    CHECK(contains(parseMap(bytes(wrong), "m.json").error, "«lighting.mode»"));
    std::string badLight = text;
    badLight.replace(badLight.find(R"("radius": 200)"), 13, R"("radius": 2)");
    CHECK(contains(parseMap(bytes(badLight), "m.json").error, "«events[0].pages[0].light.radius»"));
    std::string badColor = text;
    badColor.replace(badColor.find(R"("#ff8000")"), 9, R"("orange")");
    CHECK(contains(parseMap(bytes(badColor), "m.json").error, "events[0].pages[0].light"));
}

TEST_CASE("Свет тайла — тайлмап версии 2 (M13d)") {
    std::string text(kTilemap);
    text.replace(text.find(R"("version": 1)"), 12, R"("version": 2)");
    const std::string_view cell = R"("terrainTag": 5 })";
    text.replace(text.find(cell), cell.size(), R"("terrainTag": 5, "light": { "radius": 96, "intensity": 1.5 } })");
    const std::string_view anitile = R"("frameTime": 20,)";
    text.replace(text.find(anitile), anitile.size(), R"("frameTime": 20, "light": { "color": "#ffa040" },)");
    const auto tilemap = parseTilemap(bytes(text), "t.json");
    REQUIRE_MESSAGE(tilemap.ok(), tilemap.error);
    const TilesetDef* tileset = tilemap.value->tileset(1);
    REQUIRE(tileset != nullptr);
    REQUIRE(tileset->cell(3, 0)->props.light.has_value());
    CHECK(tileset->cell(3, 0)->props.light->radius == 96);
    CHECK(tileset->cell(3, 0)->props.light->intensity == doctest::Approx(1.5));
    CHECK_FALSE(tileset->cell(0, 0)->props.light.has_value());
    REQUIRE(tilemap.value->anitile(1)->props.light.has_value());
    CHECK(tilemap.value->anitile(1)->props.light->color == "#ffa040");

    // Свет доходит до таблицы тайлов карты.
    TilemapDatabase tilemaps;
    tilemaps.tilemaps.push_back(*tilemap.value);
    const auto map = parseMap(bytes(kMap), "m.json");
    REQUIRE_MESSAGE(map.ok(), map.error);
    const MapTileTable table(*map.value, tilemaps, MapTileTable::Scope::Used);
    const TableTile* lit = table.tile(1, kAnitileCodeBase);
    REQUIRE(lit != nullptr);
    CHECK(lit->props.light.has_value());

    std::string newer = text;
    newer.replace(newer.find(R"("version": 2)"), 12, R"("version": 4)");
    CHECK(contains(parseTilemap(bytes(newer), "t.json").error, "версии 4"));
}

TEST_CASE("Команды «Время суток» и «Свет» (M13d)") {
    const auto result = parseMap(bytes(mapWithPage(R"({ "commands": [
        { "cmd": "time", "mode": "set", "hour": 21, "minute": 45 },
        { "cmd": "time", "mode": "run" },
        { "cmd": "time", "mode": "stop" },
        { "cmd": "time", "mode": "speed", "speed": 600 },
        { "cmd": "time" },
        { "cmd": "light", "target": "player", "radius": 200, "color": "#ffe0a0", "intensity": 1.2 },
        { "cmd": "light", "target": "this", "mode": "off" },
        { "cmd": "light", "target": 3, "flicker": 0.5, "offsetY": -20 } ] })")),
                                 "m.json");
    REQUIRE_MESSAGE(result.ok(), result.error);
    const CommandList& c = result.value->events[0].pages[0].commands;
    REQUIRE(c.size() == 8);
    const auto& set = std::get<TimeCommand>(c[0].body);
    CHECK(set.mode == TimeMode::Set);
    CHECK(set.hour == 21);
    CHECK(set.minute == 45);
    CHECK(std::get<TimeCommand>(c[1].body).mode == TimeMode::Run);
    CHECK(std::get<TimeCommand>(c[2].body).mode == TimeMode::Stop);
    CHECK(std::get<TimeCommand>(c[3].body).speed == 600);
    CHECK(std::get<TimeCommand>(c[4].body).hour == 7); // по умолчанию — 7:00
    const auto& lantern = std::get<LightCommand>(c[5].body);
    CHECK(lantern.target == kRoutePlayer);
    CHECK(lantern.on);
    CHECK(lantern.light.radius == 200);
    CHECK(lantern.light.color == "#ffe0a0");
    CHECK(lantern.light.intensity == doctest::Approx(1.2));
    const auto& off = std::get<LightCommand>(c[6].body);
    CHECK(off.target == kRouteThisEvent);
    CHECK_FALSE(off.on);
    const auto& event = std::get<LightCommand>(c[7].body);
    CHECK(event.target == 3);
    CHECK(event.light.flicker == doctest::Approx(0.5));
    CHECK(event.light.offsetY == -20);
    CHECK(event.light.radius == 144);

    const auto errorOf = [](std::string_view page) { return parseMap(bytes(mapWithPage(page)), "m.json").error; };
    const std::string at = "«events[0].pages[0].commands[0].";
    CHECK(contains(errorOf(R"({ "commands": [ { "cmd": "time", "mode": "rewind" } ] })"), at + "mode»"));
    CHECK(contains(errorOf(R"({ "commands": [ { "cmd": "time", "hour": 24 } ] })"), at + "hour»"));
    CHECK(contains(errorOf(R"({ "commands": [ { "cmd": "time", "mode": "speed", "speed": -1 } ] })"), at + "speed»"));
    CHECK(contains(errorOf(R"({ "commands": [ { "cmd": "light", "target": "hero" } ] })"), at + "target»"));
    CHECK(contains(errorOf(R"({ "commands": [ { "cmd": "light", "intensity": 3 } ] })"), at + "intensity»"));
    CHECK(contains(errorOf(R"({ "commands": [ { "cmd": "light", "mode": "dim" } ] })"), at + "mode»"));
}

TEST_CASE("Команда «Фильтр экрана» и материал страницы (M13e)") {
    const auto result = parseMap(bytes(mapWithPage(R"({
        "material": { "shader": "glow.shimmer", "params": { "speed": 2, "color": "#fff4b0" } },
        "commands": [
          { "cmd": "screen-filter", "shader": "glow.tint", "params": { "strength": 0.5, "tone": "#ffc890" },
            "frames": 60, "wait": true },
          { "cmd": "screen-filter", "shader": "glow.tint", "mode": "set", "params": { "strength": 1 } },
          { "cmd": "screen-filter", "shader": "glow.tint", "mode": "off", "frames": 0 } ] })")),
                                 "m.json");
    REQUIRE_MESSAGE(result.ok(), result.error);
    const EventPage& page = result.value->events[0].pages[0];
    REQUIRE(page.material.has_value());
    CHECK(page.material->shader == "glow.shimmer");
    CHECK(page.material->paramsJson.find("\"speed\":2") != std::string::npos);
    CHECK(page.material->paramsJson.find("#fff4b0") != std::string::npos);
    REQUIRE(page.commands.size() == 3);
    const auto& on = std::get<ScreenFilterCommand>(page.commands[0].body);
    CHECK(on.shader == "glow.tint");
    CHECK(on.mode == ScreenFilterMode::On);
    CHECK(on.frames == 60);
    CHECK(on.wait);
    CHECK(on.paramsJson.find("strength") != std::string::npos);
    const auto& set = std::get<ScreenFilterCommand>(page.commands[1].body);
    CHECK(set.mode == ScreenFilterMode::Set);
    CHECK(set.frames == 30); // по умолчанию — полсекунды
    CHECK_FALSE(set.wait);
    const auto& off = std::get<ScreenFilterCommand>(page.commands[2].body);
    CHECK(off.mode == ScreenFilterMode::Off);
    CHECK(off.frames == 0);
    CHECK(off.paramsJson == "{}");
    // Страница без материала.
    const auto plain = parseMap(bytes(mapWithPage(R"({ "commands": [] })")), "m.json");
    REQUIRE(plain.ok());
    CHECK_FALSE(plain.value->events[0].pages[0].material.has_value());

    const auto errorOf = [](std::string_view text) { return parseMap(bytes(mapWithPage(text)), "m.json").error; };
    const std::string at = "«events[0].pages[0].commands[0].";
    CHECK(contains(errorOf(R"({ "commands": [ { "cmd": "screen-filter" } ] })"), at + "shader»"));
    CHECK(contains(errorOf(R"({ "commands": [ { "cmd": "screen-filter", "shader": "a.b", "mode": "dim" } ] })"),
                   at + "mode»"));
    CHECK(contains(errorOf(R"({ "commands": [ { "cmd": "screen-filter", "shader": "a.b", "frames": -1 } ] })"),
                   at + "frames»"));
    CHECK(contains(
        errorOf(R"({ "commands": [ { "cmd": "screen-filter", "shader": "a.b", "params": { "tone": "warm" } } ] })"),
        at + "params.tone»"));
    CHECK(contains(errorOf(R"({ "material": { "params": {} }, "commands": [] })"),
                   "«events[0].pages[0].material.shader»"));
    CHECK(contains(errorOf(R"({ "material": { "shader": "a.b", "params": { "speed": true } }, "commands": [] })"),
                   "«events[0].pages[0].material.params.speed»"));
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
    const std::string map = R"({ "format": "rccfrg.map", "version": 3, "id": "m", "width": 3, "height": 2,
        "tilemaps": [], "layers": [ { "name": "ground", "tiles": [-1,-1,-1, -1,-1,-1] } ],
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
        return parseMap(bytes(std::string(R"({ "format": "rccfrg.map", "version": 3, "id": "m", "width": 3, "height": 2,
            "tilemaps": [], "layers": [ { "name": "ground", "tiles": [-1,-1,-1, -1,-1,-1] } ], )") +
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

TEST_CASE("Коды клеток версии 5: 64 назначения, части тенетайлов, перевод кодов версий 3 и 4") {
    CHECK(maxLayerSlots(CellKind::Tile) == 16);
    CHECK(maxLayerSlots(CellKind::Autotile) == 64);
    CHECK(maxLayerSlots(CellKind::Shadowtile) == 64);
    CHECK(cellKind(autotileCode(63)) == CellKind::Autotile);
    CHECK(cellSlot(autotileCode(63)) == 63);
    CHECK(anitileCode(0) == 65600);
    CHECK(cellKind(anitileCode(63)) == CellKind::Anitile);
    CHECK(cellSlot(anitileCode(63)) == 63);
    const int part = shadowtileCode(5, 2, 7);
    CHECK(cellKind(part) == CellKind::Shadowtile);
    CHECK(cellSlot(part) == 5);
    CHECK(partColumn(part) == 2);
    CHECK(partRow(part) == 7);
    CHECK(cellKind(shadowtileCode(63, 7, 7)) == CellKind::Shadowtile);
    CHECK(shadowtileCode(63, 7, 7) == kCellCodeEnd - 1);
    CHECK(cellKind(kCellCodeEnd) == CellKind::Empty);
    // Версии 3 и 4: анитайлы — 65552 + назначение (по 16); автотайлы и тайлы не меняются.
    CHECK(upgradeCellCode(65552, 4) == anitileCode(0));
    CHECK(upgradeCellCode(65567, 3) == anitileCode(15));
    CHECK(upgradeCellCode(65551, 4) == autotileCode(15));
    CHECK(upgradeCellCode(1234, 4) == 1234);
    CHECK(upgradeCellCode(65552, 5) == autotileCode(16));

    // Слой: до 64 анитайлов, до 16 тайлсетов.
    const auto withSlots = [](std::string_view key, std::string_view idKey, int count) {
        std::string list;
        for (int i = 1; i <= count; ++i) {
            list += (i > 1 ? ", " : "") + std::string(R"({ "tilemap": "field", ")") + std::string(idKey) +
                    "\": " + std::to_string(i) + " }";
        }
        std::string text(kMap);
        text.replace(text.find(R"("version": 3)"), 12, R"("version": 5)");
        text.replace(text.find(R"("tiles": [0, 0, 0, 0, 1, 0])"), 0, "\"" + std::string(key) + "\": [" + list + "], ");
        text.replace(text.find("65552"), 5, "65600");
        return parseMap(bytes(text), "m.json");
    };
    CHECK(withSlots("anitiles", "anitile", 64).ok());
    CHECK(contains(withSlots("anitiles", "anitile", 65).error, "больше 64 назначений"));
    CHECK(withSlots("shadowtiles", "shadowtile", 64).ok());
    CHECK(contains(withSlots("shadowtiles", "shadowtile", 65).error, "больше 64 назначений"));
    CHECK(contains(withSlots("tilesets", "tileset", 17).error, "«layers[0].tilesets»"));
}

namespace {

// Тайлмап с тенетайлами (тайлмап версии 3): палитра 4 × 3 — дерево 1 × 2 (крона проходима, ствол — стена), фонарь
// 1 × 2 со светом у верхней ячейки и камень 1 × 1; ячейка (3, 0) — ничья. Автотайл «Изгородь» и анитайл «Фонарь» —
// с тенью, «Вода» — плоские.
constexpr std::string_view kShadowTilemap = R"({
  "format": "rccfrg.tilemap", "version": 3, "id": "field",
  "images": [ { "path": "assets/tilesets/field.png" } ],
  "tilesets": [ { "id": 1, "name": "Луг", "columns": 1, "rows": 1, "cells": [ { "at": [0, 0], "src": [0, 0, 0] } ] } ],
  "autotiles": { "columns": 2, "rows": 1,
                 "items": [ { "id": 1, "at": [0, 0], "name": "Изгородь", "src": [0, 0, 1], "shadow": true,
                              "passage": "blocked" },
                            { "id": 2, "at": [1, 0], "name": "Вода", "src": [0, 2, 1] } ] },
  "anitiles": { "columns": 2, "rows": 1,
                "items": [ { "id": 1, "at": [0, 0], "name": "Фонарь", "frames": [[0, 1, 0], [0, 2, 0]], "shadow": true },
                           { "id": 2, "at": [1, 0], "name": "Вода", "frames": [[0, 1, 1], [0, 2, 1]] } ] },
  "shadowtiles": { "columns": 4, "rows": 3,
                   "cells": [ { "at": [0, 0], "src": [0, 3, 0], "passage": "above" },
                              { "at": [0, 1], "src": [0, 3, 1], "passage": "blocked" },
                              { "at": [1, 0], "src": [0, 4, 0], "passage": "above",
                                "light": { "radius": 150, "color": "#ffd080" } },
                              { "at": [1, 1], "src": [0, 4, 1], "passage": "blocked" },
                              { "at": [2, 2], "src": [0, 5, 2], "passage": "blocked", "terrainTag": 4 },
                              { "at": [3, 0], "src": [0, 6, 0] } ],
                   "items": [ { "id": 1, "at": [0, 0], "size": [1, 2], "name": "Дерево" },
                              { "id": 7, "at": [1, 0], "size": [1, 2], "name": "Фонарь" },
                              { "id": 3, "at": [2, 2], "name": "Камень", "shadow": false } ] }
})";

std::string shadowMap(std::string_view tiles) {
    return std::string(R"({ "format": "rccfrg.map", "version": 5, "id": "m", "width": 3, "height": 2,
      "tilemaps": ["field"],
      "layers": [ { "name": "ground", "tilesets": [ { "tilemap": "field", "tileset": 1 } ], "tiles": [0, 0, 0, 0, 0, 0] },
                  { "name": "decor", "autotiles": [ { "tilemap": "field", "autotile": 1 }, { "tilemap": "field", "autotile": 2 } ],
                    "anitiles": [ { "tilemap": "field", "anitile": 1 }, { "tilemap": "field", "anitile": 2 } ],
                    "shadowtiles": [ { "tilemap": "field", "shadowtile": 1 },
                                                      { "tilemap": "field", "shadowtile": 7 },
                                                      { "tilemap": "field", "shadowtile": 3 } ],
                    "tiles": )") +
           std::string(tiles) + " } ] }";
}

} // namespace

TEST_CASE("Тенетайлы тайлмапа (версия 3): палитра, мультитайлы до 8 × 8, свойства у ячеек") {
    const auto parsed = parseTilemap(bytes(kShadowTilemap), "field.json");
    REQUIRE_MESSAGE(parsed.ok(), parsed.error);
    const TilemapDef& tilemap = *parsed.value;
    CHECK(tilemap.shadowtilePalette.columns == 4);
    CHECK(tilemap.shadowtilePalette.rows == 3);
    REQUIRE(tilemap.shadowtiles.size() == 3);
    const ShadowtileDef* tree = tilemap.shadowtile(1);
    REQUIRE(tree != nullptr);
    CHECK(tree->name == "Дерево");
    CHECK(tree->width == 1);
    CHECK(tree->height == 2);
    CHECK(tilemap.shadowtile(3)->width == 1);
    CHECK(tilemap.shadowtile(3)->height == 1);
    CHECK(tilemap.shadowtileAt(0, 1) == tree);
    CHECK(tilemap.shadowtileAt(3, 0) == nullptr);
    CHECK(tilemap.shadowtilePalette.cell(0, 1)->props.passage == Passage::Blocked);
    CHECK(tilemap.shadowtilePalette.cell(1, 0)->props.light.has_value());
    // Тень (последние штрихи M13d): у тенетайла по умолчанию есть, у анитайла — нет.
    CHECK(tree->shadow);
    CHECK_FALSE(tilemap.shadowtile(3)->shadow);
    CHECK(tilemap.anitile(1)->shadow);
    CHECK_FALSE(tilemap.anitile(2)->shadow);
    // Автотайл (ещё штрих M13d): по умолчанию без тени.
    CHECK(tilemap.autotile(1)->shadow);
    CHECK_FALSE(tilemap.autotile(2)->shadow);

    const auto errorOf = [](std::string_view from, std::string_view to) {
        std::string text(kShadowTilemap);
        text.replace(text.find(from), from.size(), to);
        return parseTilemap(bytes(text), "field.json").error;
    };
    CHECK(contains(errorOf(R"("size": [1, 2], "name": "Дерево")", R"("size": [9, 1], "name": "Дерево")"),
                   "«shadowtiles.items[0].size[0]»"));
    CHECK(contains(errorOf(R"("at": [2, 2], "name")", R"("at": [3, 2], "size": [2, 1], "name")"),
                   "выходит за край палитры 4 × 3"));
    CHECK(contains(errorOf(R"("at": [2, 2], "name")", R"("at": [0, 1], "name")"), "уже у другого тенетайла"));
    CHECK(contains(errorOf(R"("id": 3, "at")", R"("id": 7, "at")"), "тенетайл с ID 7 уже есть"));
    CHECK(contains(errorOf(R"("shadow": true,
                              "passage")",
                           R"("shadow": "да", "passage")"),
                   "«autotiles.items[0].shadow»"));
    CHECK(contains(errorOf(R"("shadow": true })", R"("shadow": 1 })"), "«anitiles.items[0].shadow»"));
    // Версия 2 тенетайлов не знает: раздел — новая версия, а читатель старой версии его бы потерял.
    std::string v4(kShadowTilemap);
    v4.replace(v4.find(R"("version": 3)"), 12, R"("version": 4)");
    CHECK(contains(parseTilemap(bytes(v4), "field.json").error, "поддерживается до 3"));
}

TEST_CASE("Части тенетайлов на карте: таблица тайлов, свойства ячейки, проверка частей") {
    TilemapDatabase tilemaps;
    auto parsed = parseTilemap(bytes(kShadowTilemap), "field.json");
    REQUIRE_MESSAGE(parsed.ok(), parsed.error);
    tilemaps.tilemaps.push_back(std::move(*parsed.value));
    // Дерево: крона (1, 0), ствол (1, 1); камень — (2, 1); у (0, 1) — нижняя часть фонаря без верхней.
    const std::string text = shadowMap(
        "[-1, " + std::to_string(shadowtileCode(0, 0, 0)) + ", -1, " + std::to_string(shadowtileCode(1, 0, 1)) + ", " +
        std::to_string(shadowtileCode(0, 0, 1)) + ", " + std::to_string(shadowtileCode(2)) + "]");
    const auto map = parseMap(bytes(text), "m.json");
    REQUIRE_MESSAGE(map.ok(), map.error);
    CHECK(validateMapTiles(*map.value, tilemaps).empty());
    const MapTileTable used(*map.value, tilemaps, MapTileTable::Scope::Used);
    const TableTile* crown = used.tile(1, map.value->tileAt(1, 1, 0));
    REQUIRE(crown != nullptr);
    CHECK(crown->kind == CellKind::Shadowtile);
    CHECK(crown->props.passage == Passage::Above);
    CHECK(crown->partColumn == 0);
    CHECK(crown->partRow == 0);
    CHECK(crown->partsWide == 1);
    CHECK(crown->partsHigh == 2);
    CHECK(used.cells()[static_cast<std::size_t>(crown->frameCell(0))] == ImageCell{0, 3, 0});
    const TableTile* trunk = used.tile(1, map.value->tileAt(1, 1, 1));
    REQUIRE(trunk != nullptr);
    CHECK(trunk->props.passage == Passage::Blocked);
    CHECK(trunk->partRow == 1);
    const TableTile* stone = used.tile(1, map.value->tileAt(1, 2, 1));
    REQUIRE(stone != nullptr);
    CHECK(stone->props.terrainTag == 4);
    CHECK(stone->partsHigh == 1);
    CHECK(used.tileOf(1, shadowtileCode(1, 0, 0)) == -1); // верхняя часть фонаря не нарисована
    // В редакторе (Assigned) — все части всех назначенных тенетайлов, со светом у верхней ячейки фонаря.
    const MapTileTable all(*map.value, tilemaps, MapTileTable::Scope::Assigned);
    const TableTile* lamp = all.tile(1, shadowtileCode(1, 0, 0));
    REQUIRE(lamp != nullptr);
    REQUIRE(lamp->props.light.has_value());
    CHECK(lamp->props.light->radius == 150);
    CHECK(all.tileOf(1, shadowtileCode(1, 0, 2)) == -1); // за краем мультитайла
    // С персонажами рисуются части тенетайлов и анитайлы с тенью; тень — у тех, у кого флажок (последние штрихи M13d).
    CHECK(crown->standing);
    CHECK(crown->shadow);
    CHECK(stone->standing);
    CHECK_FALSE(stone->shadow);
    const TableTile* lantern = all.tile(1, anitileCode(0));
    REQUIRE(lantern != nullptr);
    CHECK(lantern->standing);
    CHECK(lantern->shadow);
    CHECK(lantern->frames == 2);
    const TableTile* water = all.tile(1, anitileCode(1));
    REQUIRE(water != nullptr);
    CHECK_FALSE(water->standing);
    CHECK_FALSE(water->shadow);
    CHECK_FALSE(all.tile(0, 0)->standing);
    // Автотайл с тенью (ещё штрих M13d) — тоже с персонажами, вода — в меше слоя.
    const TableTile* hedge = all.tile(1, autotileCode(0));
    REQUIRE(hedge != nullptr);
    CHECK(hedge->kind == CellKind::Autotile);
    CHECK(hedge->standing);
    CHECK(hedge->shadow);
    CHECK(hedge->props.passage == Passage::Blocked);
    const TableTile* pond = all.tile(1, autotileCode(1));
    REQUIRE(pond != nullptr);
    CHECK_FALSE(pond->standing);
    CHECK_FALSE(pond->shadow);
    CHECK(all.tileOf(1, shadowtileCode(3)) == -1); // назначения нет

    // Часть за краем мультитайла и назначение, которого нет в тайлмапе, — ошибки проверки.
    const auto outside =
        parseMap(bytes(shadowMap("[-1, " + std::to_string(shadowtileCode(0, 1, 0)) + ", -1, -1, -1, -1]")), "m.json");
    REQUIRE_MESSAGE(outside.ok(), outside.error);
    CHECK(contains(validateMapTiles(*outside.value, tilemaps), "части (1, 0) у тенетайла 1"));
    std::string missing = shadowMap("[-1, -1, -1, -1, -1, -1]");
    missing.replace(missing.find(R"("shadowtile": 3)"), 15, R"("shadowtile": 9)");
    const auto noItem = parseMap(bytes(missing), "m.json");
    REQUIRE_MESSAGE(noItem.ok(), noItem.error);
    CHECK(contains(validateMapTiles(*noItem.value, tilemaps), "тенетайла 9 нет в тайлмапе"));
    // Код с номером назначения, которого у слоя нет, — ошибка разбора.
    CHECK(contains(
        parseMap(bytes(shadowMap("[-1, " + std::to_string(shadowtileCode(3)) + ", -1, -1, -1, -1]")), "m").error,
        "shadowtiles"));
}

TEST_CASE("Метаданные звука: петля в отсчётах, громкость, путь рядом со звуком (M15b)") {
    const auto meta = parseSoundMeta(
        bytes(
            R"({ "format": "rccfrg.sound", "version": 1, "loop": { "start": 1000, "length": 44100 }, "volume": 80 })"),
        "house.meta.json");
    REQUIRE(meta);
    REQUIRE(meta.value->loop);
    CHECK(meta.value->loop->start == 1000);
    CHECK(meta.value->loop->length == 44100);
    CHECK(meta.value->loop->end() == 45100);
    CHECK(meta.value->volume == 80);
    // Без полей — петля весь файл, громкость 100.
    const auto plain = parseSoundMeta(bytes(R"({ "format": "rccfrg.sound", "version": 1 })"), "a.meta.json");
    REQUIRE(plain);
    CHECK_FALSE(plain.value->loop);
    CHECK(plain.value->volume == 100);
    // Документ редактора — без полей по умолчанию; разбирается обратно в то же.
    CHECK(soundMetaDocument(*plain.value).dump() == R"({"format":"rccfrg.sound","version":1})");
    const std::string written = soundMetaDocument(*meta.value).dump();
    CHECK(written == R"({"format":"rccfrg.sound","version":1,"loop":{"start":1000,"length":44100},"volume":80})");
    const auto again = parseSoundMeta(bytes(written), "house.meta.json");
    REQUIRE(again);
    CHECK(*again.value == *meta.value);
    // Ошибки называют поле.
    const auto empty = parseSoundMeta(
        bytes(R"({ "format": "rccfrg.sound", "version": 1, "loop": { "start": 5, "length": 0 } })"), "b.meta.json");
    REQUIRE_FALSE(empty);
    CHECK(contains(empty.error, "loop.length"));
    const auto loud = parseSoundMeta(bytes(R"({ "format": "rccfrg.sound", "version": 1, "volume": 150 })"), "c");
    REQUIRE_FALSE(loud);
    CHECK(contains(loud.error, "volume"));
    CHECK_FALSE(parseSoundMeta(bytes(R"({ "format": "rccfrg.character", "version": 1 })"), "d"));
    CHECK_FALSE(parseSoundMeta(bytes(R"({ "format": "rccfrg.sound", "version": 2 })"), "e"));

    CHECK(soundMetaPath("assets/audio/music/house.ogg") == "assets/audio/music/house.meta.json");
    CHECK(soundMetaPath("assets/audio/v1.2/song") == "assets/audio/v1.2/song.meta.json");
    CHECK(soundMetaPath("game/.hidden") == "game/.hidden.meta.json");

    CHECK(validateSoundLoop({1000, 44100}, 45100).empty());
    CHECK(validateSoundLoop({1000, 44100}, 0).empty()); // длина неизвестна — не проверяется
    CHECK(contains(validateSoundLoop({1000, 44101}, 45100), "45101"));
    CHECK_FALSE(validateSoundLoop({0, 0}, 100).empty());
}

TEST_CASE("Позиционный звук (M15b): источник звука страницы и «Звук» с позицией") {
    const auto result = parseMap(bytes(mapWithPage(R"({ "sound": { "file": "assets/audio/ambience/fire.ogg",
        "volume": 80, "radius": 5, "onScreen": true }, "commands": [
        { "cmd": "play-sound", "file": "assets/audio/sounds/ok.ogg" },
        { "cmd": "play-sound", "file": "assets/audio/sounds/ok.ogg", "target": "player" },
        { "cmd": "play-sound", "file": "assets/audio/sounds/ok.ogg", "target": "this", "radius": 3 },
        { "cmd": "play-sound", "file": "assets/audio/sounds/ok.ogg", "target": 4 },
        { "cmd": "play-sound", "file": "assets/audio/sounds/ok.ogg", "target": "cell", "x": 5, "y": 6 } ] })")),
                                 "m.json");
    REQUIRE_MESSAGE(result.ok(), result.error);
    const EventPage& page = result.value->events[0].pages[0];
    REQUIRE(page.sound.has_value());
    CHECK(page.sound->file == "assets/audio/ambience/fire.ogg");
    CHECK(page.sound->volume == 80);
    CHECK(page.sound->pitch == 100);
    CHECK(page.sound->radius == 5);
    CHECK(page.sound->onScreen);
    const CommandList& c = page.commands;
    CHECK_FALSE(std::get<PlaySoundCommand>(c[0].body).positional());
    CHECK(std::get<PlaySoundCommand>(c[1].body).target == kRoutePlayer);
    CHECK(std::get<PlaySoundCommand>(c[1].body).radius == 8);
    CHECK(std::get<PlaySoundCommand>(c[2].body).target == kRouteThisEvent);
    CHECK(std::get<PlaySoundCommand>(c[2].body).radius == 3);
    CHECK(std::get<PlaySoundCommand>(c[3].body).target == 4);
    const auto& cell = std::get<PlaySoundCommand>(c[4].body);
    CHECK(cell.target == kSoundAtCell);
    CHECK(cell.x == 5);
    CHECK(cell.y == 6);

    // По умолчанию — радиус 6, без «только на экране»; запись описанием — без значений по умолчанию.
    const auto plain = parseMap(bytes(mapWithPage(R"({ "sound": { "file": "a.ogg" } })")), "m.json");
    REQUIRE_MESSAGE(plain.ok(), plain.error);
    CHECK(plain.value->events[0].pages[0].sound->radius == 6);
    CHECK_FALSE(plain.value->events[0].pages[0].sound->onScreen);
    CHECK(toJson(*plain.value->events[0].pages[0].sound).dump() == R"({"file":"a.ogg"})");

    const auto errorOf = [](std::string_view text) { return parseMap(bytes(mapWithPage(text)), "m.json").error; };
    CHECK(contains(errorOf(R"({ "sound": { "volume": 50 } })"), "«events[0].pages[0].sound»: у источника звука нет"));
    CHECK(contains(errorOf(R"({ "sound": { "file": "a.ogg", "radius": 0 } })"), "«events[0].pages[0].sound.radius»"));
    CHECK(contains(errorOf(R"({ "sound": "a.ogg" })"), "«events[0].pages[0].sound»"));
    CHECK(contains(errorOf(R"({ "commands": [ { "cmd": "play-sound", "file": "a.ogg", "target": "hero" } ] })"),
                   "«events[0].pages[0].commands[0].target»"));
    CHECK(contains(errorOf(R"({ "commands": [ { "cmd": "play-sound", "file": "a.ogg", "target": "cell" } ] })"),
                   "«events[0].pages[0].commands[0].x»"));
    CHECK(contains(errorOf(R"({ "commands": [ { "cmd": "play-sound", "file": "a.ogg", "target": 1, "radius": 99 } ]
        })"),
                   "«events[0].pages[0].commands[0].radius»"));
}

TEST_CASE("Шины акустики карты (M15d, пункт 0)") {
    std::string text = mapWithPage(R"({ "commands": [] })");
    text.insert(text.find("\"layers\""), R"("acoustics": { "preset": "cave", "music": false, "world": false }, )");
    const Database database;
    const auto result = parseMap(bytes(text), "m.json", &database);
    REQUIRE_MESSAGE(result.ok(), result.error);
    REQUIRE(result.value->acoustics.has_value());
    const AcousticsDef& acoustics = *result.value->acoustics;
    CHECK(acoustics.setting() == AcousticsSetting{"cave", 100});
    CHECK_FALSE(acoustics.covers(EffectTarget::Music));
    CHECK(acoustics.covers(EffectTarget::Ambience));
    CHECK_FALSE(acoustics.covers(EffectTarget::World));
    CHECK_FALSE(acoustics.covers(EffectTarget::All));
    CHECK(acoustics.active());
    // Запись — только снятые шины.
    CHECK(toJson(acoustics).dump() == R"({"music":false,"preset":"cave","world":false})");
    CHECK(toJson(AcousticsDef{"room", 30}).dump() == R"({"preset":"room","share":30})");

    std::string wrong = mapWithPage(R"({ "commands": [] })");
    wrong.insert(wrong.find("\"layers\""), R"("acoustics": { "preset": "cave", "ambience": 1 }, )");
    const auto bad = parseMap(bytes(wrong), "m.json", &database);
    REQUIRE_FALSE(bad.ok());
    CHECK(contains(bad.error, "«acoustics.ambience»"));
}

TEST_CASE("Акустика карты и команда «Эффект звука» (M15c)") {
    std::string text = mapWithPage(R"({ "commands": [
        { "cmd": "audio-effect", "preset": "cave" },
        { "cmd": "audio-effect", "bus": "music", "preset": "radio", "share": 40, "frames": 0, "wait": true },
        { "cmd": "audio-effect", "bus": "world" } ] })");
    text.insert(text.find("\"layers\""), R"("acoustics": { "preset": "room", "share": 30 }, )");
    const Database database;
    const auto result = parseMap(bytes(text), "m.json", &database);
    REQUIRE_MESSAGE(result.ok(), result.error);
    REQUIRE(result.value->acoustics.has_value());
    CHECK(*result.value->acoustics == AcousticsDef{"room", 30});
    CHECK(result.value->acoustics->covers(EffectTarget::All)); // шины по умолчанию — все
    const CommandList& c = result.value->events[0].pages[0].commands;
    const auto& all = std::get<AudioEffectCommand>(c[0].body);
    CHECK(all.bus == EffectTarget::All);
    CHECK(all.effect == AcousticsSetting{"cave", 100});
    CHECK(all.frames == 60);
    CHECK_FALSE(all.wait);
    const auto& music = std::get<AudioEffectCommand>(c[1].body);
    CHECK(music.bus == EffectTarget::Music);
    CHECK(music.effect == AcousticsSetting{"radio", 40});
    CHECK(music.frames == 0);
    CHECK(music.wait);
    const auto& off = std::get<AudioEffectCommand>(c[2].body);
    CHECK(off.bus == EffectTarget::World);
    CHECK_FALSE(off.effect.active()); // без пресета — снять
    CHECK(commandName(c[0]) == "audio-effect");
    REQUIRE(commandFeature(c[0]) != nullptr);
    CHECK(commandFeature(c[0])->id == "soundEffects");

    // Нет поля — акустика проекта; "preset": "" — без эффектов.
    CHECK_FALSE(parseMap(bytes(mapV3("")), "m.json").value->acoustics.has_value());
    std::string none = mapV3("");
    none.insert(none.find("\"layers\""), R"("acoustics": { "preset": "" }, )");
    const auto dry = parseMap(bytes(none), "m.json");
    REQUIRE_MESSAGE(dry.ok(), dry.error);
    CHECK_FALSE(dry.value->acoustics->active());

    // Пресет проверяется, когда база данных известна.
    std::string unknown = mapV3("");
    unknown.insert(unknown.find("\"layers\""), R"("acoustics": { "preset": "nope" }, )");
    CHECK(parseMap(bytes(unknown), "m.json").ok());
    CHECK(contains(parseMap(bytes(unknown), "m.json", &database).error,
                   "«acoustics.preset»: пресета эффектов \"nope\" нет"));
    const auto errorOf = [&](std::string_view command) {
        return parseMap(bytes(mapWithPage(std::string(R"({ "commands": [ )") + std::string(command) + " ] }")),
                        "m.json", &database)
            .error;
    };
    CHECK(
        contains(errorOf(R"({ "cmd": "audio-effect", "preset": "nope" })"), "«events[0].pages[0].commands[0].preset»"));
    CHECK(contains(errorOf(R"({ "cmd": "audio-effect", "bus": "ui", "preset": "cave" })"),
                   "«events[0].pages[0].commands[0].bus»"));
    CHECK(contains(errorOf(R"({ "cmd": "audio-effect", "preset": "cave", "share": 101 })"),
                   "«events[0].pages[0].commands[0].share»"));
}
