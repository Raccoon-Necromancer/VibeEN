#include <rccfrg/data/map.hpp>
#include <rccfrg/data/tileset.hpp>

#include "json_reader.hpp"

#include <unordered_set>

namespace rccfrg::data {

using namespace detail;

namespace {

constexpr int kMaxMapSide = 1024;

EventPriority parsePriority(const Json& value, const std::string& path) {
    const std::string name = asString(value, path);
    if (name == "below") {
        return EventPriority::Below;
    }
    if (name == "same") {
        return EventPriority::Same;
    }
    if (name == "above") {
        return EventPriority::Above;
    }
    fail(path, "ожидалось \"below\", \"same\" или \"above\"");
}

TileLayerDef parseLayer(const Json& object, const std::string& path, int width, int height) {
    requireObject(object, path);
    TileLayerDef layer;
    layer.name = asNonEmptyString(field(object, "name", path), child(path, "name"));
    const std::string tilesPath = child(path, "tiles");
    const Json& tiles = requireArray(field(object, "tiles", path), tilesPath);
    const auto expected = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
    if (tiles.size() != expected) {
        fail(tilesPath, "ожидалось " + std::to_string(expected) + " чисел (ширина × высота), а в файле " +
                            std::to_string(tiles.size()));
    }
    layer.tiles.reserve(expected);
    for (std::size_t i = 0; i < tiles.size(); ++i) {
        layer.tiles.push_back(asIntInRange(tiles[i], element(tilesPath, i), kNoTile, 1 << 16));
    }
    return layer;
}

MapEventDef parseEvent(const Json& object, const std::string& path, int width, int height) {
    requireObject(object, path);
    MapEventDef event;
    event.id = asIntInRange(field(object, "id", path), child(path, "id"), 1, 1 << 20);
    event.name = stringField(object, "name", path, {});
    event.x = asIntInRange(field(object, "x", path), child(path, "x"), 0, width - 1);
    event.y = asIntInRange(field(object, "y", path), child(path, "y"), 0, height - 1);
    event.direction = directionField(object, "direction", path, Direction::Down);
    event.sheet = stringField(object, "sheet", path, {});
    event.through = boolField(object, "through", path, false);
    if (const Json* priority = optionalField(object, "priority")) {
        event.priority = parsePriority(*priority, child(path, "priority"));
    }
    return event;
}

} // namespace

int MapDef::tileAt(std::size_t layer, int x, int y) const noexcept {
    if (layer >= layers.size() || !contains(x, y)) {
        return kNoTile;
    }
    return layers[layer].tiles[static_cast<std::size_t>(y) * static_cast<std::size_t>(width) +
                               static_cast<std::size_t>(x)];
}

LoadResult<MapDef> parseMap(std::span<const std::uint8_t> bytes, std::string_view sourceName) {
    return guard<MapDef>(sourceName, [&] {
        const Json document = parseDocument(bytes, "rccfrg.map");
        MapDef map;
        map.id = asNonEmptyString(field(document, "id", {}), "id");
        map.name = stringField(document, "name", {}, map.id);
        map.width = asIntInRange(field(document, "width", {}), "width", 1, kMaxMapSide);
        map.height = asIntInRange(field(document, "height", {}), "height", 1, kMaxMapSide);
        map.tileset = asNonEmptyString(field(document, "tileset", {}), "tileset");

        const Json& layers = requireArray(field(document, "layers", {}), "layers");
        if (layers.empty()) {
            fail("layers", "у карты должен быть хотя бы один слой");
        }
        std::unordered_set<std::string> layerNames;
        for (std::size_t i = 0; i < layers.size(); ++i) {
            const std::string path = element("layers", i);
            TileLayerDef layer = parseLayer(layers[i], path, map.width, map.height);
            if (!layerNames.insert(layer.name).second) {
                fail(child(path, "name"), "слой \"" + layer.name + "\" уже есть");
            }
            map.layers.push_back(std::move(layer));
        }

        if (const Json* events = optionalField(document, "events")) {
            requireArray(*events, "events");
            std::unordered_set<int> ids;
            for (std::size_t i = 0; i < events->size(); ++i) {
                const std::string path = element("events", i);
                MapEventDef event = parseEvent((*events)[i], path, map.width, map.height);
                if (!ids.insert(event.id).second) {
                    fail(child(path, "id"), "событие с ID " + std::to_string(event.id) + " уже есть");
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
            if (tile >= tileset.tileCount()) {
                const auto width = static_cast<std::size_t>(map.width);
                return "карта \"" + map.id + "\", слой \"" + layer.name + "\", клетка (" + std::to_string(i % width) +
                       ", " + std::to_string(i / width) + "): тайла " + std::to_string(tile) + " нет в тайлсете \"" +
                       tileset.id + "\" (в нём " + std::to_string(tileset.tileCount()) + " тайлов)";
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
        for (std::size_t i = 0; i < list.size(); ++i) {
            const std::string path = element("maps", i);
            const Json& object = requireObject(list[i], path);
            MapIndexEntry entry;
            entry.id = asNonEmptyString(field(object, "id", path), child(path, "id"));
            entry.file = asNonEmptyString(field(object, "file", path), child(path, "file"));
            entry.parent = stringField(object, "parent", path, {});
            if (index.find(entry.id) != nullptr) {
                fail(child(path, "id"), "карта \"" + entry.id + "\" уже есть");
            }
            index.maps.push_back(std::move(entry));
        }
        for (std::size_t i = 0; i < index.maps.size(); ++i) {
            const std::string& parent = index.maps[i].parent;
            if (!parent.empty() && index.find(parent) == nullptr) {
                fail(child(element("maps", i), "parent"), "карты \"" + parent + "\" нет в списке");
            }
        }
        return index;
    });
}

} // namespace rccfrg::data
