#include <rccfrg/data/tilemap.hpp>

#include <rccfrg/core/message.hpp>

#include "json_reader.hpp"

#include <rccfrg/data/reflect_json.hpp>

#include <algorithm>
#include <unordered_set>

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
    fail(path, core::msg("tileset.passage", "ожидалось \"passable\", \"blocked\" или \"above\""));
}

// Свойства тайла — необязательные поля объекта object.
TileProps parseProps(const Json& object, const std::string& path) {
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
    props.terrainTag = intRange(object, "terrainTag", path, -999999, 999999, 0);
    if (const Json* light = optionalField(object, "light")) {
        const std::string lightPath = child(path, "light");
        requireObject(*light, lightPath);
        readJson(*light, props.light.emplace(), lightPath);
    }
    return props;
}

// [x, y] — место в палитре columns × rows.
std::pair<int, int> parsePlace(const Json& value, const std::string& path, int columns, int rows) {
    requireArray(value, path);
    if (value.size() != 2) {
        fail(path, core::msg("tilemap.place", "ожидалось [столбец, строка]"));
    }
    return {asIntInRange(value[0], element(path, 0), 0, columns - 1),
            asIntInRange(value[1], element(path, 1), 0, rows - 1)};
}

// [изображение, столбец, строка] — ячейка мастер-файла.
ImageCell parseImageCell(const Json& value, const std::string& path, std::size_t images) {
    requireArray(value, path);
    if (value.size() != 3) {
        fail(path, core::msg("tilemap.imageCell", "ожидалось [мастер-файл, столбец, строка]"));
    }
    ImageCell cell;
    cell.image = asIntInRange(value[0], element(path, 0), 0, static_cast<int>(images) - 1);
    cell.column = asIntInRange(value[1], element(path, 1), 0, 1023);
    cell.row = asIntInRange(value[2], element(path, 2), 0, 1023);
    return cell;
}

MasterImage parseImage(const Json& object, const std::string& path) {
    requireObject(object, path);
    MasterImage image;
    image.path = asNonEmptyString(field(object, "path", path), child(path, "path"));
    image.margin = intRange(object, "margin", path, 0, kMaxImageMargin, 0);
    image.spacing = intRange(object, "spacing", path, 0, kMaxImageMargin, 0);
    return image;
}

// Размер и ячейки палитры тайлсета (и палитры тенетайлов): "columns", "rows", "cells".
void parsePalette(const Json& object, const std::string& path, std::size_t images, TilesetDef& tileset) {
    tileset.columns = asIntInRange(field(object, "columns", path), child(path, "columns"), 1, kMaxPaletteSide);
    tileset.rows = asIntInRange(field(object, "rows", path), child(path, "rows"), 1, kMaxPaletteSide);
    tileset.cells.assign(static_cast<std::size_t>(tileset.columns) * static_cast<std::size_t>(tileset.rows), {});
    if (const Json* cells = optionalField(object, "cells")) {
        const std::string cellsPath = child(path, "cells");
        requireArray(*cells, cellsPath);
        for (std::size_t i = 0; i < cells->size(); ++i) {
            const std::string cellPath = element(cellsPath, i);
            const Json& item = requireObject((*cells)[i], cellPath);
            const auto [x, y] =
                parsePlace(field(item, "at", cellPath), child(cellPath, "at"), tileset.columns, tileset.rows);
            PaletteCell& cell = *tileset.at(x, y);
            if (cell.filled) {
                fail(child(cellPath, "at"),
                     core::msg("tilemap.cellTaken", "ячейка палитры ({0}, {1}) уже занята", x, y));
            }
            cell.filled = true;
            cell.src = parseImageCell(field(item, "src", cellPath), child(cellPath, "src"), images);
            cell.props = parseProps(item, cellPath);
        }
    }
}

TilesetDef parseTileset(const Json& object, const std::string& path, std::size_t images) {
    requireObject(object, path);
    TilesetDef tileset;
    tileset.id = asIntInRange(field(object, "id", path), child(path, "id"), 1, kMaxTilemapTilesets);
    tileset.name = stringField(object, "name", path, {});
    parsePalette(object, path, images, tileset);
    return tileset;
}

