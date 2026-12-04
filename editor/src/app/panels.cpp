// Панели редактора карт: дерево карт, палитра тайлов, слои — в главном окне; свойства карты — отдельным окном
// (решение 6 плана M10).

#include "editor_app.hpp"
#include "tile_images.hpp"

#include <rccfrg/editor/map_documents.hpp>
#include <rccfrg/editor/terms.hpp>

#include <imgui.h>
#include <imgui_internal.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <sstream>

namespace rccfrg::editor {

namespace {

constexpr const char* kMapPayload = "RCCFRG_MAP";

// "1, 2, 5" → [1, 2, 5]
std::vector<int> parseNumbers(const std::string& text) {
    std::vector<int> numbers;
    std::string token;
    std::istringstream stream(text);
    while (std::getline(stream, token, ',')) {
        // Не число — пропустить: поле правят руками, недописанное «1, 2,» не должно мешать.
        const std::size_t first = token.find_first_not_of(' ');
        const std::size_t last = token.find_last_not_of(' ');
        if (first == std::string::npos) {
            continue;
        }
        int value = 0;
        const char* begin = token.data() + first;
        const char* end = token.data() + last + 1;
        if (const auto [at, error] = std::from_chars(begin, end, value); error == std::errc{} && at == end) {
            numbers.push_back(value);
        }
    }
    return numbers;
}

std::string joinNumbers(const JsonDocument& array) {
    std::string text;
    for (const JsonDocument& value : array) {
        if (value.is_number_integer()) {
            text += (text.empty() ? "" : ", ") + std::to_string(value.get<int>());
        }
    }
    return text;
}

} // namespace

const data::MapIndex& EditorApp::mapIndex() {
    // Сверка — по отметке файла, а не по номеру правки: у дерева с ошибкой JSON номер правки 0, и раньше оно
    // разбиралось заново при каждом вызове (дважды за кадр); исправление вне редактора отметка видит.
    if (m_project->stamp(kMapIndexPath) != m_indexStamp) {
        m_indexCache = m_project->mapIndex();
        m_indexStamp = m_project->stamp(kMapIndexPath); // после разбора: он мог прочитать документ в память
    }
    return m_indexCache;
}

std::string EditorApp::mapDisplayName(const std::string& id) {
    const std::string path = m_project->mapPath(id);
    const JsonDocument* map = path.empty() ? nullptr : m_project->document(path);
    if (map == nullptr || !map->is_object()) {
        return id;
    }
    return m_project->text(stringOr(*map, "name", id));
}

void EditorApp::selectMap(const std::string& id) {
    if (id == m_currentMap) {
        return;
    }
    if (m_stroke.active()) {
        endStroke();
    }
    m_currentMap = id;
    m_selection.reset();
    m_selectedEvent = 0;
    m_draggingEvent = false;
    if (m_event.kind == EventTarget::Kind::Map && m_event.mapId != id) {
        m_event = {};
    }
}

template <typename Change> bool EditorApp::editMap(const char* label, Change&& change) {
    if (m_map.path.empty()) {
        return false;
    }
    Transaction edit(*m_project, label, {m_map.path});
    JsonDocument* map = m_project->edit(m_map.path);
    if (map == nullptr) {
        edit.cancel();
        return false;
    }
    change(*map);
    return edit.commit(m_history);
}

bool EditorApp::textField(const char* label, const std::string& current, std::string& result) {
    FieldBuffer& field = m_fields[ImGui::GetID(label)];
    if (!field.editing) {
        field.text = current;
    }
    ImGui::InputText(label, &field.text);
    field.editing = ImGui::IsItemActive();
    if (ImGui::IsItemDeactivatedAfterEdit() && field.text != current) {
        result = field.text;
        return true;
    }
    return false;
}

bool EditorApp::intField(const char* label, int current, int& result, int step) {
    FieldBuffer& field = m_fields[ImGui::GetID(label)];
    if (!field.editing) {
        field.number = current;
    }
    ImGui::InputInt(label, &field.number, step, step * 10);
    field.editing = ImGui::IsItemActive();
    if (ImGui::IsItemDeactivatedAfterEdit() && field.number != current) {
        result = field.number;
        return true;
    }
    return false;
}

// ---------------------------------------------------------------------------------------------
// Дерево карт

void EditorApp::drawMapTreeNode(const data::MapIndex& index, const data::MapIndexEntry& entry) {
    bool hasChildren = false;
    for (const data::MapIndexEntry& other : index.maps) {
        hasChildren = hasChildren || other.parent == entry.id;
    }
    ImGuiTreeNodeFlags flags =
        ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_SpanAvailWidth;
    if (!hasChildren) {
        flags |= ImGuiTreeNodeFlags_Leaf;
    }
    if (entry.id == m_currentMap) {
        flags |= ImGuiTreeNodeFlags_Selected;
    }
    const std::string label = mapDisplayName(entry.id) + "  (" + entry.id + ")###" + entry.id;
    const bool open = ImGui::TreeNodeEx(label.c_str(), flags);
    if (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen()) {
        selectMap(entry.id);
    }
    // Двойной щелчок по карте — окно «Свойства карты».
    if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && !ImGui::IsItemToggledOpen()) {
        selectMap(entry.id);
        openMapProperties();
    }
    if (ImGui::BeginDragDropSource()) {
        ImGui::SetDragDropPayload(kMapPayload, entry.id.c_str(), entry.id.size() + 1);
        ImGui::TextUnformatted(mapDisplayName(entry.id).c_str());
        ImGui::EndDragDropSource();
    }
    if (ImGui::BeginDragDropTarget()) {
        if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(kMapPayload)) {
            const std::string dragged(static_cast<const char*>(payload->Data));
            Transaction move(*m_project, trf("history.moveMap", dragged), {std::string(kMapIndexPath)});
            JsonDocument* document = m_project->edit(kMapIndexPath);
            if (document == nullptr || !setMapParent(*document, dragged, entry.id)) {
                move.cancel();
            } else {
                move.commit(m_history);
            }
        }
        ImGui::EndDragDropTarget();
    }
    if (ImGui::BeginPopupContextItem()) {
        if (ImGui::MenuItem(tr("maps.properties"))) {
            selectMap(entry.id);
            openMapProperties();
        }
        if (ImGui::MenuItem(tr("maps.newChild"))) {
            createMap(entry.id);
        }
        if (ImGui::MenuItem(tr("maps.rename"))) {
            m_renameId = entry.id;
            m_renameText = mapDisplayName(entry.id);
        }
        if (ImGui::MenuItem(tr("maps.playtest"))) {
            startPlaytest(entry.id, std::nullopt);
        }
        ImGui::Separator();
        if (ImGui::MenuItem(tr("maps.delete"))) {
            m_deleteId = entry.id;
        }
        ImGui::EndPopup();
    }
    if (open) {
        for (const data::MapIndexEntry& child : index.maps) {
            if (child.parent == entry.id) {
                drawMapTreeNode(index, child);
            }
        }
        ImGui::TreePop();
    }
}

