#include <rccfrg/data/autotile.hpp>
#include <rccfrg/data/map.hpp>
#include <rccfrg/data/tile_table.hpp>
#include <rccfrg/data/tilemap.hpp>

#include <doctest/doctest.h>

#include <array>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

using namespace rccfrg::data;

namespace {

std::span<const std::uint8_t> bytes(std::string_view text) {
    return {reinterpret_cast<const std::uint8_t*>(text.data()), text.size()};
}

bool contains(const std::string& text, std::string_view part) {
    return text.find(part) != std::string::npos;
}

// Тайлмап с двумя автотайлами (M11a): дорожка — блок от ячейки (0, 4), вода — от (2, 4), три кадра.
constexpr std::string_view kTilemap = R"({
  "format": "rccfrg.tilemap", "version": 1, "id": "field",
  "images": [ { "path": "assets/tilesets/field.png", "margin": 1, "spacing": 2 } ],
  "autotiles": { "columns": 8, "rows": 1,
                 "items": [ { "id": 1, "at": [0, 0], "name": "Дорожка", "src": [0, 0, 4], "layout": "quarters",
                              "terrainTag": 2 },
                            { "id": 2, "at": [1, 0], "name": "Вода", "src": [0, 2, 4], "frames": 3, "frameTime": 20,
                              "passage": "blocked", "terrainTag": 1 } ] }
})";

std::string replaced(std::string_view text, std::string_view from, std::string_view to) {
    std::string result(text);
    const std::size_t at = result.find(from);
    REQUIRE(at != std::string::npos);
    result.replace(at, from.size(), to);
    return result;
}

} // namespace

TEST_CASE("Автотайлы: раздел тайлмапа, блок кадра и свойства") {
    const auto result = parseTilemap(bytes(kTilemap), "field.json");
    REQUIRE_MESSAGE(result.ok(), result.error);
    const TilemapDef& tilemap = *result.value;
    REQUIRE(tilemap.autotiles.size() == 2);
    CHECK(tilemap.autotilePalette == PaletteSize{8, 1});
    const AutotileDef* path = tilemap.autotile(1);
    REQUIRE(path != nullptr);
    CHECK(path->name == "Дорожка");
    CHECK(path->src == ImageCell{0, 0, 4});
    CHECK(path->layout == AutotileLayout::Quarters);
    CHECK(path->frames == 1);
    CHECK(path->props.terrainTag == 2);
    CHECK(path->props.passage == Passage::Passable);
    const AutotileDef* water = tilemap.autotile(2);
    REQUIRE(water != nullptr);
    CHECK(water->x == 1);
    CHECK(water->frames == 3);
    CHECK(water->frameTime == 20);
    CHECK(water->props.passage == Passage::Blocked);
    // Кадр k — блок через 2·k столбцов.
    CHECK(water->blockCell(0, 1, 2) == ImageCell{0, 3, 6});
    CHECK(water->blockCell(2, 0, 0) == ImageCell{0, 6, 4});
    CHECK(tilemap.autotile(3) == nullptr);

    CHECK(cellKind(autotileCode(1)) == CellKind::Autotile);
    CHECK(cellSlot(autotileCode(1)) == 1);
    CHECK_FALSE(isAutotileCode(kNoTile));
    CHECK_FALSE(isAutotileCode(anitileCode(0)));
}

TEST_CASE("Автотайлы: ошибки с путём до поля") {
    const auto check = [](std::string_view from, std::string_view to, std::string_view part) {
        const std::string error = parseTilemap(bytes(replaced(kTilemap, from, to)), "t").error;
        INFO(error);
        CHECK(contains(error, part));
    };
    check(R"("id": 2)", R"("id": 1)", "«autotiles.items[1].id»");
    check(R"("at": [1, 0])", R"("at": [0, 0])", "«autotiles.items[1].at»");
    check(R"("at": [1, 0])", R"("at": [8, 0])", "«autotiles.items[1].at");
    check(R"("frames": 3)", R"("frames": 17)", "«autotiles.items[1].frames»");
    check(R"("layout": "quarters")", R"("layout": "blob")", "«autotiles.items[0].layout»");
    check(R"("src": [0, 0, 4])", R"("src": [1, 0, 4])", "«autotiles.items[0].src[0]»");
}

