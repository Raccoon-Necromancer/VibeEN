#include <rccfrg/data/autotile.hpp>
#include <rccfrg/data/tile_table.hpp>
#include <rccfrg/data/tilemap.hpp>
#include <rccfrg/editor/history.hpp>
#include <rccfrg/editor/inspector.hpp>
#include <rccfrg/editor/map_documents.hpp>
#include <rccfrg/editor/profile_log.hpp>
#include <rccfrg/editor/project.hpp>
#include <rccfrg/editor/tile_ops.hpp>
#include <rccfrg/gameplay/resource_cache.hpp>
#include <rccfrg/test/temp_folder.hpp>

#include <doctest/doctest.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <thread>

using namespace rccfrg;
using namespace rccfrg::editor;

namespace {

const std::filesystem::path kTemplate = std::filesystem::path(RCCFRG_DEMO_DIR) / "../../editor/template";

std::string readText(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

// Копия шаблона нового проекта во временной папке; папка удаляется вместе с объектом.
test::TempFolder copyTemplate(const char* name) {
    test::TempFolder dir(name);
    std::filesystem::copy(kTemplate, dir, std::filesystem::copy_options::recursive);
    return dir;
}

std::vector<int> grid(std::initializer_list<int> values) {
    return values;
}

} // namespace

TEST_CASE("штамп: обрезка по краю, пустые клетки стирают или пропускаются") {
    std::vector<int> cells(9, 0);
    const TileBlock stamp{2, 2, {1, 2, data::kNoTile, 4}};
    CHECK(applyStamp({cells, 3, 3}, stamp, 2, 2) == CellRect{2, 2, 1, 1});
    CHECK(cells == grid({0, 0, 0, 0, 0, 0, 0, 0, 1}));
    CHECK(applyStamp({cells, 3, 3}, stamp, 0, 0, false) == CellRect{0, 0, 2, 2});
    CHECK(cells == grid({1, 2, 0, 0, 4, 0, 0, 0, 1}));
    CHECK(applyStamp({cells, 3, 3}, stamp, 0, 0, false).empty()); // ничего не изменилось
}

TEST_CASE("прямоугольник и заливка — штамп узором") {
    std::vector<int> cells(16, 0);
    const TileBlock checker{2, 1, {7, 8}};
    CHECK(fillRect({cells, 4, 4}, checker, CellRect::fromCorners(3, 1, 1, 1)) == CellRect{1, 1, 3, 1});
    CHECK(cells == grid({0, 0, 0, 0, 0, 7, 8, 7, 0, 0, 0, 0, 0, 0, 0, 0}));

    // Заливка: связная по сторонам область нулей.
    std::vector<int> fill = {0, 0, 5, 0, 5, 5, 0, 5, 0};
    CHECK(floodFill({fill, 3, 3}, TileBlock::single(9), 0, 0) == CellRect{0, 0, 2, 3});
    CHECK(fill == grid({9, 9, 5, 9, 5, 5, 9, 5, 0})); // нижний правый ноль не связан с областью
    // Узор, содержащий значение области, не обрывает заливку.
    std::vector<int> same(4, 1);
    floodFill({same, 2, 2}, TileBlock{2, 1, {1, 2}}, 0, 0);
    CHECK(same == grid({1, 2, 1, 2}));
}

TEST_CASE("копия блока и новый размер слоя") {
    const std::vector<int> cells = {1, 2, 3, 4, 5, 6};
    const TileBlock block = copyBlock(cells, 3, 2, {1, 1, 3, 2});
    CHECK(block.width == 3);
    CHECK(block.cells == grid({5, 6, data::kNoTile, data::kNoTile, data::kNoTile, data::kNoTile}));
    CHECK(resizeCells(cells, 3, 2, 2, 3, -1) == grid({1, 2, 4, 5, -1, -1}));
}

namespace {

// Тайлмап "field": тайлсет 1 — палитра 8×7 (заполнена строка 0), автотайл 1. Карта 2×1, слой 0 — с
// назначениями тайлсета 1 и автотайла 1, слой 1 — без назначений.
struct BrushFixture {
    data::TilemapDatabase tilemaps;
    data::MapDef map;

    BrushFixture() {
        data::TilemapDef tilemap;
        tilemap.id = "field";
        tilemap.images.push_back({"assets/tilesets/field.png", 0, 0});
        data::TilesetDef& tileset = tilemap.tilesets.emplace_back();
        tileset.id = 1;
        tileset.resize(8, 7);
        for (int column = 0; column < 8; ++column) {
            *tileset.at(column, 0) = {true, {0, column, 0}, {}};
        }
        data::AutotileDef& water = tilemap.autotiles.emplace_back();
        water.id = 1;
        water.src = {0, 2, 4};
        tilemaps.tilemaps.push_back(std::move(tilemap));
        map.id = "m";
        map.width = 2;
        map.height = 1;
        map.tilemaps = {"field"};
        data::TileLayerDef& ground = map.layers.emplace_back();
        ground.name = "ground";
        ground.tilesets = {{"field", 1}};
        ground.autotiles = {{"field", 1}};
        ground.tiles = {data::kNoTile, data::kNoTile};
        data::TileLayerDef& decor = map.layers.emplace_back();
        decor.name = "decor";
        decor.tiles = {data::kNoTile, data::kNoTile};
    }
};

} // namespace

TEST_CASE("кисть (M7a, M11a): только тайлы, у которых на слое есть назначение") {
    const BrushFixture fixture;
    const data::MapTileTable table(fixture.map, fixture.tilemaps, data::MapTileTable::Scope::Assigned);
    CHECK(stampFitsLayer(TileBlock::single(data::tileCode(0, 0, 0)), table, 0));
    CHECK(stampFitsLayer(TileBlock{2, 1, {data::tileCode(0, 7, 0), data::kNoTile}}, table, 0));
    CHECK(stampFitsLayer(TileBlock::single(data::autotileCode(0)), table, 0));
    CHECK(stampFitsLayer(TileBlock{}, table, 0));
    // Пустая ячейка палитры, назначения нет, на другом слое назначений нет.
    CHECK_FALSE(stampFitsLayer(TileBlock{2, 1, {data::tileCode(0, 3, 0), data::tileCode(0, 0, 1)}}, table, 0));
    CHECK_FALSE(stampFitsLayer(TileBlock::single(data::tileCode(1, 0, 0)), table, 0));
    CHECK_FALSE(stampFitsLayer(TileBlock::single(data::autotileCode(1)), table, 0));
    CHECK_FALSE(stampFitsLayer(TileBlock::single(data::anitileCode(0)), table, 0));
    CHECK_FALSE(stampFitsLayer(TileBlock::single(data::tileCode(0, 0, 0)), table, 1));
}

TEST_CASE("мазок (M7a, M11a): кисть — только подходящая слою, регионы — не тайлы") {
    const BrushFixture fixture;
    const data::MapTileTable table(fixture.map, fixture.tilemaps, data::MapTileTable::Scope::Assigned);
    // Мазок на слое тайлов — кистью, если она подходит слою; иначе мазка нет (кисть переводится или сбрасывается).
    const TileBlock brush{2, 1, {data::tileCode(0, 5, 0), data::autotileCode(0)}};
    REQUIRE(strokeStamp(brush, false, 7, table, 0).has_value());
    CHECK(strokeStamp(brush, false, 7, table, 0)->cells == brush.cells);
    CHECK_FALSE(strokeStamp(brush, false, 7, table, 1).has_value());
    CHECK_FALSE(strokeStamp(TileBlock::single(data::autotileCode(3)), false, 7, table, 0).has_value());
    // На слое регионов — номер региона, какой бы ни была кисть тайлов.
    const std::optional<TileBlock> region = strokeStamp(TileBlock::single(400), true, 7, table, 0);
    REQUIRE(region.has_value());
    CHECK(region->cells == std::vector<int>{7});
}

TEST_CASE("дерево карт: добавление, удаление, смена родителя без циклов") {
    JsonDocument index = JsonDocument::parse(R"({"format": "rccfrg.map-index", "version": 1, "maps": [
        {"id": "a", "file": "a.json"}, {"id": "b", "file": "b.json", "parent": "a"}]})");
    CHECK(uniqueMapId(index) == "map001");
    addMapEntry(index, "c", "c.json", "b");
    CHECK(mapParent(index, "c") == "b");
    CHECK_FALSE(setMapParent(index, "a", "c")); // a стала бы потомком c
    CHECK(setMapParent(index, "c", ""));
    CHECK(mapParent(index, "c").empty());
    CHECK(setMapParent(index, "c", "b"));
    CHECK(removeMapEntry(index, "b") == "b.json");
    CHECK(mapParent(index, "c") == "a"); // дочерняя карта перешла к родителю удалённой
}

