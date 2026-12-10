#pragma once

#include <rccfrg/data/direction.hpp>
#include <rccfrg/data/event.hpp>
#include <rccfrg/data/lighting.hpp>
#include <rccfrg/data/load_result.hpp>
#include <rccfrg/data/parallax.hpp>
#include <rccfrg/data/sound.hpp>
#include <rccfrg/data/tilemap.hpp>

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace rccfrg::data {

// Пустая клетка слоя.
inline constexpr int kNoTile = -1;

// Пределы карты на тайлмапах (задача пользователя M11, доработка M13d): тайлмапов на карту; назначений тайлсетов на
// слой — до 16 (коды тайлов — до 16 × 4096), автотайлов, анитайлов и тенетайлов — до 64 каждого вида.
inline constexpr int kMaxMapTilemaps = 10;
inline constexpr int kMaxLayerTilesets = 16;
inline constexpr int kMaxLayerItems = 64;

// Код клетки слоя (формат карты версии 5, доработка M13d):
//   -1 — пусто;
//   0…65535 — тайл: номер назначения тайлсета в списке слоя × 4096 + строка × 64 + столбец ячейки палитры;
//   65536…65599 — автотайл: 65536 + номер назначения автотайла;
//   65600…65663 — анитайл: 65600 + номер назначения анитайла;
//   65664…69759 — часть тенетайла: 65664 + номер назначения тенетайла × 64 + строка части × 8 + столбец части
//   (мультитайл — до 8 × 8 клеток, tilemap.hpp).
// В версиях 3 и 4 назначений каждого вида было до 16, а анитайл — 65552 + номер: такие коды переводит upgradeCellCode.
inline constexpr int kTileSlotStride = 4096;
inline constexpr int kAutotileCodeBase = 65536;
inline constexpr int kAnitileCodeBase = kAutotileCodeBase + kMaxLayerItems;
inline constexpr int kShadowtileCodeBase = kAnitileCodeBase + kMaxLayerItems;
inline constexpr int kShadowtileSlotStride = 64; // частей у назначения тенетайла: 8 × 8
inline constexpr int kCellCodeEnd = kShadowtileCodeBase + kMaxLayerItems * kShadowtileSlotStride; // первый недопустимый

enum class CellKind : std::uint8_t { Empty, Tile, Autotile, Anitile, Shadowtile };

// Назначений вида kind на слой не больше.
[[nodiscard]] constexpr int maxLayerSlots(CellKind kind) noexcept {
    return kind == CellKind::Tile ? kMaxLayerTilesets : kMaxLayerItems;
}

[[nodiscard]] constexpr int tileCode(int slot, int column, int row) noexcept {
    return slot * kTileSlotStride + row * 64 + column;
}
[[nodiscard]] constexpr int autotileCode(int slot) noexcept {
    return kAutotileCodeBase + slot;
}
[[nodiscard]] constexpr int anitileCode(int slot) noexcept {
    return kAnitileCodeBase + slot;
}
// Часть (column, row) тенетайла назначения slot: column и row — 0…7 от левого верхнего угла мультитайла.
[[nodiscard]] constexpr int shadowtileCode(int slot, int column = 0, int row = 0) noexcept {
    return kShadowtileCodeBase + slot * kShadowtileSlotStride + row * 8 + column;
}
[[nodiscard]] constexpr CellKind cellKind(int code) noexcept {
    if (code < 0 || code >= kCellCodeEnd) {
        return CellKind::Empty;
    }
    if (code < kAutotileCodeBase) {
        return CellKind::Tile;
    }
    if (code < kAnitileCodeBase) {
        return CellKind::Autotile;
    }
    return code < kShadowtileCodeBase ? CellKind::Anitile : CellKind::Shadowtile;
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
    case CellKind::Shadowtile:
        return (code - kShadowtileCodeBase) / kShadowtileSlotStride;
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
// Столбец и строка части тенетайла (0…7).
[[nodiscard]] constexpr int partColumn(int code) noexcept {
    return (code - kShadowtileCodeBase) % 8;
}
[[nodiscard]] constexpr int partRow(int code) noexcept {
    return (code - kShadowtileCodeBase) % kShadowtileSlotStride / 8;
}
// Код клетки карты версии version в коде версии 5: у версий 3 и 4 анитайлы начинались с 65552 (по 16 назначений).
[[nodiscard]] constexpr int upgradeCellCode(int code, int version) noexcept {
    constexpr int kOldAnitileBase = kAutotileCodeBase + 16;
    if (version < 5 && code >= kOldAnitileBase && code < kOldAnitileBase + 16) {
        return code - kOldAnitileBase + kAnitileCodeBase;
    }
    return code;
}

// Назначение слоя: тайлсет, автотайл, анитайл или тенетайл (id) тайлмапа tilemap.
struct LayerSlot {
    std::string tilemap;
    int id = 0;

    friend bool operator==(const LayerSlot&, const LayerSlot&) = default;
};

struct TileLayerDef {
    std::string name;
    // Назначения слоя (решения 7 и 8 плана M11): из тайлмапов карты, не больше maxLayerSlots(вид) каждого вида.
    std::vector<LayerSlot> tilesets;
    std::vector<LayerSlot> autotiles;
    std::vector<LayerSlot> anitiles;
    std::vector<LayerSlot> shadowtiles; // тенетайлы (доработка M13d)
    // width × height кодов клеток построчно сверху вниз (см. выше).
    std::vector<int> tiles;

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

// Версия формата карты: 5 — тенетайлы и до 64 назначений автотайлов и анитайлов на слой (доработка M13d); 4 — погода
// по умолчанию (M13b), зацикливание, параллакс (M13c) и освещение (M13d); 3 — тайлмапы и назначения слоёв (M11a);
// 2 — события со страницами и один тайлсет на карту ("tileset"); 1 — события без страниц. Версии 3 и 4 загрузчик
// читает, переводя коды анитайлов (upgradeCellCode), версии 1 и 2 не принимает: такой проект переводит редактор
// (решение 10 плана M11).
inline constexpr int kMapFormatVersion = 5;
// Самая старая версия, которую загрузчик читает без редактора.
inline constexpr int kMapTilemapsVersion = 3;

// Карта (data/maps/<файл>.json):
//
//   { "format": "rccfrg.map", "version": 5, "id": "meadow", "name": "str:map.meadow",
//     "width": 40, "height": 30, "tilemaps": ["field"], "music": "assets/audio/music/meadow.ogg",
//     "layers": [ { "name": "ground", "tilesets": [ { "tilemap": "field", "tileset": 1 } ],
//                   "autotiles": [ { "tilemap": "field", "autotile": 1 } ],
//                   "anitiles": [ { "tilemap": "field", "anitile": 2 } ],
//                   "shadowtiles": [ { "tilemap": "field", "shadowtile": 1 } ], "tiles": [ ... ] },
//                 { "name": "decor", "tiles": [ ... ] } ],
//     "events": [ { "id": 1, "name": "Житель", "x": 12, "y": 9,
//                   "pages": [ { "graphic": { "sheet": "villager", "direction": "left" },
//                                "commands": [ { "cmd": "text", "text": "str:villager.hello" } ] } ] } ] }
//
// Слои перечислены снизу вверх. "tilemaps" — до 10 тайлмапов (data/tilemaps/); назначения слоёв и тайлы
// событий берут только из них. Есть ли назначенные тайлсеты, автотайлы, анитайлы и тенетайлы в тайлмапах и не выходят
// ли части тенетайлов за его размер, проверяет validateMapTiles. Тенетайлы рисуются не со слоем, а с персонажами — по
// нижнему краю мультитайла, и отбрасывают тень (доработка M13d): слой для них — только место хранения.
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
// Освещение (версия 4, M13d): "lighting": { "mode": "outdoor" } — см. data/lighting.hpp. Нет поля — без освещения и
// теней. Флажок слоя "shadow" версии 4 (тень слоя) заменён тенетайлами и пропускается.
//
// Фон по умолчанию (M15a, data/sound.hpp): "ambience": [ { "file": "assets/audio/ambience/birds.ogg", "volume": 60 },
// … ] — до 4 дорожек по порядку: при входе на карту звучат они, остальные дорожки затихают ([] — тишина). Нет поля —
// фон не меняется, как музыка без "music". Команда «Фон» перекрывает его до перехода на другую карту.
//
// Акустика (M15c, data/sound.hpp): "acoustics": { "preset": "cave", "share": 100 } — эффект на музыке, фоне и звуках
// мира при входе на карту ("preset": "" — без эффектов). Шины можно снять (M15d, пункт 0): "music": false — музыка без
// эффекта, так же "ambience" и "world". Нет поля — акустика проекта ("audio.acoustics" в system.json). Команда «Эффект
// звука» перекрывает её до перехода на другую карту.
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
    std::optional<std::vector<SoundSetting>> ambience; // фон при входе (M15a); nullopt — не меняется
    std::optional<AcousticsDef> acoustics; // акустика (M15c); nullopt — акустика проекта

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
