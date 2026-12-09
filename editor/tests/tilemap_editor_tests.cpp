// Тайлмапы в редакторе (M11a): документ тайлмапа, новые, переименование и удаление, потери карт при правке
// тайлмапа, тайлмапы карты и назначения слоёв, источник клетки и перевод кисти между слоями, «Заменить
// тайл…», перевод старого демо (тайлсеты до M11) — та же проходимость и те же пиксели каждой клетки.

#include <rccfrg/data/json_writer.hpp>
#include <rccfrg/data/tile_table.hpp>
#include <rccfrg/data/tilemap.hpp>
#include <rccfrg/editor/history.hpp>
#include <rccfrg/editor/map_documents.hpp>
#include <rccfrg/editor/migrations.hpp>
#include <rccfrg/editor/project.hpp>
#include <rccfrg/editor/tile_ops.hpp>
#include <rccfrg/editor/tilemap_documents.hpp>
#include <rccfrg/test/temp_folder.hpp>

#include <rccfrg/gameplay/project_check.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

using namespace rccfrg;
using namespace rccfrg::editor;

namespace {

// Проект в копии демо: папка удаляется после проекта (поля разрушаются в обратном порядке).
struct DemoProject {
    test::TempFolder folder;
    std::unique_ptr<EditorProject> project;
    EditorProject* operator->() const noexcept { return project.get(); }
    EditorProject& operator*() const noexcept { return *project; }
};

DemoProject openDir(test::TempFolder dir) {
    auto opened = EditorProject::open((dir / "game.rccfrg").string());
    REQUIRE_MESSAGE(opened.ok(), opened.error);
    return {std::move(dir), std::move(*opened.value)};
}

DemoProject openDemoCopy(const char* name) {
    test::TempFolder dir(name);
    std::filesystem::copy(RCCFRG_DEMO_DIR, dir, std::filesystem::copy_options::recursive);
    return openDir(std::move(dir));
}

std::string describe(EditorProject& project) {
    std::string text;
    for (const gameplay::ProjectIssue& issue : gameplay::checkProject(project.projectFile(), project.files()).issues) {
        text += issue.file + ": " + issue.message + "\n";
    }
    return text;
}

const data::TilemapDef& field(EditorProject& project) {
    const data::TilemapDef* tilemap = project.tilemaps().find("field");
    REQUIRE(tilemap != nullptr);
    return *tilemap;
}

int countCode(const JsonDocument& map, int layer, int code) {
    int count = 0;
    for (const int cell : mapCells(map, layer)) {
        count += cell == code ? 1 : 0;
    }
    return count;
}

} // namespace

TEST_CASE("тайлмап: документ ⇄ структура — свойства, незнакомые ключи, байты на месте") {
    auto project = openDemoCopy("rccfrg-tilemap-document");
    const std::string path = tilemapPath("field");
    const JsonDocument* current = project->document(path);
    REQUIRE(current != nullptr);
    const std::string before = data::writeJson(*current, data::JsonStyle::Compact);
    JsonDocument document = *current;
    document["comment"] = "заметка автора";

    std::string error;
    std::optional<data::TilemapDef> tilemap = tilemapOf(document, &error);
    REQUIRE_MESSAGE(tilemap.has_value(), error);
    const data::TilemapDef original = *tilemap;
    data::PaletteCell* grass = tilemap->tileset(1)->at(0, 0);
    REQUIRE(grass != nullptr);
    grass->props.passage = data::Passage::Blocked;
    grass->props.blockedSides = data::sideBit(data::Direction::Left) | data::sideBit(data::Direction::Up);
    grass->props.terrainTag = 3;
    storeTilemap(document, *tilemap);
    CHECK(document["comment"] == "заметка автора");
    const std::optional<data::TilemapDef> again = tilemapOf(document, &error);
    REQUIRE_MESSAGE(again.has_value(), error);
    CHECK(again->tileset(1)->cell(0, 0)->props == grass->props);
    // Стороны — в порядке up, down, left, right; свойства по умолчанию не пишутся.
    const std::string written = data::writeJson(document, data::JsonStyle::Compact);
    CHECK(written.find(R"("at": [0, 0], "src": [0, 0, 0], "passage": "blocked", "blockedSides": ["up", "left"], )"
                       R"("terrainTag": 3 })") != std::string::npos);

    // Вернуть как было — файл побайтно прежний.
    storeTilemap(document, original);
    document.erase("comment");
    CHECK(data::writeJson(document, data::JsonStyle::Compact) == before);
    // Документ тайлмапа целиком — тот же, что и в файле.
    CHECK(data::writeJson(tilemapDocument(original), data::JsonStyle::Compact) == before);
}

