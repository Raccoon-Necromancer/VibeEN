#include "tile_images.hpp"

#include "imgui_backend.hpp"

#include <rccfrg/anim/sprite_sheet.hpp>
#include <rccfrg/data/map.hpp>
#include <rccfrg/editor/terms.hpp>

#include <algorithm>
#include <array>
#include <cmath>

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

GridSpan visibleCells(const ImDrawList& list, ImVec2 origin, ImVec2 step, int columns, int rows) {
    const ImVec2 min = list.GetClipRectMin();
    const ImVec2 max = list.GetClipRectMax();
    const auto index = [](float offset, float size, int count, bool up) {
        const float at = offset / std::max(1.0f, size);
        return std::clamp(static_cast<int>(up ? std::ceil(at) : std::floor(at)), 0, count);
    };
    return GridSpan{index(min.x - origin.x, step.x, columns, false), index(max.x - origin.x, step.x, columns, true),
                    index(min.y - origin.y, step.y, rows, false), index(max.y - origin.y, step.y, rows, true)};
}

float fitCell(float available, int columns, float minCell, float natural) {
    const float fit = std::floor(available / static_cast<float>(std::max(1, columns)));
    return std::clamp(fit, minCell, std::max(minCell, natural));
}

void drawTileGrid(ImDrawList& list, const render::Texture& texture, const data::TilesetDef& tileset, ImVec2 origin,
                  float cell) {
    const GridSpan span = visibleCells(list, origin, ImVec2(cell, cell), tileset.columns, tileset.rows);
    for (int row = span.firstRow; row < span.lastRow; ++row) {
        for (int column = span.firstColumn; column < span.lastColumn; ++column) {
            drawTile(list, texture, tileset, row * tileset.columns + column,
                     ImVec2(origin.x + static_cast<float>(column) * cell, origin.y + static_cast<float>(row) * cell),
                     cell);
        }
    }
}

int pickImageCell(const char* id, const render::Texture& texture, int columns, int rows, float cell, int selected,
                  const std::function<anim::FrameRect(int)>& source, const std::function<std::string(int)>& label) {
    if (columns <= 0 || rows <= 0 || !texture.valid()) {
        return -1;
    }
    const ImGuiStyle& style = ImGui::GetStyle();
    const float gap = 1.0f;
    const float step = cell + gap;
    const ImVec2 full(step * static_cast<float>(columns) - gap, step * static_cast<float>(rows) - gap);
    const ImVec2 display = ImGui::GetIO().DisplaySize;
    const ImVec2 limit(std::max(cell, display.x * 0.5f), std::max(cell, display.y * 0.5f));
    const bool wide = full.x > limit.x;
    const bool tall = full.y > limit.y;
    // Полоса прокрутки — только если сетка не помещается; место под полосу добавляется к области.
    const ImVec2 size(std::min(full.x, limit.x) + (tall ? style.ScrollbarSize : 0.0f),
                      std::min(full.y, limit.y) + (wide ? style.ScrollbarSize : 0.0f));
    int picked = -1;
    if (ImGui::BeginChild(id, size, ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar)) {
        if (ImGui::IsWindowAppearing() && selected >= 0 && selected < columns * rows) {
            ImGui::SetScrollX(static_cast<float>(selected % columns) * step - (size.x - cell) * 0.5f);
            ImGui::SetScrollY(static_cast<float>(selected / columns) * step - (size.y - cell) * 0.5f);
        }
        const ImVec2 origin = ImGui::GetCursorScreenPos();
        ImGui::InvisibleButton("grid", full);
        const bool hovered = ImGui::IsItemHovered();
        const bool clicked = ImGui::IsItemClicked(ImGuiMouseButton_Left);
        ImDrawList& draw = *ImGui::GetWindowDrawList();
        const GridSpan span = visibleCells(draw, origin, ImVec2(step, step), columns, rows);
        for (int row = span.firstRow; row < span.lastRow; ++row) {
            for (int column = span.firstColumn; column < span.lastColumn; ++column) {
                const int index = row * columns + column;
                const ImVec2 a(origin.x + static_cast<float>(column) * step, origin.y + static_cast<float>(row) * step);
                const ImVec2 b(a.x + cell, a.y + cell);
                draw.AddRectFilled(a, b, IM_COL32(20, 20, 24, 255));
                drawRect(draw, texture, source(index), a, b);
                if (index == selected) {
                    draw.AddRect(a, b, IM_COL32(255, 220, 80, 255), 0.0f, 2.0f);
                }
            }
        }
        if (hovered) {
            const ImVec2 mouse = ImGui::GetIO().MousePos;
            const int column = std::clamp(static_cast<int>((mouse.x - origin.x) / step), 0, columns - 1);
            const int row = std::clamp(static_cast<int>((mouse.y - origin.y) / step), 0, rows - 1);
            const int index = row * columns + column;
            const ImVec2 a(origin.x + static_cast<float>(column) * step, origin.y + static_cast<float>(row) * step);
            draw.AddRect(a, ImVec2(a.x + cell, a.y + cell), IM_COL32(255, 255, 255, 200), 0.0f, 1.5f);
            ImGui::SetTooltip("%s", label(index).c_str());
            if (clicked) {
                picked = index;
            }
        }
    }
    ImGui::EndChild();
    return picked;
}

} // namespace rccfrg::editor
