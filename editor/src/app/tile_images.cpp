#include "tile_images.hpp"

#include "imgui_backend.hpp"

#include <rccfrg/anim/sprite_sheet.hpp>
#include <rccfrg/data/map.hpp>

#include <algorithm>
#include <array>
#include <cmath>

namespace rccfrg::editor {

void drawTextureRect(ImDrawList& list, const render::Texture& texture, const anim::FrameRect& source, ImVec2 a,
                     ImVec2 b) {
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

void drawLoadingRect(ImDrawList& list, ImVec2 a, ImVec2 b) {
    list.AddRect(a, b, IM_COL32(150, 150, 160, 110));
}

void drawLoadingFrame(ImVec2 size, const char* label) {
    size.x = std::max(size.x, 4.0f);
    size.y = std::max(size.y, 4.0f);
    const ImVec2 a = ImGui::GetCursorScreenPos();
    const ImVec2 b(a.x + size.x, a.y + size.y);
    ImDrawList& list = *ImGui::GetWindowDrawList();
    drawLoadingRect(list, a, b);
    if (label != nullptr) {
        const ImVec2 text = ImGui::CalcTextSize(label);
        list.PushClipRect(a, b, true);
        list.AddText(ImVec2(a.x + std::max(2.0f, (size.x - text.x) * 0.5f), a.y + (size.y - text.y) * 0.5f),
                     ImGui::GetColorU32(ImGuiCol_TextDisabled), label);
        list.PopClipRect();
    }
    ImGui::Dummy(size);
}

namespace {

void drawAtlasRect(ImDrawList& list, const gameplay::TileAtlas& atlas, int cell, const render::RectF& part, ImVec2 a,
                   ImVec2 b) {
    const int page = atlas.pageOf(cell);
    if (page < 0 || static_cast<std::size_t>(page) >= atlas.pages.size()) {
        return;
    }
    const render::Texture& texture = atlas.pages[static_cast<std::size_t>(page)];
    if (!texture.valid()) {
        return;
    }
    const render::RectF whole = atlas.cellRect(cell);
    const auto w = static_cast<float>(texture.width);
    const auto h = static_cast<float>(texture.height);
    const float x = whole.x + part.x * whole.width;
    const float y = whole.y + part.y * whole.height;
    list.AddImage(ImTextureRef(static_cast<ImTextureID>(ImGuiRenderer::textureId(texture))), a, b, ImVec2(x / w, y / h),
                  ImVec2((x + part.width * whole.width) / w, (y + part.height * whole.height) / h));
}

} // namespace

void MasterSet::draw(ImDrawList& list, const data::ImageCell& cell, ImVec2 a, ImVec2 b) const {
    if (!has(cell.image)) {
        if (isLoading(cell.image)) {
            drawLoadingRect(list, a, b);
        }
        return;
    }
    const auto index = static_cast<std::size_t>(cell.image);
    drawTextureRect(list, textures[index], anim::masterCellRect(images[index], cell.column, cell.row), a, b);
}

void MasterSet::drawQuarter(ImDrawList& list, const data::AutotileDef& autotile, int frame,
                            data::AutotileQuarter quarter, ImVec2 a, ImVec2 b) const {
    const data::ImageCell cell = autotile.blockCell(frame, quarter.x / 2, quarter.y / 2);
    if (!has(cell.image)) {
        if (isLoading(cell.image)) {
            drawLoadingRect(list, a, b);
        }
        return;
    }
    const auto index = static_cast<std::size_t>(cell.image);
    const anim::FrameRect whole = anim::masterCellRect(images[index], cell.column, cell.row);
    drawTextureRect(list, textures[index], anim::quarterInCell(whole, quarter), a, b);
}

void MasterSet::drawAutotile(ImDrawList& list, const data::AutotileDef& autotile, int frame, std::uint8_t neighbors,
                             ImVec2 a, float size) const {
    const std::array<data::AutotileQuarter, 4> quarters = data::autotileQuarters(neighbors);
    const float half = size * 0.5f;
    for (std::size_t q = 0; q < quarters.size(); ++q) {
        const ImVec2 qa(a.x + static_cast<float>(q % 2) * half, a.y + static_cast<float>(q / 2) * half);
        drawQuarter(list, autotile, frame, quarters[q], qa, ImVec2(qa.x + half, qa.y + half));
    }
}

void MasterSet::drawAutotileIcon(ImDrawList& list, const data::AutotileDef& autotile, int frame, ImVec2 a,
                                 float size) const {
    draw(list, autotile.blockCell(frame, 0, 0), a, ImVec2(a.x + size, a.y + size));
}

void MasterSet::drawAnitile(ImDrawList& list, const data::AnitileDef& anitile, int frame, ImVec2 a, float size) const {
    if (anitile.frames.empty()) {
        return;
    }
    draw(list, anitile.frames[static_cast<std::size_t>(frame) % anitile.frames.size()], a,
         ImVec2(a.x + size, a.y + size));
}

void drawTableTile(ImDrawList& list, const gameplay::TileAtlas& atlas, const data::MapTileTable& table, int index,
                   std::uint8_t neighbors, ImVec2 a, float size, std::uint64_t time) {
    const data::TableTile* tile = table.tile(index);
    if (tile == nullptr) {
        return;
    }
    const int frame = tile->frameAt(time);
    if (tile->kind != data::CellKind::Autotile) {
        drawAtlasRect(list, atlas, tile->frameCell(frame), {0.0f, 0.0f, 1.0f, 1.0f}, a, ImVec2(a.x + size, a.y + size));
        return;
    }
    const std::array<data::AutotileQuarter, 4> quarters = data::autotileQuarters(neighbors);
    const float half = size * 0.5f;
    for (std::size_t q = 0; q < quarters.size(); ++q) {
        const data::AutotileQuarter quarter = quarters[q];
        const ImVec2 qa(a.x + static_cast<float>(q % 2) * half, a.y + static_cast<float>(q / 2) * half);
        drawAtlasRect(list, atlas, tile->blockCell(frame, quarter.x / 2, quarter.y / 2),
                      {static_cast<float>(quarter.x % 2) * 0.5f, static_cast<float>(quarter.y % 2) * 0.5f, 0.5f, 0.5f},
                      qa, ImVec2(qa.x + half, qa.y + half));
    }
}

void drawTableIcon(ImDrawList& list, const gameplay::TileAtlas& atlas, const data::MapTileTable& table, int index,
                   ImVec2 a, float size, std::uint64_t time) {
    const data::TableTile* tile = table.tile(index);
    if (tile == nullptr) {
        return;
    }
    const int frame = tile->frameAt(time);
    const int cell = tile->kind == data::CellKind::Autotile ? tile->blockCell(frame, 0, 0) : tile->frameCell(frame);
    drawAtlasRect(list, atlas, cell, {0.0f, 0.0f, 1.0f, 1.0f}, a, ImVec2(a.x + size, a.y + size));
}

void drawAutotilePreview(ImDrawList& list, const MasterSet& masters, const data::AutotileDef& autotile,
                         std::span<const int> cells, int width, int height, ImVec2 origin, float cell,
                         std::uint64_t time) {
    const int frame = anim::animationFrame(autotile.frames, autotile.frameTime, time);
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            if (cells[static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x)] !=
                1) {
                continue;
            }
            masters.drawAutotile(
                list, autotile, frame, data::autotileNeighbors(cells, width, height, x, y),
                ImVec2(origin.x + static_cast<float>(x) * cell, origin.y + static_cast<float>(y) * cell), cell);
        }
    }
}

