#include "tile_images.hpp"

#include "imgui_backend.hpp"

#include <rccfrg/anim/sprite_sheet.hpp>
#include <rccfrg/data/map.hpp>
#include <rccfrg/editor/terms.hpp>

#include <array>

namespace rccfrg::editor {

namespace {

void drawRect(ImDrawList& list, const render::Texture& texture, const anim::FrameRect& source, ImVec2 a, ImVec2 b) {
    if (!texture.valid() || source.width <= 0 || source.height <= 0) {
        return;
    }
    const auto w = static_cast<float>(texture.width);
    const auto h = static_cast<float>(texture.height);
    list.AddImage(
        ImTextureRef(static_cast<ImTextureID>(ImGuiRenderer::textureId(texture))), a, b,
        ImVec2(static_cast<float>(source.x) / w, static_cast<float>(source.y) / h),
        ImVec2(static_cast<float>(source.x + source.width) / w, static_cast<float>(source.y + source.height) / h));
}

} // namespace

void drawTile(ImDrawList& list, const render::Texture& texture, const data::TilesetDef& tileset, int tile, ImVec2 a,
              float size) {
    if (tile < 0 || tile >= tileset.tileCount()) {
        return;
    }
    drawRect(list, texture, anim::tileRect(tileset, tile), a, ImVec2(a.x + size, a.y + size));
}

void drawCellValue(ImDrawList& list, const render::Texture& texture, const data::TilesetDef& tileset, int value,
                   std::uint8_t neighbors, ImVec2 a, float size, std::uint64_t time) {
    if (!data::isAutotileCode(value)) {
        drawTile(list, texture, tileset, anim::animatedTile(value, tileset.props(value), time), a, size);
        return;
    }
    const data::AutotileDef* autotile = tileset.autotile(data::autotileIdOf(value));
    if (autotile == nullptr) {
        return;
    }
    const int frame = anim::autotileFrame(*autotile, time);
    const std::array<data::AutotileQuarter, 4> quarters = data::autotileQuarters(neighbors);
    const float half = size * 0.5f;
    for (std::size_t q = 0; q < quarters.size(); ++q) {
        const ImVec2 qa(a.x + static_cast<float>(q % 2) * half, a.y + static_cast<float>(q / 2) * half);
        drawRect(list, texture, anim::autotileQuarterRect(tileset, *autotile, frame, quarters[q]), qa,
                 ImVec2(qa.x + half, qa.y + half));
    }
}

void drawAutotileIcon(ImDrawList& list, const render::Texture& texture, const data::TilesetDef& tileset,
                      const data::AutotileDef& autotile, ImVec2 a, float size, std::uint64_t time) {
    const int tile = anim::autotileBlockTile(tileset, autotile, anim::autotileFrame(autotile, time), 0, 0);
    drawTile(list, texture, tileset, tile, a, size);
}

void drawCellGrid(ImDrawList& list, const render::Texture& texture, const data::TilesetDef& tileset,
                  std::span<const int> cells, int width, int height, ImVec2 origin, float cell, std::uint64_t time) {
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const int value =
                cells[static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x)];
            if (value == data::kNoTile) {
                continue;
            }
            drawCellValue(list, texture, tileset, value, data::autotileNeighbors(cells, width, height, x, y),
                          ImVec2(origin.x + static_cast<float>(x) * cell, origin.y + static_cast<float>(y) * cell),
                          cell, time);
        }
    }
}

std::string cellValueLabel(const data::TilesetDef& tileset, int value) {
    if (value == data::kNoTile) {
        return tr("autotile.empty");
    }
    if (!data::isAutotileCode(value)) {
        return trf("map.status.tile", std::to_string(value));
    }
    const int id = data::autotileIdOf(value);
    const data::AutotileDef* autotile = tileset.autotile(id);
    return trf("autotile.label", autotile != nullptr ? autotile->name : std::string(tr("autotile.missing")),
               std::to_string(id));
}

} // namespace rccfrg::editor
