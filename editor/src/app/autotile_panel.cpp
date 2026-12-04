// Автотайлы в редакторе (M5e): вкладка «Автотайлы» палитры (кисть набором — карандаш, прямоугольник,
// заливка; ластик), раздел «Наборы автотайлов» формы тайлсета (новый набор, удаление — с местами
// использования на картах, блок — щелчком по изображению, кадры, предпросмотр форм) и окно
// «Карта → Заменить тайл…» (решение 4 плана M5e) — все клетки со значением на слое или на всей
// карте одним шагом истории.

#include "editor_app.hpp"
#include "tile_images.hpp"

#include <rccfrg/anim/sprite_sheet.hpp>
#include <rccfrg/editor/map_documents.hpp>
#include <rccfrg/editor/terms.hpp>
#include <rccfrg/editor/tileset_documents.hpp>

#include <imgui.h>

#include <algorithm>
#include <cmath>

namespace rccfrg::editor {

namespace {

// Предпросмотр форм набора: пруд неправильной формы с островом и заливом — видны края, внешние и
// внутренние углы.
constexpr int kPreviewWidth = 8;
constexpr int kPreviewHeight = 6;
constexpr const char* kPreviewShape[kPreviewHeight] = {
    "........", //
    ".###.##.", //
    ".######.", //
    ".##.###.", //
    "..####..", //
    "........",
};

const char* passageKey(data::Passage passage) {
    return passage == data::Passage::Blocked ? "palette.blocked"
           : passage == data::Passage::Above ? "palette.above"
                                             : "palette.passable";
}

// Первый тайл, с которого помещается блок 2×3 и который не занят блоками других наборов; нет — 0.
int freeBlockTile(const data::TilesetDef& tileset) {
    const auto covered = [&](int tile) {
        for (const data::AutotileDef& autotile : tileset.autotiles) {
            const int column = autotile.tile % std::max(1, tileset.columns);
            const int row = autotile.tile / std::max(1, tileset.columns);
            const int x = tile % tileset.columns;
            const int y = tile / tileset.columns;
            if (y >= row && y < row + data::kAutotileBlockRows && x >= column &&
                x < column + data::kAutotileBlockColumns * std::max(1, autotile.frames)) {
                return true;
            }
        }
        return false;
    };
    for (int row = 0; row + data::kAutotileBlockRows <= tileset.rows; ++row) {
        for (int column = 0; column + data::kAutotileBlockColumns <= tileset.columns; ++column) {
            bool free = true;
            for (int dy = 0; dy < data::kAutotileBlockRows && free; ++dy) {
                for (int dx = 0; dx < data::kAutotileBlockColumns && free; ++dx) {
                    free = !covered((row + dy) * tileset.columns + column + dx);
                }
            }
            if (free) {
                return row * tileset.columns + column;
            }
        }
    }
    return 0;
}

// «На что» по умолчанию в окне «Заменить тайл…»: первый набор автотайлов тайлсета, без них — пустая клетка.
int defaultReplaceTarget(const data::TilesetDef& tileset) {
    return tileset.autotiles.empty() ? data::kNoTile : data::autotileCode(tileset.autotiles.front().id);
}

} // namespace

// ---------------------------------------------------------------------------------------------
// Палитра: вкладка «Автотайлы»

void EditorApp::drawAutotilePalette() {
    const data::TilesetDef& tileset = m_map.tileset;
    if (ImGui::Button(tr("palette.eraser"))) {
        m_stamp = TileBlock::single(data::kNoTile);
        m_paletteSelection.reset();
        m_tool = m_tool == Tool::Eyedropper || m_tool == Tool::Select ? Tool::Pencil : m_tool;
    }
    ImGui::SameLine();
    ImGui::TextDisabled("%s", tr("palette.autotileTools"));
    ImGui::Separator();
    if (tileset.autotiles.empty()) {
        ImGui::TextWrapped("%s", tr("palette.noAutotiles"));
        if (ImGui::Button(tr("palette.openAutotiles"))) {
            m_showDatabase = true;
            m_dbSection = kTilesetsSection;
            m_dbTileset = tileset.id;
            m_focusDatabase = 3;
        }
        return;
    }
    const bool single = m_stamp.width == 1 && m_stamp.height == 1 && !m_stamp.cells.empty();
    const int selected = single && data::isAutotileCode(m_stamp.cells[0]) ? data::autotileIdOf(m_stamp.cells[0]) : 0;

    ImGui::BeginChild("autotiles");
    const float icon = std::clamp(ImGui::GetFontSize() * 3.0f, 32.0f, static_cast<float>(tileset.tileSize) * 1.5f);
    const float itemWidth = icon + ImGui::GetFontSize() * 2.0f;
    const float available = ImGui::GetContentRegionAvail().x;
    const int perRow = std::max(1, static_cast<int>(available / (itemWidth + ImGui::GetStyle().ItemSpacing.x)));
    ImDrawList& drawList = *ImGui::GetWindowDrawList();
    for (std::size_t i = 0; i < tileset.autotiles.size(); ++i) {
        const data::AutotileDef& autotile = tileset.autotiles[i];
        if (i % static_cast<std::size_t>(perRow) != 0) {
            ImGui::SameLine();
        }
        ImGui::PushID(autotile.id);
        const ImVec2 a = ImGui::GetCursorScreenPos();
        const float height = icon + ImGui::GetTextLineHeightWithSpacing();
        if (ImGui::InvisibleButton("set", ImVec2(itemWidth, height))) {
            m_stamp = TileBlock::single(data::autotileCode(autotile.id));
            m_paletteSelection.reset();
            if (m_tool == Tool::Eyedropper || m_tool == Tool::Select) {
                m_tool = Tool::Pencil;
            }
        }
        const bool hovered = ImGui::IsItemHovered();
        const ImVec2 iconPos(a.x + (itemWidth - icon) * 0.5f, a.y);
        drawList.AddRectFilled(iconPos, ImVec2(iconPos.x + icon, iconPos.y + icon), IM_COL32(20, 20, 24, 255));
        drawAutotileIcon(drawList, m_map.tilesetTexture, tileset, autotile, iconPos, icon, m_time);
        // Подпись: имя по центру под значком (длинное — обрезается).
        const std::string name = autotile.name.empty() ? "#" + std::to_string(autotile.id) : autotile.name;
        const ImVec2 textSize = ImGui::CalcTextSize(name.c_str());
        const float textX = a.x + std::max(0.0f, (itemWidth - textSize.x) * 0.5f);
        drawList.PushClipRect(ImVec2(a.x, a.y), ImVec2(a.x + itemWidth, a.y + height), true);
        drawList.AddText(ImVec2(textX, a.y + icon + 2.0f), ImGui::GetColorU32(ImGuiCol_Text), name.c_str());
        drawList.PopClipRect();
        if (autotile.id == selected) {
            drawList.AddRect(ImVec2(iconPos.x - 2.0f, iconPos.y - 2.0f),
                             ImVec2(iconPos.x + icon + 2.0f, iconPos.y + icon + 2.0f), IM_COL32(255, 230, 90, 255),
                             0.0f, 2.5f);
        } else if (hovered) {
            drawList.AddRect(iconPos, ImVec2(iconPos.x + icon, iconPos.y + icon), IM_COL32(255, 255, 255, 160));
        }
        if (hovered) {
            const data::TileProps& props = tileset.props(data::autotileCode(autotile.id));
            ImGui::SetTooltip("%s",
                              trf("palette.autotileTooltip", cellValueLabel(tileset, data::autotileCode(autotile.id)),
                                  tr(passageKey(props.passage)), std::to_string(props.terrainTag))
                                  .c_str());
        }
        ImGui::PopID();
    }
    ImGui::Spacing();
    ImGui::TextWrapped("%s", tr("palette.autotileHint"));
    ImGui::EndChild();
}

// ---------------------------------------------------------------------------------------------
// Форма тайлсета: наборы автотайлов

bool EditorApp::drawAutotileSection(JsonDocument& tileset) {
    const JsonDocument before = tileset;
    const data::TilesetDef geometry = tilesetOf(tileset);
    const std::vector<data::AutotileDef>& autotiles = geometry.autotiles;
    ImGui::SeparatorText(tr("autotile.section"));
    ImGui::TextWrapped("%s", tr("autotile.sectionHint"));
    if (autotileIndex(tileset, m_dbAutotile) < 0) {
        m_dbAutotile = autotiles.empty() ? 0 : autotiles.front().id;
    }

    if (ImGui::Button(tr("autotile.new"))) {
        m_dbAutotile = addAutotile(tileset, trf("autotile.newName", std::to_string(autotiles.size() + 1)),
                                   freeBlockTile(geometry));
    }
    ImGui::SameLine();
    const std::vector<AutotileUse> uses = m_dbAutotile != 0
                                              ? autotileUses(*m_project, stringOr(tileset, "id"), m_dbAutotile)
                                              : std::vector<AutotileUse>{};
    ImGui::BeginDisabled(m_dbAutotile == 0 || !uses.empty());
    if (ImGui::Button(tr("autotile.delete"))) {
        removeAutotile(tileset, m_dbAutotile);
        m_dbAutotile = 0;
    }
    ImGui::EndDisabled();
    if (!uses.empty() && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        std::string maps;
        for (const AutotileUse& use : uses) {
            maps += (maps.empty() ? "" : ", ") +
                    trf("autotile.useOnMap", mapDisplayName(use.map), std::to_string(use.cells));
        }
        ImGui::SetTooltip("%s", trf("autotile.used", maps).c_str());
    }

    // Текстура изображения тайлсета (тайлсет формы может быть не тайлсетом текущей карты).
    render::Texture texture;
    const std::string image = stringOr(tileset, "image");
    if (!image.empty() && m_resources) {
        if (const data::LoadResult<render::Texture> loaded = m_resources->texture(image); loaded) {
            texture = *loaded.value;
        }
    }

    // Список наборов.
    const float rowHeight = std::max(ImGui::GetTextLineHeightWithSpacing(), ImGui::GetFontSize() * 1.6f);
    const float listHeight = rowHeight * static_cast<float>(std::clamp(static_cast<int>(autotiles.size()), 1, 6)) +
                             ImGui::GetStyle().WindowPadding.y * 2.0f;
    ImGui::BeginChild("autotileList", ImVec2(0.0f, listHeight), ImGuiChildFlags_Borders);
    if (autotiles.empty()) {
        ImGui::TextDisabled("%s", tr("autotile.none"));
    }
    for (const data::AutotileDef& autotile : autotiles) {
        ImGui::PushID(autotile.id);
        const ImVec2 a = ImGui::GetCursorScreenPos();
        const std::string label = "      " + std::to_string(autotile.id) + " · " + autotile.name + "  (" +
                                  trf("autotile.atTile", std::to_string(autotile.tile)) + ")";
        if (ImGui::Selectable(label.c_str(), autotile.id == m_dbAutotile, ImGuiSelectableFlags_None,
                              ImVec2(0.0f, rowHeight - ImGui::GetStyle().ItemSpacing.y))) {
            m_dbAutotile = autotile.id;
        }
        const float side = rowHeight - ImGui::GetStyle().ItemSpacing.y;
        drawAutotileIcon(*ImGui::GetWindowDrawList(), texture, geometry, autotile, a, side, m_time);
        ImGui::PopID();
    }
    ImGui::EndChild();

    // Номер выбранного набора в списке этого кадра (набор, созданный только что, появится в следующем).
    int index = -1;
    for (std::size_t i = 0; i < autotiles.size(); ++i) {
        if (autotiles[i].id == m_dbAutotile) {
            index = static_cast<int>(i);
        }
    }
    if (index >= 0) {
        const data::AutotileDef& autotile = autotiles[static_cast<std::size_t>(index)];
        const int id = autotile.id;
        ImGui::PushID("autotile");
        ImGui::PushItemWidth(ImGui::GetFontSize() * 12.0f);
        ImGui::LabelText(tr("dbfield.id"), "%d", id);
        std::string name;
        if (textField(tr("dbfield.name"), autotile.name, name)) {
            setAutotileName(tileset, id, name);
        }
        int value = 0;
        if (intField(tr("autotile.tile"), autotile.tile, value)) {
            setAutotileTile(tileset, id, std::clamp(value, 0, std::max(0, geometry.tileCount() - 1)));
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("%s", tr("autotile.tileHint"));
        }
        if (intField(tr("autotile.frames"), autotile.frames, value)) {
            setAutotileFrames(tileset, id, std::clamp(value, 1, 64), autotile.frameTime);
        }
        ImGui::BeginDisabled(autotile.frames <= 1);
        if (intField(tr("autotile.frameTime"), autotile.frameTime, value)) {
            setAutotileFrames(tileset, id, autotile.frames, std::clamp(value, 1, 6000));
        }
        ImGui::EndDisabled();
        ImGui::PopItemWidth();
        const data::TileProps props = tileProps(tileset, autotile.tile);
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ImGui::TextWrapped("%s", trf("autotile.props", std::to_string(autotile.tile), tr(passageKey(props.passage)),
                                     std::to_string(props.terrainTag))
                                     .c_str());
        ImGui::PopStyleColor();
        ImGui::PopID();
    }

    // Изображение тайлсета: блоки наборов (выбранный — со всеми кадрами), щелчок — блок выбранного набора.
    if (texture.valid() && geometry.columns > 0 && geometry.rows > 0) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ImGui::TextWrapped("%s", tr("autotile.pickHint"));
        ImGui::PopStyleColor();
        const float available = ImGui::GetContentRegionAvail().x;
        const float cell = std::clamp(std::floor(available / static_cast<float>(geometry.columns)), 12.0f,
                                      static_cast<float>(geometry.tileSize));
        const ImVec2 origin = ImGui::GetCursorScreenPos();
        const ImVec2 size(cell * static_cast<float>(geometry.columns), cell * static_cast<float>(geometry.rows));
        ImGui::InvisibleButton("image", size);
        const bool hovered = ImGui::IsItemHovered();
        const bool clicked = ImGui::IsItemClicked(ImGuiMouseButton_Left);
        ImDrawList& drawList = *ImGui::GetWindowDrawList();
        drawList.AddRectFilled(origin, ImVec2(origin.x + size.x, origin.y + size.y), IM_COL32(20, 20, 24, 255));
        for (int tile = 0; tile < geometry.tileCount(); ++tile) {
            drawTile(drawList, texture, geometry, tile,
                     ImVec2(origin.x + static_cast<float>(tile % geometry.columns) * cell,
                            origin.y + static_cast<float>(tile / geometry.columns) * cell),
                     cell);
        }
        const auto blockRect = [&](int tile, int frames, ImU32 color, float thickness) {
            const ImVec2 a(origin.x + static_cast<float>(tile % geometry.columns) * cell,
                           origin.y + static_cast<float>(tile / geometry.columns) * cell);
            drawList.AddRect(a,
                             ImVec2(a.x + cell * static_cast<float>(data::kAutotileBlockColumns * frames),
                                    a.y + cell * static_cast<float>(data::kAutotileBlockRows)),
                             color, 0.0f, thickness);
        };
        for (const data::AutotileDef& autotile : autotiles) {
            if (autotile.id != m_dbAutotile) {
                blockRect(autotile.tile, autotile.frames, IM_COL32(150, 200, 255, 170), 1.5f);
            }
        }
        if (index >= 0) {
            const data::AutotileDef& autotile = autotiles[static_cast<std::size_t>(index)];
            blockRect(autotile.tile, autotile.frames, IM_COL32(255, 230, 90, 255), 2.5f);
        }
        if (hovered) {
            const ImVec2 mouse = ImGui::GetIO().MousePos;
            const int column = std::clamp(static_cast<int>((mouse.x - origin.x) / cell), 0, geometry.columns - 1);
            const int row = std::clamp(static_cast<int>((mouse.y - origin.y) / cell), 0, geometry.rows - 1);
            const int tile = row * geometry.columns + column;
            if (index >= 0) {
                // Блок со всеми кадрами не помещается — красная рамка (проверка покажет ошибку).
                const int frames = autotiles[static_cast<std::size_t>(index)].frames;
                const bool fits = row + data::kAutotileBlockRows <= geometry.rows &&
                                  column + data::kAutotileBlockColumns * frames <= geometry.columns;
                blockRect(tile, frames, fits ? IM_COL32(255, 255, 255, 200) : IM_COL32(255, 110, 100, 230), 1.5f);
                ImGui::SetTooltip(
                    "%s", trf(fits ? "autotile.pickTooltip" : "autotile.pickTooBig", std::to_string(tile)).c_str());
                if (clicked) {
                    setAutotileTile(tileset, m_dbAutotile, tile);
                }
            }
        }

        // Предпросмотр форм выбранного набора.
        if (index >= 0) {
            const data::TilesetDef preview = tilesetOf(tileset); // с только что выбранным блоком
            const int code = data::autotileCode(m_dbAutotile);
            std::vector<int> cells;
            for (const char* row : kPreviewShape) {
                for (int x = 0; x < kPreviewWidth; ++x) {
                    cells.push_back(row[x] == '#' ? code : data::kNoTile);
                }
            }
            ImGui::TextDisabled("%s", tr("autotile.preview"));
            const float previewCell = std::clamp(std::floor(available / static_cast<float>(kPreviewWidth)), 16.0f,
                                                 std::floor(static_cast<float>(geometry.tileSize) * 0.75f));
            const ImVec2 at = ImGui::GetCursorScreenPos();
            const ImVec2 previewSize(previewCell * static_cast<float>(kPreviewWidth),
                                     previewCell * static_cast<float>(kPreviewHeight));
            ImGui::Dummy(previewSize);
            drawList.AddRectFilled(at, ImVec2(at.x + previewSize.x, at.y + previewSize.y), IM_COL32(40, 44, 40, 255));
            // Подложка — тайл 0 тайлсета (обычно трава): набор лежит на ней, как на карте.
            for (int y = 0; y < kPreviewHeight; ++y) {
                for (int x = 0; x < kPreviewWidth; ++x) {
                    drawTile(
                        drawList, texture, preview, 0,
                        ImVec2(at.x + static_cast<float>(x) * previewCell, at.y + static_cast<float>(y) * previewCell),
                        previewCell);
                }
            }
            drawCellGrid(drawList, texture, preview, cells, kPreviewWidth, kPreviewHeight, at, previewCell, m_time);
        }
    }
    return tileset != before;
}