TEST_CASE("Автотайлы: коды в слоях карты, таблица — шесть ячеек на кадр") {
    constexpr std::string_view kMap = R"({
      "format": "rccfrg.map", "version": 3, "id": "pond", "width": 3, "height": 2, "tilemaps": ["field"],
      "layers": [ { "name": "ground",
                    "autotiles": [ { "tilemap": "field", "autotile": 2 }, { "tilemap": "field", "autotile": 1 } ],
                    "tiles": [-1, 65536, 65536, 65537, 65536, -1] } ] })";
    const auto map = parseMap(bytes(kMap), "pond.json");
    REQUIRE_MESSAGE(map.ok(), map.error);
    CHECK(map.value->tileAt(0, 1, 0) == autotileCode(0));
    CHECK(map.value->tileAt(0, 0, 1) == autotileCode(1));

    const auto tilemap = parseTilemap(bytes(kTilemap), "t");
    REQUIRE(tilemap.ok());
    TilemapDatabase tilemaps;
    tilemaps.tilemaps.push_back(*tilemap.value);
    CHECK(validateMapTiles(*map.value, tilemaps).empty());

    const MapTileTable table(*map.value, tilemaps, MapTileTable::Scope::Used);
    const TableTile* water = table.tile(0, autotileCode(0));
    REQUIRE(water != nullptr);
    CHECK(water->kind == CellKind::Autotile);
    CHECK(water->frames == 3);
    CHECK(water->cells.size() == 18);
    CHECK(water->props.passage == Passage::Blocked);
    CHECK(table.cells()[static_cast<std::size_t>(water->blockCell(1, 1, 2))] == ImageCell{0, 5, 6});
    const TableTile* path = table.tile(0, autotileCode(1));
    REQUIRE(path != nullptr);
    CHECK(path->cells.size() == 6);

    // Автотайла 2 в тайлмапе нет — ошибка сверки называет назначение слоя.
    tilemaps.tilemaps.front().autotiles.pop_back();
    CHECK(contains(validateMapTiles(*map.value, tilemaps), "автотайла 2 нет в тайлмапе \"field\""));

    // Номер назначения за списком слоя — ошибка разбора.
    const auto tooBig = parseMap(bytes(replaced(kMap, "65537, 65536, -1", "65538, 65536, -1")), "pond.json");
    CHECK(contains(tooBig.error, "«layers[0].tiles[3]»"));
}

TEST_CASE("Автотайлы: соседи клетки, за краем — свои") {
    // . W W
    // W W .
    const std::vector<int> cells{0, -2, -2, -2, -2, 0};
    // (1, 0): слева чужой, справа свой, снизу свой, по диагонали вниз-влево свой, вниз-вправо чужой,
    // сверху — край карты.
    const std::uint8_t mask = autotileNeighbors(cells, 3, 2, 1, 0);
    CHECK(mask ==
          (kNeighborUp | kNeighborUpLeft | kNeighborUpRight | kNeighborRight | kNeighborDown | kNeighborDownLeft));
    // Одна клетка карты 1×1 — со всех сторон край: середина.
    const std::vector<int> single{-2};
    CHECK(autotileNeighbors(single, 1, 1, 0, 0) == 0xFF);
    CHECK(autotileNeighbors(cells, 3, 2, 5, 5) == 0); // клетка за краем
}

TEST_CASE("Автотайлы: на зацикленной оси сосед за краем — с другой стороны (M13c)") {
    // . W W
    // W W .
    const std::vector<int> cells{0, -2, -2, -2, -2, 0};
    // (2, 0) по X без края: справа — (0, 0) чужой, вниз-вправо — (0, 1) свой; сверху — край (по Y не зациклено).
    CHECK(autotileNeighbors(cells, 3, 2, 2, 0, true, false) ==
          (kNeighborUp | kNeighborUpLeft | kNeighborUpRight | kNeighborLeft | kNeighborDownLeft | kNeighborDownRight));
    // По обеим осям: сверху — (2, 1) чужой, вверх-влево — (1, 1) свой, вверх-вправо — (0, 1) свой.
    CHECK(autotileNeighbors(cells, 3, 2, 2, 0, true, true) ==
          (kNeighborUpLeft | kNeighborUpRight | kNeighborLeft | kNeighborDownLeft | kNeighborDownRight));
    // Карта: зацикливание берётся из неё.
    MapDef map;
    map.width = 3;
    map.height = 2;
    map.layers.push_back({});
    map.layers[0].tiles = cells;
    CHECK(autotileNeighbors(map, 0, 2, 0) == autotileNeighbors(cells, 3, 2, 2, 0));
    map.loop = MapLoop::Both;
    CHECK(autotileNeighbors(map, 0, 2, 0) == autotileNeighbors(cells, 3, 2, 2, 0, true, true));
}

