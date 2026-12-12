// Окно «Событие» (решение 1 плана M5b; отдельное окно — решение 7 плана M10): событие карты, открытое двойным
// щелчком по карте, команды общего события (из раздела «Общие события» базы данных) или боевые события группы.
// Страницы — вкладками; у страницы — условия, графика, триггер и приоритет, движение и список команд. Каждая
// правка — шаг истории.

#include "db_widgets.hpp"
#include "editor_app.hpp"
#include "tile_images.hpp"

#include <rccfrg/anim/sprite_sheet.hpp>
#include <rccfrg/core/file.hpp>
#include <rccfrg/core/log.hpp>
#include <rccfrg/editor/terms.hpp>

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <filesystem>
#include <system_error>
#include <utility>

namespace rccfrg::editor {

namespace {

constexpr const char* kTriggers[] = {"action", "touch", "event-touch", "autorun", "parallel"};
constexpr const char* kPriorities[] = {"below", "same", "above"};
constexpr const char* kDirections[] = {"down", "left", "right", "up"};
constexpr const char* kMovementTypes[] = {"fixed", "random", "toward-player", "away-from-player", "route"};
constexpr const char* kCommonTriggers[] = {"none", "autorun", "parallel"};
constexpr std::string_view kCommonKeyOrder[] = {"format", "version", "id", "name", "trigger", "switch", "commands"};
constexpr std::string_view kMovementKeyOrder[] = {"type", "speed", "frequency", "route", "repeat", "skip"};
constexpr std::string_view kGraphicKeyOrder[] = {"sheet", "direction", "tile"};

// Выбор строкового значения из списка с надписями по терминам prefix + значение.
bool termCombo(const char* label, const char* prefix, std::span<const char* const> values, std::string& value) {
    bool changed = false;
    const std::string current = std::string(prefix) + value;
    if (ImGui::BeginCombo(label, tr(current.c_str()))) {
        for (const char* candidate : values) {
            const std::string key = std::string(prefix) + candidate;
            if (ImGui::Selectable(tr(key.c_str()), value == candidate) && value != candidate) {
                value = candidate;
                changed = true;
            }
        }
        ImGui::EndCombo();
    }
    return changed;
}

// Тайл графики события ("tile": {"tilemap", "tileset", "at"} или {"tilemap", "anitile"}) как источник
// клетки — для выбора тайла тем же окном, что и в «Заменить тайл…». Нет тайла — пусто.
TileRef graphicTile(const JsonDocument& graphic) {
    TileRef ref;
    const JsonDocument tile = valueOr(graphic, "tile", JsonDocument::object());
    const std::string tilemap = tile.is_object() ? stringOr(tile, "tilemap") : std::string();
    if (tilemap.empty()) {
        return ref;
    }
    ref.slot.tilemap = tilemap;
    if (const int anitile = intOr(tile, "anitile", 0); anitile > 0) {
        ref.kind = data::CellKind::Anitile;
        ref.slot.id = anitile;
        return ref;
    }
    ref.kind = data::CellKind::Tile;
    ref.slot.id = intOr(tile, "tileset", 0);
    const JsonDocument at = valueOr(tile, "at", JsonDocument::array());
    if (at.is_array() && at.size() == 2 && at[0].is_number_integer() && at[1].is_number_integer()) {
        ref.column = at[0].get<int>();
        ref.row = at[1].get<int>();
    }
    return ref;
}

JsonDocument graphicTileJson(const TileRef& ref) {
    JsonDocument tile = JsonDocument::object();
    tile["tilemap"] = ref.slot.tilemap;
    if (ref.kind == data::CellKind::Anitile) {
        tile["anitile"] = ref.slot.id;
    } else {
        tile["tileset"] = ref.slot.id;
        tile["at"] = JsonDocument::array({ref.column, ref.row});
    }
    return JsonDocument::object({{"tile", std::move(tile)}});
}

// Тайл по умолчанию для графики «Тайл»: первая заполненная ячейка первого тайлсета тайлмапов карты, иначе
// первый анитайл; нет ни того, ни другого — пусто.
TileRef firstEventTile(EditorProject& project, std::span<const std::string> tilemaps) {
    for (const std::string& id : tilemaps) {
        const data::TilemapDef* tilemap = project.tilemaps().find(id);
        if (tilemap == nullptr) {
            continue;
        }
        for (const data::TilesetDef& tileset : tilemap->tilesets) {
            for (int row = 0; row < tileset.rows; ++row) {
                for (int column = 0; column < tileset.columns; ++column) {
                    if (tileset.cell(column, row) != nullptr) {
                        return TileRef{data::CellKind::Tile, {tilemap->id, tileset.id}, column, row};
                    }
                }
            }
        }
    }
    for (const std::string& id : tilemaps) {
        if (const data::TilemapDef* tilemap = project.tilemaps().find(id);
            tilemap != nullptr && !tilemap->anitiles.empty()) {
            return TileRef{data::CellKind::Anitile, {tilemap->id, tilemap->anitiles.front().id}, 0, 0};
        }
    }
    return {};
}

} // namespace

bool EditorApp::eventTarget(std::string& path, JsonPointer& root) {
    if (!m_project || m_event.empty()) {
        return false;
    }
    if (m_event.kind == EventTarget::Kind::Map) {
        if (m_event.mapId != m_map.id || m_map.path.empty()) {
            return false;
        }
        const JsonDocument* map = m_project->document(m_map.path);
        const int index = map != nullptr ? eventIndex(*map, m_event.id) : -1;
        if (index < 0) {
            return false;
        }
        path = m_map.path;
        root = eventPointer(index);
        const std::size_t pages = pageCount((*map)["events"][static_cast<std::size_t>(index)]);
        m_event.page = std::clamp(m_event.page, 0, std::max(0, static_cast<int>(pages) - 1));
        return true;
    }
    if (m_event.kind == EventTarget::Kind::Troop) {
        // Боевые события группы (M6b): запись группы в troops.json.
        path = sectionPath(DbSection::Troops);
        const JsonDocument* document = m_project->document(path);
        const int index = document != nullptr ? recordIndex(*document, DbSection::Troops, m_event.id) : -1;
        if (index < 0) {
            return false;
        }
        root = JsonPointer("/troops") / static_cast<std::size_t>(index);
        const JsonDocument* pages = fieldOf((*document)["troops"][static_cast<std::size_t>(index)], "pages");
        const std::size_t count = pages != nullptr && pages->is_array() ? pages->size() : 0;
        m_event.page = std::clamp(m_event.page, 0, std::max(0, static_cast<int>(count) - 1));
        return true;
    }
    path = commonEventPath(m_event.id);
    root = JsonPointer();
    const JsonDocument* document = m_project->document(path);
    return document != nullptr && document->is_object();
}

data::DataIssue EditorApp::eventError() {
    if (m_event.kind == EventTarget::Kind::Map) {
        return {m_map.error, m_map.errorField, m_map.path};
    }
    if (m_event.kind == EventTarget::Kind::Troop) {
        const std::string path = sectionPath(DbSection::Troops);
        const JsonDocument* document = m_project->document(path);
        return document != nullptr ? checkSection(DbSection::Troops, *document, path, &m_project->game().database)
                                   : data::DataIssue{};
    }
    if (m_event.kind != EventTarget::Kind::Common) {
        return {};
    }
    const std::string path = commonEventPath(m_event.id);
    const JsonDocument* document = m_project->document(path);
    if (document == nullptr) {
        return {};
    }
    const std::string text = data::writeJson(*document, data::JsonStyle::Expanded);
    const data::LoadResult<data::CommonEventDef> parsed = data::parseCommonEvent(
        {reinterpret_cast<const std::uint8_t*>(text.data()), text.size()}, path, &m_project->game().database);
    return parsed.ok() ? data::DataIssue{} : parsed.issue();
}

SummaryContext EditorApp::summaryContext() {
    SummaryContext context;
    context.term = [](std::string_view key) { return std::string(tr(std::string(key).c_str())); };
    context.text = [this](std::string_view value) { return m_project->text(value); };
    context.game = &m_project->game();
    context.mapName = [this](std::string_view id) { return mapDisplayName(std::string(id)); };
    return context;
}

CommandDefaults EditorApp::commandDefaults() {
    return editor::commandDefaults(m_project->game(), m_map.id.empty() ? m_project->game().project.startMap : m_map.id,
                                   [](std::string_view key) { return std::string(tr(std::string(key).c_str())); });
}

void EditorApp::drawEventPanel() {
    focusWindowFrames(m_focusEvent, "###event");
    defaultWindowRect(0.20f, 0.03f, 0.52f, 0.92f); // над картой, правее списка карт
    std::string path;
    JsonPointer root;
    m_listBattle = false;
    const bool open = eventTarget(path, root);
    std::string title = tr("panel.event");
    if (open && m_event.kind == EventTarget::Kind::Map) {
        title = trf("panel.eventNamed", std::to_string(m_event.id));
    } else if (open && m_event.kind == EventTarget::Kind::Troop) {
        title = trf("panel.troopNamed", std::to_string(m_event.id));
    } else if (open) {
        title = trf("panel.commonNamed", std::to_string(m_event.id));
    }
    if (!ImGui::Begin((title + "###event").c_str(), &m_showEvent)) {
        ImGui::End();
        return;
    }
    if (!open) {
        // Карта события ещё грузится в фоне (открытие проекта, --event): событие остаётся выбранным.
        const bool mapLoading =
            m_event.kind == EventTarget::Kind::Map && m_event.mapId == m_currentMap && m_map.id != m_currentMap;
        if (!m_event.empty() && !mapLoading) {
            m_event = {};
        }
        ImGui::TextDisabled("%s", tr("event.none"));
        ImGui::TextWrapped("%s", tr("event.hint"));
        ImGui::End();
        return;
    }
    const JsonDocument* document = m_project->document(path);
    const JsonDocument* event = document != nullptr ? resolve(*document, root) : nullptr;
    if (event == nullptr || !event->is_object()) {
        ImGui::End();
        return;
    }
    // Ошибка разбора: если она в этом событии — текст сверху, строка команды подсвечена.
    const data::DataIssue error = eventError();
    const std::string& errorPath = error.field;
    const std::string prefix = enginePath(root);
    const bool mine = !error.empty() && (prefix.empty() || errorPath.starts_with(prefix));
    if (mine) {
        ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(255, 120, 110, 255));
        ImGui::TextWrapped("%s", error.message.c_str());
        ImGui::PopStyleColor();
    }

