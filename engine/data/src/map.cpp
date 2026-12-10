#include <rccfrg/data/map.hpp>

#include <rccfrg/core/message.hpp>

#include "event_reader.hpp"
#include "json_reader.hpp"

#include <rccfrg/data/database.hpp>
#include <rccfrg/data/reflect_json.hpp>

#include <algorithm>
#include <cstdint>
#include <limits>
#include <optional>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace rccfrg::data {

using namespace detail;

std::string rccfrgValidate(const ParallaxLayer& layer) {
    if (layer.image.empty()) {
        return core::msg("parallax.noImage", "у слоя параллакса не выбрана картинка (поле «image»)");
    }
    return {};
}

namespace {

constexpr int kMaxMapSide = 1024;

// Имя списка назначений вида kind в файле карты.
const char* slotListName(CellKind kind) noexcept {
    switch (kind) {
    case CellKind::Autotile:
        return "autotiles";
    case CellKind::Anitile:
        return "anitiles";
    case CellKind::Shadowtile:
        return "shadowtiles";
    case CellKind::Tile:
    case CellKind::Empty:
        break;
    }
    return "tilesets";
}

// Назначения слоя одного вида: key — "tilesets", "autotiles", "anitiles" или "shadowtiles", idKey — "tileset",
// "autotile", "anitile" или "shadowtile"; не больше maxSlots.
std::vector<LayerSlot> parseSlots(const Json& object, const std::string& path, std::string_view key,
                                  std::string_view idKey, int maxId, int maxSlots,
                                  const std::vector<std::string>& tilemaps) {
    std::vector<LayerSlot> slots;
    const Json* list = optionalField(object, key);
    if (list == nullptr) {
        return slots;
    }
    const std::string listPath = child(path, key);
    requireArray(*list, listPath);
    if (list->size() > static_cast<std::size_t>(maxSlots)) {
        fail(listPath, core::msg("map.slotCount", "у слоя больше {0} назначений ({1})", maxSlots, list->size()));
    }
    for (std::size_t i = 0; i < list->size(); ++i) {
        const std::string slotPath = element(listPath, i);
        const Json& item = requireObject((*list)[i], slotPath);
        LayerSlot slot;
        slot.tilemap = asNonEmptyString(field(item, "tilemap", slotPath), child(slotPath, "tilemap"));
        if (std::find(tilemaps.begin(), tilemaps.end(), slot.tilemap) == tilemaps.end()) {
            fail(child(slotPath, "tilemap"),
                 core::msg("map.slotTilemap", "тайлмапа \"{0}\" нет в \"tilemaps\" карты", slot.tilemap));
        }
        slot.id = asIntInRange(field(item, idKey, slotPath), child(slotPath, idKey), 1, maxId);
        if (std::find(slots.begin(), slots.end(), slot) != slots.end()) {
            fail(slotPath, core::msg("map.slotTaken", "это назначение у слоя уже есть"));
        }
        slots.push_back(std::move(slot));
    }
    return slots;
}

// Слой карты версии version (коды версий 3 и 4 переводятся, upgradeCellCode).
TileLayerDef parseLayer(const Json& object, const std::string& path, const MapDef& map, int version) {
    requireObject(object, path);
    TileLayerDef layer;
    layer.name = asNonEmptyString(field(object, "name", path), child(path, "name"));
    layer.tilesets =
        parseSlots(object, path, "tilesets", "tileset", kMaxTilemapTilesets, kMaxLayerTilesets, map.tilemaps);
    layer.autotiles = parseSlots(object, path, "autotiles", "autotile", kMaxAutotileId, kMaxLayerItems, map.tilemaps);
    layer.anitiles = parseSlots(object, path, "anitiles", "anitile", kMaxTilemapItemId, kMaxLayerItems, map.tilemaps);
    layer.shadowtiles =
        parseSlots(object, path, "shadowtiles", "shadowtile", kMaxTilemapItemId, kMaxLayerItems, map.tilemaps);
    const std::string tilesPath = child(path, "tiles");
    const Json& tiles = requireArray(field(object, "tiles", path), tilesPath);
    const auto expected = static_cast<std::size_t>(map.width) * static_cast<std::size_t>(map.height);
    if (tiles.size() != expected) {
        fail(tilesPath, core::msg("map.tileCount", "ожидалось {0} чисел (ширина × высота), а в файле {1}", expected,
                                  tiles.size()));
    }
    layer.tiles.reserve(expected);
    for (std::size_t i = 0; i < tiles.size(); ++i) {
        const int code = upgradeCellCode(asIntElementInRange(tiles, i, tilesPath, kNoTile, kCellCodeEnd - 1), version);
        const CellKind kind = cellKind(code);
        if (kind != CellKind::Empty && cellSlot(code) >= static_cast<int>(layer.slots(kind).size())) {
            const auto width = static_cast<std::size_t>(map.width);
            fail(element(tilesPath, i),
                 core::msg("map.cellSlot",
                           "клетка ({0}, {1}): код {2} ссылается на назначение {3}, а у слоя назначено {4} ({5})",
                           i % width, i / width, code, cellSlot(code) + 1, layer.slots(kind).size(),
                           slotListName(kind)));
        }
        layer.tiles.push_back(code);
    }
    return layer;
}

MapEventDef parseEvent(const Json& object, const std::string& path, int width, int height, const Database* database) {
    requireObject(object, path);
    MapEventDef event;
    event.id = asIntInRange(field(object, "id", path), child(path, "id"), 1, 1 << 20);
    event.name = stringField(object, "name", path, {});
    event.x = asIntInRange(field(object, "x", path), child(path, "x"), 0, width - 1);
    event.y = asIntInRange(field(object, "y", path), child(path, "y"), 0, height - 1);

    const std::string pagesPath = child(path, "pages");
    const Json& pages = requireArray(field(object, "pages", path), pagesPath);
    if (pages.empty()) {
        fail(pagesPath, core::msg("map.noPages", "у события должна быть хотя бы одна страница"));
    }
    event.pages.reserve(pages.size());
    for (std::size_t i = 0; i < pages.size(); ++i) {
        event.pages.push_back(parseEventPage(pages[i], element(pagesPath, i), database));
    }
    return event;
}

EncounterDef parseEncounter(const Json& object, const std::string& path, const Database* database) {
    requireObject(object, path);
    EncounterDef encounter;
    const std::string troopPath = child(path, "troop");
    encounter.troop = asIntInRange(field(object, "troop", path), troopPath, 1, 9999);
    if (database != nullptr && database->troop(encounter.troop) == nullptr) {
        fail(troopPath, core::msg("map.noTroop", "группы врагов {0} нет в data/database/troops.json", encounter.troop));
    }
    if (const Json* weight = optionalField(object, "weight")) {
        encounter.weight = asIntInRange(*weight, child(path, "weight"), 1, 1000);
    }
    if (const Json* regions = optionalField(object, "regions")) {
        const std::string regionsPath = child(path, "regions");
        requireArray(*regions, regionsPath);
        for (std::size_t i = 0; i < regions->size(); ++i) {
            encounter.regions.push_back(asIntInRange((*regions)[i], element(regionsPath, i), 1, 255));
        }
    }
    return encounter;
}

} // namespace

