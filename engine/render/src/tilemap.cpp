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

std::vector<SpriteQuad> buildChunkQuads(int chunkX, int chunkY, int chunkSize, int width, int height, float tileSize,
                                        const TileSource& source) {
    std::vector<SpriteQuad> quads;
    const int x0 = chunkX * chunkSize;
    const int y0 = chunkY * chunkSize;
    const int x1 = std::min(width, x0 + chunkSize);
    const int y1 = std::min(height, y0 + chunkSize);
    quads.reserve(static_cast<std::size_t>(std::max(0, x1 - x0)) * static_cast<std::size_t>(std::max(0, y1 - y0)));
    for (int y = y0; y < y1; ++y) {
        for (int x = x0; x < x1; ++x) {
            const TileCell cell = source(x, y);
            for (int i = 0; i < cell.count; ++i) {
                const TilePiece& piece = cell.pieces[static_cast<std::size_t>(i)];
                quads.push_back({piece.source,
                                 {(static_cast<float>(x) + piece.place.x) * tileSize,
                                  (static_cast<float>(y) + piece.place.y) * tileSize, piece.place.width * tileSize,
                                  piece.place.height * tileSize},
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
    : m_renderer(std::exchange(other.m_renderer, nullptr)), m_texture(std::exchange(other.m_texture, {})),
      m_width(std::exchange(other.m_width, 0)), m_height(std::exchange(other.m_height, 0)),
      m_tileSize(std::exchange(other.m_tileSize, 0.0f)), m_chunkSize(std::exchange(other.m_chunkSize, 0)),
      m_chunksX(std::exchange(other.m_chunksX, 0)), m_chunksY(std::exchange(other.m_chunksY, 0)),
      m_chunkPixels(std::exchange(other.m_chunkPixels, 0.0f)), m_meshes(std::move(other.m_meshes)) {
    other.m_meshes.clear();
}

ChunkedTileLayer& ChunkedTileLayer::operator=(ChunkedTileLayer&& other) noexcept {
    if (this != &other) {
        clear();
        m_renderer = std::exchange(other.m_renderer, nullptr);
        m_texture = std::exchange(other.m_texture, {});
        m_width = std::exchange(other.m_width, 0);
        m_height = std::exchange(other.m_height, 0);
        m_tileSize = std::exchange(other.m_tileSize, 0.0f);
        m_chunkSize = std::exchange(other.m_chunkSize, 0);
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
    m_texture = texture;
    m_width = width;
    m_height = height;
    m_tileSize = tileSize;
    m_chunkSize = chunkSize;
    m_chunksX = (width + chunkSize - 1) / chunkSize;
    m_chunksY = (height + chunkSize - 1) / chunkSize;
    m_chunkPixels = static_cast<float>(chunkSize) * tileSize;
    m_meshes.resize(static_cast<std::size_t>(m_chunksX) * static_cast<std::size_t>(m_chunksY));
    for (int cy = 0; cy < m_chunksY; ++cy) {
        for (int cx = 0; cx < m_chunksX; ++cx) {
            const std::vector<SpriteQuad> quads = buildChunkQuads(cx, cy, chunkSize, width, height, tileSize, source);
            if (!quads.empty()) {
                m_meshes[chunkIndex(cx, cy)] = renderer.createSpriteMesh(texture, quads);
            }
        }
    }
}

void ChunkedTileLayer::rebuild(const CellRange& cells, const TileSource& source) {
    if (m_renderer == nullptr || cells.isEmpty()) {
        return;
    }
    const int firstX = std::max(0, cells.firstX) / m_chunkSize;
    const int firstY = std::max(0, cells.firstY) / m_chunkSize;
    const int lastX = std::min(m_width - 1, cells.lastX) / m_chunkSize;
    const int lastY = std::min(m_height - 1, cells.lastY) / m_chunkSize;
    for (int cy = firstY; cy <= lastY; ++cy) {
        for (int cx = firstX; cx <= lastX; ++cx) {
            SpriteMesh& mesh = m_meshes[chunkIndex(cx, cy)];
            if (mesh.valid()) {
                m_renderer->destroySpriteMesh(mesh);
            }
            const std::vector<SpriteQuad> quads =
                buildChunkQuads(cx, cy, m_chunkSize, m_width, m_height, m_tileSize, source);
            if (!quads.empty()) {
                mesh = m_renderer->createSpriteMesh(m_texture, quads);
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
    m_texture = {};
    m_width = 0;
    m_height = 0;
    m_chunksX = 0;
    m_chunksY = 0;
}

void ChunkedTileLayer::draw(Renderer& renderer, const RectF& view, const MeshDrawParams& params) const {
    const CellRange chunks = visibleCells({view.x - params.offsetX, view.y - params.offsetY, view.width, view.height},
                                          m_chunkPixels, m_chunksX, m_chunksY);
    for (int cy = chunks.firstY; cy <= chunks.lastY; ++cy) {
        for (int cx = chunks.firstX; cx <= chunks.lastX; ++cx) {
            const SpriteMesh& mesh = m_meshes[chunkIndex(cx, cy)];
            if (mesh.valid()) {
                renderer.drawSpriteMesh(mesh, params);
            }
        }
    }
}

int ChunkedTileLayer::meshCount() const noexcept {
    return static_cast<int>(
        std::count_if(m_meshes.begin(), m_meshes.end(), [](const SpriteMesh& m) { return m.valid(); }));
}

} // namespace rccfrg::render