void EditorApp::drawMapTree() {
    if (!ImGui::Begin(windowTitle("panel.maps", "maps").c_str(), &m_showMaps)) {
        ImGui::End();
        return;
    }
    if (ImGui::Button(tr("maps.new"))) {
        createMap({});
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(m_currentMap.empty());
    if (ImGui::Button(tr("maps.properties"))) {
        openMapProperties();
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        ImGui::SetTooltip("%s", tr("maps.propertiesHint"));
    }
    ImGui::SameLine();
    if (ImGui::Button(tr("maps.delete"))) {
        m_deleteId = m_currentMap;
    }
    ImGui::EndDisabled();
    ImGui::Separator();
    const data::MapIndex index = mapIndex(); // копия: правка дерева в цикле меняет кэш
    ImGui::BeginChild("tree");
    for (const data::MapIndexEntry& entry : index.maps) {
        if (entry.parent.empty()) {
            drawMapTreeNode(index, entry);
        }
    }
    // Перетаскивание на пустое место — карта становится корнем дерева.
    ImGui::Dummy(ImMax(ImGui::GetContentRegionAvail(), ImVec2(1.0f, ImGui::GetFontSize() * 2.0f)));
    if (ImGui::BeginDragDropTarget()) {
        if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(kMapPayload)) {
            const std::string dragged(static_cast<const char*>(payload->Data));
            Transaction move(*m_project, trf("history.moveMap", dragged), {std::string(kMapIndexPath)});
            if (JsonDocument* document = m_project->edit(kMapIndexPath);
                document != nullptr && setMapParent(*document, dragged, {})) {
                move.commit(m_history);
            } else {
                move.cancel();
            }
        }
        ImGui::EndDragDropTarget();
    }
    ImGui::EndChild();
    ImGui::End();
}

