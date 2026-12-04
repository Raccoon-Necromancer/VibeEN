// Тайлсеты (решение 9 плана M5c): поля тайлсета — формой раздела «Тайлсеты» панели «База данных»;
// свойства тайлов — режим «Свойства» палитры «Тайлы»: кисти проходимости, закрытых сторон
// (щелчок у края тайла) и terrain-тега, поля выбранного тайла (и анимация). Мазок кистью — один шаг
// истории; карта сразу показывает новую проходимость (EditorProject::tilesets()).

#include "editor_app.hpp"

#include <rccfrg/anim/sprite_sheet.hpp>
#include <rccfrg/editor/terms.hpp>
#include <rccfrg/editor/tileset_documents.hpp>

#include <imgui.h>

#include <algorithm>
#include <cmath>

namespace rccfrg::editor {

namespace {

constexpr const char* kPassages[] = {"passable", "blocked", "above"};

data::Passage passageOf(int index) {
    return index == 1 ? data::Passage::Blocked : index == 2 ? data::Passage::Above : data::Passage::Passable;
}

int passageIndex(data::Passage passage) {
    return passage == data::Passage::Blocked ? 1 : passage == data::Passage::Above ? 2 : 0;
}

} // namespace

// ---------------------------------------------------------------------------------------------
// Раздел «Тайлсеты» панели «База данных»

void EditorApp::drawTilesetList() {
    const JsonDocument* document = m_project->document(kTilesetsPath);
    const JsonDocument* list = document != nullptr ? fieldOf(*document, "tilesets") : nullptr;
    if (ImGui::Button(tr("db.new")) && document != nullptr) {
        const std::string id = uniqueTilesetId(*document);
        const JsonDocument* sample = list != nullptr && list->is_array() && !list->empty() ? &list->front() : nullptr;
        JsonDocument tileset = newTileset(id, tr("db.newName.tilesets"), sample);
        editDocument(std::string(kTilesetsPath), trf("history.newTileset", id),
                     [&](JsonDocument& target) { target["tilesets"].push_back(std::move(tileset)); });
        m_dbTileset = id;
        return;
    }
    ImGui::SameLine();
    // Удалить можно тайлсет, на который не ссылается ни одна карта.
    std::vector<std::string> usedBy;
    for (const data::MapIndexEntry& entry : mapIndex().maps) {
        const std::string path = std::string(kMapsDir) + entry.file;
        if (const JsonDocument* map = m_project->document(path);
            map != nullptr && stringOr(*map, "tileset") == m_dbTileset) {
            usedBy.push_back(entry.id);
        }
    }
    ImGui::BeginDisabled(m_dbTileset.empty() || !usedBy.empty());
    if (ImGui::Button(tr("db.delete"))) {
        const std::string id = m_dbTileset;
        editDocument(std::string(kTilesetsPath), trf("history.deleteTileset", id), [&](JsonDocument& target) {
            if (const int index = tilesetIndex(target, id); index >= 0) {
                target["tilesets"].erase(static_cast<std::size_t>(index));
            }
        });
        m_dbTileset.clear();
    }
    ImGui::EndDisabled();
    if (!usedBy.empty() && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        std::string maps;
        for (const std::string& id : usedBy) {
            maps += (maps.empty() ? "" : ", ") + id;
        }
        ImGui::SetTooltip("%s", trf("db.tilesetUsed", maps).c_str());
    }
    if (list == nullptr || !list->is_array()) {
        return;
    }
    if (tilesetIndex(*document, m_dbTileset) < 0 && !list->empty()) {
        m_dbTileset = stringOr(list->front(), "id");
    }
    ImGui::BeginChild("tilesets");
    for (const JsonDocument& tileset : *list) {
        const std::string id = stringOr(tileset, "id");
        const std::string label = m_project->text(stringOr(tileset, "name", id)) + " (" + id + ")";
        if (ImGui::Selectable(label.c_str(), id == m_dbTileset)) {
            m_dbTileset = id;
        }
    }
    ImGui::EndChild();
}

void EditorApp::drawTilesetForm() {
    const std::string path(kTilesetsPath);
    const JsonDocument* document = m_project->document(path);
    const int index = document != nullptr ? tilesetIndex(*document, m_dbTileset) : -1;
    if (index < 0) {
        ImGui::TextDisabled("%s", tr("db.noRecord"));
        return;
    }
    const JsonPointer pointer = JsonPointer("/tilesets") / static_cast<std::size_t>(index);
    const JsonDocument& original = *resolve(*document, pointer);
    ImGui::TextUnformatted(m_project->text(stringOr(original, "name", m_dbTileset)).c_str());
    ImGui::SameLine();
    ImGui::TextDisabled("%s", (path + " · " + enginePath(pointer)).c_str());
    drawObjectIssues(path, enginePath(pointer));
    if (const std::string error = checkTilesets(*document); !error.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(255, 130, 115, 255));
        ImGui::TextWrapped("%s", error.c_str());
        ImGui::PopStyleColor();
    }
    ImGui::Separator();
    JsonDocument tileset = original;
    m_dbTextWrites.clear();
    ImGui::PushID(index);
    ImGui::PushItemWidth(std::min(ImGui::GetFontSize() * 18.0f, ImGui::GetContentRegionAvail().x * 0.6f));
    ImGui::LabelText(tr("dbfield.id"), "%s", m_dbTileset.c_str());
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("%s", tr("db.tilesetIdHint"));
    }
    dbTextField(tr("dbfield.name"), tileset, "name", false, false, kTilesetKeyOrder);
    std::string image = stringOr(tileset, "image");
    if (imageCombo(tr("dbfield.tilesetImage"), "assets/tilesets", image, false)) {
        setOrdered(tileset, "image", image, kTilesetKeyOrder);
    }
    const auto number = [&](const char* label, const char* key, int min, int max, int fallback) {
        int value = 0;
        if (intField(label, intOr(tileset, key, fallback), value)) {
            setOrdered(tileset, key, std::clamp(value, min, max), kTilesetKeyOrder);
        }
    };
    number(tr("dbfield.tileSize"), "tileSize", 8, 512, 48);
    number(tr("dbfield.columns"), "columns", 1, 256, 8);
    number(tr("dbfield.rows"), "rows", 1, 256, 8);
    number(tr("dbfield.margin"), "margin", 0, 64, 0);
    number(tr("dbfield.spacing"), "spacing", 0, 64, 0);
    ImGui::PopItemWidth();
    drawAutotileSection(tileset);
    ImGui::PopID();
    ImGui::Spacing();
    ImGui::TextWrapped("%s", tr("db.tilesetPropsHint"));
    if (m_map.def && m_map.tileset.id == m_dbTileset) {
        if (ImGui::Button(tr("db.tilesetOpenProps"))) {
            m_paletteMode = PaletteMode::Properties;
            m_showPalette = true;
            ImGui::SetWindowFocus("###palette");
        }
    }
    if (tileset != original || !m_dbTextWrites.empty()) {
        commitObject(path, pointer, tileset, trf("history.editTileset", m_dbTileset));
    }
}

