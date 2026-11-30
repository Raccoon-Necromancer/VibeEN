#include <rccfrg/editor/tileset_documents.hpp>

#include <rccfrg/data/json_writer.hpp>

#include <algorithm>
#include <cstdlib>

namespace rccfrg::editor {

namespace {

constexpr std::string_view kTileKeyOrder[] = {"passage", "blockedSides", "terrainTag", "animation"};
constexpr data::Direction kSideOrder[] = {data::Direction::Up, data::Direction::Down, data::Direction::Left,
                                          data::Direction::Right};

// Объект свойств тайла (создаётся по месту — ключи тайлов по возрастанию номера).
JsonDocument& tileObject(JsonDocument& tileset, int tile) {
    JsonDocument& tiles = tileset["tiles"];
    if (!tiles.is_object()) {
        tiles = JsonDocument::object();
    }
    const std::string key = std::to_string(tile);
    if (!tiles.contains(key)) {
        JsonDocument rebuilt = JsonDocument::object();
        bool inserted = false;
        for (auto it = tiles.begin(); it != tiles.end(); ++it) {
            if (!inserted && std::atoi(it.key().c_str()) > tile) {
                rebuilt[key] = JsonDocument::object();
                inserted = true;
            }
            rebuilt[it.key()] = *it;
        }
        if (!inserted) {
            rebuilt[key] = JsonDocument::object();
        }
        tiles = std::move(rebuilt);
    }
    return tiles[key];
}

// Тайл без свойств убрать; пустой "tiles" — тоже.
void cleanup(JsonDocument& tileset, int tile) {
    if (!tileset.contains("tiles") || !tileset["tiles"].is_object()) {
        return;
    }
    JsonDocument& tiles = tileset["tiles"];
    const std::string key = std::to_string(tile);
    if (tiles.contains(key) && tiles[key].is_object() && tiles[key].empty()) {
        tiles.erase(key);
    }
    if (tiles.empty()) {
        tileset.erase("tiles");
    }
}

} // namespace

int tilesetIndex(const JsonDocument& document, std::string_view id) {
    const JsonDocument* list = fieldOf(document, "tilesets");
    if (list == nullptr || !list->is_array()) {
        return -1;
    }
    for (std::size_t i = 0; i < list->size(); ++i) {
        if (stringOr((*list)[i], "id") == id) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

std::string uniqueTilesetId(const JsonDocument& document) {
    for (int n = 2;; ++n) {
        const std::string id = "tileset" + std::to_string(n);
        if (tilesetIndex(document, id) < 0) {
            return id;
        }
    }
}

JsonDocument newTileset(const std::string& id, const std::string& name, const JsonDocument* sample) {
    JsonDocument tileset = JsonDocument::object();
    tileset["id"] = id;
    tileset["name"] = name;
    tileset["image"] = sample != nullptr ? stringOr(*sample, "image") : std::string();
    tileset["tileSize"] = sample != nullptr ? intOr(*sample, "tileSize", 48) : 48;
    tileset["columns"] = sample != nullptr ? intOr(*sample, "columns", 8) : 8;
    tileset["rows"] = sample != nullptr ? intOr(*sample, "rows", 8) : 8;
    for (const char* key : {"margin", "spacing"}) {
        if (sample != nullptr && sample->contains(key)) {
            tileset[key] = (*sample)[key];
        }
    }
    return tileset;
}

data::TileProps tileProps(const JsonDocument& tileset, int tile) {
    data::TileProps props;
    const JsonDocument* tiles = fieldOf(tileset, "tiles");
    const JsonDocument* object = tiles != nullptr ? fieldOf(*tiles, std::to_string(tile)) : nullptr;
    if (object == nullptr || !object->is_object()) {
        return props;
    }
    const std::string passage = stringOr(*object, "passage", "passable");
    props.passage = passage == "blocked" ? data::Passage::Blocked
                    : passage == "above" ? data::Passage::Above
                                         : data::Passage::Passable;
    if (const JsonDocument* sides = fieldOf(*object, "blockedSides"); sides != nullptr && sides->is_array()) {
        for (const JsonDocument& side : *sides) {
            if (side.is_string()) {
                if (const std::optional<data::Direction> direction = data::parseDirection(side.get<std::string>())) {
                    props.blockedSides |= data::sideBit(*direction);
                }
            }
        }
    }
    props.terrainTag = intOr(*object, "terrainTag", 0);
    if (const JsonDocument* animation = fieldOf(*object, "animation"); animation != nullptr && animation->is_object()) {
        props.animation.frames = intOr(*animation, "frames", 1);
        props.animation.frameTime = intOr(*animation, "frameTime", 1);
    }
    return props;
}

void setTilePassage(JsonDocument& tileset, int tile, data::Passage passage) {
    JsonDocument& object = tileObject(tileset, tile);
    if (passage == data::Passage::Passable) {
        object.erase("passage");
    } else {
        setOrdered(object, "passage", passage == data::Passage::Blocked ? "blocked" : "above", kTileKeyOrder);
    }
    cleanup(tileset, tile);
}

void setTileSide(JsonDocument& tileset, int tile, data::Direction side, bool blocked) {
    data::SideMask mask = tileProps(tileset, tile).blockedSides;
    mask = blocked ? static_cast<data::SideMask>(mask | data::sideBit(side))
                   : static_cast<data::SideMask>(mask & ~data::sideBit(side));
    JsonDocument& object = tileObject(tileset, tile);
    if (mask == 0) {
        object.erase("blockedSides");
    } else {
        JsonDocument sides = JsonDocument::array();
        for (const data::Direction direction : kSideOrder) {
            if ((mask & data::sideBit(direction)) != 0) {
                sides.push_back(data::directionName(direction));
            }
        }
        setOrdered(object, "blockedSides", std::move(sides), kTileKeyOrder);
    }
    cleanup(tileset, tile);
}

void setTileTerrain(JsonDocument& tileset, int tile, int tag) {
    JsonDocument& object = tileObject(tileset, tile);
    if (tag == 0) {
        object.erase("terrainTag");
    } else {
        setOrdered(object, "terrainTag", tag, kTileKeyOrder);
    }
    cleanup(tileset, tile);
}

void setTileAnimation(JsonDocument& tileset, int tile, int frames, int frameTime) {
    JsonDocument& object = tileObject(tileset, tile);
    if (frames <= 1) {
        object.erase("animation");
    } else {
        setOrdered(object, "animation",
                   JsonDocument::object({{"frames", frames}, {"frameTime", std::max(1, frameTime)}}), kTileKeyOrder);
    }
    cleanup(tileset, tile);
}

std::vector<data::AutotileDef> autotilesOf(const JsonDocument& tileset) {
    std::vector<data::AutotileDef> result;
    const JsonDocument* list = fieldOf(tileset, "autotiles");
    if (list == nullptr || !list->is_array()) {
        return result;
    }
    for (const JsonDocument& entry : *list) {
        if (!entry.is_object()) {
            continue;
        }
        data::AutotileDef autotile;
        autotile.id = intOr(entry, "id", 0);
        autotile.name = stringOr(entry, "name");
        autotile.tile = intOr(entry, "tile", 0);
        autotile.frames = std::max(1, intOr(entry, "frames", 1));
        autotile.frameTime = std::max(1, intOr(entry, "frameTime", 20));
        result.push_back(std::move(autotile));
    }
    return result;
}

data::TilesetDef tilesetOf(const JsonDocument& tileset) {
    data::TilesetDef result;
    result.id = stringOr(tileset, "id");
    result.image = stringOr(tileset, "image");
    result.tileSize = std::max(2, intOr(tileset, "tileSize", 48));
    result.columns = std::max(0, intOr(tileset, "columns", 0));
    result.rows = std::max(0, intOr(tileset, "rows", 0));
    result.margin = std::max(0, intOr(tileset, "margin", 0));
    result.spacing = std::max(0, intOr(tileset, "spacing", 0));
    result.autotiles = autotilesOf(tileset);
    return result;
}

int autotileIndex(const JsonDocument& tileset, int id) {
    const JsonDocument* list = fieldOf(tileset, "autotiles");
    if (list == nullptr || !list->is_array()) {
        return -1;
    }
    for (std::size_t i = 0; i < list->size(); ++i) {
        if (intOr((*list)[i], "id", 0) == id) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

int addAutotile(JsonDocument& tileset, const std::string& name, int tile) {
    int id = 1;
    for (const data::AutotileDef& autotile : autotilesOf(tileset)) {
        id = std::max(id, autotile.id + 1);
    }
    JsonDocument entry = JsonDocument::object();
    entry["id"] = id;
    entry["name"] = name;
    entry["tile"] = tile;
    entry["layout"] = data::autotileLayoutName(data::AutotileLayout::Quarters);
    if (!tileset.contains("autotiles") || !tileset["autotiles"].is_array()) {
        setOrdered(tileset, "autotiles", JsonDocument::array(), kTilesetKeyOrder);
    }
    tileset["autotiles"].push_back(std::move(entry));
    return id;
}

void removeAutotile(JsonDocument& tileset, int id) {
    const int index = autotileIndex(tileset, id);
    if (index < 0) {
        return;
    }
    tileset["autotiles"].erase(static_cast<std::size_t>(index));
    if (tileset["autotiles"].empty()) {
        tileset.erase("autotiles");
    }
}

void setAutotileName(JsonDocument& tileset, int id, const std::string& name) {
    if (const int index = autotileIndex(tileset, id); index >= 0) {
        setOrdered(tileset["autotiles"][static_cast<std::size_t>(index)], "name", name, kAutotileKeyOrder);
    }
}

void setAutotileTile(JsonDocument& tileset, int id, int tile) {
    if (const int index = autotileIndex(tileset, id); index >= 0) {
        setOrdered(tileset["autotiles"][static_cast<std::size_t>(index)], "tile", tile, kAutotileKeyOrder);
    }
}

void setAutotileFrames(JsonDocument& tileset, int id, int frames, int frameTime) {
    const int index = autotileIndex(tileset, id);
    if (index < 0) {
        return;
    }
    JsonDocument& entry = tileset["autotiles"][static_cast<std::size_t>(index)];
    if (frames <= 1) {
        entry.erase("frames");
        entry.erase("frameTime");
        return;
    }
    setOrdered(entry, "frames", frames, kAutotileKeyOrder);
    setOrdered(entry, "frameTime", std::max(1, frameTime), kAutotileKeyOrder);
}

std::string checkTilesets(const JsonDocument& document) {
    const std::string text = data::writeJson(document, data::JsonStyle::Compact);
    const data::LoadResult<data::TilesetDatabase> parsed = data::parseTilesets(
        {reinterpret_cast<const std::uint8_t*>(text.data()), text.size()}, kTilesetsPath);
    return parsed.ok() ? std::string() : parsed.error;
}

} // namespace rccfrg::editor
