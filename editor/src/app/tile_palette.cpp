// Палитра «Тайлы» главного окна и окно «Карта → Заменить тайл…» (M11a). Палитра показывает только то, что
// назначено выбранному слою (решение 7 плана M11): вкладки «Тайлсеты» (по вкладке на назначенный тайлсет),
// «Автотайлы» и «Анитайлы». Тайлы рисуются из атласа карты (data/tile_table.hpp): палитра выглядит так же,
// как карта. Свойства тайлов правятся в окне «Тайлмаппер» (tilemapper_panel.cpp).

#include "editor_app.hpp"
#include "tile_images.hpp"

#include <rccfrg/anim/sprite_sheet.hpp>
#include <rccfrg/editor/map_documents.hpp>
#include <rccfrg/editor/terms.hpp>
#include <rccfrg/editor/tilemap_documents.hpp>

#include <imgui.h>

#include <algorithm>
#include <cmath>

namespace rccfrg::editor {

namespace {

const char* passageKey(data::Passage passage) {
    return passage == data::Passage::Blocked ? "palette.blocked"
           : passage == data::Passage::Above ? "palette.above"
                                             : "palette.passable";
}

} // namespace

MasterSet EditorApp::masterSet(const data::TilemapDef& tilemap) {
    MasterSet set;
    set.images = tilemap.images;
    // Картинки — без ожидания диска (шаг M12b): непрочитанная читается в фоне, на месте её ячеек — рамка-заглушка.
    for (const data::MasterImage& image : tilemap.images) {
        render::Texture texture;
        bool loading = false;
        if (m_resources) {
            const std::optional<data::LoadResult<render::Texture>> loaded = m_resources->textureAsync(image.path);
            loading = !loaded;
            if (loaded && *loaded) {
                texture = *loaded->value;
            }
        }
        set.textures.push_back(texture);
        set.loading.push_back(loading);
    }
    return set;
}

data::LoadResult<render::Texture> EditorApp::textureFor(const std::string& path, bool* loading) {
    std::optional<data::LoadResult<render::Texture>> texture = m_resources->textureAsync(path);
    if (loading != nullptr) {
        *loading = !texture;
    }
    return texture ? std::move(*texture) : data::LoadResult<render::Texture>::failure(tr("image.loading"));
}

data::LoadResult<const gameplay::CharacterSheet*> EditorApp::sheetFor(const std::string& name, bool* loading) {
    std::optional<data::LoadResult<const gameplay::CharacterSheet*>> sheet = m_resources->characterSheetAsync(name);
    if (loading != nullptr) {
        *loading = !sheet;
    }
    return sheet ? std::move(*sheet) : data::LoadResult<const gameplay::CharacterSheet*>::failure(tr("image.loading"));
}

std::string EditorApp::tileRefLabel(const TileRef& ref) {
    if (ref.kind == data::CellKind::Empty) {
        return tr("autotile.empty");
    }
    const data::TilemapDef* tilemap = m_project->tilemaps().find(ref.slot.tilemap);
    switch (ref.kind) {
    case data::CellKind::Tile: {
        const data::TilesetDef* tileset = tilemap != nullptr ? tilemap->tileset(ref.slot.id) : nullptr;
        if (tileset == nullptr) {
            return tr("tileref.missing");
        }
        return trf("tileref.tile", m_project->text(tileset->name), std::to_string(ref.column), std::to_string(ref.row));
    }
    case data::CellKind::Autotile: {
        const data::AutotileDef* autotile = tilemap != nullptr ? tilemap->autotile(ref.slot.id) : nullptr;
        return autotile != nullptr ? trf("tileref.autotile", m_project->text(autotile->name))
                                   : std::string(tr("tileref.missing"));
    }
    case data::CellKind::Anitile: {
        const data::AnitileDef* anitile = tilemap != nullptr ? tilemap->anitile(ref.slot.id) : nullptr;
        return anitile != nullptr ? trf("tileref.anitile", m_project->text(anitile->name))
                                  : std::string(tr("tileref.missing"));
    }
    case data::CellKind::Shadowtile: {
        const data::ShadowtileDef* shadowtile = tilemap != nullptr ? tilemap->shadowtile(ref.slot.id) : nullptr;
        return shadowtile != nullptr ? trf("tileref.shadowtile", m_project->text(shadowtile->name),
                                           std::to_string(ref.column), std::to_string(ref.row))
                                     : std::string(tr("tileref.missing"));
    }
    case data::CellKind::Empty:
        break;
    }
    return tr("autotile.empty");
}

void EditorApp::drawTileRef(ImDrawList& list, const TileRef& ref, ImVec2 a, float size) {
    const data::TilemapDef* tilemap =
        ref.kind == data::CellKind::Empty ? nullptr : m_project->tilemaps().find(ref.slot.tilemap);
    if (tilemap == nullptr) {
        return;
    }
    const MasterSet masters = masterSet(*tilemap);
    const ImVec2 b(a.x + size, a.y + size);
    switch (ref.kind) {
    case data::CellKind::Tile:
        if (const data::TilesetDef* tileset = tilemap->tileset(ref.slot.id)) {
            if (const data::PaletteCell* cell = tileset->cell(ref.column, ref.row)) {
                masters.draw(list, cell->src, a, b);
            }
        }
        break;
    case data::CellKind::Autotile:
        if (const data::AutotileDef* autotile = tilemap->autotile(ref.slot.id)) {
            masters.drawAutotileIcon(list, *autotile,
                                     anim::animationFrame(autotile->frames, autotile->frameTime, m_time), a, size);
        }
        break;
    case data::CellKind::Anitile:
        if (const data::AnitileDef* anitile = tilemap->anitile(ref.slot.id)) {
            masters.drawAnitile(
                list, *anitile,
                anim::animationFrame(static_cast<int>(anitile->frames.size()), anitile->frameTime, m_time), a, size);
        }
        break;
    case data::CellKind::Shadowtile:
        if (const data::ShadowtileDef* shadowtile = tilemap->shadowtile(ref.slot.id)) {
            if (const data::PaletteCell* cell =
                    tilemap->shadowtilePalette.cell(shadowtile->x + ref.column, shadowtile->y + ref.row)) {
                masters.draw(list, cell->src, a, b);
            }
        }
        break;
    case data::CellKind::Empty:
        break;
    }
}

// ---------------------------------------------------------------------------------------------
// Палитра «Тайлы»

void EditorApp::drawTilePalette() {
    if (!ImGui::Begin(windowTitle("panel.palette", "palette").c_str(), &m_showPalette)) {
        ImGui::End();
        return;
    }
    if (!m_map.def) {
        ImGui::TextDisabled("%s", tr("map.none"));
        ImGui::End();
        return;
    }
    if (m_layer == kEventsLayer) {
        ImGui::TextWrapped("%s", tr("palette.eventsHint"));
        ImGui::End();
        return;
    }
    if (m_layer == kRegionsLayer) {
        ImGui::TextWrapped("%s", tr("palette.regionsHint"));
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 8.0f);
        if (ImGui::InputInt(tr("palette.region"), &m_region)) {
            m_region = std::clamp(m_region, 0, 255);
        }
        const float button = ImGui::GetFontSize() * 2.0f;
        for (int region = 0; region < 32; ++region) {
            if (region % 8 != 0) {
                ImGui::SameLine();
            }
            ImGui::PushID(region);
            ImVec4 colorVec = ImGui::ColorConvertU32ToFloat4(IM_COL32(60, 60, 60, 255));
            if (region != 0) {
                float r = 0.0f;
                float g = 0.0f;
                float b = 0.0f;
                ImGui::ColorConvertHSVtoRGB(std::fmod(static_cast<float>(region) * 0.618034f, 1.0f), 0.65f, 0.95f, r, g,
                                            b);
                colorVec = ImVec4(r, g, b, 1.0f);
            }
            ImGui::PushStyleColor(ImGuiCol_Button, colorVec);
            if (ImGui::Button(std::to_string(region).c_str(), ImVec2(button, button))) {
                m_region = region;
            }
            ImGui::PopStyleColor();
            if (region == m_region) {
                ImGui::GetWindowDrawList()->AddRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(),
                                                    IM_COL32(255, 255, 255, 255), 0.0f, 2.0f);
            }
            ImGui::PopID();
        }
        ImGui::End();
        return;
    }
    const data::TileLayerDef* layer = m_map.layer(m_layer);
    if (layer == nullptr) {
        ImGui::TextDisabled("%s", tr("map.none"));
        ImGui::End();
        return;
    }
    if (ImGui::Button(tr("palette.eraser"))) {
        setStamp(TileBlock::single(data::kNoTile), slotsOf(*layer));
        m_paletteSelection.reset();
        m_tool = m_tool == Tool::Eyedropper || m_tool == Tool::Select ? Tool::Pencil : m_tool;
    }
    ImGui::SameLine();
    ImGui::TextDisabled("%s",
                        trf("palette.stamp", std::to_string(m_stamp.width), std::to_string(m_stamp.height)).c_str());
    if (ImGui::BeginTabBar("kinds")) {
        const auto tab = [&](const char* key, PaletteTab which, std::size_t count) {
            const std::string label = trf(key, std::to_string(count)) + "###" + std::to_string(static_cast<int>(which));
            const ImGuiTabItemFlags flags =
                m_selectPaletteTab && m_paletteTab == which ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None;
            if (ImGui::BeginTabItem(label.c_str(), nullptr, flags)) {
                if (!m_selectPaletteTab) {
                    m_paletteTab = which;
                }
                switch (which) {
                case PaletteTab::Tilesets:
                    drawTilesetTab(*layer);
                    break;
                case PaletteTab::Autotiles:
                    drawItemTab(*layer, data::CellKind::Autotile);
                    break;
                case PaletteTab::Anitiles:
                    drawItemTab(*layer, data::CellKind::Anitile);
                    break;
                case PaletteTab::Shadowtiles:
                    drawShadowtileTab(*layer);
                    break;
                }
                ImGui::EndTabItem();
            }
        };
        tab("palette.tabTilesets", PaletteTab::Tilesets, layer->tilesets.size());
        tab("palette.tabAutotiles", PaletteTab::Autotiles, layer->autotiles.size());
        tab("palette.tabAnitiles", PaletteTab::Anitiles, layer->anitiles.size());
        tab("palette.tabShadowtiles", PaletteTab::Shadowtiles, layer->shadowtiles.size());
        m_selectPaletteTab = false;
        ImGui::EndTabBar();
    }
    ImGui::End();
}

