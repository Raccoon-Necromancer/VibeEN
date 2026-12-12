// Панели редактора карт: дерево карт, палитра тайлов, слои — в главном окне; свойства карты — отдельным окном
// (решение 6 плана M10).

#include "editor_app.hpp"
#include "tile_images.hpp"

#include <rccfrg/editor/map_documents.hpp>
#include <rccfrg/editor/terms.hpp>
#include <rccfrg/editor/tilemap_documents.hpp>

#include <imgui.h>
#include <imgui_internal.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <filesystem>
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
    // Тайлмапы и назначения слоёв — как у текущей карты (её нижнего слоя), иначе первый тайлмап проекта и его
    // первый тайлсет. Нижний слой заполнен ячейкой (0, 0) первого тайлсета, если она есть.
    std::vector<std::string> tilemaps;
    SlotLists slots;
    if (m_map.def && !m_map.def->layers.empty()) {
        tilemaps = m_map.def->tilemaps;
        slots = slotsOf(m_map.def->layers.front());
    } else if (const data::TilemapDatabase& all = m_project->tilemaps(); !all.tilemaps.empty()) {
        const data::TilemapDef& first = all.tilemaps.front();
        tilemaps.push_back(first.id);
        if (!first.tilesets.empty()) {
            slots.tilesets.push_back({first.id, first.tilesets.front().id});
        }
    }
    int fill = data::kNoTile;
    if (!slots.tilesets.empty()) {
        const TileRef corner{data::CellKind::Tile, slots.tilesets.front(), 0, 0};
        const data::TilemapDef* tilemap = m_project->tilemaps().find(corner.slot.tilemap);
        const data::TilesetDef* tileset = tilemap != nullptr ? tilemap->tileset(corner.slot.id) : nullptr;
        if (tileset != nullptr && tileset->cell(0, 0) != nullptr) {
            fill = data::tileCode(0, 0, 0);
        }
    }
    Transaction create(*m_project, trf("history.newMap", id), {std::string(kMapIndexPath), path});
    addMapEntry(*m_project->edit(kMapIndexPath), id, file, parent);
    const int number = static_cast<int>(mapIndex().maps.size());
    std::string error;
    if (!m_project->createDocument(
            path, newMapDocument(id, trf("maps.defaultName", std::to_string(number)), 20, 15, tilemaps, slots, fill),
            error)) {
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
    // Простые поля — инспектор по описанию editor::MapProperties (шаг M12e); размер, тайлмапы и группы встреч —
    // свои виджеты.
    const core::TypeInfo& props = core::typeInfo<MapProperties>();
    static const MapProperties kDefaults;
    // Имя — текст игры: показывается перевод строки "str:…", правка идёт в таблицу строк тем же шагом истории.
    const std::string nameValue = stringOr(*map, "name", m_map.id);
    if (const std::optional<core::Value> edited =
            inspectorField(*props.field("name"), core::Value{m_project->text(nameValue)})) {
        text = std::get<std::string>(*edited);
        Transaction rename(*m_project, trf("history.renameMap", m_map.id), {m_map.path, m_project->stringsPath()});
        if (JsonDocument* document = m_project->edit(m_map.path)) {
            (*document)["name"] = m_project->setText(nameValue, text);
        }
        rename.commit(m_history);
    }
    const auto inspect = [&](std::string_view field) {
        const core::FieldInfo& info = *props.field(field);
        std::optional<core::Value> edited = inspectorField(info, documentValue(*map, info, &kDefaults));
        if (edited) {
            editMap(tr("history.mapProperty"), [&](JsonDocument& document) {
                setDocumentValue(document, info.jsonKey(), info, *edited);
                // Шаги без групп: список групп — пустой массив, как раньше.
                if (document.contains("encounters") && !document["encounters"].contains("troops")) {
                    document["encounters"]["troops"] = JsonDocument::array();
                }
            });
        }
    };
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

    ImGui::SeparatorText(tr("props.tilemaps"));
    drawMapTilemaps(*map);

    ImGui::SeparatorText(tr("props.look"));
    // Необязательные поля (core::omitDefault): пусто — поле убирается из файла.
    inspect("music");
    drawMapAmbience(*map);
    // Акустика (M15c): эффект звука при входе на карту.
    bool off = beginFeatureBlock("soundEffects");
    drawMapAcoustics(*map);
    endFeatureBlock(off);
    // Поля выключенных возможностей (M14b) — серые, с кнопкой «Включить»: фон боя, погода, параллакс, свет, встречи.
    off = beginFeatureBlock("battle");
    inspect("battleBackground");
    endFeatureBlock(off);
    // Погода при входе на карту (M13b); команда «Погода» меняет её до перехода на другую карту.
    off = beginFeatureBlock("weather");
    if (data::WeatherSetting weather = mapWeather(*map); weatherFields(weather)) {
        editMap(tr("history.mapProperty"), [&](JsonDocument& document) { setMapWeather(document, weather); });
    }
    endFeatureBlock(off);
    // Зацикливание (M13c): "none" — поля нет в файле.
    const core::FieldInfo& loopField = *props.field("loop");
    if (const std::optional<core::Value> edited =
            inspectorField(loopField, core::Value{std::string(core::enumName(mapLoop(*map)))})) {
        const data::MapLoop loop =
            core::enumFromName<data::MapLoop>(std::get<std::string>(*edited)).value_or(data::MapLoop::None);
        editMap(tr("history.mapProperty"), [&](JsonDocument& document) { setMapLoop(document, loop); });
    }

    ImGui::SeparatorText(tr("props.parallax"));
    off = beginFeatureBlock("parallax");
    drawMapParallax(*map);
    endFeatureBlock(off);

    ImGui::SeparatorText(tr("props.lighting"));
    off = beginFeatureBlock("lighting");
    drawMapLighting(*map);
    endFeatureBlock(off);

    ImGui::SeparatorText(tr("props.encounters"));
    const bool encountersOff = beginFeatureBlock("encounters");
    const JsonDocument* encounters = map->contains("encounters") ? &(*map)["encounters"] : nullptr;
    inspect("encounterSteps");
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
    endFeatureBlock(encountersOff);
    ImGui::PopItemWidth();
    ImGui::End();
}

