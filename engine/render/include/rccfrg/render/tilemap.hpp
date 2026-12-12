#pragma once

#include <rccfrg/render/renderer.hpp>

#include <array>
#include <functional>
#include <vector>

namespace rccfrg::render {

// Прямоугольный диапазон клеток (границы включительно).
struct CellRange {
    int firstX = 0;
    int firstY = 0;
    int lastX = -1;
    int lastY = -1;

    [[nodiscard]] bool isEmpty() const noexcept { return lastX < firstX || lastY < firstY; }
};

// Клетки сетки width × height (размер клетки cellSize), которые пересекает прямоугольник view.
// Всё за краем сетки отсекается; view целиком вне сетки — пустой диапазон.
[[nodiscard]] CellRange visibleCells(const RectF& view, float cellSize, int width, int height) noexcept;

// Часть клетки: прямоугольник в пикселях текстуры и место в клетке в долях её стороны (0–1).
struct TilePiece {
    RectF source;
    RectF place{0.0f, 0.0f, 1.0f, 1.0f};
};

// Что нарисовать в клетке: до четырёх частей — тайл целиком или четыре четвертинки автотайла (M5e).
// Пустая клетка — без частей.
struct TileCell {
    std::array<TilePiece, 4> pieces{};
    int count = 0;

    [[nodiscard]] bool empty() const noexcept { return count == 0; }
    // Клетка из одного тайла целиком.
    [[nodiscard]] static TileCell whole(const RectF& source) noexcept {
        TileCell cell;
        cell.add(source, {0.0f, 0.0f, 1.0f, 1.0f});
        return cell;
    }
    void add(const RectF& source, const RectF& place) noexcept {
        if (count < static_cast<int>(pieces.size())) {
            pieces[static_cast<std::size_t>(count++)] = {source, place};
        }
    }
};

// Источник клетки (x, y) слоя.
using TileSource = std::function<TileCell(int x, int y)>;

// Прямоугольники одного чанка chunkSize × chunkSize клеток (крайние чанки карты могут быть меньше).
// Позиции — в логических пикселях мира: клетка (x, y) занимает (x·tileSize, y·tileSize).
[[nodiscard]] std::vector<SpriteQuad> buildChunkQuads(int chunkX, int chunkY, int chunkSize, int width, int height,
                                                      float tileSize, const TileSource& source);

// Статичный слой тайлов, разбитый на чанки. Каждый непустой чанк — меш в памяти GPU: тайлы
// не пересылаются каждый кадр, а рисуются только чанки, попавшие в вид.
// Анимированные тайлы в чанки не кладут: их рисуют отдельно, чтобы не перестраивать меши.
class ChunkedTileLayer {
public:
    static constexpr int kDefaultChunkSize = 16;

    ChunkedTileLayer() = default;
    ~ChunkedTileLayer();
    ChunkedTileLayer(ChunkedTileLayer&& other) noexcept;
    ChunkedTileLayer& operator=(ChunkedTileLayer&& other) noexcept;
    ChunkedTileLayer(const ChunkedTileLayer&) = delete;
    ChunkedTileLayer& operator=(const ChunkedTileLayer&) = delete;

    // Слой width × height клеток по tileSize логических пикселей, тайлы — из texture.
    // Рендерер должен жить дольше слоя.
    void build(Renderer& renderer, const Texture& texture, int width, int height, float tileSize,
               const TileSource& source, int chunkSize = kDefaultChunkSize);
    // Перестроить чанки, которые задевает диапазон клеток cells (правка карты в редакторе).
    void rebuild(const CellRange& cells, const TileSource& source);
    void clear();

    // view — видимая область мира в логических пикселях. params — множитель цвета, смешивание и сдвиг слоя: копия
    // зацикленной карты (M13c) — тот же меш со сдвигом на размер карты, видимые чанки — по виду минус сдвиг.
    void draw(Renderer& renderer, const RectF& view, const MeshDrawParams& params = {}) const;

    // Число непустых чанков (мешей).
    [[nodiscard]] int meshCount() const noexcept;

private:
    [[nodiscard]] std::size_t chunkIndex(int cx, int cy) const noexcept {
        return static_cast<std::size_t>(cy) * static_cast<std::size_t>(m_chunksX) + static_cast<std::size_t>(cx);
    }

    Renderer* m_renderer = nullptr;
    Texture m_texture;
    int m_width = 0;
    int m_height = 0;
    float m_tileSize = 0.0f;
    int m_chunkSize = 0;
    int m_chunksX = 0;
    int m_chunksY = 0;
    float m_chunkPixels = 0.0f;
    std::vector<SpriteMesh> m_meshes; // по строкам чанков; пустой чанк — невалидный меш
};

} // namespace rccfrg::render