void EditorApp::createMap(const std::string& parent) {
    const JsonDocument* index = m_project->document(kMapIndexPath);
    if (index == nullptr) {
        showError(tr("error.noMapIndex"));
        return;
    }
    // ID, файла которого нет: файл карты без записи в дереве новая карта не затирает.
    const std::string id = uniqueMapId(*index, *m_project);
    const std::string file = id + ".json";
    const std::string path = std::string(kMapsDir) + file;
    // Тайлсет — как у родительской (или текущей) карты, иначе первый в проекте.
    std::string tileset;
    if (m_map.def) {
        tileset = m_map.def->tileset;
    } else if (!m_project->game().tilesets.tilesets.empty()) {
        tileset = m_project->game().tilesets.tilesets.front().id;
    }
    if (tileset.empty()) {
        showError(tr("error.noTileset"));
        return;
    }
    Transaction create(*m_project, trf("history.newMap", id), {std::string(kMapIndexPath), path});
    addMapEntry(*m_project->edit(kMapIndexPath), id, file, parent);
    const int number = static_cast<int>(mapIndex().maps.size());
    std::string error;
    if (!m_project->createDocument(
            path, newMapDocument(id, trf("maps.defaultName", std::to_string(number)), 20, 15, tileset, 0), error)) {
        create.cancel();
        showError(error);
        return;
    }
    create.commit(m_history);
    selectMap(id);
}

void EditorApp::deleteMap(const std::string& id) {
    const JsonDocument* project = m_project->document(m_project->projectFileName());
    if (project != nullptr && project->contains("start") && stringOr((*project)["start"], "map") == id) {
        showError(tr("error.deleteStartMap"));
        return;
    }
    const std::string path = m_project->mapPath(id);
    Transaction remove(*m_project, trf("history.deleteMap", id), {std::string(kMapIndexPath), path});
    removeMapEntry(*m_project->edit(kMapIndexPath), id);
    m_project->setDocument(path, std::nullopt);
    remove.commit(m_history);
    if (m_currentMap == id) {
        m_currentMap.clear();
    }
}

// ---------------------------------------------------------------------------------------------
// Свойства карты — отдельное окно открытой (выбранной в «Картах») карты; выбор другой карты меняет содержимое.

void EditorApp::openMapProperties() {
    m_showProperties = true;
    m_focusProperties = 3;
}