int MapDef::regionAt(int x, int y) const noexcept {
    if (regions.empty() || !contains(x, y)) {
        return 0;
    }
    return regions[static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x)];
}

int MapDef::tileAt(std::size_t layer, int x, int y) const noexcept {
    if (layer >= layers.size() || !contains(x, y)) {
        return kNoTile;
    }
    return layers[layer]
        .tiles[static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x)];
}

LoadResult<MapDef> parseMap(std::span<const std::uint8_t> bytes, std::string_view sourceName,
                            const Database* database) {
    return guard<MapDef>(sourceName, [&] {
        const Json document = parseDocument(bytes, "rccfrg.map", kMapFormatVersion);
        const int version = document["version"].get<int>();
        if (version < kMapTilemapsVersion) {
            fail("version", legacyProjectMessage());
        }
        MapDef map;
        map.id = asNonEmptyString(field(document, "id", {}), "id");
        map.name = stringField(document, "name", {}, map.id);
        map.width = asIntInRange(field(document, "width", {}), "width", 1, kMaxMapSide);
        map.height = asIntInRange(field(document, "height", {}), "height", 1, kMaxMapSide);
        const Json& tilemaps = requireArray(field(document, "tilemaps", {}), "tilemaps");
        if (tilemaps.size() > static_cast<std::size_t>(kMaxMapTilemaps)) {
            fail("tilemaps", core::msg("map.tilemapCount", "у карты может быть не больше {0} тайлмапов, а их {1}",
                                       kMaxMapTilemaps, tilemaps.size()));
        }
        for (std::size_t i = 0; i < tilemaps.size(); ++i) {
            std::string id = asNonEmptyString(tilemaps[i], element("tilemaps", i));
            if (std::find(map.tilemaps.begin(), map.tilemaps.end(), id) != map.tilemaps.end()) {
                fail(element("tilemaps", i), core::msg("map.tilemapTaken", "тайлмап \"{0}\" уже есть в списке", id));
            }
            map.tilemaps.push_back(std::move(id));
        }
        map.music = stringField(document, "music", {}, {});
        map.battleBackground = stringField(document, "battleBackground", {}, {});
        if (const Json* weather = optionalField(document, "weather")) {
            map.weather = readWeatherSetting(requireObject(*weather, "weather"), "weather", database);
        }
        if (const Json* ambience = optionalField(document, "ambience")) {
            const Json& tracks = requireArray(*ambience, "ambience");
            if (tracks.size() > static_cast<std::size_t>(kAmbienceTracks)) {
                fail("ambience", core::msg("map.ambienceTracks", "дорожек фона больше {0}", kAmbienceTracks));
            }
            std::vector<SoundSetting>& list = map.ambience.emplace();
            for (std::size_t i = 0; i < tracks.size(); ++i) {
                const std::string at = element("ambience", i);
                list.push_back(readSoundSetting(requireObject(tracks[i], at), at, true));
            }
        }
        if (const Json* acoustics = optionalField(document, "acoustics")) {
            requireObject(*acoustics, "acoustics");
            AcousticsSetting& setting = map.acoustics.emplace();
            readJson(*acoustics, setting, "acoustics");
            if (database != nullptr && !setting.preset.empty() &&
                database->system.audio.effectPreset(setting.preset) == nullptr) {
                fail("acoustics.preset", core::msg("system.noEffect", "пресета эффектов \"{0}\" нет", setting.preset));
            }
        }
        if (const Json* loop = optionalField(document, "loop")) {
            const std::optional<MapLoop> parsed = core::enumFromName<MapLoop>(asString(*loop, "loop"));
            if (!parsed) {
                fail("loop", core::msg("map.loop", "ожидалось \"none\", \"horizontal\", \"vertical\" или \"both\""));
            }
            map.loop = *parsed;
        }
        if (const Json* lighting = optionalField(document, "lighting")) {
            requireObject(*lighting, "lighting");
            readJson(*lighting, map.lighting, "lighting");
        }
        if (const Json* parallax = optionalField(document, "parallax")) {
            requireArray(*parallax, "parallax");
            if (parallax->size() > kMaxParallaxLayers) {
                fail("parallax", core::msg("map.parallaxCount", "больше {0} слоёв параллакса ({1})", kMaxParallaxLayers,
                                           parallax->size()));
            }
            for (std::size_t i = 0; i < parallax->size(); ++i) {
                const std::string path = element("parallax", i);
                requireObject((*parallax)[i], path);
                readJson((*parallax)[i], map.parallax.emplace_back(), path);
            }
        }

        const Json& layers = requireArray(field(document, "layers", {}), "layers");
        if (layers.empty()) {
            fail("layers", core::msg("map.noLayers", "у карты должен быть хотя бы один слой"));
        }
        std::unordered_set<std::string> layerNames;
        for (std::size_t i = 0; i < layers.size(); ++i) {
            const std::string path = element("layers", i);
            TileLayerDef layer = parseLayer(layers[i], path, map, version);
            if (!layerNames.insert(layer.name).second) {
                fail(child(path, "name"), core::msg("map.layerTaken", "слой \"{0}\" уже есть", layer.name));
            }
            map.layers.push_back(std::move(layer));
        }

        if (const Json* regions = optionalField(document, "regions")) {
            requireArray(*regions, "regions");
            const auto expected = static_cast<std::size_t>(map.width) * static_cast<std::size_t>(map.height);
            if (regions->size() != expected) {
                fail("regions", core::msg("map.tileCount", "ожидалось {0} чисел (ширина × высота), а в файле {1}",
                                          expected, regions->size()));
            }
            map.regions.reserve(expected);
            for (std::size_t i = 0; i < regions->size(); ++i) {
                map.regions.push_back(static_cast<std::uint8_t>(asIntElementInRange(*regions, i, "regions", 0, 255)));
            }
        }
        if (const Json* encounters = optionalField(document, "encounters")) {
            requireObject(*encounters, "encounters");
            if (const Json* steps = optionalField(*encounters, "steps")) {
                map.encounterSteps = asIntInRange(*steps, "encounters.steps", 1, 9999);
            }
            const Json& troops = requireArray(field(*encounters, "troops", "encounters"), "encounters.troops");
            for (std::size_t i = 0; i < troops.size(); ++i) {
                map.encounters.push_back(parseEncounter(troops[i], element("encounters.troops", i), database));
            }
        }

        if (const Json* events = optionalField(document, "events")) {
            requireArray(*events, "events");
            std::unordered_set<int> ids;
            for (std::size_t i = 0; i < events->size(); ++i) {
                const std::string path = element("events", i);
                MapEventDef event = parseEvent((*events)[i], path, map.width, map.height, database);
                if (!ids.insert(event.id).second) {
                    fail(child(path, "id"), core::msg("map.eventTaken", "событие с ID {0} уже есть", event.id));
                }
                for (std::size_t page = 0; page < event.pages.size(); ++page) {
                    const std::string& tilemap = event.pages[page].graphic.tile.tilemap;
                    if (!tilemap.empty() &&
                        std::find(map.tilemaps.begin(), map.tilemaps.end(), tilemap) == map.tilemaps.end()) {
                        fail(child(child(element(child(path, "pages"), page), "graphic"), "tile"),
                             core::msg("map.slotTilemap", "тайлмапа \"{0}\" нет в \"tilemaps\" карты", tilemap));
                    }
                }
                map.events.push_back(std::move(event));
            }
        }
        return map;
    });
}