TEST_CASE("Погода карты (M13b): после музыки, версия 4, без погоды — объекта нет") {
    JsonDocument map = JsonDocument::parse(
        R"({"format": "rccfrg.map", "version": 3, "id": "m", "name": "М", "width": 2, "height": 2,
            "tilemaps": ["field"], "music": "a.ogg", "layers": [], "events": []})");
    CHECK(mapWeather(map).none());
    CHECK_FALSE(setMapWeather(map, {}));
    CHECK(setMapWeather(map, {data::WeatherKind::Rain, 12, 7}));
    CHECK(map["version"].get<int>() == data::kMapFormatVersion);
    CHECK(map["weather"] == JsonDocument::parse(R"({"kind": "rain", "power": 9})")); // сила — до 9, эффекта нет
    std::vector<std::string> keys;
    for (auto it = map.begin(); it != map.end(); ++it) {
        keys.push_back(it.key());
    }
    CHECK(keys == std::vector<std::string>{"format", "version", "id", "name", "width", "height", "tilemaps", "music",
                                           "weather", "layers", "events"});
    CHECK(mapWeather(map) == data::WeatherSetting{data::WeatherKind::Rain, 9, 0});
    CHECK_FALSE(setMapWeather(map, {data::WeatherKind::Rain, 9, 0}));
    CHECK(setMapWeather(map, {data::WeatherKind::Effect, 4, 2}));
    CHECK(map["weather"]["effect"].get<int>() == 2);
    CHECK(mapWeather(map) == data::WeatherSetting{data::WeatherKind::Effect, 4, 2});
    CHECK(setMapWeather(map, {}));
    CHECK_FALSE(map.contains("weather"));
    map["weather"] = JsonDocument::parse(R"({"kind": "hail"})");
    CHECK(mapWeather(map).none()); // вид неизвестен — без погоды (ошибку покажет проверка проекта)
}

TEST_CASE("Зацикливание и параллакс карты (M13c): после погоды, версия 4, пусто — поля нет") {
    JsonDocument map = JsonDocument::parse(
        R"({"format": "rccfrg.map", "version": 3, "id": "m", "name": "М", "width": 2, "height": 2,
            "tilemaps": ["field"], "music": "a.ogg", "weather": {"kind": "rain", "power": 5}, "layers": [],
            "events": []})");
    CHECK(mapLoop(map) == data::MapLoop::None);
    CHECK_FALSE(setMapLoop(map, data::MapLoop::None));
    CHECK_FALSE(setMapParallax(map, JsonDocument::array()));
    CHECK(map["version"].get<int>() == 3); // ничего не менялось — версия та же
    CHECK(setMapParallax(map, JsonDocument::parse(R"([{"image": "assets/parallax/sky.png"}])")));
    CHECK(map["version"].get<int>() == data::kMapFormatVersion);
    CHECK(setMapLoop(map, data::MapLoop::Horizontal));
    CHECK(mapLoop(map) == data::MapLoop::Horizontal);
    CHECK_FALSE(setMapLoop(map, data::MapLoop::Horizontal));
    std::vector<std::string> keys;
    for (auto it = map.begin(); it != map.end(); ++it) {
        keys.push_back(it.key());
    }
    // "loop" — между погодой и параллаксом, как поля окна «Свойства карты».
    CHECK(keys == std::vector<std::string>{"format", "version", "id", "name", "width", "height", "tilemaps", "music",
                                           "weather", "loop", "parallax", "layers", "events"});
    CHECK(setMapLoop(map, data::MapLoop::None));
    CHECK_FALSE(map.contains("loop"));
    CHECK(setMapParallax(map, JsonDocument::array()));
    CHECK_FALSE(map.contains("parallax"));
    map["loop"] = "diagonal";
    CHECK(mapLoop(map) == data::MapLoop::None); // значение неизвестно — без зацикливания (ошибку покажет проверка)
}