void EditorApp::drawTilesetTab(const data::TileLayerDef& layer) {
    if (layer.tilesets.empty()) {
        ImGui::TextWrapped("%s", tr("palette.noTilesets"));
        return;
    }
    m_paletteSlot = std::clamp(m_paletteSlot, 0, static_cast<int>(layer.tilesets.size()) - 1);
    // Тайлсеты слоя — вкладками по именам.
    if (ImGui::BeginTabBar("tilesets", ImGuiTabBarFlags_FittingPolicyScroll)) {
        for (std::size_t i = 0; i < layer.tilesets.size(); ++i) {
            const data::LayerSlot& slot = layer.tilesets[i];
            const data::TilemapDef* tilemap = m_project->tilemaps().find(slot.tilemap);
            const data::TilesetDef* tileset = tilemap != nullptr ? tilemap->tileset(slot.id) : nullptr;
            const std::string name =
                tileset != nullptr ? m_project->text(tileset->name) : "#" + std::to_string(slot.id);
            const std::string label = name + "###slot" + std::to_string(i);
            if (ImGui::BeginTabItem(label.c_str())) {
                if (static_cast<int>(i) != m_paletteSlot) {
                    m_paletteSlot = static_cast<int>(i);
                    m_paletteSelection.reset();
                }
                ImGui::EndTabItem();
            }
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("%s", trf("palette.tilesetTooltip", name, slot.tilemap).c_str());
            }
        }
        ImGui::EndTabBar();
    }
    const data::LayerSlot& slot = layer.tilesets[static_cast<std::size_t>(m_paletteSlot)];
    const data::TilemapDef* tilemap = m_project->tilemaps().find(slot.tilemap);
    const data::TilesetDef* tileset = tilemap != nullptr ? tilemap->tileset(slot.id) : nullptr;
    if (tileset == nullptr) {
        ImGui::TextDisabled("%s", tr("tileref.missing"));
        return;
    }
    const auto layerIndex = static_cast<std::size_t>(m_layer);
    ImGui::BeginChild("tiles", ImVec2(0, 0), ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar);
    const float available = ImGui::GetContentRegionAvail().x;
    const float cell = fitCell(available, tileset->columns, 16.0f, static_cast<float>(data::kTileSize));
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const ImVec2 size(cell * static_cast<float>(tileset->columns), cell * static_cast<float>(tileset->rows));
    ImGui::InvisibleButton("palette", size);
    const bool hovered = ImGui::IsItemHovered();
    ImDrawList& drawList = *ImGui::GetWindowDrawList();
    drawList.AddRectFilled(origin, ImVec2(origin.x + size.x, origin.y + size.y), IM_COL32(20, 20, 24, 255));
    const GridSpan span = visibleCells(drawList, origin, ImVec2(cell, cell), tileset->columns, tileset->rows);
    for (int row = span.firstRow; row < span.lastRow; ++row) {
        for (int column = span.firstColumn; column < span.lastColumn; ++column) {
            const ImVec2 a(origin.x + static_cast<float>(column) * cell, origin.y + static_cast<float>(row) * cell);
            const int tile = m_map.table.tileOf(layerIndex, data::tileCode(m_paletteSlot, column, row));
            if (tile < 0) {
                drawList.AddRect(a, ImVec2(a.x + cell, a.y + cell), IM_COL32(60, 60, 70, 120));
                continue;
            }
            drawTableTile(drawList, m_map.atlas.get(), m_map.table, tile, 0, a, cell, m_time);
        }
    }
    // Выбор прямоугольником: штамп из нескольких тайлов (пустые ячейки палитры — пустые клетки штампа).
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const int column = std::clamp(static_cast<int>((mouse.x - origin.x) / cell), 0, tileset->columns - 1);
    const int row = std::clamp(static_cast<int>((mouse.y - origin.y) / cell), 0, tileset->rows - 1);
    if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        m_paletteDrag = std::make_pair(column, row);
    }
    if (m_paletteDrag && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        m_paletteSelection = CellRect::fromCorners(m_paletteDrag->first, m_paletteDrag->second, column, row);
    }
    if (m_paletteDrag && ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
        m_paletteDrag.reset();
        if (m_paletteSelection) {
            const CellRect area = *m_paletteSelection;
            TileBlock stamp{area.width, area.height, {}};
            for (int y = 0; y < area.height; ++y) {
                for (int x = 0; x < area.width; ++x) {
                    const int code = data::tileCode(m_paletteSlot, area.x + x, area.y + y);
                    stamp.cells.push_back(m_map.table.tileOf(layerIndex, code) >= 0 ? code : data::kNoTile);
                }
            }
            setStamp(std::move(stamp), slotsOf(layer));
            if (m_tool == Tool::Eyedropper || m_tool == Tool::Select) {
                m_tool = Tool::Pencil;
            }
        }
    }
    if (m_paletteSelection) {
        const CellRect& area = *m_paletteSelection;
        const ImVec2 a(origin.x + static_cast<float>(area.x) * cell, origin.y + static_cast<float>(area.y) * cell);
        drawList.AddRect(
            a, ImVec2(a.x + static_cast<float>(area.width) * cell, a.y + static_cast<float>(area.height) * cell),
            IM_COL32(255, 230, 90, 255), 0.0f, 2.0f);
    }
    if (hovered) {
        if (const data::PaletteCell* paletteCell = tileset->cell(column, row)) {
            const data::TileProps& props = paletteCell->props;
            ImGui::SetTooltip("%s", trf("palette.tileTooltip", std::to_string(column), std::to_string(row),
                                        tr(passageKey(props.passage)), std::to_string(props.terrainTag))
                                        .c_str());
        }
    }
    ImGui::EndChild();
}