const std::vector<LayerSlot>& TileLayerDef::slots(CellKind kind) const noexcept {
    switch (kind) {
    case CellKind::Autotile:
        return autotiles;
    case CellKind::Anitile:
        return anitiles;
    case CellKind::Shadowtile:
        return shadowtiles;
    case CellKind::Tile:
    case CellKind::Empty:
        break;
    }
    return tilesets;
}

std::vector<LayerSlot>& TileLayerDef::slots(CellKind kind) noexcept {
    return const_cast<std::vector<LayerSlot>&>(std::as_const(*this).slots(kind));
}

std::string legacyProjectMessage() {
    return core::msg("map.legacy", "проект старого формата (тайлсеты до M11): откройте его в редакторе — он "
                                   "переведёт тайлсеты в тайлмапы");
}

bool isLegacyMapDocument(std::span<const std::uint8_t> bytes) noexcept {
    try {
        const Json document = Json::parse(bytes.begin(), bytes.end(), nullptr, false);
        if (!document.is_object()) {
            return false;
        }
        const auto version = document.find("version");
        return document.value("format", std::string{}) == "rccfrg.map" && version != document.end() &&
               version->is_number_integer() && version->get<long long>() >= 1 &&
               version->get<long long>() < kMapTilemapsVersion;
    } catch (const std::exception&) {
        return false;
    }
}