// Тенетайл: прямоугольник палитры тенетайлов palette, не заходящий на занятые ячейки taken (y·64 + x).
ShadowtileDef parseShadowtile(const Json& item, const std::string& path, const TilesetDef& palette,
                              std::unordered_set<int>& taken) {
    requireObject(item, path);
    ShadowtileDef shadowtile;
    shadowtile.id = asIntInRange(field(item, "id", path), child(path, "id"), 1, kMaxTilemapItemId);
    const auto [x, y] = parsePlace(field(item, "at", path), child(path, "at"), palette.columns, palette.rows);
    shadowtile.x = x;
    shadowtile.y = y;
    shadowtile.name = stringField(item, "name", path, {});
    shadowtile.shadow = boolField(item, "shadow", path, true);
    if (const Json* size = optionalField(item, "size")) {
        const std::string sizePath = child(path, "size");
        requireArray(*size, sizePath);
        if (size->size() != 2) {
            fail(sizePath, core::msg("tilemap.shadowtileSize", "ожидалось [столбцов, строк]"));
        }
        shadowtile.width = asIntInRange((*size)[0], element(sizePath, 0), 1, kMaxMultitileSide);
        shadowtile.height = asIntInRange((*size)[1], element(sizePath, 1), 1, kMaxMultitileSide);
    }
    if (x + shadowtile.width > palette.columns || y + shadowtile.height > palette.rows) {
        fail(child(path, "size"), core::msg("tilemap.shadowtileOutside",
                                            "тенетайл {0} × {1} от ({2}, {3}) выходит за край палитры {4} × {5}",
                                            shadowtile.width, shadowtile.height, x, y, palette.columns, palette.rows));
    }
    for (int row = y; row < y + shadowtile.height; ++row) {
        for (int column = x; column < x + shadowtile.width; ++column) {
            if (!taken.insert(row * kMaxPaletteSide + column).second) {
                fail(child(path, "at"), core::msg("tilemap.shadowtileOverlap",
                                                  "ячейка палитры ({0}, {1}) уже у другого тенетайла", column, row));
            }
        }
    }
    return shadowtile;
}

PaletteSize parsePaletteSize(const Json& object, const std::string& path, int limit) {
    PaletteSize size;
    size.columns = asIntInRange(field(object, "columns", path), child(path, "columns"), 1, limit);
    size.rows = asIntInRange(field(object, "rows", path), child(path, "rows"), 1, limit);
    if (size.columns * size.rows > limit) {
        fail(path, core::msg("tilemap.paletteCells", "в палитре больше {0} ячеек ({1} × {2})", limit, size.columns,
                             size.rows));
    }
    return size;
}

// Место элемента палитры автотайлов или анитайлов: занятые места — в taken (y·64 + x).
void placeItem(const Json& item, const std::string& path, const PaletteSize& palette, std::unordered_set<int>& taken,
               int& x, int& y) {
    const auto place = parsePlace(field(item, "at", path), child(path, "at"), palette.columns, palette.rows);
    x = place.first;
    y = place.second;
    if (!taken.insert(y * kMaxPaletteSide + x).second) {
        fail(child(path, "at"), core::msg("tilemap.cellTaken", "ячейка палитры ({0}, {1}) уже занята", x, y));
    }
}

AutotileDef parseAutotile(const Json& item, const std::string& path, const PaletteSize& palette,
                          std::unordered_set<int>& taken, std::size_t images) {
    requireObject(item, path);
    AutotileDef autotile;
    autotile.id = asIntInRange(field(item, "id", path), child(path, "id"), 1, kMaxAutotileId);
    placeItem(item, path, palette, taken, autotile.x, autotile.y);
    autotile.name = stringField(item, "name", path, {});
    if (const Json* layout = optionalField(item, "layout")) {
        if (asString(*layout, child(path, "layout")) != "quarters") {
            fail(child(path, "layout"),
                 core::msg("tileset.autotileLayout", "ожидалось \"quarters\" (четвертинки, блок 2×3 тайла)"));
        }
    }
    autotile.src = parseImageCell(field(item, "src", path), child(path, "src"), images);
    autotile.frames = intRange(item, "frames", path, 1, kMaxAutotileFrames, 1);
    autotile.frameTime = intRange(item, "frameTime", path, 1, kMaxFrameTime, 20);
    autotile.props = parseProps(item, path);
    autotile.shadow = boolField(item, "shadow", path, false);
    return autotile;
}

