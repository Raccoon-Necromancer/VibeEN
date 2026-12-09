#pragma once

#include <rccfrg/data/autotile.hpp>
#include <rccfrg/data/map.hpp>
#include <rccfrg/data/tile_table.hpp>
#include <rccfrg/gameplay/tile_atlas.hpp>
#include <rccfrg/render/renderer.hpp>
#include <rccfrg/render/tilemap.hpp>

#include <cstdint>
#include <vector>

namespace rccfrg::gameplay {

// Четвертинка quarter блока автотайла в ячейке атласа whole (пиксели страницы): половина ячейки, чуть уже — выборка на
// границе (дробный сдвиг камеры, масштаб) не захватывает соседнюю четвертинку. Общая для мешей слоёв и автотайлов с
// тенью среди персонажей (shadowtiles.hpp).
[[nodiscard]] render::RectF autotileQuarterRect(const render::RectF& whole, data::AutotileQuarter quarter) noexcept;

// Графика слоёв тайлов карты — общая для игры (MapScene) и окна карты редактора: статичные тайлы —
// чанками в памяти GPU (меш на страницу атласа), анимированные (автотайлы и анитайлы с кадрами) — списком
// клеток, они рисуются каждый кадр поверх чанков своего слоя. Тайлы «над персонажами» (Passage::Above) —
// отдельным проходом. Клетка автотайла (M5e) собирается из четырёх четвертинок по соседям того же
// автотайла на том же слое (data/autotile.hpp); правка клетки перестраивает и её соседей.
class MapTileGraphics {
public:
    // tileSize — размер клетки в логических пикселях мира. Рендерер, атлас и таблица тайлов должны жить
    // дольше графики (таблица и атлас — те, из которых построена графика). shadowtiles — «стоящие» клетки (части
    // тенетайлов, автотайлы и анитайлы с тенью, data::TableTile::standing) на своём слое (окно карты редактора); игра
    // рисует их не со слоем, а с персонажами (доработка M13d) — false.
    void build(render::Renderer& renderer, const TileAtlas& atlas, const data::MapDef& map,
               const data::MapTileTable& table, float tileSize, bool shadowtiles = false);
    // Перестроить клетки cells после правки карты (размер, слои и таблица — те же, что при build) — вместе с
    // соседями: у них может поменяться форма автотайла (на зацикленной карте — и у соседей за краем).
    void rebuild(const data::MapDef& map, const render::CellRange& cells);
    void clear();

    // Слои под персонажами (above = false) или над ними; layer < 0 — все слои, иначе только этот.
    // view — видимая область мира в логических пикселях, time — время карты в логических шагах. params — множитель
    // цвета и сдвиг: копия зацикленной карты (M13c) рисуется со сдвигом на её размер, в редакторе — полупрозрачной.
    void draw(render::Renderer& renderer, const render::RectF& view, bool above, std::uint64_t time, int layer = -1,
              const render::MeshDrawParams& params = {}) const;
    // Слои с first по last - 1 (M13d: нижние слои до маски теней и после неё).
    void drawLayers(render::Renderer& renderer, const render::RectF& view, bool above, std::uint64_t time,
                    std::size_t first, std::size_t last, const render::MeshDrawParams& params = {}) const;
    [[nodiscard]] std::size_t layerCount() const noexcept { return m_layers.size(); }

    [[nodiscard]] int meshCount() const noexcept;
    [[nodiscard]] std::size_t animatedCount() const noexcept;
    [[nodiscard]] bool empty() const noexcept { return m_layers.empty(); }

private:
    struct AnimatedCell {
        int x = 0;
        int y = 0;
        int tile = 0; // тайл таблицы
        std::uint8_t neighbors = 0; // соседи клетки автотайла (форма)
    };
    struct Layer {
        // [проход][страница атласа]; проход 0 — под персонажами, 1 — над ними
        std::vector<render::ChunkedTileLayer> chunks[2];
        std::vector<AnimatedCell> animated[2];
    };

    [[nodiscard]] render::TileSource source(const data::MapDef& map, std::size_t layer, int pass, int page);
    // Перестроить чанки, задетые клетками cells (в пределах карты).
    void rebuildChunks(const data::MapDef& map, const render::CellRange& cells);
    // Части клетки тайла tile (кадр frame; neighbors — форма автотайла); page < 0 — со всех страниц.
    [[nodiscard]] render::TileCell pieces(const data::TableTile& tile, int frame, std::uint8_t neighbors,
                                          int page) const;

    const TileAtlas* m_atlas = nullptr;
    const data::MapTileTable* m_table = nullptr;
    float m_tileSize = 0.0f;
    int m_width = 0;
    int m_height = 0;
    bool m_shadowtiles = false;
    std::vector<Layer> m_layers;
};

} // namespace rccfrg::gameplay