// Освещение карты (M13d): режим; у помещения — окружение и сила теней (у улицы они — по кривой суток «Системы»).
// Ниже — подсказка: тень отбрасывают персонажи, события и тенетайлы (доработка M13d), а не слои.
void EditorApp::drawMapLighting(const JsonDocument& map) {
    data::MapLightingDef lighting = mapLighting(map);
    bool changed = false;
    for (const core::FieldInfo& field : core::typeInfo<data::MapLightingDef>().fields) {
        if (field.name != "mode" && lighting.mode != data::LightingMode::Indoor) {
            continue;
        }
        if (std::optional<core::Value> value = inspectorField(field, field.get(&lighting))) {
            changed = field.set(&lighting, *value).empty() || changed;
        }
    }
    if (changed) {
        editMap(tr("history.mapProperty"), [&](JsonDocument& document) { setMapLighting(document, lighting); });
    }
    if (lighting.mode == data::LightingMode::Outdoor) {
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextDisabled("%s", tr("props.lightingOutdoor"));
        ImGui::PopTextWrapPos();
    }
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextDisabled("%s", tr("props.lightingShadowtiles"));
    ImGui::PopTextWrapPos();
}

// Фон карты (M15a): флажок «Менять фон при входе» (поле "ambience" есть), дорожки — файл из assets/audio/ambience,
// громкость, высота, панорама, «Убрать дорожку»; «Добавить дорожку фона» — до 4, с первым звуком папки.
void EditorApp::drawMapAmbience(const JsonDocument& map) {
    std::optional<std::vector<data::SoundSetting>> tracks = mapAmbience(map);
    bool changed = false;
    bool on = tracks.has_value();
    if (ImGui::Checkbox(tr("props.ambienceOn"), &on)) {
        tracks = on ? std::optional<std::vector<data::SoundSetting>>(std::in_place) : std::nullopt;
        changed = true;
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("%s", tr("props.ambienceOnHint"));
    }
    if (tracks) {
        std::optional<std::size_t> remove;
        int value = 0;
        for (std::size_t i = 0; i < tracks->size(); ++i) {
            data::SoundSetting& track = (*tracks)[i];
            ImGui::PushID(static_cast<int>(i));
            ImGui::TextUnformatted(trf("props.ambienceTrack", static_cast<int>(i + 1)).c_str());
            changed |= audioCombo(tr("props.ambienceFile"), "assets/audio/ambience", track.file, false);
            if (intField(tr("field.volume"), track.volume, value, 10)) {
                track.volume = std::clamp(value, 0, 100);
                changed = true;
            }
            if (intField(tr("field.pitch"), track.pitch, value, 10)) {
                track.pitch = std::clamp(value, data::kMinSoundPitch, data::kMaxSoundPitch);
                changed = true;
            }
            if (intField(tr("field.pan"), track.pan, value, 10)) {
                track.pan = std::clamp(value, data::kMinSoundPan, data::kMaxSoundPan);
                changed = true;
            }
            if (ImGui::SmallButton(tr("props.removeAmbience"))) {
                remove = i;
            }
            ImGui::PopID();
        }
        if (remove) {
            tracks->erase(tracks->begin() + static_cast<std::ptrdiff_t>(*remove));
            changed = true;
        }
        ImGui::BeginDisabled(tracks->size() >= static_cast<std::size_t>(data::kAmbienceTracks));
        if (ImGui::Button(tr("props.addAmbience"))) {
            // Папка читается по нажатию; файлов нет — подсказка, как их добавить.
            const std::vector<std::string> files = assetFiles("assets/audio/ambience", true);
            if (files.empty()) {
                ImGui::OpenPopup("##noAmbience");
            } else {
                tracks->push_back({files.front(), 100, 100, 0});
                changed = true;
            }
        }
        ImGui::EndDisabled();
        if (ImGui::BeginPopup("##noAmbience")) {
            ImGui::TextUnformatted(tr("props.ambienceNoFiles"));
            ImGui::EndPopup();
        }
    }
    if (changed) {
        editMap(tr("history.mapProperty"), [&](JsonDocument& document) { setMapAmbience(document, tracks); });
    }
}

