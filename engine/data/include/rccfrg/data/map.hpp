#pragma once

#include <rccfrg/data/direction.hpp>
#include <rccfrg/data/event.hpp>
#include <rccfrg/data/load_result.hpp>

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace rccfrg::data {

struct TilesetDef;

// Пустая клетка слоя.
inline constexpr int kNoTile = -1;

struct TileLayerDef {
    std::string name;
    // width × height значений построчно сверху вниз: номер тайла, kNoTile — пусто, -2 и меньше — код
    // набора автотайлов (autotileCode в autotile.hpp: -2 — набор 1, -3 — набор 2…).
    std::vector<int> tiles;
};

// Событие на карте: страницы с условиями, графикой и командами (event.hpp). Активна последняя
// страница, условия которой выполнены; если ни одной — события на карте как будто нет.
struct MapEventDef {
    int id = 0; // стабильный ID внутри карты
    std::string name;
    int x = 0;
    int y = 0;
    std::vector<EventPage> pages;
};

// Версия формата карты: 2 — события со страницами. Версию 1 загрузчик тоже принимает:
// событие версии 1 ("direction", "sheet", "through", "priority" прямо в событии) становится
// одной страницей без команд.
inline constexpr int kMapFormatVersion = 2;

// Карта (data/maps/<файл>.json):
//
//   { "format": "rccfrg.map", "version": 2, "id": "meadow", "name": "str:map.meadow",
//     "width": 40, "height": 30, "tileset": "field", "music": "assets/audio/music/meadow.ogg",
//     "layers": [ { "name": "ground", "tiles": [ ... ] }, { "name": "decor", "tiles": [ ... ] } ],
//     "events": [ { "id": 1, "name": "Житель", "x": 12, "y": 9,
//                   "pages": [ { "graphic": { "sheet": "villager", "direction": "left" },
//                                "commands": [ { "cmd": "text", "text": "str:villager.hello" } ] } ] } ] }
//
// Слои перечислены снизу вверх.
//
// Случайные встречи (решение 4 M4b): "regions" — слой регионов, номер 0–255 в каждой клетке (0 — без
// региона; не рисуется), и
//   "encounters": { "steps": 30, "troops": [ { "troop": 3, "weight": 10, "regions": [1] } ] }
// — группы врагов с весами; без "regions" группа встречается на всей карте. "steps" — среднее число
// шагов до встречи (шаги считаются только там, где встреча возможна).
struct EncounterDef {
    int troop = 0;
    int weight = 10;
    std::vector<int> regions;
};

struct MapDef {
    std::string id;
    std::string name;
    int width = 0;
    int height = 0;
    std::string tileset;
    // Музыка карты (путь от корня проекта): играет при входе. Пусто — музыка не меняется.
    std::string music;
    // Фон боя на этой карте (путь от корня проекта); пусто — "battle.background" из system.json.
    // Фон у группы врагов ("background") важнее.
    std::string battleBackground;
    std::vector<TileLayerDef> layers;
    std::vector<MapEventDef> events;
    std::vector<std::uint8_t> regions; // пусто — регионов нет
    int encounterSteps = 30;
    std::vector<EncounterDef> encounters;

    [[nodiscard]] bool contains(int x, int y) const noexcept { return x >= 0 && y >= 0 && x < width && y < height; }
    [[nodiscard]] int tileAt(std::size_t layer, int x, int y) const noexcept;
    // Номер региона клетки (0 — нет).
    [[nodiscard]] int regionAt(int x, int y) const noexcept;
};

// database — для имён переменных и проверки ссылок в командах событий (см. event.hpp).
[[nodiscard]] LoadResult<MapDef> parseMap(std::span<const std::uint8_t> bytes, std::string_view sourceName,
                                          const Database* database = nullptr);

// Проверить, что карта подходит к тайлсету: индексы тайлов слоёв и графики событий в его пределах,
// наборы автотайлов слоёв в нём есть. Пустая строка — всё в порядке.
[[nodiscard]] std::string validateMapTiles(const MapDef& map, const TilesetDef& tileset);

// Дерево карт (data/maps/index.json):
//
//   { "format": "rccfrg.map-index", "version": 1,
//     "maps": [ { "id": "meadow", "file": "meadow.json" }, { "id": "house", "file": "house.json", "parent": "meadow" }
//     ] }
struct MapIndexEntry {
    std::string id;
    std::string file; // относительно data/maps/
    std::string parent; // пусто — корень дерева
};

struct MapIndex {
    std::vector<MapIndexEntry> maps;

    [[nodiscard]] const MapIndexEntry* find(std::string_view id) const noexcept;
};

[[nodiscard]] LoadResult<MapIndex> parseMapIndex(std::span<const std::uint8_t> bytes, std::string_view sourceName);

} // namespace rccfrg::data
