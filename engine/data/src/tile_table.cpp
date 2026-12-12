#include <rccfrg/data/tile_table.hpp>

#include <algorithm>
#include <map>
#include <tuple>

namespace rccfrg::data {

namespace {

// Ключ тайла: тайлмап (номер в "tilemaps" карты), вид, ID тайлсета / автотайла / анитайла / тенетайла, ячейка палитры
// (у тенетайла — часть мультитайла).
using TileKey = std::tuple<int, CellKind, int, int, int>;

// Номер ячейки (column, row) в построчной таблице шириной columns; отрицательные дают заведомо большой номер.
std::size_t cellIndex(int column, int row, int columns) noexcept {
    if (column < 0 || row < 0 || columns <= 0) {
        return static_cast<std::size_t>(-1);
    }
    return (static_cast<std::size_t>(row) * static_cast<std::size_t>(columns)) + static_cast<std::size_t>(column);
}

} // namespace

MapTileTable::MapTileTable(const MapDef& map, const TilemapDatabase& tilemaps, Scope scope) {
    // Тайлмапы карты и номера их мастер-файлов в общем списке.
    std::vector<const TilemapDef*> sources;
    std::vector<std::vector<int>> imageIndex;
    for (const std::string& id : map.tilemaps) {
        const TilemapDef* tilemap = tilemaps.find(id);
        sources.push_back(tilemap);
        std::vector<int>& indices = imageIndex.emplace_back();
        if (tilemap == nullptr) {
            continue;
        }
        for (const MasterImage& image : tilemap->images) {
            const auto found = std::find(m_images.begin(), m_images.end(), image);
            if (found != m_images.end()) {
                indices.push_back(static_cast<int>(found - m_images.begin()));
            } else {
                m_images.push_back(image);
                indices.push_back(static_cast<int>(m_images.size()) - 1);
            }
        }
    }
    const auto tilemapOf = [&](const std::string& id) -> int {
        const auto found = std::find(map.tilemaps.begin(), map.tilemaps.end(), id);
        return found == map.tilemaps.end() ? -1 : static_cast<int>(found - map.tilemaps.begin());
    };

    // Ячейки и тайлы — без повторов (поиск по ключу: в тайлмапе бывают тысячи ячеек).
    std::map<std::tuple<int, int, int>, int> knownCells;
    const auto addCell = [&](const std::vector<int>& images, const ImageCell& cell) -> int {
        if (cell.image < 0 || static_cast<std::size_t>(cell.image) >= images.size()) {
            return -1;
        }
        const ImageCell global{images[static_cast<std::size_t>(cell.image)], cell.column, cell.row};
        const auto [found, added] =
            knownCells.emplace(std::tuple{global.image, global.column, global.row}, static_cast<int>(m_cells.size()));
        if (added) {
            m_cells.push_back(global);
        }
        return found->second;
    };
    std::map<TileKey, int> known;
    const auto addTile = [&](int source, CellKind kind, int id, int column, int row) -> int {
        if (source < 0 || sources[static_cast<std::size_t>(source)] == nullptr) {
            return -1;
        }
        const TileKey key{source, kind, id, column, row};
        if (const auto found = known.find(key); found != known.end()) {
            return found->second;
        }
        const TilemapDef& tilemap = *sources[static_cast<std::size_t>(source)];
        const std::vector<int>& images = imageIndex[static_cast<std::size_t>(source)];
        TableTile tile;
        tile.kind = kind;
        switch (kind) {
        case CellKind::Tile: {
            const TilesetDef* tileset = tilemap.tileset(id);
            const PaletteCell* cell = tileset == nullptr ? nullptr : tileset->cell(column, row);
            if (cell == nullptr || !cell->filled) {
                return -1;
            }
            tile.props = cell->props;
            tile.cells.push_back(addCell(images, cell->src));
            break;
        }
        case CellKind::Autotile: {
            const AutotileDef* autotile = tilemap.autotile(id);
            if (autotile == nullptr) {
                return -1;
            }
            tile.props = autotile->props;
            tile.frames = autotile->frames;
            tile.frameTime = autotile->frameTime;
            tile.standing = autotile->shadow;
            tile.shadow = autotile->shadow;
            for (int frame = 0; frame < autotile->frames; ++frame) {
                for (int y = 0; y < kAutotileBlockRows; ++y) {
                    for (int x = 0; x < kAutotileBlockColumns; ++x) {
                        tile.cells.push_back(addCell(images, autotile->blockCell(frame, x, y)));
                    }
                }
            }
            break;
        }
        case CellKind::Anitile: {
            const AnitileDef* anitile = tilemap.anitile(id);
            if (anitile == nullptr || anitile->frames.empty()) {
                return -1;
            }
            tile.props = anitile->props;
            tile.frames = static_cast<int>(anitile->frames.size());
            tile.frameTime = anitile->frameTime;
            tile.standing = anitile->shadow;
            tile.shadow = anitile->shadow;
            for (const ImageCell& frame : anitile->frames) {
                tile.cells.push_back(addCell(images, frame));
            }
            break;
        }
        case CellKind::Shadowtile: {
            const ShadowtileDef* shadowtile = tilemap.shadowtile(id);
            const PaletteCell* cell = shadowtile == nullptr || column >= shadowtile->width || row >= shadowtile->height
                                          ? nullptr
                                          : tilemap.shadowtilePalette.cell(shadowtile->x + column, shadowtile->y + row);
            if (cell == nullptr) {
                return -1;
            }
            tile.props = cell->props;
            tile.partColumn = column;
            tile.partRow = row;
            tile.partsWide = shadowtile->width;
            tile.partsHigh = shadowtile->height;
            tile.standing = true;
            tile.shadow = shadowtile->shadow;
            tile.cells.push_back(addCell(images, cell->src));
            break;
        }
        case CellKind::Empty:
            return -1;
        }
        m_tiles.push_back(std::move(tile));
        const int index = static_cast<int>(m_tiles.size()) - 1;
        known.emplace(key, index);
        return index;
    };

    m_layers.resize(map.layers.size());
    for (std::size_t layerIndex = 0; layerIndex < map.layers.size(); ++layerIndex) {
        const TileLayerDef& layer = map.layers[layerIndex];
        LayerTiles& tiles = m_layers[layerIndex];
        for (const LayerSlot& slot : layer.tilesets) {
            SlotTiles& slotTiles = tiles.tilesets.emplace_back();
            const int source = tilemapOf(slot.tilemap);
            const TilemapDef* tilemap = source < 0 ? nullptr : sources[static_cast<std::size_t>(source)];
            const TilesetDef* tileset = tilemap == nullptr ? nullptr : tilemap->tileset(slot.id);
            if (tileset == nullptr) {
                continue;
            }
            slotTiles.columns = tileset->columns;
            slotTiles.tiles.assign(tileset->cells.size(), -1);
            if (scope == Scope::Assigned) {
                for (int row = 0; row < tileset->rows; ++row) {
                    for (int column = 0; column < tileset->columns; ++column) {
                        slotTiles.tiles[cellIndex(column, row, tileset->columns)] =
                            addTile(source, CellKind::Tile, slot.id, column, row);
                    }
                }
            }
        }
        const auto addItems = [&](const std::vector<LayerSlot>& slots, CellKind kind, std::vector<int>& out) {
            for (const LayerSlot& slot : slots) {
                out.push_back(scope == Scope::Assigned ? addTile(tilemapOf(slot.tilemap), kind, slot.id, 0, 0) : -1);
            }
        };
        addItems(layer.autotiles, CellKind::Autotile, tiles.autotiles);
        addItems(layer.anitiles, CellKind::Anitile, tiles.anitiles);
        for (const LayerSlot& slot : layer.shadowtiles) {
            SlotTiles& slotTiles = tiles.shadowtiles.emplace_back();
            slotTiles.columns = kMaxMultitileSide;
            slotTiles.tiles.assign(static_cast<std::size_t>(kShadowtileSlotStride), -1);
            const int source = tilemapOf(slot.tilemap);
            const TilemapDef* tilemap = source < 0 ? nullptr : sources[static_cast<std::size_t>(source)];
            const ShadowtileDef* shadowtile = tilemap == nullptr ? nullptr : tilemap->shadowtile(slot.id);
            if (shadowtile == nullptr || scope != Scope::Assigned) {
                continue;
            }
            for (int row = 0; row < shadowtile->height; ++row) {
                for (int column = 0; column < shadowtile->width; ++column) {
                    slotTiles.tiles[cellIndex(column, row, kMaxMultitileSide)] =
                        addTile(source, CellKind::Shadowtile, slot.id, column, row);
                }
            }
        }

        if (scope != Scope::Used) {
            continue;
        }
        // Только нарисованное: тайл заводится при первой встрече кода на слое.
        for (const int code : layer.tiles) {
            const CellKind kind = cellKind(code);
            const auto slot = static_cast<std::size_t>(cellSlot(code));
            switch (kind) {
            case CellKind::Tile: {
                if (slot >= tiles.tilesets.size() || tiles.tilesets[slot].columns == 0) {
                    break;
                }
                SlotTiles& slotTiles = tiles.tilesets[slot];
                const int column = tileColumn(code);
                const int row = tileRow(code);
                if (column >= slotTiles.columns) {
                    break;
                }
                const std::size_t index = cellIndex(column, row, slotTiles.columns);
                if (index < slotTiles.tiles.size() && slotTiles.tiles[index] < 0) {
                    slotTiles.tiles[index] = addTile(tilemapOf(layer.tilesets[slot].tilemap), CellKind::Tile,
                                                     layer.tilesets[slot].id, column, row);
                }
                break;
            }
            case CellKind::Autotile:
                if (slot < tiles.autotiles.size() && tiles.autotiles[slot] < 0) {
                    tiles.autotiles[slot] =
                        addTile(tilemapOf(layer.autotiles[slot].tilemap), kind, layer.autotiles[slot].id, 0, 0);
                }
                break;
            case CellKind::Anitile:
                if (slot < tiles.anitiles.size() && tiles.anitiles[slot] < 0) {
                    tiles.anitiles[slot] =
                        addTile(tilemapOf(layer.anitiles[slot].tilemap), kind, layer.anitiles[slot].id, 0, 0);
                }
                break;
            case CellKind::Shadowtile: {
                if (slot >= tiles.shadowtiles.size()) {
                    break;
                }
                int& part =
                    tiles.shadowtiles[slot].tiles[cellIndex(partColumn(code), partRow(code), kMaxMultitileSide)];
                if (part < 0) {
                    part = addTile(tilemapOf(layer.shadowtiles[slot].tilemap), kind, layer.shadowtiles[slot].id,
                                   partColumn(code), partRow(code));
                }
                break;
            }
            case CellKind::Empty:
                break;
            }
        }
    }

    for (const MapEventDef& event : map.events) {
        for (const EventPage& page : event.pages) {
            const EventTileRef& ref = page.graphic.tile;
            if (ref.empty() || std::any_of(m_events.begin(), m_events.end(),
                                           [&](const EventTile& added) { return added.ref == ref; })) {
                continue;
            }
            const int source = tilemapOf(ref.tilemap);
            const int tile = ref.anitile > 0 ? addTile(source, CellKind::Anitile, ref.anitile, 0, 0)
                                             : addTile(source, CellKind::Tile, ref.tileset, ref.column, ref.row);
            m_events.push_back({ref, tile});
        }
    }
}

int MapTileTable::tileOf(std::size_t layer, int code) const noexcept {
    if (layer >= m_layers.size()) {
        return -1;
    }
    const LayerTiles& tiles = m_layers[layer];
    const auto slot = static_cast<std::size_t>(cellSlot(code));
    switch (cellKind(code)) {
    case CellKind::Tile: {
        if (slot >= tiles.tilesets.size()) {
            return -1;
        }
        const SlotTiles& slotTiles = tiles.tilesets[slot];
        const int column = tileColumn(code);
        if (column >= slotTiles.columns) {
            return -1;
        }
        const std::size_t index = cellIndex(column, tileRow(code), slotTiles.columns);
        return index < slotTiles.tiles.size() ? slotTiles.tiles[index] : -1;
    }
    case CellKind::Autotile:
        return slot < tiles.autotiles.size() ? tiles.autotiles[slot] : -1;
    case CellKind::Anitile:
        return slot < tiles.anitiles.size() ? tiles.anitiles[slot] : -1;
    case CellKind::Shadowtile:
        return slot < tiles.shadowtiles.size()
                   ? tiles.shadowtiles[slot].tiles[cellIndex(partColumn(code), partRow(code), kMaxMultitileSide)]
                   : -1;
    case CellKind::Empty:
        break;
    }
    return -1;
}

const TableTile* MapTileTable::tile(std::size_t layer, int code) const noexcept {
    return tile(tileOf(layer, code));
}

int MapTileTable::eventTile(const EventTileRef& ref) const noexcept {
    for (const EventTile& known : m_events) {
        if (known.ref == ref) {
            return known.tile;
        }
    }
    return -1;
}

} // namespace rccfrg::data