    if (m_event.kind == EventTarget::Kind::Troop) {
        drawTroopEvents(path, root, *event, mine ? errorPath : std::string());
        ImGui::End();
        return;
    }
    if (m_event.kind == EventTarget::Kind::Common) {
        // Название, запуск и переключатель — в форме раздела «Общие события» базы данных (решение 3 плана M10).
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(stringOr(*event, "name").c_str());
        ImGui::SameLine();
        if (ImGui::SmallButton(tr("common.inDatabase"))) {
            openCommonEventRecord(m_event.id);
        }
        ImGui::Separator();
        drawCommandList(path, JsonPointer("/commands"), mine ? errorPath : std::string());
        ImGui::End();
        return;
    }

    drawMapEventHeader(*event, eventIndex(*document, m_event.id));
    drawPageTabs(*event, root);
    const JsonDocument* pages = fieldOf(*event, "pages");
    if (pages == nullptr || !pages->is_array() || pages->empty()) {
        ImGui::End();
        return;
    }
    const auto pageIndex = static_cast<std::size_t>(m_event.page);
    const JsonDocument& page = (*pages)[pageIndex];
    const JsonPointer pagePointer = root / "pages" / pageIndex;
    if (!m_options.newCommand.empty()) {
        // Проверки CI (M16a): форма новой команды в конце страницы, как из палитры.
        const std::string id = std::exchange(m_options.newCommand, {});
        const JsonDocument* commands = fieldOf(page, "commands");
        openCommandForm(path, pagePointer / "commands", commands != nullptr ? commands->size() : 0,
                        defaultCommand(id, commandDefaults()), true);
    }
    if (m_options.command > 0) {
        // Проверки CI (M16e): форма команды страницы с этим номером — как двойной щелчок по ней.
        const auto number = static_cast<std::size_t>(std::exchange(m_options.command, -1));
        const JsonDocument* commands = fieldOf(page, "commands");
        if (commands != nullptr && commands->is_array() && number <= commands->size()) {
            openCommandForm(path, pagePointer / "commands", number - 1, (*commands)[number - 1], false);
        }
    }