void EditorApp::drawItemTab(const data::TileLayerDef& layer, data::CellKind kind) {
    const std::vector<data::LayerSlot>& slots = layer.slots(kind);
    const bool autotiles = kind == data::CellKind::Autotile;
    if (slots.empty()) {
        ImGui::TextWrapped("%s", tr(autotiles ? "palette.noAutotiles" : "palette.noAnitiles"));
        return;
    }
    const bool single = m_stamp.width == 1 && m_stamp.height == 1 && !m_stamp.cells.empty();
    const SlotLists layerSlots = slotsOf(layer);
    const int selected = single && m_stampSlots == layerSlots && data::cellKind(m_stamp.cells[0]) == kind
                             ? data::cellSlot(m_stamp.cells[0])
                             : -1;
    ImGui::BeginChild("items");
    const float icon = std::clamp(ImGui::GetFontSize() * 3.0f, 32.0f, static_cast<float>(data::kTileSize) * 1.5f);
    const float itemWidth = icon + ImGui::GetFontSize() * 2.0f;
    const float available = ImGui::GetContentRegionAvail().x;
    const int perRow = std::max(1, static_cast<int>(available / (itemWidth + ImGui::GetStyle().ItemSpacing.x)));
    ImDrawList& drawList = *ImGui::GetWindowDrawList();
    const auto layerIndex = static_cast<std::size_t>(m_layer);
    for (std::size_t i = 0; i < slots.size(); ++i) {
        const data::LayerSlot& slot = slots[i];
        const int code = autotiles ? data::autotileCode(static_cast<int>(i)) : data::anitileCode(static_cast<int>(i));
        const data::TilemapDef* tilemap = m_project->tilemaps().find(slot.tilemap);
        std::string name = "#" + std::to_string(slot.id);
        data::TileProps props;
        if (autotiles) {
            if (const data::AutotileDef* autotile = tilemap != nullptr ? tilemap->autotile(slot.id) : nullptr) {
                name = m_project->text(autotile->name);
                props = autotile->props;
            }
        } else if (const data::AnitileDef* anitile = tilemap != nullptr ? tilemap->anitile(slot.id) : nullptr) {
            name = m_project->text(anitile->name);
            props = anitile->props;
        }
        if (i % static_cast<std::size_t>(perRow) != 0) {
            ImGui::SameLine();
        }
        ImGui::PushID(static_cast<int>(i));
        const ImVec2 a = ImGui::GetCursorScreenPos();
        const float height = icon + ImGui::GetTextLineHeightWithSpacing();
        if (ImGui::InvisibleButton("item", ImVec2(itemWidth, height))) {
            setStamp(TileBlock::single(code), layerSlots);
            m_paletteSelection.reset();
            if (m_tool == Tool::Eyedropper || m_tool == Tool::Select) {
                m_tool = Tool::Pencil;
            }
        }
        const bool hovered = ImGui::IsItemHovered();
        const ImVec2 iconPos(a.x + (itemWidth - icon) * 0.5f, a.y);
        drawList.AddRectFilled(iconPos, ImVec2(iconPos.x + icon, iconPos.y + icon), IM_COL32(20, 20, 24, 255));
        drawTableIcon(drawList, m_map.atlas.get(), m_map.table, m_map.table.tileOf(layerIndex, code), iconPos, icon,
                      m_time);
        // Подпись: имя по центру под значком (длинное — обрезается).
        const ImVec2 textSize = ImGui::CalcTextSize(name.c_str());
        const float textX = a.x + std::max(0.0f, (itemWidth - textSize.x) * 0.5f);
        drawList.PushClipRect(ImVec2(a.x, a.y), ImVec2(a.x + itemWidth, a.y + height), true);
        drawList.AddText(ImVec2(textX, a.y + icon + 2.0f), ImGui::GetColorU32(ImGuiCol_Text), name.c_str());
        drawList.PopClipRect();
        if (static_cast<int>(i) == selected) {
            drawList.AddRect(ImVec2(iconPos.x - 2.0f, iconPos.y - 2.0f),
                             ImVec2(iconPos.x + icon + 2.0f, iconPos.y + icon + 2.0f), IM_COL32(255, 230, 90, 255),
                             0.0f, 2.5f);
        } else if (hovered) {
            drawList.AddRect(iconPos, ImVec2(iconPos.x + icon, iconPos.y + icon), IM_COL32(255, 255, 255, 160));
        }
        if (hovered) {
            ImGui::SetTooltip("%s", trf("palette.itemTooltip", name, slot.tilemap, tr(passageKey(props.passage)),
                                        std::to_string(props.terrainTag))
                                        .c_str());
        }
        ImGui::PopID();
    }
    ImGui::Spacing();
    ImGui::TextWrapped("%s", tr(autotiles ? "palette.autotileHint" : "palette.anitileHint"));
    ImGui::EndChild();
}