AnitileDef parseAnitile(const Json& item, const std::string& path, const PaletteSize& palette,
                        std::unordered_set<int>& taken, std::size_t images) {
    requireObject(item, path);
    AnitileDef anitile;
    anitile.id = asIntInRange(field(item, "id", path), child(path, "id"), 1, kMaxTilemapItemId);
    placeItem(item, path, palette, taken, anitile.x, anitile.y);
    anitile.name = stringField(item, "name", path, {});
    anitile.frameTime = intRange(item, "frameTime", path, 1, kMaxFrameTime, 20);
    const std::string framesPath = child(path, "frames");
    const Json& frames = requireArray(field(item, "frames", path), framesPath);
    if (frames.size() < static_cast<std::size_t>(kMinAnitileFrames) ||
        frames.size() > static_cast<std::size_t>(kMaxAnitileFrames)) {
        fail(framesPath, core::msg("tilemap.anitileFrames", "у анитайла должно быть от {0} до {1} кадров, а их {2}",
                                   kMinAnitileFrames, kMaxAnitileFrames, frames.size()));
    }
    for (std::size_t i = 0; i < frames.size(); ++i) {
        anitile.frames.push_back(parseImageCell(frames[i], element(framesPath, i), images));
    }
    anitile.props = parseProps(item, path);
    anitile.shadow = boolField(item, "shadow", path, false);
    return anitile;
}

template <class Item> const Item* findId(const std::vector<Item>& items, int id) noexcept {
    for (const Item& item : items) {
        if (item.id == id) {
            return &item;
        }
    }
    return nullptr;
}

} // namespace

int masterColumns(const MasterImage& image, int width) noexcept {
    const int usable = width - 2 * image.margin + image.spacing;
    return usable <= 0 ? 0 : usable / (kTileSize + image.spacing);
}

int masterRows(const MasterImage& image, int height) noexcept {
    const int usable = height - 2 * image.margin + image.spacing;
    return usable <= 0 ? 0 : usable / (kTileSize + image.spacing);
}

int masterCellX(const MasterImage& image, int column) noexcept {
    return image.margin + column * (kTileSize + image.spacing);
}

int masterCellY(const MasterImage& image, int row) noexcept {
    return image.margin + row * (kTileSize + image.spacing);
}

const PaletteCell* TilesetDef::cell(int column, int row) const noexcept {
    const PaletteCell* found = const_cast<TilesetDef*>(this)->at(column, row);
    return found != nullptr && found->filled ? found : nullptr;
}

PaletteCell* TilesetDef::at(int column, int row) noexcept {
    if (!contains(column, row)) {
        return nullptr;
    }
    const std::size_t index =
        static_cast<std::size_t>(row) * static_cast<std::size_t>(columns) + static_cast<std::size_t>(column);
    return index < cells.size() ? &cells[index] : nullptr;
}

void TilesetDef::resize(int newColumns, int newRows) {
    newColumns = std::clamp(newColumns, 1, kMaxPaletteSide);
    newRows = std::clamp(newRows, 1, kMaxPaletteSide);
    std::vector<PaletteCell> resized(static_cast<std::size_t>(newColumns) * static_cast<std::size_t>(newRows));
    for (int y = 0; y < std::min(rows, newRows); ++y) {
        for (int x = 0; x < std::min(columns, newColumns); ++x) {
            if (const PaletteCell* old = at(x, y)) {
                resized[static_cast<std::size_t>(y) * static_cast<std::size_t>(newColumns) +
                        static_cast<std::size_t>(x)] = *old;
            }
        }
    }
    columns = newColumns;
    rows = newRows;
    cells = std::move(resized);
}