void drawShadowBadge(ImDrawList& list, ImVec2 a, ImVec2 b) {
    const float radius = (b.x - a.x) * 0.12f;
    const ImVec2 mark(a.x + radius * 1.6f, b.y - radius * 1.6f);
    list.AddCircleFilled(mark, radius, IM_COL32(10, 10, 20, 200));
    list.AddCircle(mark, radius, IM_COL32(200, 200, 220, 220));
}

void drawPropsBadge(ImDrawList& list, const data::TileProps& props, ImVec2 a, ImVec2 b) {
    const float cell = b.x - a.x;
    const ImVec2 center((a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f);
    const float r = cell * 0.16f;
    list.AddRectFilled(ImVec2(center.x - r * 1.4f, center.y - r * 1.4f),
                       ImVec2(center.x + r * 1.4f, center.y + r * 1.4f), IM_COL32(0, 0, 0, 110), r * 0.4f);
    switch (props.passage) {
    case data::Passage::Passable:
        list.AddCircle(center, r, IM_COL32(120, 235, 140, 255), 0, 2.5f);
        break;
    case data::Passage::Blocked:
        list.AddLine(ImVec2(center.x - r, center.y - r), ImVec2(center.x + r, center.y + r),
                     IM_COL32(255, 110, 100, 255), 3.0f);
        list.AddLine(ImVec2(center.x - r, center.y + r), ImVec2(center.x + r, center.y - r),
                     IM_COL32(255, 110, 100, 255), 3.0f);
        break;
    case data::Passage::Above:
        list.AddTriangleFilled(ImVec2(center.x, center.y - r * 1.2f), ImVec2(center.x - r, center.y + r * 0.8f),
                               ImVec2(center.x + r, center.y + r * 0.8f), IM_COL32(120, 180, 255, 255));
        break;
    }
    const float edge = std::max(3.0f, cell * 0.08f);
    const ImU32 sideColor = IM_COL32(255, 170, 60, 255);
    if ((props.blockedSides & data::sideBit(data::Direction::Up)) != 0) {
        list.AddRectFilled(a, ImVec2(b.x, a.y + edge), sideColor);
    }
    if ((props.blockedSides & data::sideBit(data::Direction::Down)) != 0) {
        list.AddRectFilled(ImVec2(a.x, b.y - edge), b, sideColor);
    }
    if ((props.blockedSides & data::sideBit(data::Direction::Left)) != 0) {
        list.AddRectFilled(a, ImVec2(a.x + edge, b.y), sideColor);
    }
    if ((props.blockedSides & data::sideBit(data::Direction::Right)) != 0) {
        list.AddRectFilled(ImVec2(b.x - edge, a.y), b, sideColor);
    }
    if (props.terrainTag != 0) {
        const std::string tag = std::to_string(props.terrainTag);
        list.AddText(ImVec2(a.x + edge + 2.0f, a.y + edge), IM_COL32(255, 255, 255, 255), tag.c_str());
    }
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

int pickImageCell(const char* id, const render::Texture& texture, int columns, int rows, float cell, int selected,
                  const std::function<anim::FrameRect(int)>& source, const std::function<std::string(int)>& label) {
    if (!texture.valid()) {
        return -1;
    }
    return pickGridCell(
        id, columns, rows, cell, selected,
        [&](ImDrawList& list, int index, ImVec2 a, ImVec2 b) { drawTextureRect(list, texture, source(index), a, b); },
        label);
}

int pickGridCell(const char* id, int columns, int rows, float cell, int selected,
                 const std::function<void(ImDrawList&, int, ImVec2, ImVec2)>& draw,
                 const std::function<std::string(int)>& label) {
    if (columns <= 0 || rows <= 0) {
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
        ImDrawList& list = *ImGui::GetWindowDrawList();
        const GridSpan span = visibleCells(list, origin, ImVec2(step, step), columns, rows);
        for (int row = span.firstRow; row < span.lastRow; ++row) {
            for (int column = span.firstColumn; column < span.lastColumn; ++column) {
                const int index = row * columns + column;
                const ImVec2 a(origin.x + static_cast<float>(column) * step, origin.y + static_cast<float>(row) * step);
                const ImVec2 b(a.x + cell, a.y + cell);
                list.AddRectFilled(a, b, IM_COL32(20, 20, 24, 255));
                draw(list, index, a, b);
                if (index == selected) {
                    list.AddRect(a, b, IM_COL32(255, 220, 80, 255), 0.0f, 2.0f);
                }
            }
        }
        if (hovered) {
            const ImVec2 mouse = ImGui::GetIO().MousePos;
            const int column = std::clamp(static_cast<int>((mouse.x - origin.x) / step), 0, columns - 1);
            const int row = std::clamp(static_cast<int>((mouse.y - origin.y) / step), 0, rows - 1);
            const int index = row * columns + column;
            const ImVec2 a(origin.x + static_cast<float>(column) * step, origin.y + static_cast<float>(row) * step);
            list.AddRect(a, ImVec2(a.x + cell, a.y + cell), IM_COL32(255, 255, 255, 200), 0.0f, 1.5f);
            const std::string text = label(index);
            if (!text.empty()) {
                ImGui::SetTooltip("%s", text.c_str());
                if (clicked) {
                    picked = index;
                }
            }
        }
    }
    ImGui::EndChild();
    return picked;
}

} // namespace rccfrg::editor