TEST_CASE("Освещение карты (M13d): после параллакса, улица — только режим; карта версии 4 — до версии 5") {
    JsonDocument map = JsonDocument::parse(
        R"({"format": "rccfrg.map", "version": 3, "id": "m", "name": "М", "width": 2, "height": 2,
            "tilemaps": ["field"], "parallax": [{"image": "sky.png"}],
            "layers": [{"name": "ground", "tilesets": [], "tiles": [0, 0, 0, 0]}], "events": []})");
    CHECK(mapLighting(map) == data::MapLightingDef{});
    CHECK_FALSE(setMapLighting(map, {}));
    CHECK(map["version"].get<int>() == 3);
    data::MapLightingDef outdoor;
    outdoor.mode = data::LightingMode::Outdoor;
    outdoor.ambient = "#102030"; // у улицы окружение — по кривой суток: в файл не пишется
    CHECK(setMapLighting(map, outdoor));
    CHECK(map["version"].get<int>() == data::kMapFormatVersion);
    CHECK(map["lighting"] == JsonDocument::parse(R"({"mode": "outdoor"})"));
    std::vector<std::string> keys;
    for (auto it = map.begin(); it != map.end(); ++it) {
        keys.push_back(it.key());
    }
    CHECK(keys == std::vector<std::string>{"format", "version", "id", "name", "width", "height", "tilemaps", "parallax",
                                           "lighting", "layers", "events"});
    data::MapLightingDef indoor;
    indoor.mode = data::LightingMode::Indoor;
    indoor.ambient = "#b09070";
    indoor.shadow = 0.4;
    CHECK(setMapLighting(map, indoor));
    CHECK(mapLighting(map) == indoor);
    CHECK_FALSE(setMapLighting(map, indoor));
    CHECK(setMapLighting(map, {}));
    CHECK_FALSE(map.contains("lighting"));

    // Карта версии 4 (флажок тени слоя, анитайлы с 65552) при открытии поднимается до версии 5: флажок уходит,
    // коды анитайлов сдвигаются, автотайлы и тайлы — как были.
    JsonDocument old = JsonDocument::parse(
        R"({"format": "rccfrg.map", "version": 4, "id": "m", "name": "М", "width": 3, "height": 1,
            "tilemaps": ["field"],
            "layers": [{"name": "trees", "shadow": true, "tilesets": [], "tiles": [65537, 65553, 4097]}],
            "events": []})");
    CHECK(upgradeMapDocument(old));
    CHECK(old["version"].get<int>() == data::kMapFormatVersion);
    CHECK_FALSE(old["layers"][0].contains("shadow"));
    CHECK(old["layers"][0]["tiles"] == JsonDocument::parse("[65537, 65601, 4097]"));
    CHECK_FALSE(upgradeMapDocument(old));
}

TEST_CASE("Фон карты (M15a): после музыки, высота 100 и панорама 0 — без полей; пусто — тишина, нет — фон тот же") {
    JsonDocument map = JsonDocument::parse(
        R"({"format": "rccfrg.map", "version": 5, "id": "m", "name": "М", "width": 2, "height": 2,
            "tilemaps": ["field"], "music": "a.ogg", "weather": {"kind": "rain", "power": 5}, "layers": [],
            "events": []})");
    CHECK_FALSE(mapAmbience(map));
    CHECK_FALSE(setMapAmbience(map, std::nullopt));
    const std::vector<data::SoundSetting> tracks{{"assets/audio/ambience/birds.ogg", 60, 100, 0},
                                                 {"assets/audio/ambience/wind.ogg", 40, 90, -30}};
    CHECK(setMapAmbience(map, tracks));
    CHECK(map["ambience"] == JsonDocument::parse(R"([{"file": "assets/audio/ambience/birds.ogg", "volume": 60},
        {"file": "assets/audio/ambience/wind.ogg", "volume": 40, "pitch": 90, "pan": -30}])"));
    CHECK(mapAmbience(map) == tracks);
    CHECK_FALSE(setMapAmbience(map, tracks));
    std::vector<std::string> keys;
    for (auto it = map.begin(); it != map.end(); ++it) {
        keys.push_back(it.key());
    }
    CHECK(keys == std::vector<std::string>{"format", "version", "id", "name", "width", "height", "tilemaps", "music",
                                           "ambience", "weather", "layers", "events"});
    CHECK(setMapAmbience(map, std::vector<data::SoundSetting>{}));
    CHECK(map["ambience"] == JsonDocument::array());
    CHECK(mapAmbience(map) == std::vector<data::SoundSetting>{});
    CHECK(setMapAmbience(map, std::nullopt));
    CHECK_FALSE(map.contains("ambience"));
    // Дорожки без файла пропускаются, значения — в пределах полей окна.
    map["ambience"] = JsonDocument::parse(R"([{"volume": 50}, {"file": "w.ogg", "volume": 300, "pitch": 10}])");
    CHECK(mapAmbience(map) == std::vector<data::SoundSetting>{{"w.ogg", 100, data::kMinSoundPitch, 0}});
}

TEST_CASE(
    "Акустика карты (M15c): после фона, доля 100 — без поля; нет поля — как в проекте, пустой пресет — без эффектов") {
    JsonDocument map = JsonDocument::parse(
        R"({"format": "rccfrg.map", "version": 5, "id": "m", "name": "М", "width": 2, "height": 2,
            "tilemaps": ["field"], "music": "a.ogg", "ambience": [], "weather": {"kind": "rain", "power": 5},
            "layers": [], "events": []})");
    CHECK_FALSE(mapAcoustics(map));
    CHECK_FALSE(setMapAcoustics(map, std::nullopt));
    CHECK(setMapAcoustics(map, data::AcousticsDef{"cave", 100}));
    CHECK(map["acoustics"] == JsonDocument::parse(R"({"preset": "cave"})"));
    CHECK(mapAcoustics(map) == data::AcousticsDef{"cave", 100});
    CHECK_FALSE(setMapAcoustics(map, data::AcousticsDef{"cave", 100}));
    std::vector<std::string> keys;
    for (auto it = map.begin(); it != map.end(); ++it) {
        keys.push_back(it.key());
    }
    CHECK(keys == std::vector<std::string>{"format", "version", "id", "name", "width", "height", "tilemaps", "music",
                                           "ambience", "acoustics", "weather", "layers", "events"});
    CHECK(setMapAcoustics(map, data::AcousticsDef{"room", 30}));
    CHECK(map["acoustics"] == JsonDocument::parse(R"({"preset": "room", "share": 30})"));
    CHECK(setMapAcoustics(map, data::AcousticsDef{}));
    CHECK(map["acoustics"] == JsonDocument::parse(R"({"preset": ""})"));
    CHECK(mapAcoustics(map) == data::AcousticsDef{});
    // Шины (M15d, пункт 0): пишутся только снятые, после доли.
    CHECK(setMapAcoustics(map, data::AcousticsDef{.preset = "cave", .share = 80, .music = false, .world = false}));
    CHECK(map["acoustics"].dump() == R"({"preset":"cave","share":80,"music":false,"world":false})");
    const std::optional<data::AcousticsDef> buses = mapAcoustics(map);
    REQUIRE(buses);
    CHECK_FALSE(buses->music);
    CHECK(buses->ambience);
    CHECK_FALSE(buses->world);
    CHECK(acousticsToJson(data::AcousticsDef{"room", 30}) == JsonDocument::parse(R"({"preset": "room", "share": 30})"));
    CHECK(acousticsFromJson(JsonDocument::parse(R"({"preset": "room", "ambience": false})")) ==
          data::AcousticsDef{.preset = "room", .ambience = false});
    CHECK(setMapAcoustics(map, std::nullopt));
    CHECK_FALSE(map.contains("acoustics"));
}