std::string validateMapTiles(const MapDef& map, const TilemapDatabase& tilemaps) {
    for (const std::string& id : map.tilemaps) {
        if (tilemaps.find(id) == nullptr) {
            return core::msg("map.noTilemap", "карта \"{0}\": тайлмапа \"{1}\" нет в data/tilemaps/", map.id, id);
        }
    }
    const auto width = static_cast<std::size_t>(map.width);
    for (const TileLayerDef& layer : map.layers) {
        const auto where = [&](std::string_view kind, std::size_t slot) {
            return core::msg("map.slotWhere", "карта \"{0}\", слой \"{1}\", {2}[{3}]: ", map.id, layer.name, kind,
                             slot);
        };
        for (std::size_t i = 0; i < layer.tilesets.size(); ++i) {
            const TilemapDef* tilemap = tilemaps.find(layer.tilesets[i].tilemap);
            if (tilemap != nullptr && tilemap->tileset(layer.tilesets[i].id) == nullptr) {
                return core::msg("map.noSlotTileset", "{0}тайлсета {1} нет в тайлмапе \"{2}\"", where("tilesets", i),
                                 layer.tilesets[i].id, tilemap->id);
            }
        }
        for (std::size_t i = 0; i < layer.autotiles.size(); ++i) {
            const TilemapDef* tilemap = tilemaps.find(layer.autotiles[i].tilemap);
            if (tilemap != nullptr && tilemap->autotile(layer.autotiles[i].id) == nullptr) {
                return core::msg("map.noSlotAutotile", "{0}автотайла {1} нет в тайлмапе \"{2}\"", where("autotiles", i),
                                 layer.autotiles[i].id, tilemap->id);
            }
        }
        for (std::size_t i = 0; i < layer.anitiles.size(); ++i) {
            const TilemapDef* tilemap = tilemaps.find(layer.anitiles[i].tilemap);
            if (tilemap != nullptr && tilemap->anitile(layer.anitiles[i].id) == nullptr) {
                return core::msg("map.noSlotAnitile", "{0}анитайла {1} нет в тайлмапе \"{2}\"", where("anitiles", i),
                                 layer.anitiles[i].id, tilemap->id);
            }
        }
        for (std::size_t i = 0; i < layer.shadowtiles.size(); ++i) {
            const TilemapDef* tilemap = tilemaps.find(layer.shadowtiles[i].tilemap);
            if (tilemap != nullptr && tilemap->shadowtile(layer.shadowtiles[i].id) == nullptr) {
                return core::msg("map.noSlotShadowtile", "{0}тенетайла {1} нет в тайлмапе \"{2}\"",
                                 where("shadowtiles", i), layer.shadowtiles[i].id, tilemap->id);
            }
        }
        for (std::size_t i = 0; i < layer.tiles.size(); ++i) {
            const int code = layer.tiles[i];
            if (cellKind(code) == CellKind::Shadowtile) {
                const LayerSlot& slot = layer.shadowtiles[static_cast<std::size_t>(cellSlot(code))];
                const TilemapDef* tilemap = tilemaps.find(slot.tilemap);
                const ShadowtileDef* shadowtile = tilemap == nullptr ? nullptr : tilemap->shadowtile(slot.id);
                if (shadowtile != nullptr &&
                    (partColumn(code) >= shadowtile->width || partRow(code) >= shadowtile->height ||
                     tilemap->shadowtilePalette.cell(shadowtile->x + partColumn(code), shadowtile->y + partRow(code)) ==
                         nullptr)) {
                    return core::msg("map.emptyShadowtilePart",
                                     "карта \"{0}\", слой \"{1}\", клетка ({2}, {3}): части ({4}, {5}) у тенетайла {6} "
                                     "тайлмапа \"{7}\" нет (он {8} × {9}) или она пуста",
                                     map.id, layer.name, i % width, i / width, partColumn(code), partRow(code), slot.id,
                                     slot.tilemap, shadowtile->width, shadowtile->height);
                }
                continue;
            }
            if (cellKind(code) != CellKind::Tile) {
                continue;
            }
            const LayerSlot& slot = layer.tilesets[static_cast<std::size_t>(cellSlot(code))];
            const TilemapDef* tilemap = tilemaps.find(slot.tilemap);
            const TilesetDef* tileset = tilemap == nullptr ? nullptr : tilemap->tileset(slot.id);
            if (tileset != nullptr && tileset->cell(tileColumn(code), tileRow(code)) == nullptr) {
                return core::msg("map.emptyPaletteCell",
                                 "карта \"{0}\", слой \"{1}\", клетка ({2}, {3}): ячейка ({4}, {5}) тайлсета {6} "
                                 "тайлмапа \"{7}\" пуста или за краем палитры",
                                 map.id, layer.name, i % width, i / width, tileColumn(code), tileRow(code), slot.id,
                                 slot.tilemap);
            }
        }
    }
    for (const MapEventDef& event : map.events) {
        for (std::size_t page = 0; page < event.pages.size(); ++page) {
            const EventTileRef& ref = event.pages[page].graphic.tile;
            if (ref.empty()) {
                continue;
            }
            const TilemapDef* tilemap = tilemaps.find(ref.tilemap);
            if (tilemap == nullptr) {
                continue; // тайлмапа нет — сказано выше
            }
            const bool found = ref.anitile > 0
                                   ? tilemap->anitile(ref.anitile) != nullptr
                                   : tilemap->tileset(ref.tileset) != nullptr &&
                                         tilemap->tileset(ref.tileset)->cell(ref.column, ref.row) != nullptr;
            if (!found) {
                return core::msg("map.eventNoTile",
                                 "карта \"{0}\", событие {1}, страница {2}: тайла нет в тайлмапе \"{3}\"", map.id,
                                 event.id, page + 1, ref.tilemap);
            }
        }
    }
    return {};
}

