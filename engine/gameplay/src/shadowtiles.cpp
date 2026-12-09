#include <rccfrg/gameplay/shadowtiles.hpp>

#include <algorithm>

namespace rccfrg::gameplay {

void ShadowtileIndex::build(const data::MapDef& map, const data::MapTileTable& table, float tileSize) {
    clear();
    m_tileSize = tileSize;
    m_chunksX = (map.width + kChunkSize - 1) / kChunkSize;
    m_chunksY = (map.height + kChunkSize - 1) / kChunkSize;
    const std::size_t chunks = static_cast<std::size_t>(m_chunksX) * static_cast<std::size_t>(m_chunksY);
    // Два прохода: число частей в чанках, затем части на свои места (без вектора на чанк).
    std::vector<std::uint32_t> counts(chunks + 1, 0);
    const auto chunkOf = [&](int x, int y) {
        return static_cast<std::size_t>(y / kChunkSize) * static_cast<std::size_t>(m_chunksX) +
               static_cast<std::size_t>(x / kChunkSize);
    };
    const auto forEachPart = [&](const auto& visit) {
        for (std::size_t layer = 0; layer < map.layers.size(); ++layer) {
            for (int y = 0; y < map.height; ++y) {
                for (int x = 0; x < map.width; ++x) {
                    const int code = map.tileAt(layer, x, y);
                    const data::CellKind kind = data::cellKind(code);
                    if (kind != data::CellKind::Shadowtile && kind != data::CellKind::Anitile) {
                        continue;
                    }
                    const int tile = table.tileOf(layer, code);
                    if (const data::TableTile* part = table.tile(tile); part != nullptr && part->standing) {
                        visit(layer, x, y, code, tile, *part);
                    }
                }
            }
        }
    };
    forEachPart([&](std::size_t, int x, int y, int, int, const data::TableTile&) { ++counts[chunkOf(x, y) + 1]; });
    for (std::size_t i = 1; i < counts.size(); ++i) {
        counts[i] += counts[i - 1];
    }
    m_chunkStart = counts;
    m_pieces.resize(counts.back());
    forEachPart([&](std::size_t layer, int x, int y, int code, int tile, const data::TableTile& part) {
        // Мультитайл — от клетки части: левый верхний угол и размер (часть могли нарисовать и без соседних).
        const int originX = x - part.partColumn;
        const int originY = y - part.partRow;
        ShadowtilePiece& piece = m_pieces[counts[chunkOf(x, y)]++];
        piece.x = static_cast<float>(x) * tileSize;
        piece.y = static_cast<float>(y) * tileSize;
        piece.tile = tile;
        piece.baseWidth = static_cast<float>(part.partsWide) * tileSize;
        piece.footX = static_cast<float>(originX) * tileSize + piece.baseWidth / 2.0f;
        piece.footY = static_cast<float>(originY + part.partsHigh) * tileSize;
        piece.base = part.partRow == part.partsHigh - 1;
        piece.shadow = part.shadow;
        piece.owner = cellOwner(layer, x, y, code);
        m_anitiles += part.kind == data::CellKind::Anitile ? 1 : 0;
        piece.layer = static_cast<std::uint16_t>(layer);
    });
}

void ShadowtileIndex::clear() {
    m_pieces.clear();
    m_chunkStart.assign(1, 0);
    m_chunksX = 0;
    m_chunksY = 0;
    m_anitiles = 0;
}

} // namespace rccfrg::gameplay