    // Широкая панель — настройки слева, команды справа; узкая — друг под другом.
    const float width = ImGui::GetContentRegionAvail().x;
    const bool wide = width >= ImGui::GetFontSize() * 46.0f;
    if (wide) {
        beginScrollArea("page", ImVec2(ImGui::GetFontSize() * 21.0f, 0), ImGuiChildFlags_ResizeX);
        drawPageSettings(page, pagePointer);
        endScrollArea();
        ImGui::SameLine();
        ImGui::BeginChild("commands", ImVec2(0, 0));
        drawCommandList(path, pagePointer / "commands", mine ? errorPath : std::string());
        ImGui::EndChild();
    } else {
        beginScrollArea("page", ImVec2(0, ImGui::GetContentRegionAvail().y * 0.45f), ImGuiChildFlags_ResizeY);
        drawPageSettings(page, pagePointer);
        endScrollArea();
        drawCommandList(path, pagePointer / "commands", mine ? errorPath : std::string());
    }
    ImGui::End();
}

void EditorApp::drawMapEventHeader(const JsonDocument& event, int index) {
    const JsonPointer pointer = eventPointer(index);
    const std::string label = trf("history.eventProperty", std::to_string(m_event.id));
    ImGui::PushItemWidth(ImGui::GetFontSize() * 12.0f);
    std::string name;
    if (textField(tr("event.name"), stringOr(event, "name"), name)) {
        editDocument(m_map.path, label,
                     [&](JsonDocument& map) { setOrdered(*resolve(map, pointer), "name", name, kEventKeyOrder); });
    }
    ImGui::PopItemWidth();
    ImGui::SameLine();
    ImGui::TextDisabled("ID %d", m_event.id);
    ImGui::PushItemWidth(ImGui::GetFontSize() * 6.0f);
    int value = 0;
    const int x = intOr(event, "x", 0);
    const int y = intOr(event, "y", 0);
    if (intField(tr("event.x"), x, value) && m_map.def) {
        moveMapEvent(m_event.id, std::clamp(value, 0, m_map.def->width - 1), y);
    }
    ImGui::SameLine();
    if (intField(tr("event.y"), y, value) && m_map.def) {
        moveMapEvent(m_event.id, x, std::clamp(value, 0, m_map.def->height - 1));
    }
    ImGui::PopItemWidth();
    ImGui::SameLine();
    if (ImGui::SmallButton(tr("event.playtestHere"))) {
        // Герой встаёт под событием (или рядом с ним — там, где событие не стоит на пути).
        const int below = m_map.def ? std::min(y + 1, m_map.def->height - 1) : y;
        startPlaytest(m_map.id, std::make_pair(x, below));
    }
}

