#include <rccfrg/anim/sprite_sheet.hpp>

namespace rccfrg::anim {

FrameRect characterFrame(const data::CharacterSheetDef& sheet, data::Direction direction, int column) noexcept {
    return {column * sheet.frameWidth, sheet.rowFor(direction) * sheet.frameHeight, sheet.frameWidth,
            sheet.frameHeight};
}

int animatedTile(int tile, const data::TileProps& props, std::uint64_t time) noexcept {
    if (props.animation.frames <= 1) {
        return tile;
    }
    const std::uint64_t frame = (time / static_cast<std::uint64_t>(props.animation.frameTime)) %
                                static_cast<std::uint64_t>(props.animation.frames);
    return tile + static_cast<int>(frame);
}

FrameRect tileRect(const data::TilesetDef& tileset, int tile) noexcept {
    if (tileset.columns <= 0 || tile < 0) {
        return {};
    }
    const int step = tileset.tileSize + tileset.spacing;
    return {tileset.margin + (tile % tileset.columns) * step, tileset.margin + (tile / tileset.columns) * step,
            tileset.tileSize, tileset.tileSize};
}

} // namespace rccfrg::anim