TileBlock EditorApp::shadowtileStamp(const data::TileLayerDef& layer, int slot) const {
    const data::LayerSlot* assigned = slot >= 0 && static_cast<std::size_t>(slot) < layer.shadowtiles.size()
                                          ? &layer.shadowtiles[static_cast<std::size_t>(slot)]
                                          : nullptr;
    const data::TilemapDef* tilemap = assigned != nullptr ? m_project->tilemaps().find(assigned->tilemap) : nullptr;
    const data::ShadowtileDef* shadowtile = tilemap != nullptr ? tilemap->shadowtile(assigned->id) : nullptr;
    if (shadowtile == nullptr) {
        return TileBlock::single(data::kNoTile);
    }
    TileBlock stamp{shadowtile->width, shadowtile->height, {}};
    for (int row = 0; row < shadowtile->height; ++row) {
        for (int column = 0; column < shadowtile->width; ++column) {
            const bool filled = tilemap->shadowtilePalette.cell(shadowtile->x + column, shadowtile->y + row) != nullptr;
            stamp.cells.push_back(filled ? data::shadowtileCode(slot, column, row) : data::kNoTile);
        }
    }
    return stamp;
}

void EditorApp::drawShadowtileTab(const data::TileLayerDef& layer) {
    if (layer.shadowtiles.empty()) {
        ImGui::TextWrapped("%s", tr("palette.noShadowtiles"));
        return;
    }
    const SlotLists layerSlots = slotsOf(layer);
    // Выбран тот тенетайл, кисть которого сейчас — его части от левого верхнего угла.
    const int selected = m_stampSlots == layerSlots && !m_stamp.cells.empty() &&
                                 data::cellKind(m_stamp.cells[0]) == data::CellKind::Shadowtile &&
                                 data::partColumn(m_stamp.cells[0]) == 0 && data::partRow(m_stamp.cells[0]) == 0
                             ? data::cellSlot(m_stamp.cells[0])
                             : -1;
    ImGui::BeginChild("items");
    const float icon = std::clamp(ImGui::GetFontSize() * 3.5f, 40.0f, static_cast<float>(data::kTileSize) * 2.0f);
    const float itemWidth = icon + ImGui::GetFontSize() * 2.0f;
    const float available = ImGui::GetContentRegionAvail().x;
    const int perRow = std::max(1, static_cast<int>(available / (itemWidth + ImGui::GetStyle().ItemSpacing.x)));
    ImDrawList& drawList = *ImGui::GetWindowDrawList();
    for (std::size_t i = 0; i < layer.shadowtiles.size(); ++i) {
        const data::LayerSlot& slot = layer.shadowtiles[i];
        const data::TilemapDef* tilemap = m_project->tilemaps().find(slot.tilemap);
        const data::ShadowtileDef* shadowtile = tilemap != nullptr ? tilemap->shadowtile(slot.id) : nullptr;
        const std::string name =
            shadowtile != nullptr ? m_project->text(shadowtile->name) : "#" + std::to_string(slot.id);
        if (i % static_cast<std::size_t>(perRow) != 0) {
            ImGui::SameLine();
        }
        ImGui::PushID(static_cast<int>(i));
        const ImVec2 a = ImGui::GetCursorScreenPos();
        const float height = icon + ImGui::GetTextLineHeightWithSpacing();
        if (ImGui::InvisibleButton("item", ImVec2(itemWidth, height))) {
            setStamp(shadowtileStamp(layer, static_cast<int>(i)), layerSlots);
            m_paletteSelection.reset();
            if (m_tool == Tool::Eyedropper || m_tool == Tool::Select) {
                m_tool = Tool::Pencil;
            }
        }
        const bool hovered = ImGui::IsItemHovered();
        const ImVec2 iconPos(a.x + (itemWidth - icon) * 0.5f, a.y);
        drawList.AddRectFilled(iconPos, ImVec2(iconPos.x + icon, iconPos.y + icon), IM_COL32(20, 20, 24, 255));
        if (shadowtile != nullptr) {
            // Мультитайл целиком, вписанный в значок по большей стороне.
            const MasterSet masters = masterSet(*tilemap);
            const float cell = icon / static_cast<float>(std::max(shadowtile->width, shadowtile->height));
            const ImVec2 start(iconPos.x + (icon - cell * static_cast<float>(shadowtile->width)) * 0.5f,
                               iconPos.y + (icon - cell * static_cast<float>(shadowtile->height)) * 0.5f);
            for (int row = 0; row < shadowtile->height; ++row) {
                for (int column = 0; column < shadowtile->width; ++column) {
                    if (const data::PaletteCell* part =
                            tilemap->shadowtilePalette.cell(shadowtile->x + column, shadowtile->y + row)) {
                        const ImVec2 p(start.x + cell * static_cast<float>(column),
                                       start.y + cell * static_cast<float>(row));
                        masters.draw(drawList, part->src, p, ImVec2(p.x + cell, p.y + cell));
                    }
                }
            }
        }
        const ImVec2 textSize = ImGui::CalcTextSize(name.c_str());
        const float textX = a.x + std::max(0.0f, (itemWidth - textSize.x) * 0.5f);
        drawList.PushClipRect(ImVec2(a.x, a.y), ImVec2(a.x + itemWidth, a.y + height), true);
        drawList.AddText(ImVec2(textX, a.y + icon + 2.0f), ImGui::GetColorU32(ImGuiCol_Text), name.c_str());
        drawList.PopClipRect();
        if (static_cast<int>(i) == selected) {
            drawList.AddRect(ImVec2(iconPos.x - 2.0f, iconPos.y - 2.0f),
                             ImVec2(iconPos.x + icon + 2.0f, iconPos.y + icon + 2.0f), IM_COL32(255, 230, 90, 255),
                             0.0f, 2.5f);
        } else if (hovered) {
            drawList.AddRect(iconPos, ImVec2(iconPos.x + icon, iconPos.y + icon), IM_COL32(255, 255, 255, 160));
        }
        if (hovered && shadowtile != nullptr) {
            std::string tooltip = trf("palette.shadowtileTooltip", name, slot.tilemap,
                                      std::to_string(shadowtile->width), std::to_string(shadowtile->height));
            if (!shadowtile->shadow) {
                tooltip += tr("palette.withoutShadow"); // последние штрихи M13d
            }
            ImGui::SetTooltip("%s", tooltip.c_str());
        }
        ImGui::PopID();
    }
    ImGui::Spacing();
    ImGui::TextWrapped("%s", tr("palette.shadowtileHint"));
    ImGui::EndChild();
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
    m_replaceTile.from = single ? tileRefOf(m_stampSlots, m_stamp.cells[0]) : TileRef{};
    m_replaceTile.to = TileRef{};
    m_replaceTile.allLayers = m_layer < 0;
    fitReplaceTile();
    ImGui::SetWindowFocus("###replacetile");
}