void EditorApp::drawCommonEventHeader(int id, const JsonDocument& event) {
    const std::string path = commonEventPath(id);
    const std::string label = trf("history.commonProperty", std::to_string(id));
    ImGui::PushItemWidth(ImGui::GetFontSize() * 12.0f);
    std::string name;
    if (textField(tr("event.name"), stringOr(event, "name"), name)) {
        editDocument(path, label, [&](JsonDocument& document) { setOrdered(document, "name", name, kCommonKeyOrder); });
    }
    std::string trigger = stringOr(event, "trigger", "none");
    if (termCombo(tr("common.trigger"), "value.commonTrigger.", kCommonTriggers, trigger)) {
        editDocument(path, label, [&](JsonDocument& document) {
            setOrdered(document, "trigger", trigger, kCommonKeyOrder);
            if (trigger != "none" && !document.contains("switch")) {
                setOrdered(document, "switch", 1, kCommonKeyOrder);
            }
        });
    }
    const JsonDocument* sw = fieldOf(event, "switch");
    bool hasSwitch = sw != nullptr;
    if (ImGui::Checkbox(tr("common.switch"), &hasSwitch)) {
        editDocument(path, label, [&](JsonDocument& document) {
            if (hasSwitch) {
                setOrdered(document, "switch", 1, kCommonKeyOrder);
            } else {
                document.erase("switch");
            }
        });
    }
    if (sw != nullptr) {
        ImGui::SameLine();
        JsonDocument value = *sw;
        if (switchCombo("##switch", value)) {
            editDocument(path, label,
                         [&](JsonDocument& document) { setOrdered(document, "switch", value, kCommonKeyOrder); });
        }
    }
    ImGui::PopItemWidth();
    ImGui::TextDisabled("%s", tr(trigger == "none" ? "common.hintNone" : "common.hintSwitch"));
}