// ---------------------------------------------------------------------------------------------
// «Карта → Заменить тайл…»

void EditorApp::openReplaceTile() {
    if (!m_map.def) {
        return;
    }
    m_replaceTile.open = true;
    m_replaceTile.result.clear();
    const bool single = m_stamp.width == 1 && m_stamp.height == 1 && !m_stamp.cells.empty();
    m_replaceTile.from =
        single && !data::isAutotileCode(m_stamp.cells[0]) && m_stamp.cells[0] >= 0 ? m_stamp.cells[0] : 0;
    m_replaceTile.to = defaultReplaceTarget(m_map.tileset);
    m_replaceTile.allLayers = m_layer < 0;
    ImGui::SetWindowFocus("###replacetile");
}

void EditorApp::fitReplaceTile() {
    // Окно не модальное и остаётся открытым при смене карты (и правке тайлсета): значения, выбранные по
    // прежнему тайлсету, которых нет в новом, — заново. Раньше «Заменить» записывало в карту тайл или набор,
    // которых в её тайлсете нет, и карта переставала разбираться до отмены.
    if (!stampFitsTileset(TileBlock::single(m_replaceTile.from), m_map.tileset)) {
        m_replaceTile.from = 0;
        m_replaceTile.result.clear();
    }
    if (!stampFitsTileset(TileBlock::single(m_replaceTile.to), m_map.tileset)) {
        m_replaceTile.to = defaultReplaceTarget(m_map.tileset);
        m_replaceTile.result.clear();
    }
}

