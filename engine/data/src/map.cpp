#include <rccfrg/data/map.hpp>

#include <rccfrg/core/message.hpp>
#include <rccfrg/data/tileset.hpp>

#include "event_reader.hpp"
#include "json_reader.hpp"

#include <rccfrg/data/database.hpp>

#include <cstdint>
#include <limits>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace rccfrg::data {

using namespace detail;

namespace {

constexpr int kMaxMapSide = 1024;

TileLayerDef parseLayer(const Json& object, const std::string& path, int width, int height) {
    requireObject(object, path);
    TileLayerDef layer;
    layer.name = asNonEmptyString(field(object, "name", path), child(path, "name"));
    const std::string tilesPath = child(path, "tiles");
    const Json& tiles = requireArray(field(object, "tiles", path), tilesPath);
    const auto expected = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
    if (tiles.size() != expected) {
        fail(tilesPath, core::msg("map.tileCount", "ожидалось {0} чисел (ширина × высота), а в файле {1}", expected,
                                  tiles.size()));
    }
    layer.tiles.reserve(expected);
    for (std::size_t i = 0; i < tiles.size(); ++i) {
        layer.tiles.push_back(asIntElementInRange(tiles, i, tilesPath, autotileCode(kMaxAutotileId), 1 << 16));
    }
    return layer;
}

MapEventDef parseEvent(const Json& object, const std::string& path, int width, int height, int version,
                       const Database* database) {
    requireObject(object, path);
    MapEventDef event;
    event.id = asIntInRange(field(object, "id", path), child(path, "id"), 1, 1 << 20);
    event.name = stringField(object, "name", path, {});
    event.x = asIntInRange(field(object, "x", path), child(path, "x"), 0, width - 1);
    event.y = asIntInRange(field(object, "y", path), child(path, "y"), 0, height - 1);

    if (version == 1) {
        // Версия 1: событие без страниц — неподвижный объект с графикой.
        EventPage page;
        page.graphic.direction = directionField(object, "direction", path, Direction::Down);
        page.graphic.sheet = stringField(object, "sheet", path, {});
        page.through = boolField(object, "through", path, false);
        if (const Json* priority = optionalField(object, "priority")) {
            page.priority = parsePriority(*priority, child(path, "priority"));
        }
        event.pages.push_back(std::move(page));
        return event;
    }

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
        MapDef map;
        map.id = asNonEmptyString(field(document, "id", {}), "id");
        map.name = stringField(document, "name", {}, map.id);
        map.width = asIntInRange(field(document, "width", {}), "width", 1, kMaxMapSide);
        map.height = asIntInRange(field(document, "height", {}), "height", 1, kMaxMapSide);
        map.tileset = asNonEmptyString(field(document, "tileset", {}), "tileset");
        map.music = stringField(document, "music", {}, {});
        map.battleBackground = stringField(document, "battleBackground", {}, {});

        const Json& layers = requireArray(field(document, "layers", {}), "layers");
        if (layers.empty()) {
            fail("layers", core::msg("map.noLayers", "у карты должен быть хотя бы один слой"));
        }
        std::unordered_set<std::string> layerNames;
        for (std::size_t i = 0; i < layers.size(); ++i) {
            const std::string path = element("layers", i);
            TileLayerDef layer = parseLayer(layers[i], path, map.width, map.height);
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
                MapEventDef event = parseEvent((*events)[i], path, map.width, map.height, version, database);
                if (!ids.insert(event.id).second) {
                    fail(child(path, "id"), core::msg("map.eventTaken", "событие с ID {0} уже есть", event.id));
                }
                map.events.push_back(std::move(event));
            }
        }
        return map;
    });
}

std::string validateMapTiles(const MapDef& map, const TilesetDef& tileset) {
    for (const TileLayerDef& layer : map.layers) {
        for (std::size_t i = 0; i < layer.tiles.size(); ++i) {
            const int tile = layer.tiles[i];
            const auto width = static_cast<std::size_t>(map.width);
            const auto cell = [&] {
                return core::msg("map.cell", "карта \"{0}\", слой \"{1}\", клетка ({2}, {3}): ", map.id, layer.name,
                                 i % width, i / width);
            };
            if (tile >= tileset.tileCount()) {
                return core::msg("map.noTile", "{0}тайла {1} нет в тайлсете \"{2}\" (в нём {3} тайлов)", cell(), tile,
                                 tileset.id, tileset.tileCount());
            }
            if (isAutotileCode(tile) && tileset.autotile(autotileIdOf(tile)) == nullptr) {
                return core::msg("map.noAutotile", "{0}набора автотайлов {1} (код {2}) нет в тайлсете \"{3}\"", cell(),
                                 autotileIdOf(tile), tile, tileset.id);
            }
        }
    }
    for (const MapEventDef& event : map.events) {
        for (std::size_t page = 0; page < event.pages.size(); ++page) {
            const int tile = event.pages[page].graphic.tile;
            if (tile >= tileset.tileCount()) {
                return core::msg(
                    "map.eventNoTile",
                    "карта \"{0}\", событие {1}, страница {2}: тайла {3} нет в тайлсете \"{4}\" (в нём {5} тайлов)",
                    map.id, event.id, page + 1, tile, tileset.id, tileset.tileCount());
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
