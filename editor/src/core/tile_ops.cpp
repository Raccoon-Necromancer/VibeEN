#include <rccfrg/editor/tile_ops.hpp>

#include <rccfrg/data/autotile.hpp>
#include <rccfrg/data/tileset.hpp>

#include <algorithm>

namespace rccfrg::editor {

namespace {

std::size_t indexOf(int x, int y, int width) {
    return static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x);
}

// Положительный остаток: узор продолжается и влево-вверх от угла.
int wrap(int value, int size) {
    const int r = value % size;
    return r < 0 ? r + size : r;
}

struct ChangeBounds {
    int minX = 0;
    int minY = 0;
    int maxX = -1;
    int maxY = -1;
    bool any = false;

    void add(int x, int y) {
        if (!any) {
            minX = maxX = x;
            minY = maxY = y;
            any = true;
            return;
        }
        minX = std::min(minX, x);
        minY = std::min(minY, y);
        maxX = std::max(maxX, x);
        maxY = std::max(maxY, y);
    }
    [[nodiscard]] CellRect rect() const { return any ? CellRect::fromCorners(minX, minY, maxX, maxY) : CellRect{}; }
};

bool set(GridRef grid, int x, int y, int value, ChangeBounds& bounds) {
    int& cell = grid.cells[indexOf(x, y, grid.width)];
    if (cell == value) {
        return false;
    }
    cell = value;
    bounds.add(x, y);
    return true;
}

} // namespace

CellRect CellRect::fromCorners(int ax, int ay, int bx, int by) noexcept {
    const int left = std::min(ax, bx);
    const int top = std::min(ay, by);
    return {left, top, std::max(ax, bx) - left + 1, std::max(ay, by) - top + 1};
}

CellRect CellRect::united(const CellRect& other) const noexcept {
    if (other.empty()) {
        return *this;
    }
    if (empty()) {
        return other;
    }
    const int left = std::min(x, other.x);
    const int top = std::min(y, other.y);
    return {left, top, std::max(x + width, other.x + other.width) - left,
            std::max(y + height, other.y + other.height) - top};
}

CellRect CellRect::clipped(int mapWidth, int mapHeight) const noexcept {
    const int left = std::max(x, 0);
    const int top = std::max(y, 0);
    const int right = std::min(x + width, mapWidth);
    const int bottom = std::min(y + height, mapHeight);
    if (right <= left || bottom <= top) {
        return {};
    }
    return {left, top, right - left, bottom - top};
}

CellRect applyStamp(GridRef grid, const TileBlock& stamp, int x, int y, bool erase) {
    ChangeBounds bounds;
    if (stamp.empty()) {
        return {};
    }
    const CellRect area = CellRect{x, y, stamp.width, stamp.height}.clipped(grid.width, grid.height);
    for (int cy = area.y; cy < area.y + area.height; ++cy) {
        for (int cx = area.x; cx < area.x + area.width; ++cx) {
            const int value = stamp.at(cx - x, cy - y);
            if (value == data::kNoTile && !erase) {
                continue;
            }
            set(grid, cx, cy, value, bounds);
        }
    }
    return bounds.rect();
}

CellRect fillRect(GridRef grid, const TileBlock& stamp, const CellRect& area) {
    ChangeBounds bounds;
    if (stamp.empty()) {
        return {};
    }
    const CellRect clipped = area.clipped(grid.width, grid.height);
    for (int cy = clipped.y; cy < clipped.y + clipped.height; ++cy) {
        for (int cx = clipped.x; cx < clipped.x + clipped.width; ++cx) {
            set(grid, cx, cy, stamp.at(wrap(cx - area.x, stamp.width), wrap(cy - area.y, stamp.height)), bounds);
        }
    }
    return bounds.rect();
}