TEST_CASE("документ карты: размер, слои, клетки") {
    JsonDocument map = newMapDocument("m", "Карта", 3, 2, {"field"}, SlotLists{{{"field", 1}}, {}, {}, {}}, 0);
    CHECK(mapTilemaps(map) == std::vector<std::string>{"field"});
    CHECK(layerSlots(map, 0).tilesets == std::vector<data::LayerSlot>{{"field", 1}});
    writeMapCells(map, 1, {9, 9, 9, 9, 9, 9}, 1, 0, 1, 2);
    CHECK(mapCells(map, 1) == grid({-1, 9, -1, -1, 9, -1}));
    writeMapCells(map, kRegionsLayer, {0, 0, 3, 0, 0, 0}, 2, 0, 1, 1);
    CHECK(mapCells(map, kRegionsLayer) == grid({0, 0, 3, 0, 0, 0}));
    map["events"].push_back(JsonDocument::parse(R"({"id": 1, "x": 2, "y": 1, "pages": [{}]})"));
    CHECK(resizeMapDocument(map, 2, 2) == 1);
    CHECK(map["events"][0]["x"].get<int>() == 1);
    CHECK(mapCells(map, 0) == grid({0, 0, 0, 0}));
    CHECK(mapCells(map, kRegionsLayer) == grid({0, 0, 0, 0}));
    addMapLayer(map, uniqueLayerName(map, "decor"));
    CHECK(map["layers"][2]["name"].get<std::string>() == "decor 2");
    moveMapLayer(map, 2, -2);
    CHECK(map["layers"][0]["name"].get<std::string>() == "decor 2");
    removeMapLayer(map, 0);
    CHECK(map["layers"].size() == 2);
}

TEST_CASE("шаблон: файлы в стабильном виде, проект открывается") {
    for (const auto& entry : std::filesystem::recursive_directory_iterator(kTemplate)) {
        if (!entry.is_regular_file()) {
            continue;
        }
        const std::string relative = std::filesystem::relative(entry.path(), kTemplate).generic_string();
        CAPTURE(relative);
        const std::string original = readText(entry.path());
        std::string error;
        const auto document =
            data::parseJsonDocument({reinterpret_cast<const std::uint8_t*>(original.data()), original.size()}, error);
        REQUIRE(document);
        CHECK(data::writeJson(*document, data::jsonStyleForPath(relative)) == original);
    }
    const test::TempFolder dir = copyTemplate("rccfrg-editor-template-test");
    auto project = EditorProject::open((dir / "game.rccfrg").string());
    INFO(project.error);
    REQUIRE(project);
    auto map = (*project.value)->parseMap("map001");
    INFO(map.error);
    CHECK(map);
}

TEST_CASE("история: серия правок с одним ключом — один шаг (решение 8 плана M6c)") {
    const test::TempFolder dir = copyTemplate("rccfrg-editor-series-test");
    auto opened = EditorProject::open((dir / "game.rccfrg").string());
    REQUIRE(opened);
    EditorProject& project = **opened.value;
    History history;
    const std::string mapPath = project.mapPath("map001");
    const auto paint = [&](int tile, const std::string& series) {
        Transaction edit(project, "Стрелка", {mapPath});
        edit.setSeries(series);
        // Клетки — весь слой (размер карты), меняется одна.
        std::vector<int> cells = mapCells(*project.document(mapPath), 1);
        cells.at(0) = tile;
        writeMapCells(*project.edit(mapPath), 1, cells, 0, 0, 1, 1);
        return edit.commit(history);
    };
    CHECK(paint(20, "nudge/1"));
    CHECK(paint(21, "nudge/1"));
    CHECK(paint(22, "nudge/1"));
    CHECK(history.size() == 1);
    // Другая серия (новый фокус кадра) — новый шаг.
    CHECK(paint(23, "nudge/2"));
    CHECK(history.size() == 2);
    history.undo(project);
    CHECK(mapCells(*project.document(mapPath), 1)[0] == 22);
    // Отмена всей первой серии одним шагом.
    history.undo(project);
    CHECK(mapCells(*project.document(mapPath), 1)[0] == data::kNoTile);
    history.redo(project);
    CHECK(mapCells(*project.document(mapPath), 1)[0] == 22);
    // После отмены серия не продолжается в отменённый шаг: последним в истории стал другой шаг.
    CHECK(paint(24, "nudge/2"));
    CHECK(history.size() == 2);
    CHECK_FALSE(history.canRedo());
}

TEST_CASE("история (M7b): запасная копия «до» — устаревшая после отмены или чужой правки не портит шаг") {
    const test::TempFolder dir = copyTemplate("rccfrg-editor-spare-test");
    auto opened = EditorProject::open((dir / "game.rccfrg").string());
    REQUIRE(opened);
    EditorProject& project = **opened.value;
    History history;
    const std::string mapPath = project.mapPath("map001");
    const auto cell = [&] { return mapCells(*project.document(mapPath), 1).at(0); };
    const auto paint = [&](int tile) {
        Transaction edit(project, "Карандаш", {mapPath});
        std::vector<int> cells = mapCells(*project.document(mapPath), 1);
        cells.at(0) = tile;
        writeMapCells(*project.edit(mapPath), 1, cells, 0, 0, 1, 1);
        return edit.commit(history);
    };
    REQUIRE(paint(20)); // копия «до» — в запас
    REQUIRE(paint(21)); // «до» — запас, он равен документу
    history.undo(project); // документ снова 20, запас (21) устарел
    REQUIRE(cell() == 20);
    REQUIRE(paint(22));
    history.undo(project);
    CHECK(cell() == 20);
    // Документ заменён целиком без истории (как перечитанный с диска) — запас тоже устарел.
    JsonDocument replaced = *project.document(mapPath);
    writeMapCells(replaced, 1, std::vector<int>(mapCells(replaced, 1).size(), 30), 0, 0, 1, 1);
    project.setDocument(mapPath, replaced);
    REQUIRE(cell() == 30);
    REQUIRE(paint(23));
    history.undo(project);
    CHECK(cell() == 30);
    history.redo(project);
    CHECK(cell() == 23);
    // Строгое сравнение: целое и дробное различаются, знаковое и беззнаковое — нет.
    CHECK_FALSE(identicalJson(JsonDocument(1), JsonDocument(1.0)));
    CHECK(identicalJson(JsonDocument(1), JsonDocument(1U)));
}

namespace {

// Отрезки от a к b: вперёд из a получается b, назад — снова a (тексты совпадают: и порядок ключей, и 1 / 1.0).
void checkRoundTrip(const JsonDocument& a, const JsonDocument& b) {
    const std::vector<JsonSplice> splices = diffJson(a, b);
    CHECK(splices.empty() == (a.dump() == b.dump()));
    JsonDocument document = a;
    REQUIRE(applyJsonSplices(document, splices, true));
    CHECK(document.dump() == b.dump());
    REQUIRE(applyJsonSplices(document, splices, false));
    CHECK(document.dump() == a.dump());
}

} // namespace

