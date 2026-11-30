#pragma once

#include <rccfrg/data/map.hpp>
#include <rccfrg/data/tileset.hpp>
#include <rccfrg/render/renderer.hpp>
#include <rccfrg/render/tilemap.hpp>

#include <cstdint>
#include <vector>

namespace rccfrg::gameplay {

// Графика слоёв тайлов карты — общая для игры (MapScene) и окна карты редактора: статичные тайлы —
// чанками в памяти GPU, анимированные (вода) — списком клеток, они рисуются каждый кадр поверх
// чанков своего слоя. Тайлы «над персонажами» (Passage::Above) — отдельным проходом.
// Клетка набора автотайлов (M5e) собирается из четырёх четвертинок по соседям того же набора на том же
// слое (data/autotile.hpp); правка клетки перестраивает и её соседей.
class MapTileGraphics {
public:
    // tileSize — размер клетки в логических пикселях мира. Рендерер должен жить дольше графики.
    void build(render::Renderer& renderer, const render::Texture& tileset, const data::MapDef& map,
               const data::TilesetDef& tilesetDef, float tileSize);
    // Перестроить клетки cells после правки карты (размер и слои — те же, что при build) — вместе с
    // соседями: у них может поменяться форма автотайла.
    void rebuild(const data::MapDef& map, const render::CellRange& cells);
    void clear();

    // Слои под персонажами (above = false) или над ними; layer < 0 — все слои, иначе только этот.
    // view — видимая область мира в логических пикселях, time — время карты в логических шагах.
    void draw(render::Renderer& renderer, const render::RectF& view, bool above, std::uint64_t time,
              int layer = -1) const;

    [[nodiscard]] int meshCount() const noexcept;
    [[nodiscard]] std::size_t animatedCount() const noexcept;
    [[nodiscard]] bool empty() const noexcept { return m_layers.empty(); }

private:
    struct AnimatedCell {
        int x = 0;
        int y = 0;
        int tile = 0;               // номер тайла или код набора автотайлов
        std::uint8_t neighbors = 0; // соседи клетки набора (форма)
    };
    struct Layer {
        render::ChunkedTileLayer chunks[2]; // [0] — под персонажами, [1] — над ними
        std::vector<AnimatedCell> animated[2];
    };

    [[nodiscard]] render::TileSource source(const data::MapDef& map, std::size_t layer, int pass);
    // Четвертинки клетки набора (кадр frame) в клетку cell.
    void addQuarters(render::TileCell& cell, const data::AutotileDef& autotile, int frame,
                     std::uint8_t neighbors) const;

    render::Texture m_texture;
    data::TilesetDef m_tileset;
    float m_tileSize = 0.0f;
    int m_width = 0;
    int m_height = 0;
    std::vector<Layer> m_layers;
};

} // namespace rccfrg::gameplay