const MapIndexEntry* MapIndex::find(std::string_view id) const noexcept {
    for (const MapIndexEntry& entry : maps) {
        if (entry.id == id) {
            return &entry;
        }
    }
    return nullptr;
}

LoadResult<MapIndex> parseMapIndex(std::span<const std::uint8_t> bytes, std::string_view sourceName) {
    return guard<MapIndex>(sourceName, [&] {
        const Json document = parseDocument(bytes, "rccfrg.map-index");
        const Json& list = requireArray(field(document, "maps", {}), "maps");
        MapIndex index;
        // Номер карты по ID: проверки ниже линейные, а не поиском по всему списку на каждом шаге — цепочка
        // из тысяч карт иначе разбиралась бы минутами. Ключи — виды на ID в index.maps: место под все
        // карты выделено заранее, строки не переезжают.
        index.maps.reserve(list.size());
        std::unordered_map<std::string_view, std::size_t> positions;
        positions.reserve(list.size());
        for (std::size_t i = 0; i < list.size(); ++i) {
            const std::string path = element("maps", i);
            const Json& object = requireObject(list[i], path);
            MapIndexEntry entry;
            entry.id = asNonEmptyString(field(object, "id", path), child(path, "id"));
            entry.file = asNonEmptyString(field(object, "file", path), child(path, "file"));
            entry.parent = stringField(object, "parent", path, {});
            index.maps.push_back(std::move(entry));
            if (!positions.emplace(index.maps.back().id, i).second) {
                fail(child(path, "id"), core::msg("map.mapTaken", "карта \"{0}\" уже есть", index.maps.back().id));
            }
        }
        constexpr std::size_t kRoot = std::numeric_limits<std::size_t>::max();
        std::vector<std::size_t> parents(index.maps.size(), kRoot);
        for (std::size_t i = 0; i < index.maps.size(); ++i) {
            const std::string& parent = index.maps[i].parent;
            if (parent.empty()) {
                continue;
            }
            const auto found = positions.find(parent);
            if (found == positions.end()) {
                fail(child(element("maps", i), "parent"),
                     core::msg("map.noParent", "карты \"{0}\" нет в списке", parent));
            }
            parents[i] = found->second;
        }
        // Цепочка родителей каждой карты доходит до корня: карта в цикле (сама себе родитель или
        // «a → b → a») не попала бы в дерево карт редактора — его обход начинается с корней. Каждая
        // карта проходится один раз: путь от неё идёт вверх до корня или до карты, о которой уже
        // известно, что от неё корень достижим; встретилась карта этого же пути — цикл.
        enum class Mark : std::uint8_t { Unknown, OnPath, ReachesRoot };
        std::vector<Mark> marks(index.maps.size(), Mark::Unknown);
        std::vector<std::size_t> path;
        for (std::size_t i = 0; i < index.maps.size(); ++i) {
            std::size_t at = i;
            while (at != kRoot && marks[at] == Mark::Unknown) {
                marks[at] = Mark::OnPath;
                path.push_back(at);
                at = parents[at];
            }
            if (at != kRoot && marks[at] == Mark::OnPath) {
                fail(child(element("maps", i), "parent"),
                     core::msg("map.parentCycle", "карта \"{0}\" вложена сама в себя (цикл родителей)",
                               index.maps[i].id));
            }
            for (const std::size_t visited : path) {
                marks[visited] = Mark::ReachesRoot;
            }
            path.clear();
        }
        return index;
    });
}

} // namespace rccfrg::data
