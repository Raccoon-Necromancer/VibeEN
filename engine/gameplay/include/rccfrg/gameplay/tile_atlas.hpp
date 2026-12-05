#pragma once

// Атлас тайлов карты (M11a, решение 9 плана M11): каждая ячейка таблицы тайлов карты (data/tile_table.hpp)
// копируется из своего мастер-файла в общую текстуру с рамкой в 1 пиксель из своих же краёв — при дробном
// масштабе и сдвиге камеры на стыках тайлов не видно полос, а мастер-файлам не нужны зазоры. Страница —
// по размеру нужного, не больше kAtlasPageCells × kAtlasPageCells ячеек (2000×2000 пикселей). Обычно у
// карты одна страница: слой рисуется одним мешем на видимый чанк.

#include <rccfrg/data/tile_table.hpp>
#include <rccfrg/render/renderer.hpp>

#include <span>
#include <string>
#include <vector>

namespace rccfrg::gameplay {

inline constexpr int kAtlasCellStride = data::kTileSize + 2; // ячейка и рамка
inline constexpr int kAtlasPageCells = 40; // ячеек в строке и столбце страницы (2000 пикселей)

// Место ячейки в атласе: страница и левый верхний пиксель ячейки (без рамки).
struct AtlasSlot {
    int page = 0;
    int x = 0;
    int y = 0;
};

// Атлас в памяти: страницы и место каждой ячейки таблицы.
struct TileAtlasImage {
    std::vector<render::Image> pages;
    std::vector<AtlasSlot> slots; // по ячейке таблицы (MapTileTable::cells())
    // Ячейки за краем изображения и изображения, которые не прочитаны (их ячейки прозрачны).
    std::vector<std::string> errors;
};

// Собрать атлас: images — изображения table.images() по порядку (nullptr — не прочитано).
[[nodiscard]] TileAtlasImage buildTileAtlas(const data::MapTileTable& table,
                                            std::span<const render::Image* const> images);

// Атлас в памяти GPU.
struct TileAtlas {
    std::vector<render::Texture> pages;
    std::vector<AtlasSlot> slots;

    [[nodiscard]] bool empty() const noexcept { return pages.empty(); }
    // Ячейка таблицы cell в пикселях своей страницы; ячейки нет — пустой прямоугольник.
    [[nodiscard]] render::RectF cellRect(int cell) const noexcept;
    [[nodiscard]] int pageOf(int cell) const noexcept;
};

[[nodiscard]] TileAtlas uploadTileAtlas(render::Renderer& renderer, const TileAtlasImage& image,
                                        render::TextureFilter filter);
void destroyTileAtlas(render::Renderer& renderer, TileAtlas& atlas);

} // namespace rccfrg::gameplay