const TilesetDef* TilemapDef::tileset(int itemId) const noexcept {
    return findId(tilesets, itemId);
}

TilesetDef* TilemapDef::tileset(int itemId) noexcept {
    return const_cast<TilesetDef*>(std::as_const(*this).tileset(itemId));
}

const AutotileDef* TilemapDef::autotile(int itemId) const noexcept {
    return findId(autotiles, itemId);
}

AutotileDef* TilemapDef::autotile(int itemId) noexcept {
    return const_cast<AutotileDef*>(std::as_const(*this).autotile(itemId));
}

const AnitileDef* TilemapDef::anitile(int itemId) const noexcept {
    return findId(anitiles, itemId);
}

AnitileDef* TilemapDef::anitile(int itemId) noexcept {
    return const_cast<AnitileDef*>(std::as_const(*this).anitile(itemId));
}

const ShadowtileDef* TilemapDef::shadowtile(int itemId) const noexcept {
    return findId(shadowtiles, itemId);
}

ShadowtileDef* TilemapDef::shadowtile(int itemId) noexcept {
    return const_cast<ShadowtileDef*>(std::as_const(*this).shadowtile(itemId));
}

const ShadowtileDef* TilemapDef::shadowtileAt(int column, int row) const noexcept {
    for (const ShadowtileDef& shadowtile : shadowtiles) {
        if (shadowtile.covers(column, row)) {
            return &shadowtile;
        }
    }
    return nullptr;
}

const TilemapDef* TilemapDatabase::find(std::string_view id) const noexcept {
    for (const TilemapDef& tilemap : tilemaps) {
        if (tilemap.id == id) {
            return &tilemap;
        }
    }
    return nullptr;
}

const char* passageName(Passage passage) noexcept {
    switch (passage) {
    case Passage::Passable:
        return "passable";
    case Passage::Blocked:
        return "blocked";
    case Passage::Above:
        return "above";
    }
    return "passable";
}