void EditorApp::fitReplaceTile() {
    // Окно не модальное и остаётся открытым при смене карты (и правке тайлмапов): источники, которых нет в
    // тайлмапах новой карты, — заново. Иначе «Заменить» добавило бы слою назначение без цели, и карта
    // перестала бы разбираться до отмены.
    if (m_replaceTile.from.kind != data::CellKind::Empty && !refAvailable(m_replaceTile.from)) {
        m_replaceTile.from = {};
        m_replaceTile.result.clear();
    }
    if (m_replaceTile.to.kind != data::CellKind::Empty && !refAvailable(m_replaceTile.to)) {
        m_replaceTile.to = {};
        m_replaceTile.result.clear();
    }
}

bool EditorApp::tileRefPicker(const char* id, TileRef& value, bool autotiles, bool anitiles) {
    bool changed = false;
    ImGui::PushID(id);
    const float side = ImGui::GetFrameHeight() * 1.6f;
    const ImVec2 a = ImGui::GetCursorScreenPos();
    if (ImGui::Button("##value", ImVec2(side, side))) {
        ImGui::OpenPopup("values");
    }
    const float inset = 3.0f;
    drawTileRef(*ImGui::GetWindowDrawList(), value, ImVec2(a.x + inset, a.y + inset), side - inset * 2.0f);
    ImGui::SameLine();
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(tileRefLabel(value).c_str());
    if (ImGui::BeginPopup("values")) {
        if (ImGui::Selectable(tr("autotile.empty"), value.kind == data::CellKind::Empty)) {
            value = {};
            changed = true;
        }
        const float cell = std::max(24.0f, ImGui::GetFontSize() * 2.0f);
        const std::vector<std::string> mapTilemaps = m_map.def ? m_map.def->tilemaps : std::vector<std::string>{};
        for (const std::string& tilemapId : mapTilemaps) {
            const data::TilemapDef* tilemap = m_project->tilemaps().find(tilemapId);
            if (tilemap == nullptr) {
                continue;
            }
            ImGui::PushID(tilemapId.c_str());
            ImGui::SeparatorText((m_project->text(tilemap->name) + " (" + tilemap->id + ")").c_str());
            const MasterSet masters = masterSet(*tilemap);
            for (const data::TilesetDef& tileset : tilemap->tilesets) {
                ImGui::PushID(tileset.id);
                if (ImGui::TreeNode(m_project->text(tileset.name).c_str())) {
                    const int selected = value.kind == data::CellKind::Tile && value.slot.tilemap == tilemap->id &&
                                                 value.slot.id == tileset.id
                                             ? value.row * tileset.columns + value.column
                                             : -1;
                    const int picked = pickGridCell(
                        "grid", tileset.columns, tileset.rows, cell, selected,
                        [&](ImDrawList& list, int index, ImVec2 ca, ImVec2 cb) {
                            if (const data::PaletteCell* paletteCell =
                                    tileset.cell(index % tileset.columns, index / tileset.columns)) {
                                masters.draw(list, paletteCell->src, ca, cb);
                            }
                        },
                        [&](int index) {
                            const int column = index % tileset.columns;
                            const int row = index / tileset.columns;
                            return tileset.cell(column, row) != nullptr
                                       ? trf("tileref.tile", m_project->text(tileset.name), std::to_string(column),
                                             std::to_string(row))
                                       : std::string();
                        });
                    if (picked >= 0) {
                        value = TileRef{data::CellKind::Tile,
                                        {tilemap->id, tileset.id},
                                        picked % tileset.columns,
                                        picked / tileset.columns};
                        changed = true;
                        ImGui::CloseCurrentPopup();
                    }
                    ImGui::TreePop();
                }
                ImGui::PopID();
            }
            const auto items = [&](data::CellKind kind, std::size_t count, const auto& itemAt) {
                ImDrawList& popupList = *ImGui::GetWindowDrawList();
                for (std::size_t i = 0; i < count; ++i) {
                    const auto& item = itemAt(i);
                    if (i % 8 != 0) {
                        ImGui::SameLine();
                    }
                    ImGui::PushID(static_cast<int>(i));
                    const ImVec2 at = ImGui::GetCursorScreenPos();
                    const TileRef ref{kind, {tilemap->id, item.id}, 0, 0};
                    if (ImGui::InvisibleButton("item", ImVec2(cell, cell))) {
                        value = ref;
                        changed = true;
                        ImGui::CloseCurrentPopup();
                    }
                    if (ImGui::IsItemHovered()) {
                        ImGui::SetTooltip("%s", tileRefLabel(ref).c_str());
                    }
                    popupList.AddRectFilled(at, ImVec2(at.x + cell, at.y + cell), IM_COL32(20, 20, 24, 255));
                    drawTileRef(popupList, ref, at, cell);
                    if (value == ref) {
                        popupList.AddRect(at, ImVec2(at.x + cell, at.y + cell), IM_COL32(255, 230, 90, 255), 0.0f,
                                          2.0f);
                    }
                    ImGui::PopID();
                }
            };
            if (autotiles && !tilemap->autotiles.empty()) {
                ImGui::TextDisabled("%s", tr("tilemapper.autotiles"));
                ImGui::PushID("autotiles");
                items(data::CellKind::Autotile, tilemap->autotiles.size(),
                      [&](std::size_t i) -> const data::AutotileDef& { return tilemap->autotiles[i]; });
                ImGui::PopID();
            }
            if (anitiles && !tilemap->anitiles.empty()) {
                ImGui::TextDisabled("%s", tr("tilemapper.anitiles"));
                ImGui::PushID("anitiles");
                items(data::CellKind::Anitile, tilemap->anitiles.size(),
                      [&](std::size_t i) -> const data::AnitileDef& { return tilemap->anitiles[i]; });
                ImGui::PopID();
            }
            ImGui::PopID();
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
    if (!m_map.def) {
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
    if (tileRefPicker("from", m_replaceTile.from, true, true)) {
        m_replaceTile.result.clear();
    }
    ImGui::TextUnformatted(tr("replace.to"));
    if (tileRefPicker("to", m_replaceTile.to, true, true)) {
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
    const int count = document != nullptr ? countMapTiles(*document, layer, m_replaceTile.from) : 0;
    ImGui::TextUnformatted(trf("replace.count", std::to_string(count)).c_str());
    const bool same = m_replaceTile.from == m_replaceTile.to;
    // Новое значение — только из тайлмапов карты (их сверяет и reloadMap — fitReplaceTile): иное карта не
    // разобрала бы до отмены.
    const bool fits = m_replaceTile.to.kind == data::CellKind::Empty || refAvailable(m_replaceTile.to);
    ImGui::BeginDisabled(count == 0 || same || !fits || !m_map.error.empty());
    if (ImGui::Button(tr("replace.apply"))) {
        int replaced = 0;
        int skippedLayers = 0;
        const TileRef from = m_replaceTile.from;
        const TileRef to = m_replaceTile.to;
        const std::string label = trf("history.replaceTile", tileRefLabel(from), tileRefLabel(to));
        // Один шаг истории (как editMap в panels.cpp).
        Transaction edit(*m_project, label, {m_map.path});
        if (JsonDocument* map = m_project->edit(m_map.path)) {
            replaced = replaceMapTiles(*map, layer, from, to, &skippedLayers);
            edit.commit(m_history);
        } else {
            edit.cancel();
        }
        m_replaceTile.result = trf("replace.done", std::to_string(replaced));
        if (skippedLayers > 0) {
            m_replaceTile.result += " " + trf("replace.skippedLayers", std::to_string(skippedLayers));
        }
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
        ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.35f, 1.0f), "%s", tr("replace.notInTilemaps"));
    }
    if (!m_replaceTile.result.empty()) {
        ImGui::TextColored(ImVec4(0.55f, 0.95f, 0.6f, 1.0f), "%s", m_replaceTile.result.c_str());
    }
    ImGui::TextWrapped("%s", tr("replace.hint"));
    ImGui::End();
}

} // namespace rccfrg::editor
