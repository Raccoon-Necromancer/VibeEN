#include <rccfrg/gameplay/map_tiles.hpp>

#include <rccfrg/anim/sprite_sheet.hpp>

#include <algorithm>
#include <array>

namespace rccfrg::gameplay {

namespace {

render::RectF toRect(const anim::FrameRect& rect) {
    return {static_cast<float>(rect.x), static_cast<float>(rect.y), static_cast<float>(rect.width),
            static_cast<float>(rect.height)};
}

bool inside(const render::CellRange& cells, int x, int y) {
    return x >= cells.firstX && x <= cells.lastX && y >= cells.firstY && y <= cells.lastY;
}

// Четвертинки соседствуют в изображении без полей между ними: источник чуть уже, чтобы выборка на
// границе (дробный сдвиг камеры, масштаб редактора) не захватывала соседнюю четвертинку.
constexpr float kQuarterInset = 0.01f;

} // namespace

void MapTileGraphics::addQuarters(render::TileCell& cell, const data::AutotileDef& autotile, int frame,
                                  std::uint8_t neighbors) const {
    const std::array<data::AutotileQuarter, 4> quarters = data::autotileQuarters(neighbors);
    for (int q = 0; q < 4; ++q) {
        render::RectF rect =
            toRect(anim::autotileQuarterRect(m_tileset, autotile, frame, quarters[static_cast<std::size_t>(q)]));
        rect = {rect.x + kQuarterInset, rect.y + kQuarterInset, rect.width - 2.0f * kQuarterInset,
                rect.height - 2.0f * kQuarterInset};
        cell.add(rect, {static_cast<float>(q % 2) * 0.5f, static_cast<float>(q / 2) * 0.5f, 0.5f, 0.5f});
    }
}

render::TileSource MapTileGraphics::source(const data::MapDef& map, std::size_t layer, int pass) {
    const bool above = pass == 1;
    std::vector<AnimatedCell>& animated = m_layers[layer].animated[pass];
    return [this, &map, layer, above, &animated](int x, int y) -> render::TileCell {
        const int index = map.tileAt(layer, x, y);
        if (index == data::kNoTile || index >= m_tileset.tileCount()) {
            return {};
        }
        const data::AutotileDef* autotile =
            data::isAutotileCode(index) ? m_tileset.autotile(data::autotileIdOf(index)) : nullptr;
        if (data::isAutotileCode(index) && autotile == nullptr) {
            return {}; // набора нет в тайлсете — ошибку показывает проверка карты
        }
        const data::TileProps& props = m_tileset.props(index);
        if ((props.passage == data::Passage::Above) != above) {
            return {};
        }
        if (autotile != nullptr) {
            const std::uint8_t neighbors = data::autotileNeighbors(map, layer, x, y);
            if (autotile->frames > 1) {
                animated.push_back({x, y, index, neighbors});
                return {};
            }
            render::TileCell cell;
            addQuarters(cell, *autotile, 0, neighbors);
            return cell;
        }
        if (props.animation.frames > 1) {
            animated.push_back({x, y, index, 0});
            return {};
        }
        return render::TileCell::whole(toRect(anim::tileRect(m_tileset, index)));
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
    // Чанки перестраиваются целиком: клетки анимированных тайлов — во всех задетых чанках. Соседи правки
    // тоже: форма автотайла зависит от восьми соседей.
    constexpr int chunk = render::ChunkedTileLayer::kDefaultChunkSize;
    const int firstX = std::max(0, cells.firstX - 1);
    const int firstY = std::max(0, cells.firstY - 1);
    const int lastX = std::min(m_width - 1, cells.lastX + 1);
    const int lastY = std::min(m_height - 1, cells.lastY + 1);
    const render::CellRange chunkCells{firstX / chunk * chunk, firstY / chunk * chunk, (lastX / chunk + 1) * chunk - 1,
                                       (lastY / chunk + 1) * chunk - 1};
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
            const float x = static_cast<float>(cell.x) * m_tileSize;
            const float y = static_cast<float>(cell.y) * m_tileSize;
            if (data::isAutotileCode(cell.tile)) {
                const data::AutotileDef* autotile = m_tileset.autotile(data::autotileIdOf(cell.tile));
                if (autotile == nullptr) {
                    continue;
                }
                render::TileCell pieces;
                addQuarters(pieces, *autotile, anim::autotileFrame(*autotile, time), cell.neighbors);
                for (int i = 0; i < pieces.count; ++i) {
                    const render::TilePiece& piece = pieces.pieces[static_cast<std::size_t>(i)];
                    renderer.drawSprite(m_texture, piece.source,
                                        {x + piece.place.x * m_tileSize, y + piece.place.y * m_tileSize,
                                         piece.place.width * m_tileSize, piece.place.height * m_tileSize});
                }
                continue;
            }
            const int frame = anim::animatedTile(cell.tile, m_tileset.props(cell.tile), time);
            renderer.drawSprite(m_texture, toRect(anim::tileRect(m_tileset, frame)), {x, y, m_tileSize, m_tileSize});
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