TEST_CASE("история: шаг — изменённые места документа, вперёд и назад (M7b)") {
    const auto parse = [](const char* text) { return JsonDocument::parse(text); };
    SUBCASE("значения, вложенные объекты, ключи") {
        const JsonDocument a = parse(R"({"name": "Луг", "size": {"w": 20, "h": 15}, "tags": ["a", "b"]})");
        checkRoundTrip(a, parse(R"({"name": "Поле", "size": {"w": 20, "h": 16}, "tags": ["a", "b"]})"));
        // Другие ключи или их порядок — объект целиком.
        checkRoundTrip(a, parse(R"({"size": {"w": 20, "h": 15}, "name": "Луг", "tags": ["a", "b"]})"));
        checkRoundTrip(a, parse(R"({"name": "Луг", "size": {"w": 20, "h": 15, "d": 1}, "tags": ["a", "b"]})"));
        // Тип значения: число 1 и 1.0, массив и объект, null.
        checkRoundTrip(parse(R"({"x": 1, "y": [1, 2]})"), parse(R"({"x": 1.0, "y": [1.0, 2]})"));
        checkRoundTrip(parse(R"({"x": [1], "y": {"a": 1}})"), parse(R"({"x": {"a": 1}, "y": null})"));
        CHECK(diffJson(a, a).empty());
    }
    SUBCASE("массивы: вставка, удаление, отрезки, вложенные записи") {
        const JsonDocument a = parse(R"([1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16])");
        checkRoundTrip(a, parse(R"([1, 2, 3, 99, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16])"));
        checkRoundTrip(a, parse(R"([1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14])"));
        checkRoundTrip(a, parse(R"([])"));
        checkRoundTrip(parse("[]"), a);
        // Той же длины: изменённые места через одно — один отрезок, далеко друг от друга — два.
        const JsonDocument near = parse(R"([0, 2, 0, 4, 0, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16])");
        CHECK(diffJson(a, near).size() == 1);
        checkRoundTrip(a, near);
        const JsonDocument far = parse(R"([0, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 0])");
        CHECK(diffJson(a, far).size() == 2);
        checkRoundTrip(a, far);
        const JsonDocument events = parse(R"([{"id": 1, "pages": [{"commands": [1, 2]}]}, {"id": 2, "pages": []}])");
        checkRoundTrip(events, parse(R"([{"id": 1, "pages": [{"commands": [1, 5, 2]}]}, {"id": 2, "pages": []}])"));
        checkRoundTrip(events, parse(R"([{"id": 2, "pages": []}])"));
    }
    SUBCASE("мазок по большому слою — малый шаг; чужая правка — отказ") {
        JsonDocument a = JsonDocument::object();
        a["cells"] = JsonDocument::array();
        for (int i = 0; i < 256 * 256; ++i) {
            a["cells"].push_back(i % 7);
        }
        JsonDocument b = a;
        for (std::size_t x = 0; x < 10; ++x) {
            b["cells"][std::size_t{300 * 256 / 3} + x] = 100 + static_cast<int>(x);
        }
        const std::vector<JsonSplice> splices = diffJson(a, b);
        REQUIRE(splices.size() == 1);
        CHECK(splices.front().array);
        CHECK(splices.front().after.size() == 10);
        checkRoundTrip(a, b);
        // В документе не то, что шаг ожидает (файл изменён вне редактора), — документ не тронут.
        JsonDocument other = a;
        other["cells"][25600] = 5;
        const std::string text = other.dump();
        CHECK_FALSE(applyJsonSplices(other, splices, false));
        CHECK(other.dump() == text);
    }
}

