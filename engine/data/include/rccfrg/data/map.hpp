#pragma once

#include <rccfrg/data/direction.hpp>
#include <rccfrg/data/event.hpp>
#include <rccfrg/data/lighting.hpp>
#include <rccfrg/data/load_result.hpp>
#include <rccfrg/data/parallax.hpp>
#include <rccfrg/data/tilemap.hpp>

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace rccfrg::data {

// Пустая клетка слоя.
inline constexpr int kNoTile = -1;

// Пределы карты на тайлмапах (задача пользователя M11): тайлмапов на карту, назначений каждого вида на слой.
inline constexpr int kMaxMapTilemaps = 10;
inline constexpr int kMaxLayerSlots = 16;

// Код клетки слоя (формат карты версии 3, план M11):
//   -1 — пусто;
//   0…65535 — тайл: номер назначения тайлсета в списке слоя × 4096 + строка × 64 + столбец ячейки палитры;
//   65536…65551 — автотайл: 65536 + номер назначения автотайла;
//   65552…65567 — анитайл: 65552 + номер назначения анитайла.
inline constexpr int kTileSlotStride = 4096;
inline constexpr int kAutotileCodeBase = 65536;
inline constexpr int kAnitileCodeBase = kAutotileCodeBase + kMaxLayerSlots;
inline constexpr int kCellCodeEnd = kAnitileCodeBase + kMaxLayerSlots; // первый недопустимый код

enum class CellKind : std::uint8_t { Empty, Tile, Autotile, Anitile };

[[nodiscard]] constexpr int tileCode(int slot, int column, int row) noexcept {
    return slot * kTileSlotStride + row * 64 + column;
}
[[nodiscard]] constexpr int autotileCode(int slot) noexcept {
    return kAutotileCodeBase + slot;
}
[[nodiscard]] constexpr int anitileCode(int slot) noexcept {
    return kAnitileCodeBase + slot;
}
[[nodiscard]] constexpr CellKind cellKind(int code) noexcept {
    if (code < 0 || code >= kCellCodeEnd) {
        return CellKind::Empty;
    }
    if (code < kAutotileCodeBase) {
        return CellKind::Tile;
    }
    return code < kAnitileCodeBase ? CellKind::Autotile : CellKind::Anitile;
}
[[nodiscard]] constexpr bool isAutotileCode(int code) noexcept {
    return cellKind(code) == CellKind::Autotile;
}
// Номер назначения клетки в списке слоя её вида.
[[nodiscard]] constexpr int cellSlot(int code) noexcept {
    switch (cellKind(code)) {
    case CellKind::Tile:
        return code / kTileSlotStride;
    case CellKind::Autotile:
        return code - kAutotileCodeBase;
    case CellKind::Anitile:
        return code - kAnitileCodeBase;
    case CellKind::Empty:
        break;
    }
    return -1;
}
// Столбец и строка ячейки палитры тайла.
[[nodiscard]] constexpr int tileColumn(int code) noexcept {
    return code % 64;
}
[[nodiscard]] constexpr int tileRow(int code) noexcept {
    return code % kTileSlotStride / 64;
}

// Назначение слоя: тайлсет, автотайл или анитайл (id) тайлмапа tilemap.
struct LayerSlot {
    std::string tilemap;
    int id = 0;

    friend bool operator==(const LayerSlot&, const LayerSlot&) = default;
};

struct TileLayerDef {
    std::string name;
    // Назначения слоя (решения 7 и 8 плана M11): из тайлмапов карты, до kMaxLayerSlots каждого вида.
    std::vector<LayerSlot> tilesets;
    std::vector<LayerSlot> autotiles;
    std::vector<LayerSlot> anitiles;
    // width × height кодов клеток построчно сверху вниз (см. выше).
    std::vector<int> tiles;
    // Слой отбрасывает тень (M13d, "shadow": true): его тайлы — силуэтом со сдвигом по солнцу в маске теней.
    bool shadow = false;

    // Назначения вида kind (Tile — тайлсеты).
    [[nodiscard]] const std::vector<LayerSlot>& slots(CellKind kind) const noexcept;
    [[nodiscard]] std::vector<LayerSlot>& slots(CellKind kind) noexcept;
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

// Зацикливание карты (версия 4, M13c): за краем по оси снова начинается карта — ходьба, поиск пути, события и
// отрисовка идут через край. "loop": "none" (нет, по умолчанию), "horizontal", "vertical" или "both".
enum class MapLoop : std::uint8_t { None, Horizontal, Vertical, Both };
RCCFRG_ENUM(MapLoop, {MapLoop::None, "none"}, {MapLoop::Horizontal, "horizontal"}, {MapLoop::Vertical, "vertical"},
            {MapLoop::Both, "both"})

[[nodiscard]] constexpr bool loopsX(MapLoop loop) noexcept {
    return loop == MapLoop::Horizontal || loop == MapLoop::Both;
}
[[nodiscard]] constexpr bool loopsY(MapLoop loop) noexcept {
    return loop == MapLoop::Vertical || loop == MapLoop::Both;
}

// Версия формата карты: 4 — погода по умолчанию (M13b), зацикливание и параллакс (M13c); 3 — тайлмапы и назначения
// слоёв (M11a); 2 — события со страницами и один тайлсет на карту ("tileset"); 1 — события без страниц. Версию 3
// загрузчик читает как есть (у неё просто нет новых полей), версии 1 и 2 не принимает: такой проект переводит редактор
// (решение 10 плана M11).
inline constexpr int kMapFormatVersion = 4;
// Самая старая версия, которую загрузчик читает без редактора.
inline constexpr int kMapTilemapsVersion = 3;

// Карта (data/maps/<файл>.json):
//
//   { "format": "rccfrg.map", "version": 4, "id": "meadow", "name": "str:map.meadow",
//     "width": 40, "height": 30, "tilemaps": ["field"], "music": "assets/audio/music/meadow.ogg",
//     "layers": [ { "name": "ground", "tilesets": [ { "tilemap": "field", "tileset": 1 } ],
//                   "autotiles": [ { "tilemap": "field", "autotile": 1 } ],
//                   "anitiles": [ { "tilemap": "field", "anitile": 2 } ], "tiles": [ ... ] },
//                 { "name": "decor", "tiles": [ ... ] } ],
//     "events": [ { "id": 1, "name": "Житель", "x": 12, "y": 9,
//                   "pages": [ { "graphic": { "sheet": "villager", "direction": "left" },
//                                "commands": [ { "cmd": "text", "text": "str:villager.hello" } ] } ] } ] }
//
// Слои перечислены снизу вверх. "tilemaps" — до 10 тайлмапов (data/tilemaps/); назначения слоёв и тайлы
// событий берут только из них. Есть ли назначенные тайлсеты, автотайлы и анитайлы в тайлмапах, проверяет
// validateMapTiles.
//
// Случайные встречи (решение 4 M4b): "regions" — слой регионов, номер 0–255 в каждой клетке (0 — без
// региона; не рисуется), и
//   "encounters": { "steps": 30, "troops": [ { "troop": 3, "weight": 10, "regions": [1] } ] }
// — группы врагов с весами; без "regions" группа встречается на всей карте. "steps" — среднее число
// шагов до встречи (шаги считаются только там, где встреча возможна).
//
// Погода по умолчанию (версия 4, data/weather.hpp): "weather": { "kind": "snow", "power": 4 } — при входе на карту.
// Нет поля — без погоды. Команда «Погода» перекрывает её до перехода на другую карту.
//
// Зацикливание (версия 4, M13c): "loop": "both" — см. MapLoop. Нет поля — карта с краями.
//
// Параллакс (версия 4, M13c): "parallax": [ { "image": "assets/parallax/sky.png", "place": "below", … } ] — до 4
// слоёв, поля — data/parallax.hpp. Нет поля — без параллакса.
//
// Освещение (версия 4, M13d): "lighting": { "mode": "outdoor" } — см. data/lighting.hpp; у слоя — "shadow": true
// (отбрасывает тень: деревья, дом, забор). Нет поля — без освещения и теней.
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
    std::vector<std::string> tilemaps;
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
    WeatherSetting weather; // погода при входе
    MapLoop loop = MapLoop::None; // зацикливание (M13c)
    std::vector<ParallaxLayer> parallax; // слои параллакса (M13c), до kMaxParallaxLayers
    MapLightingDef lighting; // освещение (M13d)

    [[nodiscard]] bool contains(int x, int y) const noexcept { return x >= 0 && y >= 0 && x < width && y < height; }
    [[nodiscard]] bool loopsX() const noexcept { return data::loopsX(loop); }
    [[nodiscard]] bool loopsY() const noexcept { return data::loopsY(loop); }
    [[nodiscard]] int tileAt(std::size_t layer, int x, int y) const noexcept;
    // Номер региона клетки (0 — нет).
    [[nodiscard]] int regionAt(int x, int y) const noexcept;
};

// database — для имён переменных и проверки ссылок в командах событий (см. event.hpp).
[[nodiscard]] LoadResult<MapDef> parseMap(std::span<const std::uint8_t> bytes, std::string_view sourceName,
                                          const Database* database = nullptr);

// Проверить, что карта подходит к своим тайлмапам: тайлмапы есть, назначения слоёв указывают на их
// тайлсеты, автотайлы и анитайлы, у каждой клетки есть назначение и (у тайла) непустая ячейка палитры, тайлы
// событий — в тайлмапах карты. Пустая строка — всё в порядке.
[[nodiscard]] std::string validateMapTiles(const MapDef& map, const TilemapDatabase& tilemaps);

// «Проект старого формата: откройте его в редакторе» — для плеера, проверки проекта и разборщика карт.
[[nodiscard]] std::string legacyProjectMessage();
// Это карта старого формата (версии 1–2, с тайлсетом вместо тайлмапов)? Только по заголовку документа.
[[nodiscard]] bool isLegacyMapDocument(std::span<const std::uint8_t> bytes) noexcept;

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