TEST_CASE("Автотайлы: форма по всем 256 сочетаниям соседей — 47 форм из четвертинок") {
    std::set<std::array<std::tuple<int, int>, 4>> shapes;
    for (int mask = 0; mask < 256; ++mask) {
        const auto n = static_cast<std::uint8_t>(mask);
        const std::array<AutotileQuarter, 4> quarters = autotileQuarters(n);
        std::array<std::tuple<int, int>, 4> key{};
        for (int q = 0; q < 4; ++q) {
            const AutotileQuarter& quarter = quarters[static_cast<std::size_t>(q)];
            // Четвертинка — в блоке 4×6 и из той же половины тайла, что её место в клетке.
            CHECK(quarter.x >= 0);
            CHECK(quarter.x < 4);
            CHECK(quarter.y >= 0);
            CHECK(quarter.y < 6);
            CHECK(quarter.x % 2 == q % 2);
            CHECK(quarter.y % 2 == q / 2);
            // Значок набора (тайл 0 строки 0) в клетку не попадает.
            CHECK_FALSE((quarter.x < 2 && quarter.y < 2));
            key[static_cast<std::size_t>(q)] = {quarter.x, quarter.y};
        }
        shapes.insert(key);

        // Сосед по диагонали важен, только когда оба соседа сбоку свои.
        const struct {
            std::uint8_t vertical;
            std::uint8_t horizontal;
            std::uint8_t diagonal;
        } kQuadrants[] = {{kNeighborUp, kNeighborLeft, kNeighborUpLeft},
                          {kNeighborUp, kNeighborRight, kNeighborUpRight},
                          {kNeighborDown, kNeighborLeft, kNeighborDownLeft},
                          {kNeighborDown, kNeighborRight, kNeighborDownRight}};
        for (int q = 0; q < 4; ++q) {
            const auto& quadrant = kQuadrants[q];
            const bool sides = (n & quadrant.vertical) != 0 && (n & quadrant.horizontal) != 0;
            const auto flipped = static_cast<std::uint8_t>(n ^ quadrant.diagonal);
            const bool same =
                autotileQuarters(flipped)[static_cast<std::size_t>(q)] == quarters[static_cast<std::size_t>(q)];
            CHECK(same == !sides);
        }
    }
    CHECK(shapes.size() == 47);

    // Середина — внутренние четвертинки рамки, одиночная клетка — внешние углы рамки, внутренние углы —
    // тайл 1 строки 0.
    CHECK(autotileQuarters(0xFF) == std::array<AutotileQuarter, 4>{{{2, 4}, {1, 4}, {2, 3}, {1, 3}}});
    CHECK(autotileQuarters(0) == std::array<AutotileQuarter, 4>{{{0, 2}, {3, 2}, {0, 5}, {3, 5}}});
    const auto cross = static_cast<std::uint8_t>(kNeighborUp | kNeighborDown | kNeighborLeft | kNeighborRight);
    CHECK(autotileQuarters(cross) == std::array<AutotileQuarter, 4>{{{2, 0}, {3, 0}, {2, 1}, {3, 1}}});
    // Берег сверху: верхние четвертинки — край рамки сверху, нижние — середина.
    const auto shore = static_cast<std::uint8_t>(0xFF & ~(kNeighborUp | kNeighborUpLeft | kNeighborUpRight));
    CHECK(autotileQuarters(shore) == std::array<AutotileQuarter, 4>{{{2, 2}, {1, 2}, {2, 3}, {1, 3}}});
}