LoadResult<TilemapDef> parseTilemap(std::span<const std::uint8_t> bytes, std::string_view sourceName) {
    return guard<TilemapDef>(sourceName, [&] {
        const Json document = parseDocument(bytes, "rccfrg.tilemap", kTilemapFormatVersion);
        TilemapDef tilemap;
        tilemap.id = asNonEmptyString(field(document, "id", {}), "id");
        tilemap.name = stringField(document, "name", {}, tilemap.id);

        const Json& images = requireArray(field(document, "images", {}), "images");
        if (images.empty() || images.size() > static_cast<std::size_t>(kMaxMasterImages)) {
            fail("images", core::msg("tilemap.imageCount", "у тайлмапа должно быть от 1 до {0} мастер-файлов, а их {1}",
                                     kMaxMasterImages, images.size()));
        }
        for (std::size_t i = 0; i < images.size(); ++i) {
            tilemap.images.push_back(parseImage(images[i], element("images", i)));
        }

        if (const Json* tilesets = optionalField(document, "tilesets")) {
            requireArray(*tilesets, "tilesets");
            if (tilesets->size() > static_cast<std::size_t>(kMaxTilemapTilesets)) {
                fail("tilesets", core::msg("tilemap.tilesetCount", "в тайлмапе больше {0} тайлсетов ({1})",
                                           kMaxTilemapTilesets, tilesets->size()));
            }
            for (std::size_t i = 0; i < tilesets->size(); ++i) {
                const std::string path = element("tilesets", i);
                TilesetDef tileset = parseTileset((*tilesets)[i], path, tilemap.images.size());
                if (tilemap.tileset(tileset.id) != nullptr) {
                    fail(child(path, "id"), core::msg("tilemap.tilesetTaken", "тайлсет с ID {0} уже есть", tileset.id));
                }
                tilemap.tilesets.push_back(std::move(tileset));
            }
        }

        if (const Json* section = optionalField(document, "autotiles")) {
            requireObject(*section, "autotiles");
            tilemap.autotilePalette = parsePaletteSize(*section, "autotiles", kMaxTilemapAutotiles);
            std::unordered_set<int> taken;
            if (const Json* items = optionalField(*section, "items")) {
                requireArray(*items, "autotiles.items");
                for (std::size_t i = 0; i < items->size(); ++i) {
                    const std::string path = element("autotiles.items", i);
                    AutotileDef autotile =
                        parseAutotile((*items)[i], path, tilemap.autotilePalette, taken, tilemap.images.size());
                    if (tilemap.autotile(autotile.id) != nullptr) {
                        fail(child(path, "id"),
                             core::msg("tileset.autotileTaken", "набор с ID {0} уже есть", autotile.id));
                    }
                    tilemap.autotiles.push_back(std::move(autotile));
                }
            }
        }

        if (const Json* section = optionalField(document, "anitiles")) {
            requireObject(*section, "anitiles");
            tilemap.anitilePalette = parsePaletteSize(*section, "anitiles", kMaxTilemapAnitiles);
            std::unordered_set<int> taken;
            if (const Json* items = optionalField(*section, "items")) {
                requireArray(*items, "anitiles.items");
                for (std::size_t i = 0; i < items->size(); ++i) {
                    const std::string path = element("anitiles.items", i);
                    AnitileDef anitile =
                        parseAnitile((*items)[i], path, tilemap.anitilePalette, taken, tilemap.images.size());
                    if (tilemap.anitile(anitile.id) != nullptr) {
                        fail(child(path, "id"),
                             core::msg("tilemap.anitileTaken", "анитайл с ID {0} уже есть", anitile.id));
                    }
                    tilemap.anitiles.push_back(std::move(anitile));
                }
            }
        }

        if (const Json* section = optionalField(document, "shadowtiles")) {
            requireObject(*section, "shadowtiles");
            parsePalette(*section, "shadowtiles", tilemap.images.size(), tilemap.shadowtilePalette);
            std::unordered_set<int> taken;
            if (const Json* items = optionalField(*section, "items")) {
                requireArray(*items, "shadowtiles.items");
                if (items->size() > static_cast<std::size_t>(kMaxTilemapShadowtiles)) {
                    fail("shadowtiles.items",
                         core::msg("tilemap.shadowtileCount", "в тайлмапе больше {0} тенетайлов ({1})",
                                   kMaxTilemapShadowtiles, items->size()));
                }
                for (std::size_t i = 0; i < items->size(); ++i) {
                    const std::string path = element("shadowtiles.items", i);
                    ShadowtileDef shadowtile = parseShadowtile((*items)[i], path, tilemap.shadowtilePalette, taken);
                    if (tilemap.shadowtile(shadowtile.id) != nullptr) {
                        fail(child(path, "id"),
                             core::msg("tilemap.shadowtileTaken", "тенетайл с ID {0} уже есть", shadowtile.id));
                    }
                    tilemap.shadowtiles.push_back(std::move(shadowtile));
                }
            }
        }
        return tilemap;
    });
}

LoadResult<TilemapIndex> parseTilemapIndex(std::span<const std::uint8_t> bytes, std::string_view sourceName) {
    return guard<TilemapIndex>(sourceName, [&] {
        const Json document = parseDocument(bytes, "rccfrg.tilemap-index");
        const Json& list = requireArray(field(document, "tilemaps", {}), "tilemaps");
        TilemapIndex index;
        std::unordered_set<std::string> seen;
        for (std::size_t i = 0; i < list.size(); ++i) {
            const std::string path = element("tilemaps", i);
            std::string id = asNonEmptyString(list[i], path);
            if (!isTilemapId(id)) {
                fail(path,
                     core::msg("tilemap.badId", "ID тайлмапа — латинские буквы, цифры, «-» и «_» (это имя его файла)"));
            }
            if (!seen.insert(id).second) {
                fail(path, core::msg("tilemap.tilemapTaken", "тайлмап \"{0}\" уже есть в списке", id));
            }
            index.tilemaps.push_back(std::move(id));
        }
        return index;
    });
}

bool isTilemapId(std::string_view id) noexcept {
    if (id.empty() || id.size() > 64) {
        return false;
    }
    return std::all_of(id.begin(), id.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_';
    });
}

} // namespace rccfrg::data