void EditorApp::drawMapProperties() {
    focusWindowFrames(m_focusProperties, "###properties");
    defaultWindowRect(0.185f, 0.03f, 0.27f, 0.64f); // правее списка карт, над картой и окном консоли
    const std::string title = m_currentMap.empty() ? std::string(tr("panel.properties"))
                                                   : trf("panel.propertiesNamed", mapDisplayName(m_currentMap));
    if (!ImGui::Begin((title + "###properties").c_str(), &m_showProperties)) {
        ImGui::End();
        return;
    }
    const JsonDocument* map = m_map.path.empty() ? nullptr : m_project->document(m_map.path);
    if (map == nullptr || !map->is_object()) {
        ImGui::TextDisabled("%s", tr("map.none"));
        ImGui::End();
        return;
    }
    const gameplay::GameData& game = m_project->game();
    ImGui::PushItemWidth(-ImGui::GetFontSize() * 7.0f);

    ImGui::LabelText(tr("props.id"), "%s", m_map.id.c_str());
    std::string text;
    const std::string nameValue = stringOr(*map, "name", m_map.id);
    if (textField(tr("props.name"), m_project->text(nameValue), text)) {
        Transaction rename(*m_project, trf("history.renameMap", m_map.id), {m_map.path, m_project->stringsPath()});
        if (JsonDocument* document = m_project->edit(m_map.path)) {
            (*document)["name"] = m_project->setText(nameValue, text);
        }
        rename.commit(m_history);
    }
    if (nameValue.starts_with("str:")) {
        ImGui::TextDisabled("%s", trf("props.stringKey", nameValue).c_str());
    }

    ImGui::SeparatorText(tr("props.size"));
    int value = 0;
    const int width = intOr(*map, "width", 1);
    const int height = intOr(*map, "height", 1);
    if (intField(tr("props.width"), width, value)) {
        value = std::clamp(value, 1, 500);
        editMap(tr("history.resizeMap"), [&](JsonDocument& document) { resizeMapDocument(document, value, height); });
    }
    if (intField(tr("props.height"), height, value)) {
        value = std::clamp(value, 1, 500);
        editMap(tr("history.resizeMap"), [&](JsonDocument& document) { resizeMapDocument(document, width, value); });
    }

    ImGui::SeparatorText(tr("props.look"));
    const std::string tileset = stringOr(*map, "tileset");
    if (ImGui::BeginCombo(tr("props.tileset"), tileset.c_str())) {
        for (const data::TilesetDef& def : game.tilesets.tilesets) {
            const std::string label = m_project->text(def.name) + " (" + def.id + ")";
            if (ImGui::Selectable(label.c_str(), def.id == tileset) && def.id != tileset) {
                editMap(tr("history.mapProperty"), [&](JsonDocument& document) { document["tileset"] = def.id; });
            }
        }
        ImGui::EndCombo();
    }
    // Необязательные поля: пусто — поле убирается из файла.
    const auto optionalText = [&](const char* label, const char* key) {
        std::string result;
        if (textField(label, map->value(key, std::string()), result)) {
            editMap(tr("history.mapProperty"), [&](JsonDocument& document) {
                if (result.empty()) {
                    document.erase(key);
                } else {
                    document[key] = result;
                }
            });
        }
    };
    optionalText(tr("props.music"), "music");
    optionalText(tr("props.battleBackground"), "battleBackground");

    ImGui::SeparatorText(tr("props.encounters"));
    const JsonDocument* encounters = map->contains("encounters") ? &(*map)["encounters"] : nullptr;
    const int steps = encounters != nullptr ? intOr(*encounters, "steps", 30) : 30;
    if (intField(tr("props.encounterSteps"), steps, value)) {
        value = std::clamp(value, 1, 9999);
        editMap(tr("history.mapProperty"), [&](JsonDocument& document) {
            document["encounters"]["steps"] = value;
            if (!document["encounters"].contains("troops")) {
                document["encounters"]["troops"] = JsonDocument::array();
            }
        });
    }
    const std::size_t troopCount =
        encounters != nullptr && encounters->contains("troops") ? (*encounters)["troops"].size() : 0;
    std::optional<std::size_t> removeTroop;
    for (std::size_t i = 0; i < troopCount; ++i) {
        const JsonDocument& troop = (*encounters)["troops"][i];
        ImGui::PushID(static_cast<int>(i));
        const int troopId = intOr(troop, "troop", 0);
        const data::TroopDef* def = game.database.troop(troopId);
        const std::string troopName = def != nullptr ? m_project->text(def->name) : "#" + std::to_string(troopId);
        if (ImGui::BeginCombo(tr("props.troop"), troopName.c_str())) {
            for (const data::TroopDef& candidate : game.database.troops) {
                const std::string label = std::to_string(candidate.id) + ": " + m_project->text(candidate.name);
                if (ImGui::Selectable(label.c_str(), candidate.id == troopId) && candidate.id != troopId) {
                    editMap(tr("history.mapProperty"), [&](JsonDocument& document) {
                        document["encounters"]["troops"][i]["troop"] = candidate.id;
                    });
                }
            }
            ImGui::EndCombo();
        }
        if (intField(tr("props.weight"), intOr(troop, "weight", 10), value)) {
            value = std::clamp(value, 1, 1000);
            editMap(tr("history.mapProperty"),
                    [&](JsonDocument& document) { document["encounters"]["troops"][i]["weight"] = value; });
        }
        if (textField(tr("props.troopRegions"),
                      troop.contains("regions") ? joinNumbers(troop["regions"]) : std::string(), text)) {
            const std::vector<int> regions = parseNumbers(text);
            editMap(tr("history.mapProperty"), [&](JsonDocument& document) {
                JsonDocument& target = document["encounters"]["troops"][i];
                if (regions.empty()) {
                    target.erase("regions");
                } else {
                    target["regions"] = regions;
                }
            });
        }
        if (ImGui::SmallButton(tr("props.removeTroop"))) {
            removeTroop = i;
        }
        ImGui::Separator();
        ImGui::PopID();
    }
    if (removeTroop) {
        editMap(tr("history.mapProperty"), [&](JsonDocument& document) {
            document["encounters"]["troops"].erase(*removeTroop);
            if (document["encounters"]["troops"].empty()) {
                document.erase("encounters");
            }
        });
    }
    ImGui::BeginDisabled(game.database.troops.empty());
    if (ImGui::Button(tr("props.addTroop"))) {
        const int firstTroop = game.database.troops.front().id;
        editMap(tr("history.mapProperty"), [&](JsonDocument& document) {
            JsonDocument troop = JsonDocument::object();
            troop["troop"] = firstTroop;
            troop["weight"] = 10;
            if (!document.contains("encounters")) {
                document["encounters"]["steps"] = 30;
            }
            document["encounters"]["troops"].push_back(std::move(troop));
        });
    }
    ImGui::EndDisabled();
    ImGui::PopItemWidth();
    ImGui::End();
}