bool EditorApp::tileValuePicker(const char* id, int& value) {
    const data::TilesetDef& tileset = m_map.tileset;
    bool changed = false;
    ImGui::PushID(id);
    const float side = ImGui::GetFrameHeight() * 1.6f;
    const ImVec2 a = ImGui::GetCursorScreenPos();
    if (ImGui::Button("##value", ImVec2(side, side))) {
        ImGui::OpenPopup("values");
    }
    ImDrawList& drawList = *ImGui::GetWindowDrawList();
    const float inset = 3.0f;
    const ImVec2 imageAt(a.x + inset, a.y + inset);
    if (!data::isAutotileCode(value)) {
        drawTile(drawList, m_map.tilesetTexture, tileset, value, imageAt, side - inset * 2.0f);
    } else if (const data::AutotileDef* autotile = tileset.autotile(data::autotileIdOf(value))) {
        drawAutotileIcon(drawList, m_map.tilesetTexture, tileset, *autotile, imageAt, side - inset * 2.0f, m_time);
    }
    ImGui::SameLine();
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(cellValueLabel(tileset, value).c_str());
    if (ImGui::BeginPopup("values")) {
        if (ImGui::Selectable(tr("autotile.empty"), value == data::kNoTile)) {
            value = data::kNoTile;
            changed = true;
        }
        const float cell = std::clamp(ImGui::GetFontSize() * 2.0f, 24.0f, static_cast<float>(tileset.tileSize));
        ImDrawList& popupList = *ImGui::GetWindowDrawList();
        if (!tileset.autotiles.empty()) {
            ImGui::SeparatorText(tr("palette.modeAutotiles"));
            for (std::size_t i = 0; i < tileset.autotiles.size(); ++i) {
                const data::AutotileDef& autotile = tileset.autotiles[i];
                if (i % 8 != 0) {
                    ImGui::SameLine();
                }
                ImGui::PushID(autotile.id);
                const ImVec2 at = ImGui::GetCursorScreenPos();
                if (ImGui::InvisibleButton("set", ImVec2(cell, cell))) {
                    value = data::autotileCode(autotile.id);
                    changed = true;
                    ImGui::CloseCurrentPopup();
                }
                if (ImGui::IsItemHovered()) {
                    ImGui::SetTooltip("%s", cellValueLabel(tileset, data::autotileCode(autotile.id)).c_str());
                }
                drawAutotileIcon(popupList, m_map.tilesetTexture, tileset, autotile, at, cell, m_time);
                if (value == data::autotileCode(autotile.id)) {
                    popupList.AddRect(at, ImVec2(at.x + cell, at.y + cell), IM_COL32(255, 230, 90, 255), 0.0f, 2.0f);
                }
                ImGui::PopID();
            }
        }
        ImGui::SeparatorText(tr("palette.modeTiles"));
        const ImVec2 origin = ImGui::GetCursorScreenPos();
        ImGui::InvisibleButton(
            "tiles", ImVec2(cell * static_cast<float>(tileset.columns), cell * static_cast<float>(tileset.rows)));
        const bool hovered = ImGui::IsItemHovered();
        for (int tile = 0; tile < tileset.tileCount(); ++tile) {
            const ImVec2 at(origin.x + static_cast<float>(tile % tileset.columns) * cell,
                            origin.y + static_cast<float>(tile / tileset.columns) * cell);
            drawTile(popupList, m_map.tilesetTexture, tileset, tile, at, cell);
            if (tile == value) {
                popupList.AddRect(at, ImVec2(at.x + cell, at.y + cell), IM_COL32(255, 230, 90, 255), 0.0f, 2.0f);
            }
        }
        if (hovered) {
            const ImVec2 mouse = ImGui::GetIO().MousePos;
            const int column = std::clamp(static_cast<int>((mouse.x - origin.x) / cell), 0, tileset.columns - 1);
            const int row = std::clamp(static_cast<int>((mouse.y - origin.y) / cell), 0, tileset.rows - 1);
            ImGui::SetTooltip("%s", cellValueLabel(tileset, row * tileset.columns + column).c_str());
            if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                value = row * tileset.columns + column;
                changed = true;
                ImGui::CloseCurrentPopup();
            }
        }
        ImGui::EndPopup();
    }
    ImGui::PopID();
    return changed;
}

