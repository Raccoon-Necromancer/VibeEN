// Автотайлы в редакторе (M5e): наборы в документе тайлсета, «Заменить тайл…», места использования
// набора на картах, кисть, заливка и пипетка с кодами наборов.

#include <rccfrg/editor/map_documents.hpp>
#include <rccfrg/editor/project.hpp>
#include <rccfrg/editor/tile_ops.hpp>
#include <rccfrg/editor/tileset_documents.hpp>
#include <rccfrg/test/temp_folder.hpp>

#include <rccfrg/gameplay/project_check.hpp>

#include <doctest/doctest.h>

#include <filesystem>
#include <string>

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

DemoProject openDemoCopy(const char* name) {
    test::TempFolder dir(name);
    std::filesystem::copy(RCCFRG_DEMO_DIR, dir, std::filesystem::copy_options::recursive);
    auto opened = EditorProject::open((dir / "game.rccfrg").string());
    REQUIRE_MESSAGE(opened.ok(), opened.error);
    return {std::move(dir), std::move(*opened.value)};
}

std::string describe(EditorProject& project) {
    std::string text;
    for (const gameplay::ProjectIssue& issue : gameplay::checkProject(project.projectFile(), project.files()).issues) {
        text += issue.message + "\n";
    }
    return text;
}

// Тайлсет демо в документе проекта (для правки).
JsonDocument& demoTileset(EditorProject& project) {
    JsonDocument* document = project.edit(kTilesetsPath);
    REQUIRE(document != nullptr);
    const int index = tilesetIndex(*document, "field");
    REQUIRE(index >= 0);
    return (*document)["tilesets"][static_cast<std::size_t>(index)];
}

} // namespace

TEST_CASE("наборы автотайлов в документе тайлсета: новый, кадры, имя, удаление — файл разбирается") {
    auto project = openDemoCopy("rccfrg-autotile-tileset");
    const JsonDocument* current = project->document(kTilesetsPath);
    REQUIRE(current != nullptr);
    const std::string before = data::writeJson(*current, data::JsonStyle::Compact);
    JsonDocument document = *current;
    JsonDocument& tileset = document["tilesets"][static_cast<std::size_t>(tilesetIndex(document, "field"))];
    const int existing = static_cast<int>(autotilesOf(tileset).size());

    const int first = addAutotile(tileset, "Песок", 0);
    const int second = addAutotile(tileset, "Глина", 2);
    CHECK(second == first + 1);
    CHECK(autotileIndex(tileset, second) == existing + 1);
    CHECK(checkTilesets(document).empty());

    setAutotileName(tileset, first, "Пляж");
    setAutotileFrames(tileset, second, 3, 15);
    CHECK(checkTilesets(document).empty());
    const std::vector<data::AutotileDef> autotiles = autotilesOf(tileset);
    CHECK(autotiles[static_cast<std::size_t>(existing)].name == "Пляж");
    CHECK(autotiles[static_cast<std::size_t>(existing) + 1].frames == 3);
    CHECK(autotiles[static_cast<std::size_t>(existing) + 1].frameTime == 15);
    // Ключи набора — в порядке формата, набор — одной строкой.
    const std::string written = data::writeJson(document, data::JsonStyle::Compact);
    CHECK(written.find(R"({ "id": )" + std::to_string(second) +
                       R"(, "name": "Глина", "tile": 2, "layout": "quarters", "frames": 3, "frameTime": 15 })") !=
          std::string::npos);
    CHECK(written.find("\"autotiles\"") < written.find("\"tiles\""));

    // Кадры не помещаются (2 + 4·2 > 8 столбцов) — ошибка с путём до поля.
    setAutotileFrames(tileset, second, 4, 15);
    CHECK(checkTilesets(document).find("autotiles[" + std::to_string(existing + 1) + "].frames") != std::string::npos);
    setAutotileTile(tileset, second, 7); // блок не помещается по ширине
    CHECK(checkTilesets(document).find("autotiles[" + std::to_string(existing + 1) + "].tile") != std::string::npos);

    // Без наборов — файл побайтно прежний.
    removeAutotile(tileset, first);
    removeAutotile(tileset, second);
    CHECK(data::writeJson(document, data::JsonStyle::Compact) == before);
}

