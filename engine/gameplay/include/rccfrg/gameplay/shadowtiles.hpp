#pragma once

// Части тенетайлов карты (доработка M13d) — общие для игры (MapWorld: рисование с персонажами и тени) и предпросмотра
// «Вид → Освещение и тени» в окне карты редактора. Тенетайл — тайл или мультитайл до 8 × 8 из раздела «Тенетайлы»
// тайлмапа (data/tilemap.hpp); каждая клетка карты с его частью — отдельная часть. Части одного мультитайла рисуются
// по общей линии ног (нижний край мультитайла), их тени сходятся без шва, а его собственный свет (фонарь) его не
// затеняет. С последних штрихов M13d частями становятся и анитайлы с тенью (часть 1 × 1 с кадрами), а тенетайл без
// тени остаётся частью, но тени не даёт (data::TableTile: standing и shadow). С ещё одного штриха — и клетки автотайлов
// с тенью: часть 1 × 1 из четвертинок по соседям (pieceSprites).

#include <rccfrg/data/map.hpp>
#include <rccfrg/data/tile_table.hpp>
#include <rccfrg/gameplay/tile_atlas.hpp>
#include <rccfrg/render/camera.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace rccfrg::gameplay {

// Хозяин мультитайла слоя layer с левым верхним углом (originX, originY) — общий у его частей и у света его ячеек.
// Не 0 и не пересекается с хозяевами-персонажами (entityOwner).
[[nodiscard]] constexpr std::uint64_t shadowtileOwner(std::size_t layer, int originX, int originY) noexcept {
    return (std::uint64_t{1} << 62) | (static_cast<std::uint64_t>(layer) << 40) |
           (static_cast<std::uint64_t>(static_cast<std::uint32_t>(originY)) << 20) |
           static_cast<std::uint64_t>(static_cast<std::uint32_t>(originX) & 0xfffffu);
}
// Хозяин-персонаж (герой, событие): номер сущности + 1.
[[nodiscard]] constexpr std::uint64_t entityOwner(std::uint32_t entity) noexcept {
    return static_cast<std::uint64_t>(entity) + 1;
}
// Хозяин клетки (x, y) слоя layer с кодом code — её свет и её часть: у части тенетайла — весь мультитайл, у других
// клеток — сама клетка (фонарь-анитайл с тенью не затеняет сам себя).
[[nodiscard]] constexpr std::uint64_t cellOwner(std::size_t layer, int x, int y, int code) noexcept {
    return data::cellKind(code) == data::CellKind::Shadowtile
               ? shadowtileOwner(layer, x - data::partColumn(code), y - data::partRow(code))
               : shadowtileOwner(layer, x, y);
}

struct ShadowtilePiece {
    float x = 0.0f; // левый верхний угол клетки, лп
    float y = 0.0f;
    int tile = -1; // тайл таблицы (у анитайла кадр — по времени: TableTile::frameAt)
    float footX = 0.0f; // середина нижнего края мультитайла, лп: от неё — тень, по ней — порядок рисования
    float footY = 0.0f;
    bool base = false; // нижний ряд мультитайла: под ним — круглое пятно тени без солнца
    bool shadow = true; // отбрасывает тень (у тенетайла без тени и только рисуется с персонажами — нет)
    std::uint8_t neighbors = 0; // форма клетки автотайла с тенью — маска соседей (data/autotile.hpp)
    std::uint16_t layer = 0; // слой карты (окно карты редактора скрывает слои)
    float baseWidth = 0.0f; // ширина мультитайла, лп
    std::uint64_t owner = 0;
};

class ShadowtileIndex {
public:
    // Части всех слоёв — по чанкам: клетки, тайл которых рисуется с персонажами (TableTile::standing; тайлы — из
    // таблицы, которой построена карта; правка карты — build заново).
    void build(const data::MapDef& map, const data::MapTileTable& table, float tileSize);
    void clear();
    [[nodiscard]] std::size_t size() const noexcept { return m_pieces.size(); }
    // Сколько частей — анитайлы и клетки автотайлов с тенью (остальные — части тенетайлов).
    [[nodiscard]] std::size_t anitileCount() const noexcept { return m_anitiles; }
    [[nodiscard]] std::size_t autotileCount() const noexcept { return m_autotiles; }
    [[nodiscard]] bool empty() const noexcept { return m_pieces.empty(); }
    [[nodiscard]] const ShadowtilePiece& operator[](std::size_t index) const noexcept { return m_pieces[index]; }

    // Части, клетки которых задевают area (лп, без сдвига копий): fn(номер части).
    template <class Fn> void forEachIn(const render::RectF& area, Fn&& fn) const {
        if (m_pieces.empty() || m_tileSize <= 0.0f) {
            return;
        }
        const float chunkPixels = static_cast<float>(kChunkSize) * m_tileSize;
        const auto first = [chunkPixels](float position) {
            return static_cast<int>(std::max(0.0f, position) / chunkPixels);
        };
        const int firstX = first(area.x);
        const int firstY = first(area.y);
        const int lastX = std::min(m_chunksX - 1, static_cast<int>((area.x + area.width) / chunkPixels));
        const int lastY = std::min(m_chunksY - 1, static_cast<int>((area.y + area.height) / chunkPixels));
        const float right = area.x + area.width;
        const float bottom = area.y + area.height;
        for (int chunkY = firstY; chunkY <= lastY; ++chunkY) {
            for (int chunkX = firstX; chunkX <= lastX; ++chunkX) {
                const auto chunk = static_cast<std::size_t>(chunkY) * static_cast<std::size_t>(m_chunksX) +
                                   static_cast<std::size_t>(chunkX);
                for (std::uint32_t i = m_chunkStart[chunk]; i < m_chunkStart[chunk + 1]; ++i) {
                    const ShadowtilePiece& piece = m_pieces[i];
                    if (piece.x + m_tileSize > area.x && piece.x < right && piece.y + m_tileSize > area.y &&
                        piece.y < bottom) {
                        fn(static_cast<std::size_t>(i));
                    }
                }
            }
        }
    }

private:
    static constexpr int kChunkSize = 16;

    std::vector<ShadowtilePiece> m_pieces; // по чанкам подряд
    std::vector<std::uint32_t> m_chunkStart; // начало чанка в m_pieces; последний — конец
    int m_chunksX = 0;
    int m_chunksY = 0;
    float m_tileSize = 0.0f;
    std::size_t m_anitiles = 0;
    std::size_t m_autotiles = 0;
};

// Спрайт части: страница атласа, источник в пикселях страницы и место в мире (лп, без сдвига копии карты).
struct PieceSprite {
    const render::Texture* texture = nullptr;
    render::RectF source;
    render::RectF target;
};
// Спрайты части piece (тайл таблицы tile) в момент time: у части тенетайла и анитайла — ячейка кадра во всю клетку, у
// автотайла — до четырёх четвертинок по форме (piece.neighbors), как в мешах слоёв. Возвращает число спрайтов в out.
[[nodiscard]] int pieceSprites(const TileAtlas& atlas, const data::TableTile& tile, const ShadowtilePiece& piece,
                               std::uint64_t time, float tileSize, std::array<PieceSprite, 4>& out);

} // namespace rccfrg::gameplay