// ---------------------------------------------------------------------------------------------
// Палитра тайлов

void EditorApp::drawTilePalette() {
    if (!ImGui::Begin(windowTitle("panel.palette", "palette").c_str(), &m_showPalette)) {
        ImGui::End();
        return;
    }
    if (!m_map.def || !m_map.tilesetTexture.valid()) {
        ImGui::TextDisabled("%s", tr("map.none"));
        ImGui::End();
        return;
    }
    // Режим: тайлы или наборы автотайлов (M5e) для кисти карты, свойства тайлсета (решение 9 плана M5c).
    int mode = static_cast<int>(m_paletteMode);
    ImGui::RadioButton(tr("palette.modeTiles"), &mode, static_cast<int>(PaletteMode::Tiles));
    ImGui::SameLine();
    ImGui::RadioButton(tr("palette.modeAutotiles"), &mode, static_cast<int>(PaletteMode::Autotiles));
    ImGui::SameLine();
    ImGui::RadioButton(tr("palette.modeProperties"), &mode, static_cast<int>(PaletteMode::Properties));
    m_paletteMode = static_cast<PaletteMode>(mode);
    if (m_paletteMode == PaletteMode::Properties) {
        ImGui::SameLine();
        ImGui::TextDisabled("%s", (m_project->text(m_map.tileset.name) + " (" + m_map.tileset.id + ")").c_str());
        drawTileProperties();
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
            const ImU32 color = region == 0 ? IM_COL32(60, 60, 60, 255) : 0;
            ImVec4 colorVec = ImGui::ColorConvertU32ToFloat4(color);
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

    if (m_paletteMode == PaletteMode::Autotiles) {
        drawAutotilePalette();
        ImGui::End();
        return;
    }

    const data::TilesetDef& tileset = m_map.tileset;
    if (ImGui::Button(tr("palette.eraser"))) {
        m_stamp = TileBlock::single(data::kNoTile);
        m_paletteSelection.reset();
        m_tool = m_tool == Tool::Eyedropper ? Tool::Pencil : m_tool;
    }
    ImGui::SameLine();
    ImGui::TextDisabled("%s",
                        trf("palette.stamp", std::to_string(m_stamp.width), std::to_string(m_stamp.height)).c_str());
    ImGui::Separator();

    ImGui::BeginChild("tiles", ImVec2(0, 0), ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar);
    const float available = ImGui::GetContentRegionAvail().x;
    const float natural = static_cast<float>(tileset.tileSize);
    const float cell = fitCell(available, tileset.columns, 16.0f, natural);
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const ImVec2 size(cell * static_cast<float>(tileset.columns), cell * static_cast<float>(tileset.rows));
    ImGui::InvisibleButton("palette", size);
    const bool hovered = ImGui::IsItemHovered();
    ImDrawList& drawList = *ImGui::GetWindowDrawList();
    drawList.AddRectFilled(origin, ImVec2(origin.x + size.x, origin.y + size.y), IM_COL32(20, 20, 24, 255));
    drawTileGrid(drawList, m_map.tilesetTexture, tileset, origin, cell);
    // Выбор прямоугольником: штамп из нескольких тайлов.
    static std::optional<std::pair<int, int>> dragStart;
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const int column = std::clamp(static_cast<int>((mouse.x - origin.x) / cell), 0, tileset.columns - 1);
    const int row = std::clamp(static_cast<int>((mouse.y - origin.y) / cell), 0, tileset.rows - 1);
    if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        dragStart = std::make_pair(column, row);
    }
    if (dragStart && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        m_paletteSelection = CellRect::fromCorners(dragStart->first, dragStart->second, column, row);
    }
    if (dragStart && ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
        dragStart.reset();
        if (m_paletteSelection) {
            const CellRect area = *m_paletteSelection;
            TileBlock stamp{area.width, area.height, {}};
            for (int y = 0; y < area.height; ++y) {
                for (int x = 0; x < area.width; ++x) {
                    stamp.cells.push_back((area.y + y) * tileset.columns + area.x + x);
                }
            }
            m_stamp = std::move(stamp);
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
        const int tile = row * tileset.columns + column;
        const data::TileProps& props = tileset.props(tile);
        const char* passage = props.passage == data::Passage::Blocked ? tr("palette.blocked")
                              : props.passage == data::Passage::Above ? tr("palette.above")
                                                                      : tr("palette.passable");
        ImGui::SetTooltip("%s", trf("palette.tooltip", std::to_string(tile), passage).c_str());
    }
    ImGui::EndChild();
    ImGui::End();
}

// ---------------------------------------------------------------------------------------------
// Слои

void EditorApp::drawLayers() {
    if (!ImGui::Begin(windowTitle("panel.layers", "layers").c_str(), &m_showLayers)) {
        ImGui::End();
        return;
    }
    if (!m_map.def) {
        ImGui::TextDisabled("%s", tr("map.none"));
        ImGui::End();
        return;
    }
    const data::MapDef& def = *m_map.def;
    // Сверху — верхний слой, как в редакторах графики.
    for (int layer = static_cast<int>(def.layers.size()) - 1; layer >= 0; --layer) {
        ImGui::PushID(layer);
        bool visible = !m_layerHidden[static_cast<std::size_t>(layer)];
        if (ImGui::Checkbox("##visible", &visible)) {
            m_layerHidden[static_cast<std::size_t>(layer)] = !visible;
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("%s", tr("layers.visibility"));
        }
        ImGui::SameLine();
        if (ImGui::Selectable(def.layers[static_cast<std::size_t>(layer)].name.c_str(), m_layer == layer)) {
            m_layer = layer;
        }
        ImGui::PopID();
    }
    ImGui::Separator();
    if (ImGui::Selectable(tr("layers.regions"), m_layer == kRegionsLayer)) {
        m_layer = kRegionsLayer;
    }
    if (ImGui::Selectable(tr("layers.events"), m_layer == kEventsLayer)) {
        m_layer = kEventsLayer;
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("%s", tr("layers.eventsHint"));
    }
    ImGui::Separator();

    if (ImGui::Button(tr("layers.add"))) {
        const int count = static_cast<int>(def.layers.size());
        editMap(tr("history.addLayer"), [&](JsonDocument& document) {
            addMapLayer(document, uniqueLayerName(document, tr("layers.defaultName")));
        });
        m_layer = count;
    }
    if (m_layer >= 0) {
        ImGui::SameLine();
        ImGui::BeginDisabled(def.layers.size() <= 1);
        if (ImGui::Button(tr("layers.remove"))) {
            const int layer = m_layer;
            editMap(tr("history.removeLayer"), [&](JsonDocument& document) { removeMapLayer(document, layer); });
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::ArrowButton("##up", ImGuiDir_Up) && m_layer + 1 < static_cast<int>(def.layers.size())) {
            const int layer = m_layer;
            editMap(tr("history.moveLayer"), [&](JsonDocument& document) { moveMapLayer(document, layer, 1); });
            m_layer = layer + 1;
        }
        ImGui::SameLine();
        if (ImGui::ArrowButton("##down", ImGuiDir_Down) && m_layer > 0) {
            const int layer = m_layer;
            editMap(tr("history.moveLayer"), [&](JsonDocument& document) { moveMapLayer(document, layer, -1); });
            m_layer = layer - 1;
        }
        // def — разбор карты на начало кадра: слой, только что добавленный кнопкой выше, в нём появится
        // со следующего кадра (раньше здесь было чтение за концом списка слоёв).
        std::string name;
        ImGui::SetNextItemWidth(-ImGui::GetFontSize() * 5.0f);
        if (m_layer < static_cast<int>(def.layers.size()) &&
            textField(tr("layers.name"), def.layers[static_cast<std::size_t>(m_layer)].name, name) && !name.empty()) {
            const int layer = m_layer;
            editMap(tr("history.renameLayer"), [&](JsonDocument& document) {
                document["layers"][static_cast<std::size_t>(layer)]["name"] = name;
            });
        }
    }
    ImGui::End();
}

} // namespace rccfrg::editor
