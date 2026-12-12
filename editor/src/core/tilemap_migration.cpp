#include <rccfrg/editor/migrations.hpp>

#include <rccfrg/core/message.hpp>

#include <rccfrg/editor/json_utils.hpp>
#include <rccfrg/editor/tilemap_documents.hpp>

#include <algorithm>
#include <set>

namespace rccfrg::editor {

namespace {

constexpr int kChunk = data::kMaxPaletteSide; // кусок сетки изображения на тайлсет — 64×64
constexpr int kItemColumns = 8; // столбцов палитры автотайлов и анитайлов после перевода

data::TileProps legacyProps(const JsonDocument* tile) {
    data::TileProps props;
    if (tile == nullptr || !tile->is_object()) {
        return props;
    }
    const std::string passage = stringOr(*tile, "passage", "passable");
    props.passage = passage == "blocked" ? data::Passage::Blocked
                    : passage == "above" ? data::Passage::Above
                                         : data::Passage::Passable;
    if (const JsonDocument* sides = fieldOf(*tile, "blockedSides"); sides != nullptr && sides->is_array()) {
        for (const JsonDocument& side : *sides) {
            if (side.is_string()) {
                if (const std::optional<data::Direction> direction = data::parseDirection(side.get<std::string>())) {
                    props.blockedSides = static_cast<data::SideMask>(props.blockedSides | data::sideBit(*direction));
                }
            }
        }
    }
    props.terrainTag = intOr(*tile, "terrainTag", 0);
    return props;
}

// Место элемента палитры автотайлов или анитайлов по порядку.
void placeItem(int index, int& x, int& y) {
    x = index % kItemColumns;
    y = index / kItemColumns;
}

data::PaletteSize itemPalette(std::size_t count) {
    const int rows = std::max(1, static_cast<int>((count + kItemColumns - 1) / kItemColumns));
    return {kItemColumns, rows};
}

// Документ карты: заменить ключ from на to на том же месте (значение value).
void replaceKey(JsonDocument& object, std::string_view from, std::string_view to, JsonDocument value) {
    JsonDocument result = JsonDocument::object();
    bool placed = false;
    for (auto it = object.begin(); it != object.end(); ++it) {
        if (it.key() == from) {
            result[std::string(to)] = value;
            placed = true;
        } else if (it.key() != to) {
            result[it.key()] = std::move(it.value());
        }
    }
    if (!placed) {
        result[std::string(to)] = std::move(value);
    }
    object = std::move(result);
}

// Событие версии 1 (без страниц) — одна страница (как разбирал его движок до M11).
void convertLegacyEvent(JsonDocument& event) {
    if (!event.is_object() || event.contains("pages")) {
        return;
    }
    JsonDocument page = JsonDocument::object();
    JsonDocument graphic = JsonDocument::object();
    if (const JsonDocument* sheet = fieldOf(event, "sheet"); sheet != nullptr && sheet->is_string()) {
        graphic["sheet"] = *sheet;
    }
    if (const JsonDocument* direction = fieldOf(event, "direction"); direction != nullptr) {
        graphic["direction"] = *direction;
    }
    if (!graphic.empty()) {
        page["graphic"] = std::move(graphic);
    }
    for (const char* key : {"priority", "through"}) {
        if (const JsonDocument* value = fieldOf(event, key)) {
            page[key] = *value;
        }
    }
    for (const char* key : {"sheet", "direction", "priority", "through"}) {
        event.erase(key);
    }
    event["pages"] = JsonDocument::array({std::move(page)});
}

JsonDocument eventTileJson(const data::EventTileRef& ref) {
    JsonDocument tile = JsonDocument::object();
    tile["tilemap"] = ref.tilemap;
    if (ref.anitile > 0) {
        tile["anitile"] = ref.anitile;
    } else {
        tile["tileset"] = ref.tileset;
        tile["at"] = JsonDocument::array({ref.column, ref.row});
    }
    return tile;
}

} // namespace

std::string convertLegacyTileset(const JsonDocument& tileset, LegacyTileset& out) {
    const std::string id = stringOr(tileset, "id");
    const auto where = [&id](const std::string& what) {
        return core::msg("migrate.tileset", "тайлсет \"{0}\": {1}", id, what);
    };
    if (id.empty() || !data::isTilemapId(id)) {
        return where(core::msg("migrate.tilesetId", "ID не годится в имя файла тайлмапа"));
    }
    const int tileSize = intOr(tileset, "tileSize", 0);
    if (tileSize != data::kTileSize) {
        return where(core::msg("migrate.tileSize",
                               "размер тайла {0}, а тайлмапы — только с тайлами {1}×{1}: перерисуйте изображение "
                               "под сетку {1} и переведите проект снова",
                               tileSize, data::kTileSize));
    }
    const int columns = intOr(tileset, "columns", 0);
    const int rows = intOr(tileset, "rows", 0);
    if (columns <= 0 || rows <= 0) {
        return where(core::msg("migrate.tilesetSize", "нет столбцов или строк"));
    }
    const int chunksX = (columns + kChunk - 1) / kChunk;
    const int chunksY = (rows + kChunk - 1) / kChunk;
    if (chunksX * chunksY > data::kMaxTilemapTilesets) {
        return where(core::msg("migrate.tilesetTooBig", "сетка {0}×{1} больше {2} кусков {3}×{3}", columns, rows,
                               data::kMaxTilemapTilesets, kChunk));
    }
    const JsonDocument* tiles = fieldOf(tileset, "tiles");
    const auto tileObject = [tiles](int index) -> const JsonDocument* {
        return tiles == nullptr || !tiles->is_object() ? nullptr : fieldOf(*tiles, std::to_string(index));
    };

    data::TilemapDef& tilemap = out.tilemap;
    tilemap = {};
    tilemap.id = id;
    tilemap.name = stringOr(tileset, "name", id);
    tilemap.images.push_back({stringOr(tileset, "image"), intOr(tileset, "margin", 0), intOr(tileset, "spacing", 0)});
    for (int cy = 0; cy < chunksY; ++cy) {
        for (int cx = 0; cx < chunksX; ++cx) {
            data::TilesetDef chunk;
            chunk.id = static_cast<int>(tilemap.tilesets.size()) + 1;
            chunk.name = chunksX * chunksY == 1
                             ? tilemap.name
                             : core::msg("migrate.chunkName", "{0} ({1}, {2})", tilemap.name, cx * kChunk, cy * kChunk);
            chunk.resize(std::min(kChunk, columns - cx * kChunk), std::min(kChunk, rows - cy * kChunk));
            tilemap.tilesets.push_back(std::move(chunk));
        }
    }
    const auto chunkRef = [&](int index) {
        const int column = index % columns;
        const int row = index / columns;
        data::EventTileRef ref;
        ref.tilemap = id;
        ref.tileset = (row / kChunk) * chunksX + column / kChunk + 1;
        ref.column = column % kChunk;
        ref.row = row % kChunk;
        return ref;
    };
    // Тайлы — ячейки палитр со свойствами.
    out.tiles.clear();
    for (int index = 0; index < columns * rows; ++index) {
        const data::EventTileRef ref = chunkRef(index);
        data::PaletteCell& cell = *tilemap.tileset(ref.tileset)->at(ref.column, ref.row);
        cell.filled = true;
        cell.src = {0, index % columns, index / columns};
        cell.props = legacyProps(tileObject(index));
        out.tiles.emplace(index, ref);
    }
    // Анимированные тайлы — анитайлы (кадры — тайлы подряд).
    if (tiles != nullptr && tiles->is_object()) {
        std::vector<int> animated;
        for (const auto& [key, value] : tiles->items()) {
            const JsonDocument* animation = fieldOf(value, "animation");
            if (animation != nullptr && intOr(*animation, "frames", 1) > 1 && !key.empty() &&
                std::all_of(key.begin(), key.end(), [](char c) { return c >= '0' && c <= '9'; })) {
                animated.push_back(std::stoi(key));
            }
        }
        std::sort(animated.begin(), animated.end());
        if (animated.size() > static_cast<std::size_t>(data::kMaxTilemapAnitiles)) {
            return where(
                core::msg("migrate.tooManyAnimated", "анимированных тайлов больше {0}", data::kMaxTilemapAnitiles));
        }
        tilemap.anitilePalette = itemPalette(animated.size());
        for (const int index : animated) {
            const JsonDocument& animation = *fieldOf(*tileObject(index), "animation");
            const int frames = intOr(animation, "frames", 1);
            if (frames > data::kMaxAnitileFrames || index + frames > columns * rows) {
                return where(core::msg("migrate.animatedFrames",
                                       "у анимированного тайла {0} кадров {1} — больше {2} "
                                       "или за краем тайлсета",
                                       index, frames, data::kMaxAnitileFrames));
            }
            data::AnitileDef anitile;
            anitile.id = static_cast<int>(tilemap.anitiles.size()) + 1;
            placeItem(anitile.id - 1, anitile.x, anitile.y);
            anitile.name = core::msg("migrate.anitileName", "Тайл {0}", index);
            anitile.frameTime = std::clamp(intOr(animation, "frameTime", 20), 1, data::kMaxFrameTime);
            anitile.props = legacyProps(tileObject(index));
            for (int k = 0; k < frames; ++k) {
                anitile.frames.push_back({0, (index + k) % columns, (index + k) / columns});
            }
            data::EventTileRef ref;
            ref.tilemap = id;
            ref.anitile = anitile.id;
            out.tiles[index] = ref;
            tilemap.anitiles.push_back(std::move(anitile));
        }
    }
    // Наборы автотайлов — автотайлы со свойствами своего тайла.
    out.autotiles.clear();
    if (const JsonDocument* autotiles = fieldOf(tileset, "autotiles"); autotiles != nullptr && autotiles->is_array()) {
        if (autotiles->size() > static_cast<std::size_t>(data::kMaxTilemapAutotiles)) {
            return where(
                core::msg("migrate.tooManyAutotiles", "наборов автотайлов больше {0}", data::kMaxTilemapAutotiles));
        }
        tilemap.autotilePalette = itemPalette(autotiles->size());
        for (const JsonDocument& item : *autotiles) {
            data::AutotileDef autotile;
            autotile.id = intOr(item, "id", 0);
            placeItem(static_cast<int>(tilemap.autotiles.size()), autotile.x, autotile.y);
            autotile.name = stringOr(item, "name");
            const int tile = intOr(item, "tile", 0);
            autotile.src = {0, tile % columns, tile / columns};
            autotile.frames = std::clamp(intOr(item, "frames", 1), 1, data::kMaxAutotileFrames);
            autotile.frameTime = std::clamp(intOr(item, "frameTime", 20), 1, data::kMaxFrameTime);
            autotile.props = legacyProps(tileObject(tile));
            out.autotiles.emplace(autotile.id, autotile.id);
            tilemap.autotiles.push_back(std::move(autotile));
        }
    }
    return {};
}

std::string convertLegacyMap(JsonDocument& map, const std::map<std::string, LegacyTileset>& tilesets) {
    const std::string mapId = stringOr(map, "id");
    const auto where = [&mapId](const std::string& what) {
        return core::msg("migrate.map", "карта \"{0}\": {1}", mapId, what);
    };
    const std::string tilesetId = stringOr(map, "tileset");
    const auto found = tilesets.find(tilesetId);
    if (found == tilesets.end()) {
        return where(core::msg("migrate.noTileset", "тайлсета \"{0}\" нет в data/database/tilesets.json", tilesetId));
    }
    const LegacyTileset& legacy = found->second;
    const int version = intOr(map, "version", 2);

    JsonDocument* layers = map.contains("layers") ? &map["layers"] : nullptr;
    if (layers != nullptr && layers->is_array()) {
        for (std::size_t index = 0; index < layers->size(); ++index) {
            JsonDocument& layer = (*layers)[index];
            if (!layer.is_object() || !layer.contains("tiles") || !layer["tiles"].is_array()) {
                continue;
            }
            const std::string layerName = stringOr(layer, "name");
            // Назначения — по порядку первой встречи на слое.
            SlotLists slots;
            for (JsonDocument& value : layer["tiles"]) {
                if (!value.is_number_integer()) {
                    continue;
                }
                const int old = value.get<int>();
                if (old == data::kNoTile) {
                    continue;
                }
                TileRef ref;
                if (old <= -2) {
                    const auto autotile = legacy.autotiles.find(-1 - old);
                    if (autotile == legacy.autotiles.end()) {
                        return where(core::msg("migrate.noAutotile", "слой \"{0}\": набора автотайлов {1} нет",
                                               layerName, -1 - old));
                    }
                    ref.kind = data::CellKind::Autotile;
                    ref.slot = {tilesetId, autotile->second};
                } else {
                    const auto tile = legacy.tiles.find(old);
                    if (tile == legacy.tiles.end()) {
                        return where(
                            core::msg("migrate.noTile", "слой \"{0}\": тайла {1} нет в тайлсете", layerName, old));
                    }
                    if (tile->second.anitile > 0) {
                        ref.kind = data::CellKind::Anitile;
                        ref.slot = {tilesetId, tile->second.anitile};
                    } else {
                        ref.kind = data::CellKind::Tile;
                        ref.slot = {tilesetId, tile->second.tileset};
                        ref.column = tile->second.column;
                        ref.row = tile->second.row;
                    }
                }
                const std::optional<int> code = codeOf(slots, ref, true);
                if (!code) {
                    return where(core::msg("migrate.tooManySlots", "слой \"{0}\": назначений больше {1}", layerName,
                                           data::maxLayerSlots(ref.kind)));
                }
                value = *code;
            }
            JsonDocument wrapper = JsonDocument::object();
            wrapper["layers"] = JsonDocument::array({std::move(layer)});
            setLayerSlots(wrapper, 0, slots);
            layer = std::move(wrapper["layers"][0]);
        }
    }

    if (map.contains("events") && map["events"].is_array()) {
        for (JsonDocument& event : map["events"]) {
            if (version < 2) {
                convertLegacyEvent(event);
            }
            if (!event.is_object() || !event.contains("pages") || !event["pages"].is_array()) {
                continue;
            }
            for (JsonDocument& page : event["pages"]) {
                if (!page.is_object() || !page.contains("graphic") || !page["graphic"].is_object()) {
                    continue;
                }
                JsonDocument& graphic = page["graphic"];
                const JsonDocument* tile = fieldOf(graphic, "tile");
                if (tile == nullptr || !tile->is_number_integer()) {
                    continue;
                }
                const auto ref = legacy.tiles.find(tile->get<int>());
                if (ref == legacy.tiles.end()) {
                    return where(core::msg("migrate.noEventTile", "событие {0}: тайла {1} нет в тайлсете",
                                           intOr(event, "id", 0), tile->get<int>()));
                }
                graphic["tile"] = eventTileJson(ref->second);
            }
        }
    }
    replaceKey(map, "tileset", "tilemaps", JsonDocument::array({tilesetId}));
    map["version"] = data::kMapFormatVersion;
    return {};
}

bool hasLegacyTilesets(EditorProject& project) {
    return project.exists(kLegacyTilesetsPath);
}

TilesetMigration migrateLegacyTilesets(EditorProject& project, Transaction& edit) {
    TilesetMigration result;
    if (!hasLegacyTilesets(project)) {
        return result;
    }
    std::string error;
    const JsonDocument* document = project.document(kLegacyTilesetsPath, &error);
    if (document == nullptr) {
        result.error =
            error.empty() ? core::msg("migrate.tilesetsBroken", "data/database/tilesets.json не читается") : error;
        return result;
    }
    // Тайлсеты.
    std::map<std::string, LegacyTileset> converted;
    std::vector<std::string> order;
    if (const JsonDocument* list = fieldOf(*document, "tilesets"); list != nullptr && list->is_array()) {
        for (const JsonDocument& tileset : *list) {
            LegacyTileset legacy;
            if (std::string failure = convertLegacyTileset(tileset, legacy); !failure.empty()) {
                result.error = std::move(failure);
                return result;
            }
            if (converted.contains(legacy.tilemap.id)) {
                continue;
            }
            order.push_back(legacy.tilemap.id);
            converted.emplace(legacy.tilemap.id, std::move(legacy));
        }
    }
    for (const std::string& id : tilemapIds(project)) {
        if (converted.contains(id)) {
            result.error = core::msg("migrate.tilemapExists", "тайлмап \"{0}\" уже есть в data/tilemaps", id);
            return result;
        }
    }
    // Карты — сначала все в памяти: ошибка в любой — ничего не меняется.
    std::vector<std::pair<std::string, JsonDocument>> maps;
    for (const data::MapIndexEntry& entry : project.mapIndex().maps) {
        const std::string path = std::string(kMapsDir) + entry.file;
        const JsonDocument* map = project.document(path, &error);
        if (map == nullptr) {
            result.error = core::msg("migrate.mapBroken", "{0}: {1}", path, error);
            return result;
        }
        if (intOr(*map, "version", 0) >= data::kMapTilemapsVersion) {
            continue;
        }
        JsonDocument copy = *map;
        if (std::string failure = convertLegacyMap(copy, converted); !failure.empty()) {
            result.error = std::move(failure);
            return result;
        }
        maps.emplace_back(path, std::move(copy));
    }

    // Запись.
    std::vector<std::string> ids = tilemapIds(project);
    for (const std::string& id : order) {
        const std::string path = tilemapPath(id);
        edit.touch(path);
        project.setDocument(path, tilemapDocument(converted.at(id).tilemap));
        result.files.push_back(path);
        result.anitiles += static_cast<int>(converted.at(id).tilemap.anitiles.size());
        ids.push_back(id);
    }
    result.tilemaps = static_cast<int>(order.size());
    edit.touch(std::string(kTilemapIndexPath));
    project.setDocument(kTilemapIndexPath, tilemapIndexDocument(ids));
    result.files.emplace_back(kTilemapIndexPath);
    for (auto& [path, map] : maps) {
        edit.touch(path);
        project.setDocument(path, std::move(map));
        result.files.push_back(path);
    }
    result.maps = static_cast<int>(maps.size());
    edit.touch(std::string(kLegacyTilesetsPath));
    project.setDocument(kLegacyTilesetsPath, std::nullopt);
    result.files.emplace_back(kLegacyTilesetsPath);
    return result;
}

} // namespace rccfrg::editor
