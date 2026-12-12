#include <rccfrg/data/autotile.hpp>
#include <rccfrg/data/map.hpp>

namespace rccfrg::data {

namespace {

// Четвертинка рамки 2×2 (4×4 четвертинки) — строки блока 2–5.
constexpr AutotileQuarter frame(int x, int y) noexcept {
    return {x, y + 2};
}

// Четвертинка клетки: right — правая половина, bottom — нижняя. vertical — сосед сверху (снизу) свой,
// horizontal — сосед слева (справа) свой, diagonal — свой сосед по диагонали между ними.
// Четвертинка берётся из той же половины тайла, что и место в клетке: узор тайла (волны, камешки)
// стыкуется с соседними клетками, как у целого тайла.
constexpr AutotileQuarter quarter(bool right, bool bottom, bool vertical, bool horizontal, bool diagonal) noexcept {
    const int side = right ? 3 : 0; // столбец рамки у её края
    const int inner = right ? 1 : 2; // столбец рамки внутри: та же половина тайла, что и side
    const int edge = bottom ? 3 : 0; // строка рамки у её края
    const int middle = bottom ? 1 : 2;
    if (!vertical && !horizontal) {
        return frame(side, edge); // внешний угол
    }
    if (!vertical) {
        return frame(inner, edge); // край сверху (снизу)
    }
    if (!horizontal) {
        return frame(side, middle); // край слева (справа)
    }
    if (!diagonal) {
        return {2 + (right ? 1 : 0), bottom ? 1 : 0}; // внутренний угол — тайл 1 строки 0 блока
    }
    return frame(inner, middle); // середина
}

bool has(std::uint8_t mask, std::uint8_t bit) noexcept {
    return (mask & bit) != 0;
}

} // namespace

std::array<AutotileQuarter, 4> autotileQuarters(std::uint8_t n) noexcept {
    const bool up = has(n, kNeighborUp);
    const bool down = has(n, kNeighborDown);
    const bool left = has(n, kNeighborLeft);
    const bool right = has(n, kNeighborRight);
    return {quarter(false, false, up, left, has(n, kNeighborUpLeft)),
            quarter(true, false, up, right, has(n, kNeighborUpRight)),
            quarter(false, true, down, left, has(n, kNeighborDownLeft)),
            quarter(true, true, down, right, has(n, kNeighborDownRight))};
}

std::uint8_t autotileNeighbors(std::span<const int> cells, int width, int height, int x, int y, bool wrapX,
                               bool wrapY) noexcept {
    if (x < 0 || y < 0 || x >= width || y >= height ||
        cells.size() < static_cast<std::size_t>(width) * static_cast<std::size_t>(height)) {
        return 0;
    }
    const auto at = [&](int cx, int cy) {
        return cells[static_cast<std::size_t>(cy) * static_cast<std::size_t>(width) + static_cast<std::size_t>(cx)];
    };
    const int value = at(x, y);
    const auto same = [&](int dx, int dy) {
        int cx = x + dx;
        int cy = y + dy;
        if (wrapX) {
            cx = (cx + width) % width;
        }
        if (wrapY) {
            cy = (cy + height) % height;
        }
        if (cx < 0 || cy < 0 || cx >= width || cy >= height) {
            return true; // за краем карты — «свой»
        }
        return at(cx, cy) == value;
    };
    std::uint8_t mask = 0;
    constexpr struct {
        int dx;
        int dy;
        std::uint8_t bit;
    } kNeighbors[] = {{0, -1, kNeighborUp},       {1, -1, kNeighborUpRight}, {1, 0, kNeighborRight},
                      {1, 1, kNeighborDownRight}, {0, 1, kNeighborDown},     {-1, 1, kNeighborDownLeft},
                      {-1, 0, kNeighborLeft},     {-1, -1, kNeighborUpLeft}};
    for (const auto& neighbor : kNeighbors) {
        if (same(neighbor.dx, neighbor.dy)) {
            mask = static_cast<std::uint8_t>(mask | neighbor.bit);
        }
    }
    return mask;
}

std::uint8_t autotileNeighbors(const MapDef& map, std::size_t layer, int x, int y) noexcept {
    if (layer >= map.layers.size()) {
        return 0;
    }
    return autotileNeighbors(map.layers[layer].tiles, map.width, map.height, x, y, map.loopsX(), map.loopsY());
}

const char* autotileLayoutName(AutotileLayout layout) noexcept {
    switch (layout) {
    case AutotileLayout::Quarters:
        return "quarters";
    }
    return "quarters";
}

} // namespace rccfrg::data
