#include <rccfrg/data/tileset.hpp>

#include "json_reader.hpp"

#include <charconv>

namespace rccfrg::data {

using namespace detail;

namespace {

Passage parsePassage(const Json& value, const std::string& path) {
    const std::string name = asString(value, path);
    if (name == "passable") {
        return Passage::Passable;
    }
    if (name == "blocked") {
        return Passage::Blocked;
    }
    if (name == "above") {
        return Passage::Above;
    }
    fail(path, "ожидалось \"passable\", \"blocked\" или \"above\"");
}

TileProps parseTileProps(const Json& object, const std::string& path) {
    requireObject(object, path);
    TileProps props;
    if (const Json* passage = optionalField(object, "passage")) {
        props.passage = parsePassage(*passage, child(path, "passage"));
    }
    if (const Json* sides = optionalField(object, "blockedSides")) {
        const std::string sidesPath = child(path, "blockedSides");
        requireArray(*sides, sidesPath);
        for (std::size_t i = 0; i < sides->size(); ++i) {
            props.blockedSides |= sideBit(asDirection((*sides)[i], element(sidesPath, i)));
        }
    }
    props.terrainTag = intField(object, "terrainTag", path, 0);
    if (const Json* animation = optionalField(object, "animation")) {
        const std::string animationPath = child(path, "animation");
        requireObject(*animation, animationPath);
        props.animation.frames =
            asIntInRange(field(*animation, "frames", animationPath), child(animationPath, "frames"), 1, 64);
        props.animation.frameTime =
            asIntInRange(field(*animation, "frameTime", animationPath), child(animationPath, "frameTime"), 1, 6000);
    }
    return props;
}

TilesetDef parseTileset(const Json& object, const std::string& path) {
    requireObject(object, path);
    TilesetDef tileset;
    tileset.id = asNonEmptyString(field(object, "id", path), child(path, "id"));
    tileset.name = stringField(object, "name", path, tileset.id);
    tileset.image = asNonEmptyString(field(object, "image", path), child(path, "image"));
    tileset.tileSize = asIntInRange(field(object, "tileSize", path), child(path, "tileSize"), 8, 256);
    tileset.columns = asIntInRange(field(object, "columns", path), child(path, "columns"), 1, 256);
    tileset.rows = asIntInRange(field(object, "rows", path), child(path, "rows"), 1, 256);
    if (const Json* margin = optionalField(object, "margin")) {
        tileset.margin = asIntInRange(*margin, child(path, "margin"), 0, 64);
    }
    if (const Json* spacing = optionalField(object, "spacing")) {
        tileset.spacing = asIntInRange(*spacing, child(path, "spacing"), 0, 64);
    }

    if (const Json* tiles = optionalField(object, "tiles")) {
        const std::string tilesPath = child(path, "tiles");
        requireObject(*tiles, tilesPath);
        for (const auto& [key, value] : tiles->items()) {
            const std::string tilePath = child(tilesPath, key);
            int index = -1;
            const auto [end, error] = std::from_chars(key.data(), key.data() + key.size(), index);
            if (error != std::errc{} || end != key.data() + key.size() || index < 0) {
                fail(tilePath, "ключ должен быть номером тайла");
            }
            if (index >= tileset.tileCount()) {
                fail(tilePath, "номер тайла больше, чем тайлов в тайлсете (" + std::to_string(tileset.tileCount()) +
                                   ")");
            }
            TileProps props = parseTileProps(value, tilePath);
            if (index + props.animation.frames > tileset.tileCount()) {
                fail(child(tilePath, "animation"), "кадры анимации выходят за пределы тайлсета");
            }
            tileset.tiles.emplace(index, props);
        }
    }
    return tileset;
}

} // namespace

const TileProps& TilesetDef::props(int tile) const {
    static const TileProps kDefault{};
    const auto it = tiles.find(tile);
    return it == tiles.end() ? kDefault : it->second;
}

const TilesetDef* TilesetDatabase::find(std::string_view id) const noexcept {
    for (const TilesetDef& tileset : tilesets) {
        if (tileset.id == id) {
            return &tileset;
        }
    }
    return nullptr;
}

LoadResult<TilesetDatabase> parseTilesets(std::span<const std::uint8_t> bytes, std::string_view sourceName) {
    return guard<TilesetDatabase>(sourceName, [&] {
        const Json document = parseDocument(bytes, "rccfrg.tilesets");
        const Json& list = requireArray(field(document, "tilesets", {}), "tilesets");
        TilesetDatabase database;
        for (std::size_t i = 0; i < list.size(); ++i) {
            const std::string path = element("tilesets", i);
            TilesetDef tileset = parseTileset(list[i], path);
            if (database.find(tileset.id) != nullptr) {
                fail(child(path, "id"), "тайлсет \"" + tileset.id + "\" уже объявлен");
            }
            database.tilesets.push_back(std::move(tileset));
        }
        return database;
    });
}

} // namespace rccfrg::data
