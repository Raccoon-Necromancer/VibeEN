#include <rccfrg/gameplay/map_tiles.hpp>

#include <algorithm>
#include <array>

namespace rccfrg::gameplay {

namespace {

bool inside(const render::CellRange& cells, int x, int y) {
    return x >= cells.firstX && x <= cells.lastX && y >= cells.firstY && y <= cells.lastY;
}

// Четвертинки соседствуют в изображении без полей между ними: источник чуть уже, чтобы выборка на
// границе (дробный сдвиг камеры, масштаб редактора) не захватывала соседнюю четвертинку.
constexpr float kQuarterInset = 0.01f;

} // namespace

render::RectF autotileQuarterRect(const render::RectF& whole, data::AutotileQuarter quarter) noexcept {
    const float half = whole.width * 0.5f;
    return {whole.x + static_cast<float>(quarter.x % 2) * half + kQuarterInset,
            whole.y + static_cast<float>(quarter.y % 2) * half + kQuarterInset, half - 2.0f * kQuarterInset,
            half - 2.0f * kQuarterInset};
}

render::TileCell MapTileGraphics::pieces(const data::TableTile& tile, int frame, std::uint8_t neighbors,
                                         int page) const {
    render::TileCell cell;
    if (tile.kind != data::CellKind::Autotile) {
        const int source = tile.frameCell(frame);
        if (source >= 0 && (page < 0 || m_atlas->pageOf(source) == page)) {
            cell.add(m_atlas->cellRect(source), {0.0f, 0.0f, 1.0f, 1.0f});
        }
        return cell;
    }
    const std::array<data::AutotileQuarter, 4> quarters = data::autotileQuarters(neighbors);
    for (int q = 0; q < 4; ++q) {
        const data::AutotileQuarter quarter = quarters[static_cast<std::size_t>(q)];
        const int source = tile.blockCell(frame, quarter.x / 2, quarter.y / 2);
        if (source < 0 || (page >= 0 && m_atlas->pageOf(source) != page)) {
            continue;
        }
        cell.add(autotileQuarterRect(m_atlas->cellRect(source), quarter),
                 {static_cast<float>(q % 2) * 0.5f, static_cast<float>(q / 2) * 0.5f, 0.5f, 0.5f});
    }
    return cell;
}

render::TileSource MapTileGraphics::source(const data::MapDef& map, std::size_t layer, int pass, int page) {
    const bool above = pass == 1;
    // Анимированные клетки собирает только меш первой страницы: рисуются они отдельно, со всех страниц.
    std::vector<AnimatedCell>* animated = page == 0 ? &m_layers[layer].animated[pass] : nullptr;
    return [this, &map, layer, above, animated, page](int x, int y) -> render::TileCell {
        const int code = map.tileAt(layer, x, y);
        const int index = m_table->tileOf(layer, code);
        const data::TableTile* tile = m_table->tile(index);
        if (tile == nullptr || (tile->props.passage == data::Passage::Above) != above ||
            (tile->standing && !m_shadowtiles)) {
            return {};
        }
        const std::uint8_t neighbors =
            tile->kind == data::CellKind::Autotile ? data::autotileNeighbors(map, layer, x, y) : std::uint8_t{0};
        if (tile->frames > 1) {
            if (animated != nullptr) {
                animated->push_back({x, y, index, neighbors});
            }
            return {};
        }
        return pieces(*tile, 0, neighbors, page);
    };
}

void MapTileGraphics::build(render::Renderer& renderer, const TileAtlas& atlas, const data::MapDef& map,
                            const data::MapTileTable& table, float tileSize, bool shadowtiles) {
    clear();
    m_atlas = &atlas;
    m_table = &table;
    m_tileSize = tileSize;
    m_shadowtiles = shadowtiles;
    m_width = map.width;
    m_height = map.height;
    m_layers.resize(map.layers.size());
    const std::size_t pages = std::max<std::size_t>(atlas.pages.size(), 1);
    for (std::size_t layer = 0; layer < map.layers.size(); ++layer) {
        for (int pass = 0; pass < 2; ++pass) {
            std::vector<render::ChunkedTileLayer>& chunks = m_layers[layer].chunks[pass];
            chunks.resize(pages);
            for (std::size_t page = 0; page < pages; ++page) {
                const render::Texture texture = page < atlas.pages.size() ? atlas.pages[page] : render::Texture{};
                chunks[page].build(renderer, texture, map.width, map.height, tileSize,
                                   source(map, layer, pass, static_cast<int>(page)));
            }
        }
    }
}

void MapTileGraphics::rebuild(const data::MapDef& map, const render::CellRange& cells) {
    if (map.width != m_width || map.height != m_height || map.layers.size() != m_layers.size() || cells.isEmpty()) {
        return;
    }
    // Соседи правки тоже: форма автотайла зависит от восьми соседей. На зацикленной оси сосед у края — на той
    // стороне карты (M13c): полоса соседей, вышедшая за край, перестраивается и со сдвигом на ширину или высоту.
    const int firstX = cells.firstX - 1;
    const int firstY = cells.firstY - 1;
    const int lastX = cells.lastX + 1;
    const int lastY = cells.lastY + 1;
    for (const int shiftX : {0, -m_width, m_width}) {
        if (shiftX != 0 && !map.loopsX()) {
            continue;
        }
        for (const int shiftY : {0, -m_height, m_height}) {
            if (shiftY != 0 && !map.loopsY()) {
                continue;
            }
            const render::CellRange part{std::max(0, firstX + shiftX), std::max(0, firstY + shiftY),
                                         std::min(m_width - 1, lastX + shiftX), std::min(m_height - 1, lastY + shiftY)};
            if (!part.isEmpty()) {
                rebuildChunks(map, part);
            }
        }
    }
}

void MapTileGraphics::rebuildChunks(const data::MapDef& map, const render::CellRange& cells) {
    // Чанки перестраиваются целиком: клетки анимированных тайлов — во всех задетых чанках.
    constexpr int chunk = render::ChunkedTileLayer::kDefaultChunkSize;
    const render::CellRange chunkCells{cells.firstX / chunk * chunk, cells.firstY / chunk * chunk,
                                       (cells.lastX / chunk + 1) * chunk - 1, (cells.lastY / chunk + 1) * chunk - 1};
    for (std::size_t layer = 0; layer < m_layers.size(); ++layer) {
        for (int pass = 0; pass < 2; ++pass) {
            std::vector<AnimatedCell>& animated = m_layers[layer].animated[pass];
            animated.erase(std::remove_if(animated.begin(), animated.end(),
                                          [&](const AnimatedCell& cell) { return inside(chunkCells, cell.x, cell.y); }),
                           animated.end());
            std::vector<render::ChunkedTileLayer>& chunks = m_layers[layer].chunks[pass];
            for (std::size_t page = 0; page < chunks.size(); ++page) {
                chunks[page].rebuild(chunkCells, source(map, layer, pass, static_cast<int>(page)));
            }
        }
    }
}

void MapTileGraphics::clear() {
    m_layers.clear();
    m_atlas = nullptr;
    m_table = nullptr;
    m_width = 0;
    m_height = 0;
}

void MapTileGraphics::draw(render::Renderer& renderer, const render::RectF& view, bool above, std::uint64_t time,
                           int layer, const render::MeshDrawParams& params) const {
    if (layer < 0) {
        drawLayers(renderer, view, above, time, 0, m_layers.size(), params);
    } else {
        const auto index = static_cast<std::size_t>(layer);
        drawLayers(renderer, view, above, time, index, index + 1, params);
    }
}

void MapTileGraphics::drawLayers(render::Renderer& renderer, const render::RectF& view, bool above, std::uint64_t time,
                                 std::size_t first, std::size_t last, const render::MeshDrawParams& params) const {
    const int pass = above ? 1 : 0;
    // Видимые клетки для анимированных тайлов: за краем вида они не рисуются (у копии — вид минус её сдвиг).
    const render::CellRange cells = render::visibleCells(
        {view.x - params.offsetX, view.y - params.offsetY, view.width, view.height}, m_tileSize, m_width, m_height);
    for (std::size_t index = first; index < std::min(last, m_layers.size()); ++index) {
        const Layer& graphics = m_layers[index];
        for (const render::ChunkedTileLayer& chunks : graphics.chunks[pass]) {
            chunks.draw(renderer, view, params);
        }
        for (const AnimatedCell& cell : graphics.animated[pass]) {
            const data::TableTile* tile = m_table == nullptr ? nullptr : m_table->tile(cell.tile);
            if (tile == nullptr || !inside(cells, cell.x, cell.y)) {
                continue;
            }
            const float x = static_cast<float>(cell.x) * m_tileSize + params.offsetX;
            const float y = static_cast<float>(cell.y) * m_tileSize + params.offsetY;
            const int frame = tile->frameAt(time);
            for (std::size_t page = 0; page < m_atlas->pages.size(); ++page) {
                const render::TileCell parts = pieces(*tile, frame, cell.neighbors, static_cast<int>(page));
                for (int i = 0; i < parts.count; ++i) {
                    const render::TilePiece& piece = parts.pieces[static_cast<std::size_t>(i)];
                    renderer.drawSprite(m_atlas->pages[page], piece.source,
                                        {x + piece.place.x * m_tileSize, y + piece.place.y * m_tileSize,
                                         piece.place.width * m_tileSize, piece.place.height * m_tileSize},
                                        params.colorMul, params.blend);
                }
            }
        }
    }
}

int MapTileGraphics::meshCount() const noexcept {
    int count = 0;
    for (const Layer& layer : m_layers) {
        for (const std::vector<render::ChunkedTileLayer>& pass : layer.chunks) {
            for (const render::ChunkedTileLayer& chunks : pass) {
                count += chunks.meshCount();
            }
        }
    }
    return count;
}

std::size_t MapTileGraphics::animatedCount() const noexcept {
    std::size_t count = 0;
    for (const Layer& layer : m_layers) {
        count += layer.animated[0].size() + layer.animated[1].size();
    }
    return count;
}

} // namespace rccfrg::gameplay
