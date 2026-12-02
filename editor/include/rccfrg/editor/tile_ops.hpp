#pragma once

// Операции над слоем карты (тайлы или регионы): клетки width × height построчно сверху вниз.
// Инструменты редактора карт — карандаш, прямоугольник, заливка, выделение — сводятся к ним.

#include <rccfrg/data/map.hpp>

#include <optional>
#include <vector>

namespace rccfrg::editor {

// Прямоугольник клеток.
struct CellRect {
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;

    [[nodiscard]] bool empty() const noexcept { return width <= 0 || height <= 0; }
    [[nodiscard]] bool contains(int cx, int cy) const noexcept {
        return cx >= x && cy >= y && cx < x + width && cy < y + height;
    }
    // Прямоугольник с углами в клетках a и b (включительно, в любом порядке).
    [[nodiscard]] static CellRect fromCorners(int ax, int ay, int bx, int by) noexcept;
    // Объединение (пустой не учитывается).
    [[nodiscard]] CellRect united(const CellRect& other) const noexcept;
    // Пересечение с картой width × height.
    [[nodiscard]] CellRect clipped(int mapWidth, int mapHeight) const noexcept;

    friend bool operator==(const CellRect&, const CellRect&) = default;
};

// Прямоугольник значений: штамп кисти, выделение, буфер обмена. data::kNoTile — пустая клетка.
struct TileBlock {
    int width = 0;
    int height = 0;
    std::vector<int> cells;

    [[nodiscard]] bool empty() const noexcept { return width <= 0 || height <= 0; }
    [[nodiscard]] int at(int x, int y) const noexcept {
        return cells[static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x)];
    }
    [[nodiscard]] static TileBlock single(int value) { return {1, 1, {value}}; }
};

// Слой: клетки карты и её размер.
struct GridRef {
    std::vector<int>& cells;
    int width = 0;
    int height = 0;
};

// Штамп с левым верхним углом в (x, y); за краем карты не рисуется. Пустые клетки штампа стирают,
// если erase, иначе пропускаются. Результат — изменённая область (пусто — ничего не изменилось).
CellRect applyStamp(GridRef grid, const TileBlock& stamp, int x, int y, bool erase = true);

// Прямоугольник area, заполненный штампом как узором (узор привязан к углу area).
CellRect fillRect(GridRef grid, const TileBlock& stamp, const CellRect& area);

// Заливка: связная по сторонам область клеток с тем же значением, что в (x, y), — штампом-узором,
// привязанным к (x, y).
CellRect floodFill(GridRef grid, const TileBlock& stamp, int x, int y);

// Штамп можно рисовать на слое тайлов карты с этим тайлсетом: в нём только пустые клетки (kNoTile), тайлы
// тайлсета и его наборы автотайлов. Иное записалось бы в слой, и карта перестала бы разбираться
// (data::validateMapTiles) до отмены.
[[nodiscard]] bool stampFitsTileset(const TileBlock& stamp, const data::TilesetDef& tileset);

// Штамп мазка (карандаш, прямоугольник, заливка): на слое регионов — номер региона region, на слое тайлов —
// кисть brush, если она подходит тайлсету карты (stampFitsTileset). nullopt — мазка нет: кисть собрана не
// для этой карты (вставка буфера, снятого с другой карты, смена тайлсета), её надо сбросить.
[[nodiscard]] std::optional<TileBlock> strokeStamp(const TileBlock& brush, bool regionsLayer, int region,
                                                   const data::TilesetDef& tileset);

// Буфер обмена карты можно взять в кисть слоя тайлов: он не пуст, снят со слоя тайлов (регионы 0…255 —
// не тайлы, хотя малые номера и есть в тайлсете: кисть записала бы их в слой тайлов) и подходит тайлсету
// карты (stampFitsTileset).
[[nodiscard]] bool clipboardFitsTileLayer(const TileBlock& clipboard, bool fromRegions,
                                          const data::TilesetDef& tileset);

// Копия прямоугольника; за краем карты — kNoTile.
[[nodiscard]] TileBlock copyBlock(const std::vector<int>& cells, int width, int height, const CellRect& area);

// Заполнить прямоугольник одним значением.
CellRect clearRect(GridRef grid, const CellRect& area, int value = data::kNoTile);

// Слой нового размера: левый верхний угол на месте, новые клетки — fill.
[[nodiscard]] std::vector<int> resizeCells(const std::vector<int>& cells, int oldWidth, int oldHeight, int newWidth,
                                           int newHeight, int fill);

} // namespace rccfrg::editor