TEST_CASE("тайлмап: свет тайла (M13d) — объект \"light\" без полей по умолчанию, версия 2") {
    data::TilemapDef tilemap = newTilemap("lamps", "Фонари", "assets/tilesets/field.png");
    data::PaletteCell* cell = tilemap.tileset(1)->at(1, 0);
    REQUIRE(cell != nullptr);
    cell->filled = true;
    cell->src = {0, 1, 0};
    JsonDocument document = tilemapDocument(tilemap);
    CHECK(document["version"].get<int>() == 1); // без света — версия 1, как до M13d
    cell->props.light = data::LightSource{};
    cell->props.light->radius = 96;
    cell->props.light->flicker = 0.25;
    storeTilemap(document, tilemap);
    CHECK(document["version"].get<int>() == 2);
    const std::string written = data::writeJson(document, data::JsonStyle::Compact);
    CHECK(written.find(R"("light": { "radius": 96, "color": "#ffd890", "flicker": 0.25 })") != std::string::npos);
    std::string error;
    const std::optional<data::TilemapDef> again = tilemapOf(document, &error);
    REQUIRE_MESSAGE(again.has_value(), error);
    CHECK(again->tileset(1)->cell(1, 0)->props.light == cell->props.light);
    // Свет убран — версия не понижается.
    cell->props.light.reset();
    storeTilemap(document, tilemap);
    CHECK(document["version"].get<int>() == 2);
    CHECK(data::writeJson(document, data::JsonStyle::Compact).find("light") == std::string::npos);
}

TEST_CASE("тайлмап: тенетайлы (доработка M13d) — раздел \"shadowtiles\", версия 3, без них раздела нет") {
    data::TilemapDef tilemap = newTilemap("trees", "Деревья", "assets/tilesets/field.png");
    JsonDocument document = tilemapDocument(tilemap);
    CHECK_FALSE(document.contains("shadowtiles"));
    tilemap.shadowtilePalette.resize(4, 2);
    for (int row = 0; row < 2; ++row) {
        for (int column = 0; column < 2; ++column) {
            *tilemap.shadowtilePalette.at(column, row) = {true, {0, column, row + 3}, {}};
        }
    }
    tilemap.shadowtilePalette.at(0, 1)->props.passage = data::Passage::Blocked;
    tilemap.shadowtiles.push_back({2, 1, 0, 1, 1, "Камень"});
    tilemap.shadowtiles.push_back({1, 0, 0, 1, 2, "Ель"});
    storeTilemap(document, tilemap);
    CHECK(document["version"].get<int>() == data::kTilemapFormatVersion);
    const std::string written = data::writeJson(document, data::JsonStyle::Compact);
    // Элементы — по месту в палитре; размер 1 × 1 не пишется.
    const std::size_t spruce = written.find(R"({ "id": 1, "at": [0, 0], "size": [1, 2], "name": "Ель" })");
    const std::size_t stone = written.find(R"({ "id": 2, "at": [1, 0], "name": "Камень" })");
    CHECK(spruce != std::string::npos);
    CHECK(stone != std::string::npos);
    CHECK(spruce < stone);
    std::string error;
    const std::optional<data::TilemapDef> again = tilemapOf(document, &error);
    REQUIRE_MESSAGE(again.has_value(), error);
    REQUIRE(again->shadowtile(1) != nullptr);
    CHECK(*again->shadowtile(1) == tilemap.shadowtiles[1]);
    CHECK(again->shadowtileAt(0, 1) == again->shadowtile(1));
    CHECK(again->shadowtileAt(1, 1) == nullptr);
    CHECK(again->shadowtilePalette.cell(0, 1)->props.passage == data::Passage::Blocked);
    CHECK(again->shadowtilePalette.cell(1, 1)->src == data::ImageCell{0, 1, 4});
    // Тенетайлы убраны — раздела нет, версия не понижается.
    tilemap.shadowtiles.clear();
    tilemap.shadowtilePalette.cells.assign(tilemap.shadowtilePalette.cells.size(), data::PaletteCell{});
    storeTilemap(document, tilemap);
    CHECK_FALSE(document.contains("shadowtiles"));
    CHECK(document["version"].get<int>() == data::kTilemapFormatVersion);
}

TEST_CASE(
    "тайлмап: тень анитайла и тенетайла (штрихи M13d) — поле только не по умолчанию, анитайл с тенью — версия 3") {
    data::TilemapDef tilemap = newTilemap("lamps", "Фонари", "assets/tilesets/field.png");
    data::AnitileDef lamp;
    lamp.id = 4;
    lamp.name = "Фонарь";
    lamp.frames = {{0, 1, 0}, {0, 2, 0}};
    tilemap.anitiles.push_back(lamp);
    JsonDocument document = tilemapDocument(tilemap);
    CHECK(document["version"].get<int>() == 1);
    CHECK(data::writeJson(document, data::JsonStyle::Compact).find("shadow") == std::string::npos);
    tilemap.anitiles.front().shadow = true;
    storeTilemap(document, tilemap);
    CHECK(document["version"].get<int>() == 3);
    CHECK(document["anitiles"]["items"][0]["shadow"].get<bool>());
    // Тенетайл: с тенью — поля нет, без тени — "shadow": false.
    tilemap.shadowtilePalette.resize(2, 1);
    *tilemap.shadowtilePalette.at(0, 0) = {true, {0, 3, 3}, {}};
    *tilemap.shadowtilePalette.at(1, 0) = {true, {0, 4, 3}, {}};
    tilemap.shadowtiles.push_back({1, 0, 0, 1, 1, "Ковёр", false});
    tilemap.shadowtiles.push_back({2, 1, 0, 1, 1, "Стол", true});
    storeTilemap(document, tilemap);
    CHECK(document["shadowtiles"]["items"][0]["shadow"] == JsonDocument(false));
    CHECK_FALSE(document["shadowtiles"]["items"][1].contains("shadow"));
    std::string error;
    const std::optional<data::TilemapDef> again = tilemapOf(document, &error);
    REQUIRE_MESSAGE(again.has_value(), error);
    CHECK(again->anitile(4)->shadow);
    CHECK_FALSE(again->shadowtile(1)->shadow);
    CHECK(again->shadowtile(2)->shadow);
}

TEST_CASE("тайлмап: тень автотайла (ещё штрих M13d) — поле перед свойствами только с тенью, версия 3") {
    data::TilemapDef tilemap = newTilemap("hedges", "Изгороди", "assets/tilesets/field.png");
    data::AutotileDef hedge;
    hedge.id = 2;
    hedge.name = "Живая изгородь";
    hedge.src = {0, 0, 4};
    hedge.props.passage = data::Passage::Blocked;
    tilemap.autotiles.push_back(hedge);
    JsonDocument document = tilemapDocument(tilemap);
    CHECK(document["version"].get<int>() == 1);
    CHECK(data::writeJson(document, data::JsonStyle::Compact).find("shadow") == std::string::npos);
    tilemap.autotiles.front().shadow = true;
    storeTilemap(document, tilemap);
    CHECK(document["version"].get<int>() == 3);
    // Как у анитайла: после кадров (у автотайла в один кадр их нет), перед свойствами.
    std::vector<std::string> keys;
    for (const auto& [key, value] : document["autotiles"]["items"][0].items()) {
        keys.push_back(key);
    }
    CHECK(keys == std::vector<std::string>{"id", "at", "name", "src", "shadow", "passage"});
    std::string error;
    const std::optional<data::TilemapDef> again = tilemapOf(document, &error);
    REQUIRE_MESSAGE(again.has_value(), error);
    CHECK(again->autotile(2)->shadow);
    // Флажок снят — поля нет, версия не понижается.
    tilemap.autotiles.front().shadow = false;
    storeTilemap(document, tilemap);
    CHECK_FALSE(document["autotiles"]["items"][0].contains("shadow"));
    CHECK(document["version"].get<int>() == 3);
}

TEST_CASE("тайлмап: новый, переименование и удаление — карты следом, проект без ошибок") {
    auto project = openDemoCopy("rccfrg-tilemap-files");
    History history;
    std::string error;
    {
        Transaction create(*project, "Новый тайлмап", {});
        const std::string id = uniqueTilemapId(*project);
        CHECK(id == "tilemap");
        REQUIRE_MESSAGE(createTilemap(*project, create, newTilemap(id, "Новый", "assets/tilesets/field.png"), error),
                        error);
        CHECK(create.commit(history));
    }
    CHECK(tilemapIds(*project) == std::vector<std::string>{"field", "house", "tilemap"});
    CHECK(uniqueTilemapId(*project) == "tilemap2");
    CHECK(describe(*project).empty());
    {
        // Тайлмап с таким ID уже есть.
        Transaction again(*project, "Ещё раз", {});
        CHECK_FALSE(createTilemap(*project, again, newTilemap("field", "Поле", "assets/tilesets/field.png"), error));
        again.cancel();
    }

    // Переименование: файл, список, тайлмапы карт, назначения слоёв и тайлы событий.
    const std::vector<std::string> maps = tilemapMaps(*project, "field");
    REQUIRE_FALSE(maps.empty());
    {
        Transaction rename(*project, "Переименовать", {});
        REQUIRE_MESSAGE(renameTilemap(*project, rename, "field", "meadow", error), error);
        CHECK(rename.commit(history));
    }
    CHECK(tilemapIds(*project) == std::vector<std::string>{"meadow", "house", "tilemap"});
    CHECK_FALSE(project->exists(tilemapPath("field")));
    CHECK(tilemapMaps(*project, "meadow") == maps);
    CHECK(project->document(project->mapPath("meadow"))->dump().find("\"field\"") == std::string::npos);
    CHECK_MESSAGE(describe(*project).empty(), describe(*project));

    // Удаление: тайлмап уходит с карт со всем, что от него; карты разбираются.
    {
        Transaction remove(*project, "Удалить", {});
        deleteTilemap(*project, remove, "meadow");
        CHECK(remove.commit(history));
    }
    CHECK(tilemapIds(*project) == std::vector<std::string>{"house", "tilemap"});
    for (const std::string& mapId : maps) {
        CAPTURE(mapId);
        const data::LoadResult<data::MapDef> map = project->parseMap(mapId);
        REQUIRE_MESSAGE(map.ok(), map.error);
        CHECK(std::find(map.value->tilemaps.begin(), map.value->tilemaps.end(), "meadow") == map.value->tilemaps.end());
        // У дома остаётся тайлмап «house» и нарисованное от него; луг и «Бескрайнее поле» были только на «field».
        const bool onlyField = mapId == "meadow" || mapId == "endless";
        CHECK(map.value->tilemaps.empty() == onlyField);
        for (const data::TileLayerDef& layer : map.value->layers) {
            for (const auto* slots : {&layer.tilesets, &layer.autotiles, &layer.anitiles}) {
                CHECK(std::none_of(slots->begin(), slots->end(),
                                   [](const data::LayerSlot& slot) { return slot.tilemap == "meadow"; }));
            }
            if (onlyField) {
                CHECK(std::all_of(layer.tiles.begin(), layer.tiles.end(),
                                  [](int code) { return code == data::kNoTile; }));
            }
        }
    }
    // Отмена возвращает всё, как было до удаления.
    history.undo(*project);
    CHECK(tilemapIds(*project) == std::vector<std::string>{"meadow", "house", "tilemap"});
    CHECK_MESSAGE(describe(*project).empty(), describe(*project));
}

TEST_CASE("правка тайлмапа отнимает у карт: палитра меньше — клетки очищаются тем же шагом, отмена возвращает") {
    auto project = openDemoCopy("rccfrg-tilemap-losses");
    const std::string meadowPath = project->mapPath("meadow");
    const std::string meadowBefore = data::writeJson(*project->document(meadowPath), data::JsonStyle::Map);
    data::TilemapDef after = field(*project);
    // Без потерь: свойства тайла.
    after.tileset(1)->at(0, 0)->props.terrainTag = 9;
    CHECK(tilemapLosses(*project, "field", &after).empty());
    // Палитра тайлсета 1 — две строки: тайлы строк 2–7 пропадают.
    after.tileset(1)->resize(after.tileset(1)->columns, 2);
    const std::vector<TileLoss> losses = tilemapLosses(*project, "field", &after);
    REQUIRE_FALSE(losses.empty());
    int cells = 0;
    for (const TileLoss& loss : losses) {
        cells += loss.cells;
    }
    CHECK(cells > 0);
    // Удалить тайлмап — карты теряют всё и назначения тоже.
    const std::vector<TileLoss> all = tilemapLosses(*project, "field", nullptr);
    REQUIRE_FALSE(all.empty());
    CHECK(all.front().slots > 0);

    History history;
    Transaction edit(*project, "Палитра", {});
    applyTilemap(*project, edit, after);
    CHECK(edit.commit(history));
    CHECK(field(*project).tileset(1)->rows == 2);
    CHECK(field(*project).tileset(1)->cell(0, 0)->props.terrainTag == 9);
    CHECK_MESSAGE(describe(*project).empty(), describe(*project));
    const data::LoadResult<data::MapDef> meadow = project->parseMap("meadow");
    REQUIRE_MESSAGE(meadow.ok(), meadow.error);
    for (const data::TileLayerDef& layer : meadow.value->layers) {
        for (const int code : layer.tiles) {
            CHECK((data::cellKind(code) != data::CellKind::Tile || data::tileRow(code) < 2));
        }
    }
    history.undo(*project);
    CHECK(data::writeJson(*project->document(meadowPath), data::JsonStyle::Map) == meadowBefore);
    CHECK(field(*project).tileset(1)->rows == 8);
}

TEST_CASE("тенетайлы (доработка M13d): дерево ниже — стволы с карт уходят тем же шагом, «Разбить» — и кроны") {
    auto project = openDemoCopy("rccfrg-shadowtile-losses");
    const std::string meadowPath = project->mapPath("meadow");
    const std::string meadowBefore = data::writeJson(*project->document(meadowPath), data::JsonStyle::Map);
    const auto treeParts = [&](int row) {
        const data::LoadResult<data::MapDef> meadow = project->parseMap("meadow");
        REQUIRE_MESSAGE(meadow.ok(), meadow.error);
        int count = 0;
        for (const data::TileLayerDef& layer : meadow.value->layers) {
            for (const int code : layer.tiles) {
                if (data::cellKind(code) == data::CellKind::Shadowtile &&
                    layer.shadowtiles[static_cast<std::size_t>(data::cellSlot(code))] == data::LayerSlot{"field", 1} &&
                    data::partRow(code) == row) {
                    ++count;
                }
            }
        }
        return count;
    };
    const int crowns = treeParts(0);
    CHECK(crowns > 100);
    CHECK(treeParts(1) == crowns);

    // Дерево 1 × 1: ствол — за краем тенетайла.
    data::TilemapDef after = field(*project);
    REQUIRE(after.shadowtile(1) != nullptr);
    after.shadowtile(1)->height = 1;
    REQUIRE_FALSE(tilemapLosses(*project, "field", &after).empty());
    History history;
    {
        Transaction edit(*project, "Тенетайл", {});
        applyTilemap(*project, edit, after);
        CHECK(edit.commit(history));
    }
    CHECK(treeParts(0) == crowns);
    CHECK(treeParts(1) == 0);
    CHECK_MESSAGE(describe(*project).empty(), describe(*project));

    // «Разбить»: тенетайла нет — назначения и клетки уходят.
    std::erase_if(after.shadowtiles, [](const data::ShadowtileDef& item) { return item.id == 1; });
    {
        Transaction edit(*project, "Разбить", {});
        applyTilemap(*project, edit, after);
        CHECK(edit.commit(history));
    }
    CHECK(treeParts(0) == 0);
    CHECK_MESSAGE(describe(*project).empty(), describe(*project));
    history.undo(*project);
    history.undo(*project);
    CHECK(data::writeJson(*project->document(meadowPath), data::JsonStyle::Map) == meadowBefore);
}

TEST_CASE("тайлмапы карты и назначения слоя: добавить, снять — коды клеток сдвигаются") {
    JsonDocument map = newMapDocument("m", "Карта", 3, 1, {"field"}, SlotLists{{{"field", 1}}, {}, {}, {}}, 0);
    // Тайлмап уже есть; второй — добавляется; переставить.
    CHECK_FALSE(addMapTilemap(map, "field"));
    CHECK(addMapTilemap(map, "house"));
    moveMapTilemap(map, 1, -1);
    CHECK(mapTilemaps(map) == std::vector<std::string>{"house", "field"});
    moveMapTilemap(map, 0, 1);

    // Два автотайла и анитайл на слое ground.
    CHECK(addLayerSlot(map, 0, data::CellKind::Autotile, {"field", 1}) == 0);
    CHECK(addLayerSlot(map, 0, data::CellKind::Autotile, {"house", 2}) == 1);
    CHECK(addLayerSlot(map, 0, data::CellKind::Autotile, {"field", 1}) == 0); // уже назначен
    CHECK(addLayerSlot(map, 0, data::CellKind::Anitile, {"house", 1}) == 0);
    writeMapCells(map, 0, {data::autotileCode(0), data::autotileCode(1), data::anitileCode(0)}, 0, 0, 3, 1);
    CHECK(layerSlotUses(map, 0, data::CellKind::Autotile, 1) == 1);

    // Снять первый автотайл: его клетка пуста, у второго номер назначения — 0.
    CHECK(removeLayerSlot(map, 0, data::CellKind::Autotile, 0) == 1);
    CHECK(mapCells(map, 0) == std::vector<int>{data::kNoTile, data::autotileCode(0), data::anitileCode(0)});
    CHECK(layerSlots(map, 0).autotiles == std::vector<data::LayerSlot>{{"house", 2}});

    // Убрать тайлмап house — со всем, что от него.
    CHECK(mapTilemapUses(map, "house") == 2);
    CHECK(removeMapTilemap(map, "house") == 2);
    CHECK(mapTilemaps(map) == std::vector<std::string>{"field"});
    CHECK(mapCells(map, 0) == std::vector<int>{data::kNoTile, data::kNoTile, data::kNoTile});
    CHECK(layerSlots(map, 0).autotiles.empty());
    CHECK(layerSlots(map, 0).anitiles.empty());
    CHECK(layerSlots(map, 0).tilesets == std::vector<data::LayerSlot>{{"field", 1}});

    // Не больше 64 назначений анитайлов и тенетайлов, 16 — тайлсетов (доработка M13d).
    for (int id = 1; id <= data::kMaxLayerItems; ++id) {
        CHECK(addLayerSlot(map, 1, data::CellKind::Anitile, {"field", id}) == id - 1);
        CHECK(addLayerSlot(map, 1, data::CellKind::Shadowtile, {"field", id}) == id - 1);
    }
    CHECK(addLayerSlot(map, 1, data::CellKind::Anitile, {"field", 99}) == -1);
    CHECK(addLayerSlot(map, 1, data::CellKind::Shadowtile, {"field", 99}) == -1);
    for (int id = 1; id <= data::kMaxLayerTilesets; ++id) {
        (void)addLayerSlot(map, 1, data::CellKind::Tile, {"house", id});
    }
    CHECK(addLayerSlot(map, 1, data::CellKind::Tile, {"field", 99}) == -1);
}

TEST_CASE("источник клетки: код ⇄ источник, кисть переводится на слой с другими назначениями") {
    const SlotLists from{{{"field", 1}, {"house", 2}}, {{"field", 1}}, {{"house", 1}}, {{"field", 1}}};
    const TileRef cell = tileRefOf(from, data::tileCode(1, 3, 2));
    CHECK(cell == TileRef{data::CellKind::Tile, {"house", 2}, 3, 2});
    CHECK(tileRefOf(from, data::autotileCode(0)) == TileRef{data::CellKind::Autotile, {"field", 1}, 0, 0});
    CHECK(tileRefOf(from, data::anitileCode(5)).kind == data::CellKind::Empty); // назначения нет
    CHECK(tileRefOf(from, data::kNoTile).kind == data::CellKind::Empty);

    SlotLists to{{{"house", 2}}, {}, {}, {}};
    CHECK(codeOf(to, cell, false) == data::tileCode(0, 3, 2));
    CHECK_FALSE(codeOf(to, TileRef{data::CellKind::Anitile, {"house", 1}, 0, 0}, false).has_value());

    // Блок со слоя from — на слой to: недостающие назначения добавляются.
    const TileBlock block{3, 1, {data::tileCode(0, 1, 1), data::autotileCode(0), data::anitileCode(0)}};
    int skipped = 0;
    const TileBlock moved = translateBlock(block, from, to, skipped);
    CHECK(skipped == 0);
    CHECK(to.tilesets == std::vector<data::LayerSlot>{{"house", 2}, {"field", 1}});
    CHECK(moved.cells == std::vector<int>{data::tileCode(1, 1, 1), data::autotileCode(0), data::anitileCode(0)});

    // Часть тенетайла: источник — назначение и место части в мультитайле; на другом слое — тот же тенетайл.
    const int part = data::shadowtileCode(0, 1, 2);
    const TileRef piece = tileRefOf(from, part);
    CHECK(piece == TileRef{data::CellKind::Shadowtile, {"field", 1}, 1, 2});
    SlotLists other{{}, {}, {}, {{"house", 4}, {"field", 1}}};
    CHECK(codeOf(other, piece, false) == data::shadowtileCode(1, 1, 2));
    SlotLists none;
    CHECK_FALSE(codeOf(none, piece, false).has_value());
    CHECK(codeOf(none, piece, true) == data::shadowtileCode(0, 1, 2));
    CHECK(none.shadowtiles == std::vector<data::LayerSlot>{{"field", 1}});

    // Места нет — клетка пустая.
    SlotLists full;
    for (int id = 1; id <= data::kMaxLayerItems; ++id) {
        full.anitiles.push_back({"other", id});
    }
    const TileBlock dropped = translateBlock(TileBlock::single(data::anitileCode(0)), from, full, skipped);
    CHECK(skipped == 1);
    CHECK(dropped.cells == std::vector<int>{data::kNoTile});
}

TEST_CASE("«Заменить тайл…»: тайл карты становится автотайлом одним шагом, назначение добавляется") {
    auto project = openDemoCopy("rccfrg-tilemap-replace");
    JsonDocument map = *project->document(project->mapPath("meadow"));
    const SlotLists ground = layerSlots(map, 0);
    REQUIRE_FALSE(ground.tilesets.empty());
    // Самый частый тайл слоя ground.
    const std::vector<int> cells = mapCells(map, 0);
    REQUIRE_FALSE(cells.empty());
    const int code = cells.front();
    REQUIRE(data::cellKind(code) == data::CellKind::Tile);
    const TileRef from = tileRefOf(ground, code);
    const int before = countMapTiles(map, 0, from);
    CHECK(before == countCode(map, 0, code));
    REQUIRE(before > 0);
    // Анитайл тайлмапа field, которого у слоя ещё нет, — назначение добавится.
    const data::TilemapDef& tilemap = field(*project);
    REQUIRE_FALSE(tilemap.anitiles.empty());
    const TileRef to{data::CellKind::Anitile, {"field", tilemap.anitiles.front().id}, 0, 0};
    int skippedLayers = 0;
    CHECK(replaceMapTiles(map, 0, from, to, &skippedLayers) == before);
    CHECK(skippedLayers == 0);
    CHECK(countMapTiles(map, 0, from) == 0);
    CHECK(countMapTiles(map, 0, to) >= before);
    CHECK(countMapTiles(map, std::nullopt, to) >= before);
    project->setDocument(project->mapPath("meadow"), map);
    CHECK_MESSAGE(describe(*project).empty(), describe(*project));
}

namespace {

// Свойства тайла t старого тайлсета (раздел "tiles" записи тайлсета).
data::TileProps legacyProps(const JsonDocument& tileset, int tile) {
    data::TileProps props;
    const std::string key = std::to_string(tile);
    if (!tileset.contains("tiles") || !tileset["tiles"].contains(key)) {
        return props;
    }
    const JsonDocument& entry = tileset["tiles"][key];
    const std::string passage = stringOr(entry, "passage", "passable");
    props.passage = passage == "blocked" ? data::Passage::Blocked
                    : passage == "above" ? data::Passage::Above
                                         : data::Passage::Passable;
    if (entry.contains("blockedSides")) {
        for (const JsonDocument& side : entry["blockedSides"]) {
            const std::string name = side.get<std::string>();
            props.blockedSides |= data::sideBit(name == "up"     ? data::Direction::Up
                                                : name == "down" ? data::Direction::Down
                                                : name == "left" ? data::Direction::Left
                                                                 : data::Direction::Right);
        }
    }
    props.terrainTag = intOr(entry, "terrainTag", 0);
    return props;
}

// Левый верхний пиксель ячейки: файл и координаты.
struct Pixel {
    std::string image;
    int x = 0;
    int y = 0;

    friend bool operator==(const Pixel&, const Pixel&) = default;
};

Pixel legacyPixel(const JsonDocument& tileset, int tile) {
    const int columns = intOr(tileset, "columns", 1);
    const int size = intOr(tileset, "tileSize", 48);
    const int margin = intOr(tileset, "margin", 0);
    const int spacing = intOr(tileset, "spacing", 0);
    return {stringOr(tileset, "image"), margin + (tile % columns) * (size + spacing),
            margin + (tile / columns) * (size + spacing)};
}

Pixel tablePixel(const data::MapTileTable& table, int cell) {
    REQUIRE(cell >= 0);
    const data::ImageCell& source = table.cells()[static_cast<std::size_t>(cell)];
    const data::MasterImage& image = table.images()[static_cast<std::size_t>(source.image)];
    return {image.path, data::masterCellX(image, source.column), data::masterCellY(image, source.row)};
}

// Старый тайл (или клетка набора автотайлов, код -1 - ID) и тайл таблицы — одни и те же пиксели и свойства.
void checkSameTile(const JsonDocument& tileset, int legacyCode, const data::MapTileTable& table, int tileIndex) {
    const data::TableTile* tile = table.tile(tileIndex);
    REQUIRE(tile != nullptr);
    if (legacyCode <= -2) {
        // Набор автотайлов: блок от тайла набора, свойства — его тайла.
        const int setId = -1 - legacyCode;
        const JsonDocument* set = nullptr;
        for (const JsonDocument& candidate : tileset["autotiles"]) {
            if (intOr(candidate, "id", 0) == setId) {
                set = &candidate;
            }
        }
        REQUIRE(set != nullptr);
        const int first = intOr(*set, "tile", 0);
        const int columns = intOr(tileset, "columns", 1);
        CHECK(tile->kind == data::CellKind::Autotile);
        CHECK(tile->frames == intOr(*set, "frames", 1));
        CHECK(tile->props == legacyProps(tileset, first));
        for (int frame = 0; frame < tile->frames; ++frame) {
            for (int row = 0; row < data::kAutotileBlockRows; ++row) {
                for (int column = 0; column < data::kAutotileBlockColumns; ++column) {
                    const int legacy = first + row * columns + frame * data::kAutotileBlockColumns + column;
                    CHECK(tablePixel(table, tile->blockCell(frame, column, row)) == legacyPixel(tileset, legacy));
                }
            }
        }
        return;
    }
    const data::TileProps props = legacyProps(tileset, legacyCode);
    CHECK(tile->props == props);
    const std::string key = std::to_string(legacyCode);
    const bool animated =
        tileset.contains("tiles") && tileset["tiles"].contains(key) && tileset["tiles"][key].contains("animation");
    if (animated) {
        // Анимированный тайл: кадры — тайлы подряд, теперь анитайл.
        const JsonDocument& animation = tileset["tiles"][key]["animation"];
        CHECK(tile->kind == data::CellKind::Anitile);
        CHECK(tile->frames == intOr(animation, "frames", 1));
        CHECK(tile->frameTime == intOr(animation, "frameTime", 1));
        for (int frame = 0; frame < tile->frames; ++frame) {
            CHECK(tablePixel(table, tile->frameCell(frame)) == legacyPixel(tileset, legacyCode + frame));
        }
        return;
    }
    CHECK(tile->kind == data::CellKind::Tile);
    CHECK(tablePixel(table, tile->frameCell(0)) == legacyPixel(tileset, legacyCode));
}

} // namespace

TEST_CASE("перевод старого демо (M11a): проходимость и пиксели каждой клетки и тайла события — как до перевода") {
    // Демо до M11 — data/database/tilesets.json и папка карт версии 2 целиком (копия в данных тестов): карт,
    // добавленных в демо позже, в старом проекте нет.
    const std::filesystem::path legacy = std::filesystem::path(RCCFRG_EDITOR_TEST_DATA) / "legacy-tilesets";
    test::TempFolder dir("rccfrg-tilemap-migrate-demo");
    std::filesystem::copy(RCCFRG_DEMO_DIR, dir, std::filesystem::copy_options::recursive);
    std::filesystem::remove_all(dir / "data/tilemaps");
    std::filesystem::remove_all(dir / "data/maps");
    std::filesystem::copy(legacy / "maps", dir / "data/maps", std::filesystem::copy_options::recursive);
    std::filesystem::copy_file(legacy / "tilesets.json", dir / "data/database/tilesets.json");
    std::vector<std::string> mapIds;
    for (const auto& entry : std::filesystem::directory_iterator(legacy / "maps")) {
        if (entry.path().filename() != "index.json") {
            mapIds.push_back(entry.path().stem().string());
        }
    }
    std::sort(mapIds.begin(), mapIds.end());
    REQUIRE(mapIds == std::vector<std::string>{"house", "meadow"});
    auto project = openDir(std::move(dir));
    REQUIRE(hasLegacyTilesets(*project));
    CHECK_FALSE(describe(*project).empty()); // старый формат — проект с ошибками

    // Старые документы — до перевода.
    const JsonDocument tilesets = *project->document(kLegacyTilesetsPath);
    std::map<std::string, JsonDocument> before;
    for (const std::string& id : mapIds) {
        before[id] = *project->document(project->mapPath(id));
    }

    History history;
    Transaction edit(*project, "Перевод", {});
    const TilesetMigration migration = migrateLegacyTilesets(*project, edit);
    REQUIRE_MESSAGE(migration.error.empty(), migration.error);
    CHECK(edit.commit(history));
    CHECK(migration.tilemaps == 1);
    CHECK(migration.maps == 2);
    CHECK(migration.anitiles == 1);
    CHECK_FALSE(hasLegacyTilesets(*project));
    CHECK_MESSAGE(describe(*project).empty(), describe(*project));

    const JsonDocument& tileset = tilesets["tilesets"][0];
    int checkedCells = 0;
    int checkedEvents = 0;
    for (const std::string& id : mapIds) {
        INFO(id);
        const data::LoadResult<data::MapDef> map = project->parseMap(id);
        REQUIRE_MESSAGE(map.ok(), map.error);
        const data::MapTileTable table(*map.value, project->tilemaps(), data::MapTileTable::Scope::Used);
        const JsonDocument& old = before[id];
        REQUIRE(old["layers"].size() == map.value->layers.size());
        for (std::size_t layer = 0; layer < map.value->layers.size(); ++layer) {
            const JsonDocument& oldTiles = old["layers"][layer]["tiles"];
            REQUIRE(oldTiles.size() == map.value->layers[layer].tiles.size());
            for (std::size_t i = 0; i < oldTiles.size(); ++i) {
                const int legacyCode = oldTiles[i].get<int>();
                const int code = map.value->layers[layer].tiles[i];
                if (legacyCode == data::kNoTile) {
                    CHECK(code == data::kNoTile);
                    continue;
                }
                checkSameTile(tileset, legacyCode, table, table.tileOf(layer, code));
                ++checkedCells;
            }
        }
        // Тайлы событий.
        for (const JsonDocument& oldEvent : old["events"]) {
            const data::MapEventDef* event = nullptr;
            for (const data::MapEventDef& candidate : map.value->events) {
                if (candidate.id == intOr(oldEvent, "id", 0)) {
                    event = &candidate;
                }
            }
            REQUIRE(event != nullptr);
            for (std::size_t page = 0; page < oldEvent["pages"].size(); ++page) {
                const JsonDocument& graphic = oldEvent["pages"][page].contains("graphic")
                                                  ? oldEvent["pages"][page]["graphic"]
                                                  : JsonDocument::object();
                if (!graphic.contains("tile")) {
                    CHECK(event->pages[page].graphic.tile.empty());
                    continue;
                }
                checkSameTile(tileset, graphic["tile"].get<int>(), table,
                              table.eventTile(event->pages[page].graphic.tile));
                ++checkedEvents;
            }
        }
    }
    CHECK(checkedCells > 1000);
    CHECK(checkedEvents >= 1);

    // Отмена — проект снова старого формата, файлы на месте.
    history.undo(*project);
    CHECK(hasLegacyTilesets(*project));
    CHECK_FALSE(project->exists(tilemapPath("field")));
}

TEST_CASE("перевод старого проекта: размер тайла не 48 — ошибка, ничего не меняется") {
    LegacyTileset out;
    const JsonDocument tileset = JsonDocument::parse(R"({ "id": "big", "image": "assets/tilesets/big.png",
        "tileSize": 32, "columns": 4, "rows": 4 })");
    CHECK(convertLegacyTileset(tileset, out).find("32") != std::string::npos);
    // Сетка больше 10 кусков 64×64.
    const JsonDocument huge = JsonDocument::parse(R"({ "id": "huge", "image": "assets/tilesets/huge.png",
        "tileSize": 48, "columns": 640, "rows": 128 })");
    CHECK_FALSE(convertLegacyTileset(huge, out).empty());
    // Сетка 100×70 — четыре куска: 64×64, 36×64, 64×6, 36×6.
    const JsonDocument wide = JsonDocument::parse(R"({ "id": "wide", "image": "assets/tilesets/wide.png",
        "tileSize": 48, "columns": 100, "rows": 70 })");
    REQUIRE(convertLegacyTileset(wide, out).empty());
    REQUIRE(out.tilemap.tilesets.size() == 4);
    CHECK(out.tilemap.tilesets[1].columns == 36);
    CHECK(out.tilemap.tilesets[2].rows == 6);
    CHECK(out.tiles.at(99) == data::EventTileRef{"wide", 2, 35, 0, 0});
    CHECK(out.tiles.at(64 * 100) == data::EventTileRef{"wide", 3, 0, 0, 0});
}