void EditorApp::drawReplaceTileWindow() {
    if (!m_replaceTile.open) {
        return;
    }
    ImGui::SetNextWindowSize(ImVec2(ImGui::GetFontSize() * 26.0f, 0.0f), ImGuiCond_Appearing);
    if (!ImGui::Begin(windowTitle("replace.title", "replacetile").c_str(), &m_replaceTile.open,
                      ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::End();
        return;
    }
    if (!m_map.def || !m_map.tilesetTexture.valid()) {
        ImGui::TextDisabled("%s", tr("map.none"));
        ImGui::End();
        return;
    }
    const data::MapDef& def = *m_map.def;
    if (!m_replaceTile.result.empty() && m_project->revision(m_map.path) != m_replaceTile.resultRevision) {
        m_replaceTile.result.clear(); // карту правили после замены (или отменили её)
    }
    ImGui::TextDisabled("%s", trf("replace.map", mapDisplayName(m_map.id)).c_str());
    ImGui::TextUnformatted(tr("replace.from"));
    if (tileValuePicker("from", m_replaceTile.from)) {
        m_replaceTile.result.clear();
    }
    ImGui::TextUnformatted(tr("replace.to"));
    if (tileValuePicker("to", m_replaceTile.to)) {
        m_replaceTile.result.clear();
    }
    ImGui::Separator();
    const bool hasLayer = m_layer >= 0 && static_cast<std::size_t>(m_layer) < def.layers.size();
    if (!hasLayer) {
        m_replaceTile.allLayers = true;
    }
    ImGui::BeginDisabled(!hasLayer);
    const std::string layerLabel =
        trf("replace.layer", hasLayer ? def.layers[static_cast<std::size_t>(m_layer)].name : std::string("—"));
    if (ImGui::RadioButton(layerLabel.c_str(), !m_replaceTile.allLayers)) {
        m_replaceTile.allLayers = false;
        m_replaceTile.result.clear();
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::RadioButton(tr("replace.allLayers"), m_replaceTile.allLayers)) {
        m_replaceTile.allLayers = true;
        m_replaceTile.result.clear();
    }
    const std::optional<int> layer = m_replaceTile.allLayers ? std::nullopt : std::optional<int>(m_layer);
    const JsonDocument* document = m_project->document(m_map.path);
    const int count = document != nullptr ? countMapCells(*document, layer, m_replaceTile.from) : 0;
    ImGui::TextUnformatted(trf("replace.count", std::to_string(count)).c_str());
    const bool same = m_replaceTile.from == m_replaceTile.to;
    // Новое значение — только из тайлсета карты (его сверяет и reloadMap — fitReplaceTile): иное карта не
    // разобрала бы до отмены.
    const bool fits = stampFitsTileset(TileBlock::single(m_replaceTile.to), m_map.tileset);
    ImGui::BeginDisabled(count == 0 || same || !fits || !m_map.error.empty());
    if (ImGui::Button(tr("replace.apply"))) {
        int replaced = 0;
        const int from = m_replaceTile.from;
        const int to = m_replaceTile.to;
        const std::string label =
            trf("history.replaceTile", cellValueLabel(m_map.tileset, from), cellValueLabel(m_map.tileset, to));
        // Один шаг истории (как editMap в panels.cpp).
        Transaction edit(*m_project, label, {m_map.path});
        if (JsonDocument* map = m_project->edit(m_map.path)) {
            replaced = replaceMapCells(*map, layer, from, to);
            edit.commit(m_history);
        } else {
            edit.cancel();
        }
        m_replaceTile.result = trf("replace.done", std::to_string(replaced));
        m_replaceTile.resultRevision = m_project->revision(m_map.path);
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button(tr("replace.close"))) {
        m_replaceTile.open = false;
    }
    if (same) {
        ImGui::TextDisabled("%s", tr("replace.same"));
    }
    if (!fits) {
        ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.35f, 1.0f), "%s", tr("replace.notInTileset"));
    }
    if (!m_replaceTile.result.empty()) {
        ImGui::TextColored(ImVec4(0.55f, 0.95f, 0.6f, 1.0f), "%s", m_replaceTile.result.c_str());
    }
    ImGui::TextWrapped("%s", tr("replace.hint"));
    ImGui::End();
}

} // namespace rccfrg::editor