CellRect floodFill(GridRef grid, const TileBlock& stamp, int x, int y) {
    if (stamp.empty() || x < 0 || y < 0 || x >= grid.width || y >= grid.height) {
        return {};
    }
    const int target = grid.cells[indexOf(x, y, grid.width)];
    // Сначала — вся область (по старым значениям), затем узор: иначе узор, содержащий значение
    // области, оборвал бы заливку.
    std::vector<bool> inArea(grid.cells.size(), false);
    std::vector<std::pair<int, int>> stack{{x, y}};
    std::vector<std::pair<int, int>> area;
    inArea[indexOf(x, y, grid.width)] = true;
    while (!stack.empty()) {
        const auto [cx, cy] = stack.back();
        stack.pop_back();
        area.emplace_back(cx, cy);
        constexpr int kSteps[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
        for (const auto& step : kSteps) {
            const int nx = cx + step[0];
            const int ny = cy + step[1];
            if (nx < 0 || ny < 0 || nx >= grid.width || ny >= grid.height) {
                continue;
            }
            const std::size_t i = indexOf(nx, ny, grid.width);
            if (!inArea[i] && grid.cells[i] == target) {
                inArea[i] = true;
                stack.emplace_back(nx, ny);
            }
        }
    }
    ChangeBounds bounds;
    for (const auto& [cx, cy] : area) {
        set(grid, cx, cy, stamp.at(wrap(cx - x, stamp.width), wrap(cy - y, stamp.height)), bounds);
    }
    return bounds.rect();
}

bool stampFitsTileset(const TileBlock& stamp, const data::TilesetDef& tileset) {
    return std::all_of(stamp.cells.begin(), stamp.cells.end(), [&](int cell) {
        if (cell == data::kNoTile) {
            return true;
        }
        if (data::isAutotileCode(cell)) {
            return tileset.autotile(data::autotileIdOf(cell)) != nullptr;
        }
        return cell >= 0 && cell < tileset.tileCount();
    });
}

std::optional<TileBlock> strokeStamp(const TileBlock& brush, bool regionsLayer, int region,
                                     const data::TilesetDef& tileset) {
    if (regionsLayer) {
        return TileBlock::single(region);
    }
    if (!stampFitsTileset(brush, tileset)) {
        return std::nullopt;
    }
    return brush;
}

bool clipboardFitsTileLayer(const TileBlock& clipboard, bool fromRegions, const data::TilesetDef& tileset) {
    return !clipboard.empty() && !fromRegions && stampFitsTileset(clipboard, tileset);
}

TileBlock copyBlock(const std::vector<int>& cells, int width, int height, const CellRect& area) {
    TileBlock block;
    if (area.empty()) {
        return block;
    }
    block.width = area.width;
    block.height = area.height;
    block.cells.assign(static_cast<std::size_t>(area.width) * static_cast<std::size_t>(area.height), data::kNoTile);
    for (int y = 0; y < area.height; ++y) {
        for (int x = 0; x < area.width; ++x) {
            const int mx = area.x + x;
            const int my = area.y + y;
            if (mx >= 0 && my >= 0 && mx < width && my < height) {
                block.cells[indexOf(x, y, area.width)] = cells[indexOf(mx, my, width)];
            }
        }
    }
    return block;
}

CellRect clearRect(GridRef grid, const CellRect& area, int value) {
    return fillRect(grid, TileBlock::single(value), area);
}

std::vector<int> resizeCells(const std::vector<int>& cells, int oldWidth, int oldHeight, int newWidth, int newHeight,
                             int fill) {
    std::vector<int> result(
        static_cast<std::size_t>(std::max(newWidth, 0)) * static_cast<std::size_t>(std::max(newHeight, 0)), fill);
    for (int y = 0; y < std::min(oldHeight, newHeight); ++y) {
        for (int x = 0; x < std::min(oldWidth, newWidth); ++x) {
            result[indexOf(x, y, newWidth)] = cells[indexOf(x, y, oldWidth)];
        }
    }
    return result;
}

} // namespace rccfrg::editor
