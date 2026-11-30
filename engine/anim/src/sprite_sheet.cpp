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

int autotileFrame(const data::AutotileDef& autotile, std::uint64_t time) noexcept {
    if (autotile.frames <= 1 || autotile.frameTime <= 0) {
        return 0;
    }
    return static_cast<int>((time / static_cast<std::uint64_t>(autotile.frameTime)) %
                            static_cast<std::uint64_t>(autotile.frames));
}

int autotileBlockTile(const data::TilesetDef& tileset, const data::AutotileDef& autotile, int frame, int column,
                      int row) noexcept {
    return autotile.tile + frame * data::kAutotileBlockColumns + column + row * tileset.columns;
}

FrameRect autotileQuarterRect(const data::TilesetDef& tileset, const data::AutotileDef& autotile, int frame,
                              data::AutotileQuarter quarter) noexcept {
    const FrameRect tile = tileRect(tileset, autotileBlockTile(tileset, autotile, frame, quarter.x / 2, quarter.y / 2));
    const int half = tileset.tileSize / 2;
    return {tile.x + (quarter.x % 2) * half, tile.y + (quarter.y % 2) * half, half, half};
}

} // namespace rccfrg::anim
