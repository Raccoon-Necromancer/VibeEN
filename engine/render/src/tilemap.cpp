#include <rccfrg/render/tilemap.hpp>

#include <algorithm>
#include <cmath>
#include <utility>

namespace rccfrg::render {

CellRange visibleCells(const RectF& view, float cellSize, int width, int height) noexcept {
    CellRange range;
    if (cellSize <= 0.0f || width <= 0 || height <= 0 || view.width <= 0.0f || view.height <= 0.0f) {
        return range;
    }
    const auto first = [cellSize](float value) { return static_cast<int>(std::floor(value / cellSize)); };
    // Правая и нижняя границы не включаются: клетка, которой вид только касается, не видна.
    const auto last = [cellSize](float value) { return static_cast<int>(std::ceil(value / cellSize)) - 1; };
    range.firstX = std::max(0, first(view.x));
    range.firstY = std::max(0, first(view.y));
    range.lastX = std::min(width - 1, last(view.x + view.width));
    range.lastY = std::min(height - 1, last(view.y + view.height));
    return range;
}

std::vector<SpriteQuad> buildChunkQuads(int chunkX, int chunkY, int chunkSize, int width, int height,
                                        float tileSize, const TileSource& source) {
    std::vector<SpriteQuad> quads;
    const int x0 = chunkX * chunkSize;
    const int y0 = chunkY * chunkSize;
    const int x1 = std::min(width, x0 + chunkSize);
    const int y1 = std::min(height, y0 + chunkSize);
    for (int y = y0; y < y1; ++y) {
        for (int x = x0; x < x1; ++x) {
            if (const std::optional<RectF> rect = source(x, y)) {
                quads.push_back({*rect,
                                 {static_cast<float>(x) * tileSize, static_cast<float>(y) * tileSize, tileSize,
                                  tileSize},
                                 {}});
            }
        }
    }
    return quads;
}

ChunkedTileLayer::~ChunkedTileLayer() {
    clear();
}

ChunkedTileLayer::ChunkedTileLayer(ChunkedTileLayer&& other) noexcept
    : m_renderer(std::exchange(other.m_renderer, nullptr)), m_chunksX(std::exchange(other.m_chunksX, 0)),
      m_chunksY(std::exchange(other.m_chunksY, 0)), m_chunkPixels(std::exchange(other.m_chunkPixels, 0.0f)),
      m_meshes(std::move(other.m_meshes)) {
    other.m_meshes.clear();
}

ChunkedTileLayer& ChunkedTileLayer::operator=(ChunkedTileLayer&& other) noexcept {
    if (this != &other) {
        clear();
        m_renderer = std::exchange(other.m_renderer, nullptr);
        m_chunksX = std::exchange(other.m_chunksX, 0);
        m_chunksY = std::exchange(other.m_chunksY, 0);
        m_chunkPixels = std::exchange(other.m_chunkPixels, 0.0f);
        m_meshes = std::move(other.m_meshes);
        other.m_meshes.clear();
    }
    return *this;
}

void ChunkedTileLayer::build(Renderer& renderer, const Texture& texture, int width, int height, float tileSize,
                             const TileSource& source, int chunkSize) {
    clear();
    if (width <= 0 || height <= 0 || chunkSize <= 0 || tileSize <= 0.0f) {
        return;
    }
    m_renderer = &renderer;
    m_chunksX = (width + chunkSize - 1) / chunkSize;
    m_chunksY = (height + chunkSize - 1) / chunkSize;
    m_chunkPixels = static_cast<float>(chunkSize) * tileSize;
    m_meshes.resize(static_cast<std::size_t>(m_chunksX) * static_cast<std::size_t>(m_chunksY));
    for (int cy = 0; cy < m_chunksY; ++cy) {
        for (int cx = 0; cx < m_chunksX; ++cx) {
            const std::vector<SpriteQuad> quads = buildChunkQuads(cx, cy, chunkSize, width, height, tileSize, source);
            if (!quads.empty()) {
                m_meshes[static_cast<std::size_t>(cy * m_chunksX + cx)] = renderer.createSpriteMesh(texture, quads);
            }
        }
    }
}

void ChunkedTileLayer::clear() {
    if (m_renderer != nullptr) {
        for (SpriteMesh& mesh : m_meshes) {
            if (mesh.valid()) {
                m_renderer->destroySpriteMesh(mesh);
            }
        }
    }
    m_meshes.clear();
    m_renderer = nullptr;
    m_chunksX = 0;
    m_chunksY = 0;
}

void ChunkedTileLayer::draw(Renderer& renderer, const RectF& view) const {
    const CellRange chunks = visibleCells(view, m_chunkPixels, m_chunksX, m_chunksY);
    for (int cy = chunks.firstY; cy <= chunks.lastY; ++cy) {
        for (int cx = chunks.firstX; cx <= chunks.lastX; ++cx) {
            const SpriteMesh& mesh = m_meshes[static_cast<std::size_t>(cy * m_chunksX + cx)];
            if (mesh.valid()) {
                renderer.drawSpriteMesh(mesh);
            }
        }
    }
}

int ChunkedTileLayer::meshCount() const noexcept {
    return static_cast<int>(std::count_if(m_meshes.begin(), m_meshes.end(), [](const SpriteMesh& m) { return m.valid(); }));
}

} // namespace rccfrg::render