// Акустика карты (M15c): «Как в проекте» (поля нет), «Без эффектов» или пресет с долей и шинами (M15d, пункт 0).
void EditorApp::drawMapAcoustics(const JsonDocument& map) {
    const auto term = [](std::string_view key) { return std::string(tr(std::string(key).c_str())); };
    std::optional<data::AcousticsDef> acoustics = mapAcoustics(map);
    const data::AudioSystemDef& audio = m_project->game().database.system.audio;
    const auto presetName = [&](const std::string& id) {
        if (id.empty()) {
            return std::string(tr("value.effectNone"));
        }
        const data::EffectPresetDef* preset = audio.effectPreset(id);
        return preset != nullptr ? effectPresetName(*preset, term) : trf("fx.unknown", id);
    };
    const std::string projectDefault = audio.acoustics.active() ? presetName(audio.acoustics.preset) + " " +
                                                                      std::to_string(audio.acoustics.share) + " %"
                                                                : std::string(tr("value.effectNone"));
    const std::string shown = acoustics ? presetName(acoustics->preset) : trf("props.acousticsProject", projectDefault);
    bool changed = false;
    if (ImGui::BeginCombo(tr("props.acoustics"), shown.c_str())) {
        if (ImGui::Selectable(trf("props.acousticsProject", projectDefault).c_str(), !acoustics) && acoustics) {
            acoustics.reset();
            changed = true;
        }
        if (ImGui::Selectable(tr("value.effectNone"), acoustics && acoustics->preset.empty()) &&
            !(acoustics && acoustics->preset.empty())) {
            acoustics = data::AcousticsDef{"", 100};
            changed = true;
        }
        for (const data::EffectPresetDef& preset : audio.effectPresets()) {
            ImGui::PushID(preset.id.c_str());
            const bool current = acoustics && acoustics->preset == preset.id;
            if (ImGui::Selectable(effectPresetName(preset, term).c_str(), current) && !current) {
                // Доля и шины остаются прежними — меняется только пресет.
                data::AcousticsDef next = acoustics && !acoustics->preset.empty() ? *acoustics : data::AcousticsDef{};
                next.preset = preset.id;
                acoustics = next;
                changed = true;
            }
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("%s", tr("props.acousticsHint"));
    }
    if (acoustics && !acoustics->preset.empty()) {
        int share = acoustics->share;
        if (ImGui::SliderInt(tr("fx.share"), &share, 0, 100, "%d %%")) {
            acoustics->share = std::clamp(share, 0, 100);
            changed = true;
        }
        changed |= drawAcousticsBuses(*acoustics);
    } else if (!acoustics && audio.acoustics.active()) {
        // Как в проекте — его шины, только для просмотра (меняются в «Технологии → Звук»).
        data::AcousticsDef shownBuses = audio.acoustics;
        ImGui::BeginDisabled();
        drawAcousticsBuses(shownBuses);
        ImGui::EndDisabled();
    }
    if (changed) {
        editMap(tr("history.mapProperty"), [&](JsonDocument& document) { setMapAcoustics(document, acoustics); });
    }
}

// Слои параллакса карты (M13c): у каждого — узел с полями по описанию data::ParallaxLayer (картинка — список
// с миниатюрами из assets/parallax), «Убрать слой»; «Добавить слой» — до 4, с первой картинкой папки.
void EditorApp::drawMapParallax(const JsonDocument& map) {
    const JsonDocument* layers = map.contains("parallax") && map["parallax"].is_array() ? &map["parallax"] : nullptr;
    const std::size_t count = layers != nullptr ? layers->size() : 0;
    const core::TypeInfo& type = core::typeInfo<data::ParallaxLayer>();
    static const data::ParallaxLayer kDefaults;
    static const JsonDocument kEmpty = JsonDocument::object();
    std::optional<std::size_t> remove;
    for (std::size_t i = 0; i < count; ++i) {
        const JsonDocument& layer = (*layers)[i].is_object() ? (*layers)[i] : kEmpty;
        ImGui::PushID(static_cast<int>(i));
        const std::string image = stringOr(layer, "image");
        const std::string title = trf("props.parallaxLayer", static_cast<int>(i + 1)) + "  " +
                                  (image.empty() ? std::string() : std::filesystem::path(image).filename().string());
        if (ImGui::TreeNode("##layer", "%s", title.c_str())) {
            if (const std::optional<InspectorEdit> edit = drawInspector(type, layer, &kDefaults)) {
                JsonDocument changed = *layers;
                if (!changed[i].is_object()) {
                    changed[i] = JsonDocument::object();
                }
                if (setDocumentValue(changed[i], edit->path, *edit->field, edit->value)) {
                    orderLike(changed[i], type);
                    editMap(tr("history.mapProperty"),
                            [&](JsonDocument& document) { setMapParallax(document, std::move(changed)); });
                }
            }
            if (ImGui::SmallButton(tr("props.removeParallax"))) {
                remove = i;
            }
            ImGui::TreePop();
        }
        ImGui::PopID();
    }
    if (remove) {
        JsonDocument changed = *layers;
        changed.erase(*remove);
        editMap(tr("history.mapProperty"),
                [&](JsonDocument& document) { setMapParallax(document, std::move(changed)); });
    }
    ImGui::BeginDisabled(count >= data::kMaxParallaxLayers);
    if (ImGui::Button(tr("props.addParallax"))) {
        // Папка читается по нажатию, не каждый кадр; картинок нет — подсказка, как их добавить.
        const std::vector<std::string> images = assetFiles("assets/parallax", false, true);
        if (images.empty()) {
            ImGui::OpenPopup("##noParallaxImages");
        } else {
            JsonDocument changed = layers != nullptr ? *layers : JsonDocument::array();
            JsonDocument layer = JsonDocument::object();
            layer["image"] = images.front();
            changed.push_back(std::move(layer));
            editMap(tr("history.mapProperty"),
                    [&](JsonDocument& document) { setMapParallax(document, std::move(changed)); });
        }
    }
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        ImGui::SetTooltip("%s", trf("props.addParallaxHint", static_cast<int>(data::kMaxParallaxLayers)).c_str());
    }
    if (ImGui::BeginPopup("##noParallaxImages")) {
        ImGui::TextUnformatted(tr("props.parallaxNoImages"));
        ImGui::EndPopup();
    }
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
        // Новый слой получает назначения текущего (план M11).
        const data::TileLayerDef* current = m_map.layer(m_layer);
        const SlotLists slots = current != nullptr ? slotsOf(*current) : SlotLists{};
        editMap(tr("history.addLayer"), [&](JsonDocument& document) {
            addMapLayer(document, uniqueLayerName(document, tr("layers.defaultName")), slots);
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
        if (const data::TileLayerDef* layer = m_map.layer(m_layer)) {
            drawLayerSlots(*layer);
        }
    }
    ImGui::End();
}

// ---------------------------------------------------------------------------------------------
// Тайлмапы карты и назначения слоёв (M11a)

void EditorApp::drawMapTilemaps(const JsonDocument& map) {
    const std::vector<std::string> tilemaps = mapTilemaps(map);
    std::optional<std::size_t> remove;
    for (std::size_t i = 0; i < tilemaps.size(); ++i) {
        ImGui::PushID(static_cast<int>(i));
        const data::TilemapDef* tilemap = m_project->tilemaps().find(tilemaps[i]);
        const std::string label =
            tilemap != nullptr ? m_project->text(tilemap->name) + " (" + tilemaps[i] + ")" : tilemaps[i] + " (?)";
        if (ImGui::ArrowButton("##up", ImGuiDir_Up) && i > 0) {
            editMap(tr("history.mapTilemaps"),
                    [&](JsonDocument& document) { moveMapTilemap(document, static_cast<int>(i), -1); });
        }
        ImGui::SameLine();
        if (ImGui::ArrowButton("##down", ImGuiDir_Down) && i + 1 < tilemaps.size()) {
            editMap(tr("history.mapTilemaps"),
                    [&](JsonDocument& document) { moveMapTilemap(document, static_cast<int>(i), 1); });
        }
        ImGui::SameLine();
        if (ImGui::SmallButton(tr("props.removeTilemap"))) {
            remove = i;
        }
        ImGui::SameLine();
        if (ImGui::Selectable(label.c_str(), false)) {
            openTilemapper(tilemaps[i]);
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("%s", tr("props.tilemapHint"));
        }
        ImGui::PopID();
    }
    if (remove) {
        // Убрать тайлмап — со всем, что на карте от него (решение 4 плана M11): сначала вопрос, если что-то есть.
        const std::string& id = tilemaps[*remove];
        const int uses = mapTilemapUses(map, id);
        if (uses == 0) {
            editMap(tr("history.mapTilemaps"), [&](JsonDocument& document) { (void)removeMapTilemap(document, id); });
        } else {
            m_removeTilemap = {true, id, uses};
            ImGui::OpenPopup("###removetilemap");
        }
    }
    if (ImGui::BeginPopupModal((std::string(tr("props.removeTilemapTitle")) + "###removetilemap").c_str(), nullptr,
                               ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextWrapped(
            "%s", trf("props.removeTilemapAsk", m_removeTilemap.id, std::to_string(m_removeTilemap.uses)).c_str());
        if (ImGui::Button(tr("props.removeTilemapApply"))) {
            const std::string id = m_removeTilemap.id;
            editMap(tr("history.mapTilemaps"), [&](JsonDocument& document) { (void)removeMapTilemap(document, id); });
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button(tr("modal.cancel"))) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    // Добавить: тайлмапы проекта, которых у карты ещё нет.
    ImGui::BeginDisabled(tilemaps.size() >= static_cast<std::size_t>(data::kMaxMapTilemaps));
    if (ImGui::BeginCombo("##addTilemap", tr("props.addTilemap"))) {
        for (const data::TilemapDef& tilemap : m_project->tilemaps().tilemaps) {
            if (std::find(tilemaps.begin(), tilemaps.end(), tilemap.id) != tilemaps.end()) {
                continue;
            }
            const std::string label = m_project->text(tilemap.name) + " (" + tilemap.id + ")";
            if (ImGui::Selectable(label.c_str())) {
                editMap(tr("history.mapTilemaps"),
                        [&](JsonDocument& document) { addMapTilemap(document, tilemap.id); });
            }
        }
        ImGui::EndCombo();
    }
    ImGui::EndDisabled();
    ImGui::TextDisabled(
        "%s",
        trf("props.tilemapCount", std::to_string(tilemaps.size()), std::to_string(data::kMaxMapTilemaps)).c_str());
}

void EditorApp::drawLayerSlots(const data::TileLayerDef& layer) {
    const int currentLayer = m_layer;
    const auto section = [&](const char* key, data::CellKind kind) {
        const std::vector<data::LayerSlot>& slots = layer.slots(kind);
        ImGui::PushID(key);
        ImGui::SeparatorText(trf(key, std::to_string(slots.size()), std::to_string(data::maxLayerSlots(kind))).c_str());
        std::optional<int> remove;
        for (std::size_t i = 0; i < slots.size(); ++i) {
            ImGui::PushID(static_cast<int>(i));
            const TileRef ref{kind, slots[i], 0, 0};
            const float side = ImGui::GetFrameHeight();
            const ImVec2 at = ImGui::GetCursorScreenPos();
            ImGui::Dummy(ImVec2(side, side));
            drawTileRef(*ImGui::GetWindowDrawList(), ref, at, side); // у тайлсета — его ячейка (0, 0)
            ImGui::SameLine();
            if (ImGui::SmallButton("×")) {
                remove = static_cast<int>(i);
            }
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("%s", tr("layers.removeSlot"));
            }
            ImGui::SameLine();
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted((slotLabel(kind, slots[i]) + "  · " + slots[i].tilemap).c_str());
            ImGui::PopID();
        }
        if (remove) {
            const JsonDocument* document = m_project->document(m_map.path);
            const int uses = document != nullptr ? layerSlotUses(*document, currentLayer, kind, *remove) : 0;
            const int slot = *remove;
            if (uses == 0) {
                editMap(tr("history.layerSlots"),
                        [&](JsonDocument& target) { (void)removeLayerSlot(target, currentLayer, kind, slot); });
            } else {
                m_removeSlot = {true, kind, slot, uses}; // вопрос — вне ID раздела (ниже)
            }
        }
        // «+» — тайлсеты, автотайлы, анитайлы или тенетайлы тайлмапов карты, которых у слоя ещё нет.
        ImGui::BeginDisabled(slots.size() >= static_cast<std::size_t>(data::maxLayerSlots(kind)));
        if (ImGui::BeginCombo("##add", "+", ImGuiComboFlags_NoArrowButton)) {
            for (const std::string& tilemapId : m_map.def->tilemaps) {
                const data::TilemapDef* tilemap = m_project->tilemaps().find(tilemapId);
                if (tilemap == nullptr) {
                    continue;
                }
                ImGui::SeparatorText((m_project->text(tilemap->name) + " (" + tilemapId + ")").c_str());
                const auto option = [&](int id, const std::string& name) {
                    const data::LayerSlot slot{tilemapId, id};
                    if (std::find(slots.begin(), slots.end(), slot) != slots.end()) {
                        return;
                    }
                    ImGui::PushID(id);
                    if (ImGui::Selectable(name.c_str())) {
                        editMap(tr("history.layerSlots"),
                                [&](JsonDocument& target) { (void)addLayerSlot(target, currentLayer, kind, slot); });
                    }
                    ImGui::PopID();
                };
                ImGui::PushID(tilemapId.c_str());
                if (kind == data::CellKind::Tile) {
                    for (const data::TilesetDef& tileset : tilemap->tilesets) {
                        option(tileset.id, m_project->text(tileset.name));
                    }
                } else if (kind == data::CellKind::Autotile) {
                    for (const data::AutotileDef& autotile : tilemap->autotiles) {
                        option(autotile.id, m_project->text(autotile.name));
                    }
                } else if (kind == data::CellKind::Anitile) {
                    for (const data::AnitileDef& anitile : tilemap->anitiles) {
                        option(anitile.id, m_project->text(anitile.name));
                    }
                } else {
                    for (const data::ShadowtileDef& shadowtile : tilemap->shadowtiles) {
                        option(shadowtile.id, m_project->text(shadowtile.name));
                    }
                }
                ImGui::PopID();
            }
            ImGui::EndCombo();
        }
        ImGui::EndDisabled();
        ImGui::PopID();
    };
    section("layers.tilesets", data::CellKind::Tile);
    section("layers.autotiles", data::CellKind::Autotile);
    section("layers.anitiles", data::CellKind::Anitile);
    section("layers.shadowtiles", data::CellKind::Shadowtile);
    if (m_map.def->tilemaps.empty()) {
        ImGui::TextWrapped("%s", tr("layers.noTilemaps"));
    }
    if (m_removeSlot.open) {
        m_removeSlot.open = false;
        ImGui::OpenPopup("###removeslot");
    }
    if (ImGui::BeginPopupModal((std::string(tr("layers.removeSlotTitle")) + "###removeslot").c_str(), nullptr,
                               ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextWrapped("%s", trf("layers.removeSlotAsk", std::to_string(m_removeSlot.uses)).c_str());
        if (ImGui::Button(tr("layers.removeSlotApply"))) {
            const data::CellKind kind = m_removeSlot.kind;
            const int slot = m_removeSlot.slot;
            editMap(tr("history.layerSlots"),
                    [&](JsonDocument& target) { (void)removeLayerSlot(target, currentLayer, kind, slot); });
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button(tr("modal.cancel"))) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
}

std::string EditorApp::slotLabel(data::CellKind kind, const data::LayerSlot& slot) {
    const data::TilemapDef* tilemap = m_project->tilemaps().find(slot.tilemap);
    if (tilemap != nullptr) {
        if (kind == data::CellKind::Tile) {
            if (const data::TilesetDef* tileset = tilemap->tileset(slot.id)) {
                return m_project->text(tileset->name);
            }
        } else if (kind == data::CellKind::Autotile) {
            if (const data::AutotileDef* autotile = tilemap->autotile(slot.id)) {
                return m_project->text(autotile->name);
            }
        } else if (kind == data::CellKind::Shadowtile) {
            if (const data::ShadowtileDef* shadowtile = tilemap->shadowtile(slot.id)) {
                return m_project->text(shadowtile->name);
            }
        } else if (const data::AnitileDef* anitile = tilemap->anitile(slot.id)) {
            return m_project->text(anitile->name);
        }
    }
    return "#" + std::to_string(slot.id) + " (" + tr("tileref.missing") + ")";
}

} // namespace rccfrg::editor