void EditorApp::drawPageTabs(const JsonDocument& event, const JsonPointer& eventPointer) {
    const std::size_t pages = pageCount(event);
    const std::string label = trf("history.eventPages", std::to_string(m_event.id));
    if (ImGui::BeginTabBar("pages", ImGuiTabBarFlags_FittingPolicyScroll)) {
        for (std::size_t i = 0; i < pages; ++i) {
            const std::string name = std::to_string(i + 1) + "###page" + std::to_string(i);
            const ImGuiTabItemFlags flags = static_cast<int>(i) == m_event.page && m_selectPage
                                                ? ImGuiTabItemFlags_SetSelected
                                                : ImGuiTabItemFlags_None;
            if (ImGui::BeginTabItem(name.c_str(), nullptr, flags)) {
                if (m_event.page != static_cast<int>(i) && !m_selectPage) {
                    m_event.page = static_cast<int>(i);
                    m_commandSelection = {};
                    m_commandCursor = -1;
                }
                ImGui::EndTabItem();
            }
        }
        ImGui::EndTabBar();
    }
    m_selectPage = false;
    const auto page = static_cast<std::size_t>(m_event.page);
    const auto edit = [&](auto&& change) {
        editDocument(m_map.path, label, [&](JsonDocument& map) { change(*resolve(map, eventPointer)); });
    };
    if (ImGui::SmallButton(tr("page.new"))) {
        edit([&](JsonDocument& target) { insertPage(target, page + 1, newEventPage()); });
        m_event.page = static_cast<int>(page) + 1;
        m_selectPage = true;
    }
    ImGui::SameLine();
    if (ImGui::SmallButton(tr("page.copy"))) {
        const JsonDocument copy = event["pages"][page];
        edit([&](JsonDocument& target) { insertPage(target, page + 1, copy); });
        m_event.page = static_cast<int>(page) + 1;
        m_selectPage = true;
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(pages <= 1);
    if (ImGui::SmallButton(tr("page.delete"))) {
        edit([&](JsonDocument& target) { removePage(target, page); });
        m_event.page = std::max(0, static_cast<int>(page) - 1);
        m_selectPage = true;
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(page == 0);
    if (ImGui::ArrowButton("##pageLeft", ImGuiDir_Left)) {
        edit([&](JsonDocument& target) { movePage(target, page, -1); });
        m_event.page = static_cast<int>(page) - 1;
        m_selectPage = true;
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(page + 1 >= pages);
    if (ImGui::ArrowButton("##pageRight", ImGuiDir_Right)) {
        edit([&](JsonDocument& target) { movePage(target, page, 1); });
        m_event.page = static_cast<int>(page) + 1;
        m_selectPage = true;
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::TextDisabled("%s", tr("page.hint"));
}

void EditorApp::drawPageSettings(const JsonDocument& page, const JsonPointer& pagePointer) {
    const std::string label = trf("history.pageProperty", std::to_string(m_event.id));
    const auto edit = [&](auto&& change) {
        editDocument(m_map.path, label, [&](JsonDocument& map) { change(*resolve(map, pagePointer)); });
    };

    if (ImGui::CollapsingHeader(tr("page.conditions"), ImGuiTreeNodeFlags_DefaultOpen)) {
        JsonDocument conditions = valueOr(page, "conditions", JsonDocument::object());
        if (drawConditionEditor(conditions, true)) {
            edit([&](JsonDocument& target) {
                if (conditions.empty()) {
                    target.erase("conditions");
                } else {
                    setOrdered(target, "conditions", conditions, kPageKeyOrder);
                }
            });
        }
    }
    if (ImGui::CollapsingHeader(tr("page.graphic"), ImGuiTreeNodeFlags_DefaultOpen)) {
        drawPageGraphic(page, pagePointer);
    }
    if (ImGui::CollapsingHeader(tr("page.options"), ImGuiTreeNodeFlags_DefaultOpen)) {
        ImGui::PushItemWidth(ImGui::GetFontSize() * 12.0f);
        std::string trigger = stringOr(page, "trigger", "action");
        if (termCombo(tr("page.trigger"), "value.trigger.", kTriggers, trigger)) {
            edit([&](JsonDocument& target) {
                if (trigger == "action") {
                    target.erase("trigger");
                } else {
                    setOrdered(target, "trigger", trigger, kPageKeyOrder);
                }
            });
        }
        std::string priority = stringOr(page, "priority", "same");
        if (termCombo(tr("page.priority"), "value.priority.", kPriorities, priority)) {
            edit([&](JsonDocument& target) {
                if (priority == "same") {
                    target.erase("priority");
                } else {
                    setOrdered(target, "priority", priority, kPageKeyOrder);
                }
            });
        }
        ImGui::PopItemWidth();
        const auto flag = [&](const char* text, const char* key) {
            bool value = boolOr(page, key, false);
            if (ImGui::Checkbox(text, &value)) {
                edit([&](JsonDocument& target) {
                    if (value) {
                        setOrdered(target, key, true, kPageKeyOrder);
                    } else {
                        target.erase(key);
                    }
                });
            }
        };
        flag(tr("page.through"), "through");
        ImGui::SameLine();
        flag(tr("page.directionFix"), "directionFix");
        // Постоянный эффект частиц страницы (M13a): идёт, пока страница действует. Частицы выключены (M14b) — серое.
        bool off = beginFeatureBlock("particles");
        int particles = intOr(page, "particles", 0);
        const std::string current =
            particles == 0 ? std::string(tr("page.noParticles")) : recordName(Record::Particle, particles);
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 12.0f);
        if (ImGui::BeginCombo(tr("page.particles"), current.c_str())) {
            if (ImGui::Selectable(tr("page.noParticles"), particles == 0) && particles != 0) {
                edit([&](JsonDocument& target) { target.erase("particles"); });
            }
            for (const data::ParticleEffectDef& effect : m_project->game().database.particles) {
                ImGui::PushID(effect.id);
                if (ImGui::Selectable(recordName(Record::Particle, effect.id).c_str(), effect.id == particles) &&
                    effect.id != particles) {
                    edit([&](JsonDocument& target) { setOrdered(target, "particles", effect.id, kPageKeyOrder); });
                }
                ImGui::PopID();
            }
            ImGui::EndCombo();
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("%s", tr("page.particlesHint"));
        }
        endFeatureBlock(off);
        off = beginFeatureBlock("lighting"); // тень и свет страницы — возможность «Свет и тени» (M14b)
        // Тень и свет страницы (M13d). Тень по умолчанию — у персонажа (графика — лист), у тайла и пустого события
        // её нет; совпадает с умолчанием — поля в файле нет.
        const JsonDocument graphic = valueOr(page, "graphic", JsonDocument::object());
        const bool shadowByDefault = graphic.is_object() && !stringOr(graphic, "sheet").empty();
        bool shadow = boolOr(page, "shadow", shadowByDefault);
        if (ImGui::Checkbox(tr("page.shadow"), &shadow)) {
            edit([&](JsonDocument& target) {
                if (shadow == shadowByDefault) {
                    target.erase("shadow");
                } else {
                    setOrdered(target, "shadow", shadow, kPageKeyOrder);
                }
            });
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("%s", tr("page.shadowHint"));
        }
        std::optional<data::LightSource> light;
        if (const auto found = page.find("light"); found != page.end() && found->is_object()) {
            light = reflectedObject<data::LightSource>(*found);
        }
        ImGui::PushItemWidth(ImGui::GetFontSize() * 12.0f);
        if (lightFields(light, "light.pageHint")) {
            edit([&](JsonDocument& target) {
                if (light) {
                    setOrdered(target, "light", reflectedDocument(*light), kPageKeyOrder);
                } else {
                    target.erase("light");
                }
            });
        }
        ImGui::PopItemWidth();
        endFeatureBlock(off);
        // Материал персонажа (M13e): шейдер плагина вида «материал» и его параметры; «нет» — поля в файле нет.
        off = beginFeatureBlock("pluginShaders");
        const JsonDocument material = valueOr(page, "material", JsonDocument::object());
        std::string shader = material.is_object() ? stringOr(material, "shader") : std::string();
        ImGui::PushItemWidth(ImGui::GetFontSize() * 12.0f);
        if (shaderCombo(tr("page.material"), data::PluginShaderKind::Material, shader, true)) {
            edit([&](JsonDocument& target) {
                if (shader.empty()) {
                    target.erase("material");
                } else {
                    JsonDocument value = JsonDocument::object();
                    value["shader"] = shader; // параметры другого шейдера ему не подходят
                    setOrdered(target, "material", std::move(value), kPageKeyOrder);
                }
            });
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("%s", tr("page.materialHint"));
        }
        if (const data::PluginShaderDef* def = shader.empty() ? nullptr : projectShader(shader)) {
            ImGui::Indent();
            JsonDocument params = valueOr(material, "params", JsonDocument::object());
            if (drawShaderParams(*def, params)) {
                edit([&](JsonDocument& target) {
                    JsonDocument value = JsonDocument::object();
                    value["shader"] = shader;
                    if (!params.empty()) {
                        value["params"] = params;
                    }
                    setOrdered(target, "material", std::move(value), kPageKeyOrder);
                });
            }
            ImGui::Unindent();
        }
        ImGui::PopItemWidth();
        endFeatureBlock(off);
        // Источник звука страницы (M15b): звук по кругу, громче у события и со стороны события. Позиционный звук
        // выключен (окно «Технологии») — серое.
        off = beginFeatureBlock("positionalSound");
        std::optional<data::SoundSource> sound;
        if (const auto found = page.find("sound"); found != page.end() && found->is_object()) {
            sound = reflectedObject<data::SoundSource>(*found);
        }
        ImGui::PushItemWidth(ImGui::GetFontSize() * 12.0f);
        if (soundSourceFields(sound)) {
            edit([&](JsonDocument& target) {
                if (sound) {
                    setOrdered(target, "sound", reflectedDocument(*sound), kPageKeyOrder);
                } else {
                    target.erase("sound");
                }
            });
        }
        ImGui::PopItemWidth();
        endFeatureBlock(off);
    }
    if (ImGui::CollapsingHeader(tr("page.movement"), ImGuiTreeNodeFlags_DefaultOpen)) {
        drawPageMovement(page, pagePointer);
    }
}

void EditorApp::drawPageGraphic(const JsonDocument& page, const JsonPointer& pagePointer) {
    const std::string label = trf("history.pageProperty", std::to_string(m_event.id));
    const JsonDocument graphic = valueOr(page, "graphic", JsonDocument::object());
    const std::string sheet = stringOr(graphic, "sheet");
    const TileRef tile = graphicTile(graphic);
    const auto setGraphic = [&](JsonDocument value) {
        editDocument(m_map.path, label, [&](JsonDocument& map) {
            JsonDocument& target = *resolve(map, pagePointer);
            if (value.empty()) {
                target.erase("graphic");
            } else {
                setOrdered(target, "graphic", value, kPageKeyOrder);
            }
        });
    };
    int kind = !sheet.empty() ? 1 : graphic.contains("tile") ? 2 : 0;
    const int before = kind;
    ImGui::RadioButton(tr("graphic.none"), &kind, 0);
    ImGui::SameLine();
    ImGui::RadioButton(tr("graphic.sheet"), &kind, 1);
    ImGui::SameLine();
    // Тайл события — из тайлмапов карты (ячейка тайлсета или анитайл).
    const TileRef firstTile = m_map.def ? firstEventTile(*m_project, m_map.def->tilemaps) : TileRef{};
    ImGui::BeginDisabled(kind != 2 && firstTile.kind == data::CellKind::Empty);
    ImGui::RadioButton(tr("graphic.tile"), &kind, 2);
    ImGui::EndDisabled();
    if (kind != 2 && firstTile.kind == data::CellKind::Empty &&
        ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        ImGui::SetTooltip("%s", tr("graphic.noTiles"));
    }
    if (!m_sheetsScanned) {
        m_sheetsScanned = true;
        m_sheetNames.clear();
        std::error_code ec;
        const std::filesystem::path dir = core::fsPath(m_project->paths().resolve("assets/characters"));
        for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
            const std::string file = core::utf8Path(entry.path().filename());
            if (file.ends_with(".meta.json")) {
                m_sheetNames.push_back(file.substr(0, file.size() - std::string_view(".meta.json").size()));
            }
        }
        std::sort(m_sheetNames.begin(), m_sheetNames.end());
    }
    if (kind != before) {
        if (kind == 0) {
            setGraphic(JsonDocument::object());
        } else if (kind == 1) {
            JsonDocument value = JsonDocument::object();
            // По умолчанию — житель (если такой лист есть), иначе первый по алфавиту.
            const bool villager = std::find(m_sheetNames.begin(), m_sheetNames.end(), "villager") != m_sheetNames.end();
            value["sheet"] = villager               ? std::string("villager")
                             : m_sheetNames.empty() ? std::string("hero")
                                                    : m_sheetNames.front();
            value["direction"] = "down";
            setGraphic(value);
        } else {
            setGraphic(graphicTileJson(firstTile));
        }
        return;
    }
    ImGui::PushItemWidth(ImGui::GetFontSize() * 10.0f);
    if (kind == 1) {
        if (ImGui::BeginCombo(tr("graphic.sheetName"), sheet.c_str())) {
            for (const std::string& name : m_sheetNames) {
                if (ImGui::Selectable(name.c_str(), name == sheet) && name != sheet) {
                    JsonDocument value = graphic;
                    setOrdered(value, "sheet", name, kGraphicKeyOrder);
                    setGraphic(value);
                }
            }
            ImGui::EndCombo();
        }
        std::string direction = stringOr(graphic, "direction", "down");
        if (termCombo(tr("graphic.direction"), "value.direction.", kDirections, direction)) {
            JsonDocument value = graphic;
            setOrdered(value, "direction", direction, kGraphicKeyOrder);
            setGraphic(value);
        }
        // Кадр листа в выбранном направлении.
        bool loading = false;
        data::LoadResult<const gameplay::CharacterSheet*> loaded = sheetFor(sheet, &loading);
        if (loading) {
            drawLoadingFrame(ImVec2(64.0f, 64.0f));
        } else if (loaded) {
            const gameplay::CharacterSheet& character = **loaded.value;
            const data::Direction dir = direction == "left"    ? data::Direction::Left
                                        : direction == "right" ? data::Direction::Right
                                        : direction == "up"    ? data::Direction::Up
                                                               : data::Direction::Down;
            const anim::FrameRect frame = anim::characterFrame(character.def, dir, 0);
            const auto w = static_cast<float>(character.texture().width);
            const auto h = static_cast<float>(character.texture().height);
            const float scale =
                std::max(1.0f, std::floor(64.0f / static_cast<float>(std::max(frame.width, frame.height)) + 0.5f));
            ImGui::Image(
                ImTextureRef(static_cast<ImTextureID>(ImGuiRenderer::textureId(character.texture()))),
                ImVec2(static_cast<float>(frame.width) * scale, static_cast<float>(frame.height) * scale),
                ImVec2(static_cast<float>(frame.x) / w, static_cast<float>(frame.y) / h),
                ImVec2(static_cast<float>(frame.x + frame.width) / w, static_cast<float>(frame.y + frame.height) / h));
        } else {
            ImGui::TextColored(ImVec4(1.0f, 0.5f, 0.45f, 1.0f), "%s", loaded.error.c_str());
        }
    } else if (kind == 2) {
        TileRef value = tile;
        if (tileRefPicker("tile", value, false, true)) {
            setGraphic(value.kind == data::CellKind::Empty ? JsonDocument::object() : graphicTileJson(value));
        }
    }
    ImGui::PopItemWidth();
}

void EditorApp::drawPageMovement(const JsonDocument& page, const JsonPointer& pagePointer) {
    const std::string label = trf("history.pageProperty", std::to_string(m_event.id));
    const JsonDocument movement = valueOr(page, "movement", JsonDocument::object());
    const auto setMovement = [&](JsonDocument value) {
        editDocument(m_map.path, label, [&](JsonDocument& map) {
            JsonDocument& target = *resolve(map, pagePointer);
            const bool plain = stringOr(value, "type", "fixed") == "fixed" && intOr(value, "speed", 3) == 3 &&
                               intOr(value, "frequency", 3) == 3;
            if (plain) {
                target.erase("movement");
            } else {
                setOrdered(target, "movement", value, kPageKeyOrder);
            }
        });
    };
    ImGui::PushItemWidth(ImGui::GetFontSize() * 12.0f);
    std::string type = stringOr(movement, "type", "fixed");
    if (termCombo(tr("movement.type"), "value.movement.", kMovementTypes, type)) {
        JsonDocument value = movement;
        setOrdered(value, "type", type, kMovementKeyOrder);
        if (type == "route" && !value.contains("route")) {
            setOrdered(value, "route", JsonDocument::array({JsonDocument::object({{"move", "random"}})}),
                       kMovementKeyOrder);
        } else if (type != "route") {
            value.erase("route");
            value.erase("repeat");
            value.erase("skip");
        }
        setMovement(value);
    }
    const auto level = [&](const char* text, const char* key, int count, const char* prefix) {
        const int current = intOr(movement, key, 3);
        const std::string currentKey = std::string(prefix) + std::to_string(current);
        if (ImGui::BeginCombo(text, tr(currentKey.c_str()))) {
            for (int i = 1; i <= count; ++i) {
                const std::string itemKey = std::string(prefix) + std::to_string(i);
                if (ImGui::Selectable(tr(itemKey.c_str()), i == current) && i != current) {
                    JsonDocument value = movement;
                    setOrdered(value, key, i, kMovementKeyOrder);
                    setMovement(value);
                }
            }
            ImGui::EndCombo();
        }
    };
    level(tr("movement.speed"), "speed", 6, "value.speed.");
    level(tr("movement.frequency"), "frequency", 5, "value.frequency.");
    ImGui::PopItemWidth();
    if (type == "route") {
        const JsonDocument* route = fieldOf(movement, "route");
        const SummaryContext context = summaryContext();
        if (route != nullptr && route->is_array()) {
            for (std::size_t i = 0; i < route->size() && i < 4; ++i) {
                ImGui::BulletText("%s", routeStepSummary((*route)[i], context).c_str());
            }
            if (route->size() > 4) {
                ImGui::TextDisabled("%s", trf("movement.more", std::to_string(route->size() - 4)).c_str());
            }
        }
        ImGui::TextDisabled("%s%s", boolOr(movement, "repeat", true) ? tr("movement.repeats") : "",
                            boolOr(movement, "skip", true) ? tr("movement.skips") : "");
        if (ImGui::Button(tr("movement.editRoute"))) {
            m_routeForm.open = true;
            m_routeForm.path = m_map.path;
            m_routeForm.movement = pagePointer / "movement";
            m_routeForm.value = movement;
            if (!m_routeForm.value.contains("repeat")) {
                m_routeForm.value["repeat"] = true;
            }
            m_routeForm.step = -1;
        }
    }
}

} // namespace rccfrg::editor
