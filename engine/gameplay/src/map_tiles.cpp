#include <rccfrg/gameplay/map_tiles.hpp>

#include <rccfrg/anim/sprite_sheet.hpp>

#include <algorithm>

namespace rccfrg::gameplay {

namespace {

render::RectF toRect(const anim::FrameRect& rect) {
    return {static_cast<float>(rect.x), static_cast<float>(rect.y), static_cast<float>(rect.width),
            static_cast<float>(rect.height)};
}

bool inside(const render::CellRange& cells, int x, int y) {
    return x >= cells.firstX && x <= cells.lastX && y >= cells.firstY && y <= cells.lastY;
}

} // namespace

render::TileSource MapTileGraphics::source(const data::MapDef& map, std::size_t layer, int pass) {
    const bool above = pass == 1;
    std::vector<AnimatedCell>& animated = m_layers[layer].animated[pass];
    return [this, &map, layer, above, &animated](int x, int y) -> std::optional<render::RectF> {
        const int index = map.tileAt(layer, x, y);
        if (index == data::kNoTile || index >= m_tileset.tileCount()) {
            return std::nullopt;
        }
        const data::TileProps& props = m_tileset.props(index);
        if ((props.passage == data::Passage::Above) != above) {
            return std::nullopt;
        }
        if (props.animation.frames > 1) {
            animated.push_back({x, y, index});
            return std::nullopt;
        }
        return toRect(anim::tileRect(m_tileset, index));
    };
}

void MapTileGraphics::build(render::Renderer& renderer, const render::Texture& tileset, const data::MapDef& map,
                            const data::TilesetDef& tilesetDef, float tileSize) {
    clear();
    m_texture = tileset;
    m_tileset = tilesetDef;
    m_tileSize = tileSize;
    m_width = map.width;
    m_height = map.height;
    m_layers.resize(map.layers.size());
    for (std::size_t layer = 0; layer < map.layers.size(); ++layer) {
        for (int pass = 0; pass < 2; ++pass) {
            m_layers[layer].chunks[pass].build(renderer, m_texture, map.width, map.height, tileSize,
                                               source(map, layer, pass));
        }
    }
}

void MapTileGraphics::rebuild(const data::MapDef& map, const render::CellRange& cells) {
    if (map.width != m_width || map.height != m_height || map.layers.size() != m_layers.size() || cells.isEmpty()) {
        return;
    }
    // Чанки перестраиваются целиком: клетки анимированных тайлов — во всех задетых чанках.
    constexpr int chunk = render::ChunkedTileLayer::kDefaultChunkSize;
    const render::CellRange chunkCells{std::max(0, cells.firstX) / chunk * chunk, std::max(0, cells.firstY) / chunk * chunk,
                                       (std::min(m_width - 1, cells.lastX) / chunk + 1) * chunk - 1,
                                       (std::min(m_height - 1, cells.lastY) / chunk + 1) * chunk - 1};
    for (std::size_t layer = 0; layer < m_layers.size(); ++layer) {
        for (int pass = 0; pass < 2; ++pass) {
            std::vector<AnimatedCell>& animated = m_layers[layer].animated[pass];
            animated.erase(std::remove_if(animated.begin(), animated.end(),
                                          [&](const AnimatedCell& cell) { return inside(chunkCells, cell.x, cell.y); }),
                           animated.end());
            m_layers[layer].chunks[pass].rebuild(chunkCells, source(map, layer, pass));
        }
    }
}

void MapTileGraphics::clear() {
    m_layers.clear();
    m_texture = {};
    m_width = 0;
    m_height = 0;
}

void MapTileGraphics::draw(render::Renderer& renderer, const render::RectF& view, bool above, std::uint64_t time,
                           int layer) const {
    const int pass = above ? 1 : 0;
    // Видимые клетки для анимированных тайлов: за краем вида они не рисуются.
    const render::CellRange cells = render::visibleCells(view, m_tileSize, m_width, m_height);
    for (std::size_t index = 0; index < m_layers.size(); ++index) {
        if (layer >= 0 && static_cast<std::size_t>(layer) != index) {
            continue;
        }
        const Layer& graphics = m_layers[index];
        graphics.chunks[pass].draw(renderer, view);
        for (const AnimatedCell& cell : graphics.animated[pass]) {
            if (!inside(cells, cell.x, cell.y)) {
                continue;
            }
            const int frame = anim::animatedTile(cell.tile, m_tileset.props(cell.tile), time);
            renderer.drawSprite(m_texture, toRect(anim::tileRect(m_tileset, frame)),
                                {static_cast<float>(cell.x) * m_tileSize, static_cast<float>(cell.y) * m_tileSize,
                                 m_tileSize, m_tileSize});
        }
    }
}

int MapTileGraphics::meshCount() const noexcept {
    int count = 0;
    for (const Layer& layer : m_layers) {
        count += layer.chunks[0].meshCount() + layer.chunks[1].meshCount();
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
