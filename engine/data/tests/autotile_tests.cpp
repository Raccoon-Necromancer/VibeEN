#include <rccfrg/data/autotile.hpp>
#include <rccfrg/data/map.hpp>
#include <rccfrg/data/tileset.hpp>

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

// Тайлсет 8×7: вода — блок от тайла 34 (строка 4, столбец 2) с тремя кадрами, дорожка — от тайла 32.
constexpr std::string_view kTilesets = R"({
  "format": "rccfrg.tilesets", "version": 1,
  "tilesets": [ { "id": "field", "image": "assets/tilesets/field.png", "tileSize": 48, "columns": 8, "rows": 7,
                  "tiles": { "34": { "passage": "blocked", "terrainTag": 1 }, "32": { "terrainTag": 2 } },
                  "autotiles": [ { "id": 1, "name": "Дорожка", "tile": 32, "layout": "quarters" },
                                 { "id": 2, "name": "Вода", "tile": 34, "frames": 3, "frameTime": 20 } ] } ]
})";

std::string replaced(std::string_view text, std::string_view from, std::string_view to) {
    std::string result(text);
    const std::size_t at = result.find(from);
    REQUIRE(at != std::string::npos);
    result.replace(at, from.size(), to);
    return result;
}

} // namespace

TEST_CASE("Автотайлы: наборы в тайлсете и свойства клетки набора") {
    const auto result = parseTilesets(bytes(kTilesets), "tilesets.json");
    REQUIRE_MESSAGE(result.ok(), result.error);
    const TilesetDef& tileset = result.value->tilesets.front();
    REQUIRE(tileset.autotiles.size() == 2);
    const AutotileDef* path = tileset.autotile(1);
    REQUIRE(path != nullptr);
    CHECK(path->name == "Дорожка");
    CHECK(path->tile == 32);
    CHECK(path->layout == AutotileLayout::Quarters);
    CHECK(path->frames == 1);
    const AutotileDef* water = tileset.autotile(2);
    REQUIRE(water != nullptr);
    CHECK(water->frames == 3);
    CHECK(water->frameTime == 20);
    CHECK(tileset.autotile(3) == nullptr);

    // Код набора: -1 - ID; свойства клетки — свойства тайла tile набора.
    CHECK(autotileCode(1) == -2);
    CHECK(autotileIdOf(-3) == 2);
    CHECK_FALSE(isAutotileCode(kNoTile));
    CHECK(tileset.props(autotileCode(2)).passage == Passage::Blocked);
    CHECK(tileset.props(autotileCode(2)).terrainTag == 1);
    CHECK(tileset.props(autotileCode(1)).terrainTag == 2);
    CHECK(tileset.props(autotileCode(7)).passage == Passage::Passable); // набора нет
}

TEST_CASE("Автотайлы: ошибки с путём до поля") {
    const auto error = [](const std::string& text) { return parseTilesets(bytes(text), "t").error; };
    CHECK(contains(error(replaced(kTilesets, R"("id": 2)", R"("id": 1)")),
                   "«tilesets[0].autotiles[1].id»: набор с ID 1 уже есть"));
    // Блок 2×3 от тайла 54 (строка 6) не помещается по высоте.
    CHECK(contains(error(replaced(kTilesets, R"("tile": 34)", R"("tile": 54)")),
                   "«tilesets[0].autotiles[1].tile»: блок набора"));
    // Блок от столбца 7 не помещается по ширине.
    CHECK(contains(error(replaced(kTilesets, R"("tile": 32)", R"("tile": 39)")), "«tilesets[0].autotiles[0].tile»"));
    // Четыре кадра от столбца 2: 2 + 4·2 > 8.
    CHECK(
        contains(error(replaced(kTilesets, R"("frames": 3)", R"("frames": 4)")), "«tilesets[0].autotiles[1].frames»"));
    CHECK(contains(error(replaced(kTilesets, R"("layout": "quarters")", R"("layout": "blob")")),
                   "«tilesets[0].autotiles[0].layout»"));
    CHECK(contains(error(replaced(kTilesets, R"("tileSize": 48)", R"("tileSize": 47)")),
                   "«tilesets[0].tileSize»: у тайлсета с автотайлами размер тайла должен быть чётным"));
    CHECK(contains(error(replaced(kTilesets, R"("tile": 32)", R"("tile": 56)")), "«tilesets[0].autotiles[0].tile»"));
}

TEST_CASE("Автотайлы: коды наборов в слоях карты") {
    constexpr std::string_view kMap = R"({
      "format": "rccfrg.map", "version": 2, "id": "pond", "width": 3, "height": 2, "tileset": "field",
      "layers": [ { "name": "ground", "tiles": [0, -3, -3, -2, -3, -1] } ] })";
    const auto map = parseMap(bytes(kMap), "pond.json");
    REQUIRE_MESSAGE(map.ok(), map.error);
    CHECK(map.value->tileAt(0, 1, 0) == autotileCode(2));
    CHECK(map.value->tileAt(0, 0, 1) == autotileCode(1));

    const auto tilesets = parseTilesets(bytes(kTilesets), "t");
    REQUIRE(tilesets.ok());
    CHECK(validateMapTiles(*map.value, tilesets.value->tilesets.front()).empty());

    // Набора 3 в тайлсете нет — ошибка с клеткой.
    const auto missing = parseMap(bytes(replaced(kMap, "-2, -3, -1", "-4, -3, -1")), "pond.json");
    REQUIRE(missing.ok());
    const std::string error = validateMapTiles(*missing.value, tilesets.value->tilesets.front());
    CHECK(contains(error, "клетка (0, 1): набора автотайлов 3 (код -4) нет в тайлсете \"field\""));

    // Код меньше допустимого — ошибка разбора.
    const auto tooSmall = parseMap(bytes(replaced(kMap, "-2, -3, -1", "-5000, -3, -1")), "pond.json");
    CHECK(contains(tooSmall.error, "«layers[0].tiles[3]»"));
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