// ---------------------------------------------------------------------------------------------
// Режим «Свойства» палитры «Тайлы»

void EditorApp::editTileset(const std::function<void(JsonDocument& tileset)>& change) {
    const std::string path(kTilesetsPath);
    const std::string id = m_map.tileset.id;
    const auto apply = [&] {
        if (JsonDocument* document = m_project->edit(path)) {
            if (const int index = tilesetIndex(*document, id); index >= 0) {
                change((*document)["tilesets"][static_cast<std::size_t>(index)]);
            }
        }
    };
    if (m_tilesetStroke.active()) {
        apply();
        return;
    }
    Transaction edit(*m_project, trf("history.tileProps", id), {path});
    apply();
    edit.commit(m_history);
}

void EditorApp::drawTileProperties() {
    const data::TilesetDef& tileset = m_map.tileset;
    const JsonDocument* document = m_project->document(kTilesetsPath);
    const int index = document != nullptr ? tilesetIndex(*document, tileset.id) : -1;
    if (index < 0) {
        ImGui::TextDisabled("%s", tr("palette.noTileset"));
        return;
    }
    const JsonDocument& record = (*document)["tilesets"][static_cast<std::size_t>(index)];

    // Кисть.
    int brush = static_cast<int>(m_tileBrush);
    ImGui::RadioButton(tr("palette.brushPassage"), &brush, static_cast<int>(TileBrush::Passage));
    ImGui::SameLine();
    ImGui::RadioButton(tr("palette.brushSides"), &brush, static_cast<int>(TileBrush::Sides));
    ImGui::SameLine();
    ImGui::RadioButton(tr("palette.brushTerrain"), &brush, static_cast<int>(TileBrush::Terrain));
    ImGui::SameLine();
    ImGui::RadioButton(tr("palette.brushSelect"), &brush, static_cast<int>(TileBrush::Select));
    m_tileBrush = static_cast<TileBrush>(brush);
    switch (m_tileBrush) {
    case TileBrush::Passage:
        for (int i = 0; i < 3; ++i) {
            if (i > 0) {
                ImGui::SameLine();
            }
            const std::string key = std::string("palette.") + kPassages[i];
            ImGui::RadioButton(tr(key.c_str()), &m_brushPassage, i);
        }
        break;
    case TileBrush::Sides:
        ImGui::TextDisabled("%s", tr("palette.sidesHint"));
        break;
    case TileBrush::Terrain:
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 8.0f);
        ImGui::InputInt(tr("palette.terrainValue"), &m_brushTerrain);
        m_brushTerrain = std::clamp(m_brushTerrain, 0, 255);
        break;
    case TileBrush::Select:
        break;
    }
    ImGui::Separator();

    const float footer = m_tileBrush == TileBrush::Select ? ImGui::GetFrameHeightWithSpacing() * 7.0f : 0.0f;
    ImGui::BeginChild("props", ImVec2(0.0f, -footer), ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar);
    const float available = ImGui::GetContentRegionAvail().x;
    const float natural = static_cast<float>(tileset.tileSize);
    const float cell = std::clamp(std::floor(available / static_cast<float>(tileset.columns)), 24.0f, natural);
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const ImVec2 size(cell * static_cast<float>(tileset.columns), cell * static_cast<float>(tileset.rows));
    ImGui::InvisibleButton("palette", size);
    const bool hovered = ImGui::IsItemHovered();
    ImDrawList& drawList = *ImGui::GetWindowDrawList();
    const auto texture = static_cast<ImTextureID>(ImGuiRenderer::textureId(m_map.tilesetTexture));
    const auto width = static_cast<float>(m_map.tilesetTexture.width);
    const auto height = static_cast<float>(m_map.tilesetTexture.height);
    drawList.AddRectFilled(origin, ImVec2(origin.x + size.x, origin.y + size.y), IM_COL32(20, 20, 24, 255));
    for (int tile = 0; tile < tileset.tileCount(); ++tile) {
        const anim::FrameRect source = anim::tileRect(tileset, tile);
        const ImVec2 a(origin.x + static_cast<float>(tile % tileset.columns) * cell,
                       origin.y + static_cast<float>(tile / tileset.columns) * cell);
        const ImVec2 b(a.x + cell, a.y + cell);
        drawList.AddImage(ImTextureRef(texture), a, b,
                          ImVec2(static_cast<float>(source.x) / width, static_cast<float>(source.y) / height),
                          ImVec2(static_cast<float>(source.x + source.width) / width,
                                 static_cast<float>(source.y + source.height) / height));
        drawList.AddRect(a, b, IM_COL32(0, 0, 0, 90));
        // Значки свойств поверх тайла.
        const data::TileProps props = tileProps(record, tile);
        const ImVec2 center((a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f);
        const float r = cell * 0.16f;
        drawList.AddRectFilled(ImVec2(center.x - r * 1.4f, center.y - r * 1.4f),
                               ImVec2(center.x + r * 1.4f, center.y + r * 1.4f), IM_COL32(0, 0, 0, 110), r * 0.4f);
        switch (props.passage) {
        case data::Passage::Passable:
            drawList.AddCircle(center, r, IM_COL32(120, 235, 140, 255), 0, 2.5f);
            break;
        case data::Passage::Blocked:
            drawList.AddLine(ImVec2(center.x - r, center.y - r), ImVec2(center.x + r, center.y + r),
                             IM_COL32(255, 110, 100, 255), 3.0f);
            drawList.AddLine(ImVec2(center.x - r, center.y + r), ImVec2(center.x + r, center.y - r),
                             IM_COL32(255, 110, 100, 255), 3.0f);
            break;
        case data::Passage::Above:
            drawList.AddTriangleFilled(ImVec2(center.x, center.y - r * 1.2f), ImVec2(center.x - r, center.y + r * 0.8f),
                                       ImVec2(center.x + r, center.y + r * 0.8f), IM_COL32(120, 180, 255, 255));
            break;
        }
        const float edge = std::max(3.0f, cell * 0.08f);
        const ImU32 sideColor = IM_COL32(255, 170, 60, 255);
        if ((props.blockedSides & data::sideBit(data::Direction::Up)) != 0) {
            drawList.AddRectFilled(a, ImVec2(b.x, a.y + edge), sideColor);
        }
        if ((props.blockedSides & data::sideBit(data::Direction::Down)) != 0) {
            drawList.AddRectFilled(ImVec2(a.x, b.y - edge), b, sideColor);
        }
        if ((props.blockedSides & data::sideBit(data::Direction::Left)) != 0) {
            drawList.AddRectFilled(a, ImVec2(a.x + edge, b.y), sideColor);
        }
        if ((props.blockedSides & data::sideBit(data::Direction::Right)) != 0) {
            drawList.AddRectFilled(ImVec2(b.x - edge, a.y), b, sideColor);
        }
        if (props.terrainTag != 0) {
            const std::string tag = std::to_string(props.terrainTag);
            drawList.AddText(ImVec2(a.x + edge + 2.0f, a.y + edge), IM_COL32(255, 255, 255, 255), tag.c_str());
        }
        if (props.animation.frames > 1) {
            const std::string frames = "▶" + std::to_string(props.animation.frames);
            drawList.AddText(ImVec2(a.x + edge + 2.0f, b.y - ImGui::GetFontSize() - edge), IM_COL32(255, 240, 160, 255),
                             frames.c_str());
        }
        if (m_tileBrush == TileBrush::Select && tile == m_propTile) {
            drawList.AddRect(a, b, IM_COL32(255, 230, 90, 255), 0.0f, 3.0f);
        }
    }

    // Мышь: кисть по тайлам (мазок — один шаг истории), стороны — щелчок у края.
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const int column = static_cast<int>((mouse.x - origin.x) / cell);
    const int row = static_cast<int>((mouse.y - origin.y) / cell);
    const bool inside = hovered && column >= 0 && row >= 0 && column < tileset.columns && row < tileset.rows;
    const int tile = inside ? row * tileset.columns + column : -1;
    if (inside && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        m_strokeTiles.clear();
        if (m_tileBrush == TileBrush::Select) {
            m_propTile = tile;
        } else if (m_tileBrush == TileBrush::Sides) {
            // Ближайшая сторона к точке щелчка.
            const float fx = (mouse.x - origin.x) / cell - static_cast<float>(column);
            const float fy = (mouse.y - origin.y) / cell - static_cast<float>(row);
            const float distances[] = {1.0f - fy, fx, 1.0f - fx, fy}; // down, left, right, up
            const auto side = static_cast<data::Direction>(
                std::min_element(std::begin(distances), std::end(distances)) - std::begin(distances));
            const bool blocked = (tileProps(record, tile).blockedSides & data::sideBit(side)) == 0;
            editTileset([&](JsonDocument& target) { setTileSide(target, tile, side, blocked); });
        } else {
            m_tilesetStroke =
                Transaction(*m_project, trf("history.tileProps", tileset.id), {std::string(kTilesetsPath)});
        }
    }
    if (m_tilesetStroke.active()) {
        if (inside && ImGui::IsMouseDown(ImGuiMouseButton_Left) && m_strokeTiles.insert(tile).second) {
            if (m_tileBrush == TileBrush::Passage) {
                const data::Passage passage = passageOf(m_brushPassage);
                if (tileProps(record, tile).passage != passage) {
                    editTileset([&](JsonDocument& target) { setTilePassage(target, tile, passage); });
                }
            } else if (m_tileBrush == TileBrush::Terrain && tileProps(record, tile).terrainTag != m_brushTerrain) {
                editTileset([&](JsonDocument& target) { setTileTerrain(target, tile, m_brushTerrain); });
            }
        }
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            m_tilesetStroke.commit(m_history);
            m_tilesetStroke = {};
        }
    }
    if (inside) {
        const data::TileProps props = tileProps(record, tile);
        const std::string passage = std::string("palette.") + kPassages[passageIndex(props.passage)];
        ImGui::SetTooltip("%s", trf("palette.propsTooltip", std::to_string(tile), tr(passage.c_str()),
                                    std::to_string(props.terrainTag))
                                    .c_str());
    }
    ImGui::EndChild();

    // Поля выбранного тайла.
    if (m_tileBrush == TileBrush::Select && m_propTile >= 0 && m_propTile < tileset.tileCount()) {
        const int selected = m_propTile;
        const data::TileProps props = tileProps(record, selected);
        ImGui::SeparatorText(trf("palette.tileFields", std::to_string(selected)).c_str());
        // Свои ID: надписи «Проходимость» и «Terrain-тег» — те же, что у кистей выше (ImGui: «conflicting ID»).
        ImGui::PushID("tileFields");
        ImGui::PushItemWidth(ImGui::GetFontSize() * 9.0f);
        int passage = passageIndex(props.passage);
        const std::string current = std::string("palette.") + kPassages[passage];
        if (ImGui::BeginCombo(tr("palette.passage"), tr(current.c_str()))) {
            for (int i = 0; i < 3; ++i) {
                const std::string key = std::string("palette.") + kPassages[i];
                if (ImGui::Selectable(tr(key.c_str()), i == passage) && i != passage) {
                    editTileset([&](JsonDocument& target) { setTilePassage(target, selected, passageOf(i)); });
                }
            }
            ImGui::EndCombo();
        }
        ImGui::TextUnformatted(tr("palette.sides"));
        constexpr data::Direction kSides[] = {data::Direction::Up, data::Direction::Down, data::Direction::Left,
                                              data::Direction::Right};
        for (const data::Direction side : kSides) {
            ImGui::SameLine();
            bool blocked = (props.blockedSides & data::sideBit(side)) != 0;
            const std::string key = std::string("value.direction.") + data::directionName(side);
            if (ImGui::Checkbox(tr(key.c_str()), &blocked)) {
                editTileset([&](JsonDocument& target) { setTileSide(target, selected, side, blocked); });
            }
        }
        int value = 0;
        if (intField(tr("palette.terrain"), props.terrainTag, value)) {
            editTileset([&](JsonDocument& target) { setTileTerrain(target, selected, std::clamp(value, 0, 255)); });
        }
        if (intField(tr("palette.animFrames"), props.animation.frames, value)) {
            const int frameTime = props.animation.frameTime;
            editTileset([&](JsonDocument& target) {
                setTileAnimation(target, selected, std::clamp(value, 1, 64), frameTime > 1 ? frameTime : 20);
            });
        }
        ImGui::BeginDisabled(props.animation.frames <= 1);
        if (intField(tr("palette.animFrameTime"), props.animation.frameTime, value)) {
            const int frames = props.animation.frames;
            editTileset(
                [&](JsonDocument& target) { setTileAnimation(target, selected, frames, std::clamp(value, 1, 600)); });
        }
        ImGui::EndDisabled();
        ImGui::PopItemWidth();
        ImGui::PopID();
    }
}

} // namespace rccfrg::editor