TEST_CASE("«Заменить тайл…»: тайл карты становится набором одним шагом, места использования набора") {
    auto project = openDemoCopy("rccfrg-autotile-replace");
    JsonDocument& tileset = demoTileset(*project);
    const int sand = addAutotile(tileset, "Песок", 0);
    const int code = data::autotileCode(sand);

    const std::string meadow = project->mapPath("meadow");
    JsonDocument* map = project->edit(meadow);
    REQUIRE(map != nullptr);
    const std::string original = data::writeJson(*map, data::JsonStyle::Map);
    // Трава (тайл 0) нижнего слоя — набором; на других слоях травы нет.
    const int grass = countMapCells(*map, 0, 0);
    CHECK(grass > 0);
    CHECK(countMapCells(*map, std::nullopt, 0) == grass + countMapCells(*map, 1, 0) + countMapCells(*map, 2, 0));
    CHECK(replaceMapCells(*map, 0, 0, code) == grass);
    CHECK(countMapCells(*map, 0, 0) == 0);
    CHECK(countMapCells(*map, 0, code) == grass);
    CHECK(replaceMapCells(*map, 0, 0, code) == 0); // заменять больше нечего

    // Карта с кодом набора разбирается и проходит проверку проекта.
    CHECK(describe(*project).empty());
    const auto parsed = project->parseMap("meadow");
    REQUIRE_MESSAGE(parsed.ok(), parsed.error);

    const std::vector<AutotileUse> uses = autotileUses(*project, "field", sand);
    REQUIRE(uses.size() == 1);
    CHECK(uses[0].map == "meadow");
    CHECK(uses[0].path == meadow);
    CHECK(uses[0].cells == grass);
    CHECK(autotileUses(*project, "field", sand + 1).empty());

    // Набор удалён, а клетки остались — ошибка проверки с клеткой.
    removeAutotile(demoTileset(*project), sand);
    CHECK(describe(*project).find("набора автотайлов " + std::to_string(sand)) != std::string::npos);

    // Обратная замена — карта побайтно прежняя.
    map = project->edit(meadow);
    CHECK(replaceMapCells(*map, std::nullopt, code, 0) == grass);
    CHECK(data::writeJson(*map, data::JsonStyle::Map) == original);
}

TEST_CASE("кисть, заливка, копия блока и пипетка переносят код набора") {
    const int water = data::autotileCode(2);
    std::vector<int> cells(16, 0);
    GridRef grid{cells, 4, 4};
    // Прямоугольник набором, затем заливка соседней области набором — две области одного набора
    // сливаются (форму подберёт тайлмап).
    CHECK(fillRect(grid, TileBlock::single(water), {0, 0, 2, 2}) == CellRect{0, 0, 2, 2});
    CHECK(floodFill(grid, TileBlock::single(water), 3, 3) == CellRect{0, 0, 4, 4});
    for (const int cell : cells) {
        CHECK(cell == water);
    }
    // Ластик посередине.
    CHECK(applyStamp(grid, TileBlock::single(data::kNoTile), 1, 1) == CellRect{1, 1, 1, 1});
    // Заливка набора заливает связную область набора, а не пустую клетку.
    CHECK(floodFill(grid, TileBlock::single(data::autotileCode(1)), 0, 0).width == 4);
    CHECK(cells[5] == data::kNoTile);
    const TileBlock block = copyBlock(cells, 4, 4, {0, 0, 2, 2});
    CHECK(block.at(0, 0) == data::autotileCode(1));
    CHECK(block.at(1, 1) == data::kNoTile);
}
