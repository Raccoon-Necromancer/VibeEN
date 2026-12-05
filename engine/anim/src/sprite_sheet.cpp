#include <rccfrg/anim/sprite_sheet.hpp>

namespace rccfrg::anim {

FrameRect characterFrame(const data::CharacterSheetDef& sheet, data::Direction direction, int column) noexcept {
    return {column * sheet.frameWidth, sheet.rowFor(direction) * sheet.frameHeight, sheet.frameWidth,
            sheet.frameHeight};
}

int animationFrame(int frames, int frameTime, std::uint64_t time) noexcept {
    if (frames <= 1 || frameTime <= 0) {
        return 0;
    }
    return static_cast<int>((time / static_cast<std::uint64_t>(frameTime)) % static_cast<std::uint64_t>(frames));
}

FrameRect masterCellRect(const data::MasterImage& image, int column, int row) noexcept {
    if (column < 0 || row < 0) {
        return {};
    }
    return {data::masterCellX(image, column), data::masterCellY(image, row), data::kTileSize, data::kTileSize};
}

FrameRect quarterInCell(const FrameRect& cell, data::AutotileQuarter quarter) noexcept {
    const int halfWidth = cell.width / 2;
    const int halfHeight = cell.height / 2;
    return {cell.x + (quarter.x % 2) * halfWidth, cell.y + (quarter.y % 2) * halfHeight, halfWidth, halfHeight};
}

} // namespace rccfrg::anim