TEST_CASE("проект (M7b): проверка в фоне — итог в начале кадра, правки во время неё проверит следующая") {
    const test::TempFolder dir = copyTemplate("rccfrg-editor-async-check");
    auto opened = EditorProject::open((dir / "game.rccfrg").string());
    REQUIRE(opened);
    EditorProject& project = **opened.value;
    const std::size_t issues = project.issues().size();
    const std::uint64_t checks = project.checkCount();
    const std::string actors = "data/database/actors.json";
    (*project.edit(actors))["actors"][0]["class"] = 99; // класса 99 нет — ошибка проверки
    REQUIRE(project.startCheck());
    CHECK(project.checking());
    CHECK_FALSE(project.startCheck()); // уже идёт
    // Правка во время проверки: в её снимок не попала.
    (*project.edit(actors))["actors"][0]["name"] = "Другой";
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
    while (!project.finishCheck()) {
        REQUIRE(std::chrono::steady_clock::now() < deadline);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    CHECK_FALSE(project.checking());
    CHECK(project.checkCount() == checks + 1);
    CHECK(project.issues().size() > issues);
    CHECK(project.game().database.actors.front().name == "Герой");
    CHECK(project.checkedEdit() < project.editCount());
    // Проверка сразу (кнопка, сохранение) отменяет фоновую: её снимок старше.
    REQUIRE(project.startCheck());
    project.refresh();
    CHECK_FALSE(project.checking());
    CHECK_FALSE(project.finishCheck());
    CHECK(project.checkedEdit() == project.editCount());
    CHECK(project.game().database.actors.front().name == "Другой");
    // Сохранение без правок после проверки проект заново не проверяет.
    std::string error;
    REQUIRE(project.save(error));
    CHECK(project.checkCount() == checks + 2);
    // Текст документа фоновая проверка пишет из его копии и отдаёт в кэш: сохранение пишет этот текст.
    (*project.edit(actors))["actors"][0]["name"] = "Третий";
    REQUIRE(project.startCheck());
    while (!project.finishCheck()) {
        REQUIRE(std::chrono::steady_clock::now() < deadline);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    REQUIRE(project.save(error));
    CHECK(project.checkCount() == checks + 3);
    const std::string saved = readText(dir / actors);
    CHECK(saved == data::writeJson(*project.document(actors), data::jsonStyleForPath(actors)));
    CHECK(saved.find("Третий") != std::string::npos);
}

TEST_CASE("проект: правка, отмена и повтор, сохранение и удаление файла") {
    const test::TempFolder dir = copyTemplate("rccfrg-editor-project-test");
    auto opened = EditorProject::open((dir / "game.rccfrg").string());
    REQUIRE(opened);
    EditorProject& project = **opened.value;
    History history;
    const std::string mapPath = project.mapPath("map001");
    REQUIRE(mapPath == "data/maps/map001.json");
    CHECK_FALSE(project.dirty());

    // Мазок: одна правка в истории.
    Transaction stroke(project, "Карандаш", {mapPath});
    const std::uint64_t revision = project.revision(mapPath);
    JsonDocument* map = project.edit(mapPath);
    REQUIRE(map != nullptr);
    writeMapCells(*map, 1, std::vector<int>(300, 20), 0, 0, 2, 2);
    CHECK(project.revision(mapPath) > revision);
    CHECK(stroke.commit(history));
    CHECK(history.canUndo());
    CHECK(project.dirty());

    // Новая карта и запись в дерево — тоже одна правка.
    Transaction create(project, "Новая карта", {std::string(kMapIndexPath), "data/maps/map002.json"});
    JsonDocument* index = project.edit(kMapIndexPath);
    addMapEntry(*index, "map002", "map002.json", "map001");
    project.setDocument("data/maps/map002.json",
                        newMapDocument("map002", "Вторая", 5, 5, {"field"}, SlotLists{{{"field", 1}}, {}, {}, {}},
                                       data::tileCode(0, 1, 0)));
    CHECK(create.commit(history));
    CHECK(project.parseMap("map002"));

    std::string error;
    REQUIRE(project.save(error));
    CHECK(std::filesystem::exists(dir / "data/maps/map002.json"));
    CHECK_FALSE(project.dirty());

    // Отмена создания удаляет файл при следующем сохранении.
    const std::vector<std::string> touched = history.undo(project);
    CHECK(touched.size() == 2);
    CHECK(project.mapPath("map002").empty());
    REQUIRE(project.save(error));
    CHECK_FALSE(std::filesystem::exists(dir / "data/maps/map002.json"));

    history.undo(project);
    CHECK(mapCells(*project.document(mapPath), 1)[0] == data::kNoTile);
    history.redo(project);
    CHECK(mapCells(*project.document(mapPath), 1)[0] == 20);
    CHECK(history.redoLabel() == "Новая карта");

    // Неизменённый документ после пустой правки — шаг не добавляется.
    Transaction nothing(project, "Ничего", {mapPath});
    CHECK_FALSE(nothing.commit(history));

    // Строки: имя "str:" правится в таблице, обычный текст — прямо в данных.
    CHECK(project.setText("Карта 1", "Луг") == "Луг");
}

TEST_CASE("Профайлер плейтеста: строка ##profile разбирается, история — 30 с, медленное сложено") {
    core::ProfileSummary summary;
    summary.time = 7.0;
    summary.frames = 59;
    summary.avgFrameMs = 16.9;
    summary.maxFrameMs = 33.5;
    summary.phaseMs[static_cast<std::size_t>(core::ProfilePhase::Events)] = 1.25;
    summary.otherMs = 0.5;
    summary.counters = {.drawCalls = 40,
                        .vertices = 9000,
                        .textures = 12,
                        .textureBytes = 4096,
                        .bufferBytes = 8192,
                        .gpuMs = 2.5,
                        .lightingGpuMs = 0.75,
                        .entities = 15};
    summary.slow.push_back({{core::ProfileSource::Kind::MapEvent, "meadow", 5, 1, {}, {}}, 3.5, 3.5, 1});
    summary.slow.push_back(
        {{core::ProfileSource::Kind::Plugin, {}, 0, -1, "chatter", "событие frame"}, 0.75, 0.125, 59});
    const std::string line = "INFO: [player] ##profile " + core::profileSummaryJson(summary);
    REQUIRE(isProfileLine(line));
    CHECK_FALSE(isProfileLine("INFO: [player] Перезагрузка: 1 файл"));
    const std::optional<core::ProfileSummary> parsed = parseProfileLine(line);
    REQUIRE(parsed.has_value());
    CHECK(parsed->frames == 59);
    CHECK(parsed->avgFrameMs == doctest::Approx(16.9));
    CHECK(parsed->phaseMs[static_cast<std::size_t>(core::ProfilePhase::Events)] == doctest::Approx(1.25));
    CHECK(parsed->counters.vertices == 9000);
    CHECK(parsed->counters.gpuMs == doctest::Approx(2.5));
    CHECK(parsed->counters.lightingGpuMs == doctest::Approx(0.75)); // освещение карты (M13d)
    REQUIRE(parsed->slow.size() == 2);
    CHECK(parsed->slow[0].source == summary.slow[0].source);
    CHECK(parsed->slow[1].source == summary.slow[1].source);
    CHECK(parsed->slow[1].calls == 59);
    CHECK_FALSE(parseProfileLine("##profile {не JSON").has_value());

    ProfileHistory history;
    for (int i = 0; i < 40; ++i) {
        history.add(*parsed);
    }
    CHECK(history.seconds().size() == ProfileHistory::kSeconds);
    const std::vector<core::ProfileSlow> slow = history.slowest();
    REQUIRE(slow.size() == 2);
    CHECK(slow[0].source.map == "meadow");
    CHECK(slow[0].totalMs == doctest::Approx(3.5 * 30));
    CHECK(slow[0].calls == 30);
    CHECK(slow[1].maxMs == doctest::Approx(0.125));
}

TEST_CASE("Профайлер плейтеста: память и задачи из ##profile (M12d)") {
    core::ProfileSummary summary;
    summary.frames = 60;
    core::MemorySummary memory;
    memory.counting = true;
    memory.allocations = 0;
    memory.allocationsMax = 58;
    memory.allocationsTotal = 120;
    memory.frameBytes = 49688;
    memory.stats.poolBlocksUsed = 3;
    memory.stats.poolBlocks = 40;
    memory.stats.poolBytes = std::uint64_t{40} * 256;
    memory.stats.arenas = 4;
    memory.stats.arenaBytes = 262144;
    memory.pools.push_back({.name = "audio.voices", .blockSize = 256, .used = 3, .capacity = 40, .peak = 5});
    summary.memory = memory;
    summary.jobs =
        core::JobSummary{.workers = 3, .perFrame = 1.5, .stolen = 2, .waitMs = 0.25, .load = {0.5, 0.0, 1.0}};
    const std::optional<core::ProfileSummary> parsed =
        parseProfileLine("INFO: [player] ##profile " + core::profileSummaryJson(summary));
    REQUIRE(parsed.has_value());
    REQUIRE(parsed->memory.has_value());
    CHECK(parsed->memory->counting);
    CHECK(parsed->memory->allocations == 0);
    CHECK(parsed->memory->allocationsMax == 58);
    CHECK(parsed->memory->allocationsTotal == 120);
    CHECK(parsed->memory->frameBytes == 49688);
    CHECK(parsed->memory->stats.poolBlocks == 40);
    CHECK(parsed->memory->stats.arenaBytes == 262144);
    REQUIRE(parsed->memory->pools.size() == 1);
    CHECK(parsed->memory->pools[0].name == "audio.voices");
    CHECK(parsed->memory->pools[0].peak == 5);
    REQUIRE(parsed->jobs.has_value());
    CHECK(parsed->jobs->workers == 3);
    CHECK(parsed->jobs->perFrame == doctest::Approx(1.5));
    CHECK(parsed->jobs->stolen == 2);
    CHECK(parsed->jobs->waitMs == doctest::Approx(0.25));
    CHECK(parsed->jobs->load == std::vector<double>{0.5, 0.0, 1.0});
    // Старый плеер (до M12d) памяти и задач не пишет.
    core::ProfileSummary old;
    old.frames = 60;
    const std::optional<core::ProfileSummary> oldParsed =
        parseProfileLine("INFO: [player] ##profile " + core::profileSummaryJson(old));
    REQUIRE(oldParsed.has_value());
    CHECK_FALSE(oldParsed->memory.has_value());
    CHECK_FALSE(oldParsed->jobs.has_value());
}

TEST_CASE("Профайлер плейтеста: ресурсы из ##profile — числа по типам и список, который приходит, когда изменился") {
    core::ProfileSummary summary;
    summary.frames = 60;
    summary.resources = core::ResourceStats{.count = 3, .unused = 1, .bytes = 5000, .budget = 1 << 20, .types = {}};
    summary.resources->types.push_back(
        {.name = "texture", .count = 2, .unused = 1, .bytes = 4096, .loads = 4, .reloads = 1});
    summary.resources->types.push_back(
        {.name = "sound", .count = 1, .unused = 0, .bytes = 904, .loads = 1, .reloads = 0});
    summary.resourceList = std::vector<core::ResourceInfo>{{.type = "sound",
                                                            .path = "project://assets/audio/cursor.wav",
                                                            .status = core::ResourceStatus::Ready,
                                                            .refs = 1,
                                                            .bytes = 904,
                                                            .version = 0},
                                                           {.type = "texture",
                                                            .path = "project://assets/characters/hero.png",
                                                            .status = core::ResourceStatus::Failed,
                                                            .refs = 0,
                                                            .bytes = 0,
                                                            .version = 2}};
    const std::optional<core::ProfileSummary> parsed =
        parseProfileLine("INFO: [player] ##profile " + core::profileSummaryJson(summary));
    REQUIRE(parsed.has_value());
    REQUIRE(parsed->resources.has_value());
    CHECK(parsed->resources->count == 3);
    CHECK(parsed->resources->budget == (1 << 20));
    REQUIRE(parsed->resources->types.size() == 2);
    CHECK(parsed->resources->types[0].loads == 4);
    CHECK(parsed->resources->type("sound")->bytes == 904);
    REQUIRE(parsed->resourceList.has_value());
    CHECK(*parsed->resourceList == *summary.resourceList);

    const gameplay::ResourceOverview overview = gameplay::resourceOverview(*parsed->resources);
    CHECK(overview.textures == 2);
    CHECK(overview.sounds == 1);
    CHECK(overview.data == 0);
    CHECK(overview.unused == 1);
    CHECK(overview.textureLoads == 4);
    CHECK(overview.loads == 5);

    // Список запоминается до следующего; сводки без списка его не стирают.
    ProfileHistory history;
    history.add(*parsed);
    CHECK(history.resources().size() == 2);
    CHECK_FALSE(history.seconds().back().resourceList.has_value());
    summary.resourceList.reset();
    history.add(*parseProfileLine("##profile " + core::profileSummaryJson(summary)));
    CHECK(history.resources().size() == 2);
    history.clear();
    CHECK(history.resources().empty());
}

TEST_CASE("Недавние проекты (M7a): записи в одном виде пути, без повторов") {
    using List = std::vector<std::string>;
    // Записи старых настроек: тот же проект в другом виде пути и пустая строка.
    List recent = {"/games/a/./game.rccfrg", "/games/b/game.rccfrg", "", "/games/x/../a/game.rccfrg",
                   "/games/a/game.rccfrg"};
    normalizeRecentProjects(recent);
    CHECK(recent == List{"/games/a/game.rccfrg", "/games/b/game.rccfrg"});
    // Открытие проекта из старой записи — не второй строкой в списке.
    addRecentProject(recent, "/games/b/./game.rccfrg", 10);
    CHECK(recent == List{"/games/b/game.rccfrg", "/games/a/game.rccfrg"});
    removeRecentProject(recent, "/games/x/../a/game.rccfrg");
    CHECK(recent == List{"/games/b/game.rccfrg"});
    for (int i = 0; i < 12; ++i) {
        addRecentProject(recent, "/games/" + std::to_string(i) + "/game.rccfrg", 10);
    }
    CHECK(recent.size() == 10);
    CHECK(recent.front() == "/games/11/game.rccfrg");
#ifdef _WIN32
    // До M7a редактор на Windows писал пути с «\», с M7a — с «/».
    List windows = {"C:\\Games\\A\\game.rccfrg", "C:/Games/B/game.rccfrg", "C:/Games/A/game.rccfrg"};
    normalizeRecentProjects(windows);
    CHECK(windows == List{"C:/Games/A/game.rccfrg", "C:/Games/B/game.rccfrg"});
    addRecentProject(windows, "C:\\Games\\B\\game.rccfrg", 10);
    CHECK(windows == List{"C:/Games/B/game.rccfrg", "C:/Games/A/game.rccfrg"});
#endif
}

TEST_CASE("Файлы проекта (M7a): файл с ошибкой JSON читается и разбирается заново, только когда он изменился") {
    const test::TempFolder dir = copyTemplate("rccfrg-editor-failed-m7a");
    const std::string mapPath = "data/maps/map001.json";
    const std::filesystem::path mapFile = dir / mapPath;
    const std::string mapText = readText(mapFile);
    const auto writeMap = [&](const std::string& text) {
        std::ofstream file(mapFile, std::ios::binary | std::ios::trunc);
        file << text;
    };
    // Две ошибки JSON в файлах одной длины: в конце файла и в его начале (нет «:»).
    const std::string atEnd = R"({ "format": "rccfrg.map", )";
    const std::string noColon = R"({ "format" "rccfrg.map",  )";
    REQUIRE(atEnd.size() == noColon.size());
    writeMap(atEnd);
    auto opened = EditorProject::open((dir / "game.rccfrg").string());
    REQUIRE(opened);
    EditorProject& project = **opened.value;

    std::string first;
    CHECK(project.document(mapPath, &first) == nullptr);
    REQUIRE_FALSE(first.empty());
    // Другие байты той же длины с прежним временем изменения: по отметке файл тот же — он не читается и не
    // разбирается заново (раньше — при каждом обращении: «Свойства карты» и дерево карт делали это каждый кадр).
    // Ошибка — запомненная: по ней и видно, что файл не прочитан.
    const std::filesystem::file_time_type modified = std::filesystem::last_write_time(mapFile);
    writeMap(noColon);
    std::filesystem::last_write_time(mapFile, modified);
    std::string again;
    CHECK(project.document(mapPath, &again) == nullptr);
    CHECK(again == first);
    CHECK(project.broken(mapPath));
    const data::LoadResult<data::MapDef> parsed = project.parseMap("map001");
    REQUIRE_FALSE(parsed);
    CHECK(parsed.error == first);
    // Время изменения другое — файл читается заново.
    std::filesystem::last_write_time(mapFile, modified + std::chrono::seconds(1));
    std::string changed;
    CHECK(project.document(mapPath, &changed) == nullptr);
    CHECK(changed != first);
    // «Забыть неизменённые» (файл изменили вне редактора) забывает и запомненную ошибку: следующее чтение — с диска.
    writeMap(atEnd);
    std::filesystem::last_write_time(mapFile, modified + std::chrono::seconds(1));
    std::string kept;
    CHECK(project.document(mapPath, &kept) == nullptr);
    CHECK(kept == changed);
    project.forgetClean("data/maps/");
    std::string reread;
    CHECK(project.document(mapPath, &reread) == nullptr);
    CHECK(reread == first);
    // Размер другой, время изменения прежнее (запись в тот же отсчёт времени: файл обрезали, редактор прочитал
    // его, запись закончилась) — файл читается заново.
    writeMap(noColon + " ");
    std::filesystem::last_write_time(mapFile, modified + std::chrono::seconds(1));
    std::string resized;
    CHECK(project.document(mapPath, &resized) == nullptr);
    CHECK(resized != first);
    CHECK(resized == changed);
    // Исправлен — разбирается.
    writeMap(mapText);
    CHECK(project.document(mapPath) != nullptr);
    CHECK(project.parseMap("map001"));
}

TEST_CASE("Окно карты (M7a): карта с ошибкой JSON разбирается заново и пишется в консоль, только когда изменилась") {
    const test::TempFolder dir = copyTemplate("rccfrg-editor-stamp-m7a");
    const std::string mapPath = "data/maps/map001.json";
    const std::string mapText = readText(dir / mapPath);
    const auto writeMap = [&](const std::string& text) {
        std::ofstream file(dir / mapPath, std::ios::binary | std::ios::trunc);
        file << text;
    };
    writeMap(R"({ "format": "rccfrg.map", )");
    auto opened = EditorProject::open((dir / "game.rccfrg").string());
    REQUIRE(opened);
    EditorProject& project = **opened.value;

    // Окно карты разбирает карту и запоминает ключ разбора (файл, тайлсеты, база данных): пока он тот же,
    // карта не разбирается заново. У карты с ошибкой JSON номер правки не растёт (0, как у «ещё не разобрана»):
    // окно, которое сверялось с ним, разбирало такую карту заново дважды за кадр.
    const data::LoadResult<data::MapDef> broken = project.parseMap("map001");
    REQUIRE_FALSE(broken);
    const MapParseKey shown = project.mapParseKey(mapPath);
    CHECK(shown.file.revision == 0);
    CHECK(project.mapParseKey(mapPath) == shown);
    CHECK(project.mapParseKey(mapPath) == shown);
    // Ошибка — в консоль при первом разборе карты; та же ошибка той же карты при разборе заново (после проверки
    // проекта) — нет: окно карты показывает её и так (раньше — строка в консоли на каждый разбор).
    CHECK(reportMapError("", "", "map001", broken.error));
    // Проверка без правок базы данных ключ не меняет (M7b): раньше карта разбиралась заново после каждой проверки.
    project.refresh();
    CHECK(project.mapParseKey(mapPath) == shown);
    // Правка базы данных меняет его с проверкой: ссылки и имена при разборе — из её данных.
    REQUIRE(project.edit("data/database/actors.json") != nullptr);
    CHECK(project.mapParseKey(mapPath) == shown);
    project.refresh();
    const MapParseKey checked = project.mapParseKey(mapPath);
    CHECK(checked != shown);
    const data::LoadResult<data::MapDef> again = project.parseMap("map001");
    REQUIRE_FALSE(again);
    CHECK_FALSE(reportMapError("map001", broken.error, "map001", again.error));
    CHECK(reportMapError("map002", broken.error, "map001", again.error)); // до неё показывалась другая карта
    CHECK(reportMapError("map001", "", "map001", again.error)); // прошлый разбор удался
    // Исправление вне редактора меняет ключ (по времени изменения и размеру файла на диске).
    writeMap(mapText);
    CHECK(project.mapParseKey(mapPath) != checked);
    REQUIRE(project.parseMap("map001"));
    // Документ в памяти: ключ — по номеру правки, диск больше не спрашивается; правка карты или тайлмапов меняет
    // его.
    const MapParseKey loaded = project.mapParseKey(mapPath);
    CHECK(loaded.file.revision != 0);
    CHECK_FALSE(loaded.file.modified.has_value());
    writeMap(R"({ "format": "rccfrg.map", )");
    CHECK(project.mapParseKey(mapPath) == loaded);
    REQUIRE(project.edit(mapPath) != nullptr);
    const MapParseKey edited = project.mapParseKey(mapPath);
    CHECK(edited != loaded);
    REQUIRE(project.edit("data/tilemaps/field.json") != nullptr);
    CHECK(project.mapParseKey(mapPath) != edited);
}

TEST_CASE("Инспектор по описанию: значения полей карты из документа и запись с пределами (M12e)") {
    const core::TypeInfo& props = core::typeInfo<MapProperties>();
    REQUIRE(props.fields.size() == 5);
    CHECK(props.field("loop")->kind == core::ValueKind::Enum); // зацикливание (M13c) — список значений
    const MapProperties defaults;
    JsonDocument map = JsonDocument::parse(R"({ "name": "Луг", "width": 5, "music": "assets/audio/music/a.ogg" })");
    const core::FieldInfo& music = *props.field("music");
    const core::FieldInfo& background = *props.field("battleBackground");
    const core::FieldInfo& steps = *props.field("encounterSteps");
    CHECK(music.attributes.asset == "assets/audio/music");
    CHECK(props.field("name")->attributes.translatable);
    CHECK(std::get<std::string>(documentValue(map, music, &defaults)) == "assets/audio/music/a.ogg");
    CHECK(std::get<std::string>(documentValue(map, background, &defaults)).empty());
    CHECK(std::get<std::int64_t>(documentValue(map, steps, &defaults)) == 30); // нет — по умолчанию

    // Путь JSON: шаги — в "encounters"; пределы — из описания.
    CHECK(setDocumentValue(map, steps.jsonKey(), steps, core::Value{std::int64_t{20000}}));
    CHECK(map["encounters"]["steps"] == 9999);
    CHECK(std::get<std::int64_t>(documentValue(map, steps, &defaults)) == 9999);
    CHECK_FALSE(setDocumentValue(map, steps.jsonKey(), steps, core::Value{std::int64_t{9999}})); // то же
    CHECK_FALSE(setDocumentValue(map, steps.jsonKey(), steps, core::Value{std::string("x")})); // не того вида

    // Пустая строка поля с omitDefault убирает поле; новое поле — в конце документа, как раньше.
    CHECK(setDocumentValue(map, music.jsonKey(), music, core::Value{std::string()}));
    CHECK_FALSE(map.contains("music"));
    CHECK_FALSE(setDocumentValue(map, music.jsonKey(), music, core::Value{std::string()}));
    CHECK(
        setDocumentValue(map, background.jsonKey(), background, core::Value{std::string("assets/battlebacks/m.png")}));
    CHECK(map.dump() ==
          R"({"name":"Луг","width":5,"encounters":{"steps":9999},"battleBackground":"assets/battlebacks/m.png"})");
}
