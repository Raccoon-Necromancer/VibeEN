// Плагины (план M6c, решения 4, 5, 9, 10): панель «Плагины» — плагины папки plugins/ (включённые —
// по порядку загрузки, затем выключенные), флажок включения, порядок перетаскиванием, версия, автор,
// уровень API, ошибки (манифест, совместимость, зависимости, порядок — «Исправить порядок»); справа —
// описание, разрешения, зависимости, команды и форма параметров. «Новый плагин…» — папка из шаблона
// редактора. Правки списка и параметров — в game.rccfrg, шагами истории. Плагины редактора (вид
// "editor") — отдельной группой: их состояние, пункты и «Собрать» — editor_plugins_ui.cpp (M6f). Форма
// команды плагина в событиях — по
// описанию аргументов в манифесте.

#include "db_widgets.hpp"
#include "editor_app.hpp"
#include "terms.hpp"

#include <rccfrg/core/file.hpp>
#include <rccfrg/core/log.hpp>
#include <rccfrg/core/version.hpp>
#include <rccfrg/data/window_skin.hpp>
#include <rccfrg/editor/plugin_build.hpp>
#include <rccfrg/editor/plugin_documents.hpp>
#include <rccfrg/script/plugin_api.hpp>

#include <SDL3/SDL_misc.h>
#include <imgui.h>
#include <imgui_internal.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <filesystem>
#include <fstream>

namespace rccfrg::editor {

namespace {

const ImVec4 kErrorColor(1.0f, 0.51f, 0.45f, 1.0f);
const ImVec4 kOkColor(0.55f, 0.9f, 0.65f, 1.0f);
constexpr const char* kDragPayload = "RCCFRG_PLUGIN";

std::string manifestPath(const std::string& id) {
    return "plugins/" + id + "/plugin.json";
}

Record recordOf(data::PluginRecord record) {
    switch (record) {
    case data::PluginRecord::Actor:
        return Record::Actor;
    case data::PluginRecord::Item:
        return Record::Item;
    case data::PluginRecord::Weapon:
        return Record::Weapon;
    case data::PluginRecord::Armor:
        return Record::Armor;
    case data::PluginRecord::Accessory:
        return Record::Accessory;
    case data::PluginRecord::Skill:
        return Record::Skill;
    case data::PluginRecord::State:
        return Record::State;
    case data::PluginRecord::Enemy:
        return Record::Enemy;
    case data::PluginRecord::Troop:
        return Record::Troop;
    case data::PluginRecord::CommonEvent:
        return Record::CommonEvent;
    }
    return Record::Actor;
}

std::string colorText(const data::Rgba8& c) {
    char text[16];
    std::snprintf(text, sizeof(text), "#%02x%02x%02x%02x", c.r, c.g, c.b, c.a);
    return text;
}

} // namespace

// ---------------------------------------------------------------------------------------------
// Манифесты: с диска, заново, когда файл изменился (его правят во внешнем редакторе кода)

const data::PluginDef* EditorApp::pluginManifest(const std::string& id, std::string* error) {
    const std::string path = manifestPath(id);
    const std::filesystem::path full(m_project->paths().resolve(path));
    std::error_code ec;
    const auto time = std::filesystem::last_write_time(full, ec);
    const long long stamp = ec ? -1 : static_cast<long long>(time.time_since_epoch().count());
    PluginManifestCache& cache = m_pluginManifests[id];
    if (!cache.loaded || cache.stamp != stamp) {
        const bool reloaded = cache.loaded;
        cache = {};
        cache.loaded = true;
        cache.stamp = stamp;
        if (ec) {
            cache.error = path + ": файла нет";
        } else if (const auto bytes = core::readFile(full.string()); !bytes) {
            cache.error = path + ": не удалось прочитать файл";
        } else if (auto parsed = data::parsePlugin(*bytes, path); !parsed) {
            cache.error = parsed.error;
        } else if (parsed.value->id != id) {
            cache.error = path + ": поле «id»: \"" + parsed.value->id + "\", а папка — \"" + id + "\"";
        } else {
            cache.def = std::make_shared<const data::PluginDef>(std::move(*parsed.value));
        }
        if (reloaded) {
            // Манифест изменился на диске: проверка проекта и палитра — по новому.
            m_project->forgetClean("plugins/");
            m_project->refresh();
        }
    }
    if (error != nullptr) {
        *error = cache.error;
    }
    return cache.def.get();
}

std::pair<const data::PluginDef*, const data::PluginCommandDef*> EditorApp::pluginCommandOf(const JsonDocument& command) {
    if (stringOr(command, "cmd") != "plugin") {
        return {nullptr, nullptr};
    }
    const std::string id = stringOr(command, "id");
    const data::PluginDef* plugin = m_project->game().plugin(data::pluginOfCommand(id));
    const data::PluginCommandDef* def = plugin != nullptr ? plugin->command(id) : nullptr;
    return {def != nullptr ? plugin : nullptr, def};
}

void EditorApp::writePlugins(const std::vector<PluginEntry>& entries, const std::string& label) {
    editDocument(m_project->projectFileName(), label,
                 [&](JsonDocument& project) { writePluginEntries(project, entries); });
}

// ---------------------------------------------------------------------------------------------
// Поле параметра или аргумента команды — теми же виджетами, что формы команд и БД

bool EditorApp::drawPluginField(const data::PluginField& field, JsonDocument& value) {
    const std::string label = field.title();
    bool changed = false;
    ImGui::PushID(field.id.c_str());
    switch (field.type) {
    case data::PluginValueType::Int: {
        int number = value.is_number_integer() ? value.get<int>() : field.defaultValue.get<int>();
        if (ImGui::InputInt(label.c_str(), &number)) {
            const double min = field.min.value_or(std::numeric_limits<int>::min());
            const double max = field.max.value_or(std::numeric_limits<int>::max());
            value = static_cast<int>(std::clamp(static_cast<double>(number), min, max));
            changed = true;
        }
        break;
    }
    case data::PluginValueType::Number: {
        double number = value.is_number() ? value.get<double>() : field.defaultValue.get<double>();
        if (ImGui::InputDouble(label.c_str(), &number, 0.1, 1.0, "%.4g")) {
            number = std::clamp(number, field.min.value_or(-1e15), field.max.value_or(1e15));
            value = numberValue(number);
            changed = true;
        }
        break;
    }
    case data::PluginValueType::Bool: {
        bool flag = value.is_boolean() ? value.get<bool>() : false;
        if (ImGui::Checkbox(label.c_str(), &flag)) {
            value = flag;
            changed = true;
        }
        break;
    }
    case data::PluginValueType::Text:
    case data::PluginValueType::StringKey: {
        std::string text = value.is_string() ? value.get<std::string>() : std::string();
        if (ImGui::InputText(label.c_str(), &text)) {
            value = text;
            changed = true;
        }
        if (field.type == data::PluginValueType::StringKey && text.starts_with(data::kStringKeyPrefix)) {
            ImGui::TextDisabled("%s", m_project->text(text).c_str());
        }
        break;
    }
    case data::PluginValueType::Choice: {
        const std::string current = value.is_string() ? value.get<std::string>() : std::string();
        const auto name = [](const data::PluginChoice& choice) { return choice.label.empty() ? choice.value : choice.label; };
        std::string shown = current;
        for (const data::PluginChoice& choice : field.values) {
            if (choice.value == current) {
                shown = name(choice);
            }
        }
        if (ImGui::BeginCombo(label.c_str(), shown.c_str())) {
            for (const data::PluginChoice& choice : field.values) {
                if (ImGui::Selectable(name(choice).c_str(), choice.value == current) && choice.value != current) {
                    value = choice.value;
                    changed = true;
                }
            }
            ImGui::EndCombo();
        }
        break;
    }
    case data::PluginValueType::Switch:
    case data::PluginValueType::Variable: {
        // В параметрах и аргументах плагина — ID (выбор по имени переводится в его ID).
        const bool isSwitch = field.type == data::PluginValueType::Switch;
        JsonDocument edited = value;
        if (isSwitch ? switchCombo(label.c_str(), edited) : variableCombo(label.c_str(), edited)) {
            const data::NameTable& names = m_project->game().database.names;
            if (edited.is_string()) {
                const std::optional<int> id = isSwitch ? names.switchId(edited.get<std::string>())
                                                       : names.variableId(edited.get<std::string>());
                edited = id.value_or(1);
            }
            value = std::move(edited);
            changed = true;
        }
        break;
    }
    case data::PluginValueType::Record: {
        int id = value.is_number_integer() ? value.get<int>() : 1;
        if (recordCombo(label.c_str(), recordOf(field.record), id)) {
            value = id;
            changed = true;
        }
        break;
    }
    case data::PluginValueType::File: {
        std::string file = value.is_string() ? value.get<std::string>() : std::string();
        bool picked = false;
        if (field.folder.starts_with("assets/audio")) {
            picked = audioCombo(label.c_str(), field.folder, file, true);
        } else if (!field.folder.empty()) {
            picked = imageCombo(label.c_str(), field.folder, file, true, false);
        } else {
            picked = ImGui::InputText(label.c_str(), &file);
        }
        if (picked) {
            value = file;
            changed = true;
        }
        break;
    }
    case data::PluginValueType::Color: {
        const data::Rgba8 color =
            value.is_string() ? data::parseHexColor(value.get<std::string>()).value_or(data::Rgba8{}) : data::Rgba8{};
        float rgba[4] = {static_cast<float>(color.r) / 255.0f, static_cast<float>(color.g) / 255.0f,
                         static_cast<float>(color.b) / 255.0f, static_cast<float>(color.a) / 255.0f};
        if (ImGui::ColorEdit4(label.c_str(), rgba, ImGuiColorEditFlags_AlphaBar)) {
            const auto channel = [](float v) { return static_cast<std::uint8_t>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f)); };
            value = colorText({channel(rgba[0]), channel(rgba[1]), channel(rgba[2]), channel(rgba[3])});
            changed = true;
        }
        break;
    }
    }
    if (!field.description.empty()) {
        ImGui::SameLine();
        helpMarker(field.description.c_str());
    }
    ImGui::PopID();
    return changed;
}

// ---------------------------------------------------------------------------------------------
// Панель «Плагины»

void EditorApp::drawPluginsPanel() {
    if (m_focusPlugins > 0) {
        --m_focusPlugins;
        if (ImGui::FindWindowByName("###plugins") != nullptr) {
            ImGui::SetWindowFocus("###plugins");
        } else {
            ImGui::SetNextWindowFocus();
        }
    }
    if (!ImGui::Begin(windowTitle("panel.plugins", "plugins").c_str(), &m_showPlugins)) {
        ImGui::End();
        return;
    }
    // Папки plugins/ — раз в две секунды (и сразу после «Нового плагина…»).
    const double now = ImGui::GetTime();
    if (m_pluginFoldersTime < 0.0 || now - m_pluginFoldersTime > 2.0) {
        const std::string root = m_project->paths().root();
        m_pluginFolders = pluginFolders(root.empty() ? std::filesystem::path(".") : std::filesystem::path(root));
        m_pluginFoldersTime = now;
    }
    const JsonDocument* project = m_project->document(m_project->projectFileName());
    if (project == nullptr) {
        ImGui::TextColored(kErrorColor, "%s", tr("plugins.noProject"));
        ImGui::End();
        return;
    }
    std::vector<PluginEntry> entries = pluginPanelEntries(*project, m_pluginFolders);
    const data::PluginManifests manifests = [this](std::string_view id) { return pluginManifest(std::string(id)); };
    const std::vector<data::ProjectPlugin> list = projectPlugins(entries);
    const auto problemOf = [&](std::size_t index) -> data::PluginListProblem {
        if (!entries[index].listed) {
            std::string error;
            if (pluginManifest(entries[index].id, &error) == nullptr) {
                return {data::PluginProblem::NoManifest, error};
            }
            return {};
        }
        // Список правили в этом кадре (флажок, перетаскивание) — проблемы покажет следующий кадр.
        if (index >= list.size() || list[index].id != entries[index].id) {
            return {};
        }
        data::PluginListProblem problem = data::pluginListProblem(list, index, manifests, core::versionString());
        if (problem.kind == data::PluginProblem::NoManifest) {
            std::string error;
            (void)pluginManifest(entries[index].id, &error);
            if (!error.empty()) {
                problem.message = error;
            }
        }
        return problem;
    };
    bool orderProblem = false;
    for (std::size_t i = 0; i < entries.size(); ++i) {
        orderProblem = orderProblem || problemOf(i).kind == data::PluginProblem::DependencyOrder;
    }

    // Строка инструментов.
    if (ImGui::Button(tr("plugins.new"))) {
        m_newPlugin = {};
        m_newPlugin.open = true;
        m_newPlugin.author = m_settings.pluginAuthor;
    }
    if (orderProblem) {
        ImGui::SameLine();
        if (ImGui::Button(tr("plugins.fixOrder"))) {
            if (fixPluginOrder(entries, manifests)) {
                writePlugins(entries, tr("history.pluginsOrder"));
            }
        }
    }
    ImGui::SameLine();
    ImGui::TextDisabled("%s", trf("plugins.engineApi", std::to_string(data::kPluginApiLevel), core::versionString()).c_str());

    // Слева — список, справа — выбранный плагин.
    if (!ImGui::BeginTable("layout", 2, ImGuiTableFlags_Resizable | ImGuiTableFlags_BordersInnerV,
                           ImVec2(0.0f, ImGui::GetContentRegionAvail().y))) {
        ImGui::End();
        return;
    }
    ImGui::TableSetupColumn("list", ImGuiTableColumnFlags_WidthStretch, 0.36f);
    ImGui::TableSetupColumn("details", ImGuiTableColumnFlags_WidthStretch, 0.64f);
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);
    ImGui::BeginChild("list");
    if (entries.empty()) {
        hintText(tr("plugins.empty"));
    }
    bool editorHeader = false;
    for (int pass = 0; pass < 2; ++pass) {
        for (std::size_t i = 0; i < entries.size(); ++i) {
            PluginEntry& entry = entries[i];
            const data::PluginDef* def = pluginManifest(entry.id);
            const bool editorKind = def != nullptr && def->kind == data::PluginKind::Editor;
            if (editorKind != (pass == 1)) {
                continue;
            }
            if (editorKind && !editorHeader) {
                ImGui::SeparatorText(tr("plugins.editorGroup"));
                hintText(tr("plugins.editorGroupHint"));
                editorHeader = true;
            }
            ImGui::PushID(entry.id.c_str());
            bool enabled = entry.enabled;
            if (ImGui::Checkbox("##on", &enabled)) {
                setPluginEnabled(entries, i, enabled);
                writePlugins(entries, trf(enabled ? "history.pluginOn" : "history.pluginOff",
                                          def != nullptr ? def->name : entry.id));
                ImGui::PopID();
                break; // список изменился — дорисуем в следующем кадре
            }
            ImGui::SameLine();
            std::string label = def != nullptr ? def->name : entry.id;
            if (def != nullptr && !def->version.empty()) {
                label += "  " + def->version;
            }
            const data::PluginListProblem problem = problemOf(i);
            if (!entry.enabled) {
                ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
            } else if (problem.kind != data::PluginProblem::None) {
                ImGui::PushStyleColor(ImGuiCol_Text, kErrorColor);
            }
            if (ImGui::Selectable(label.c_str(), m_pluginSelected == entry.id)) {
                m_pluginSelected = entry.id;
            }
            if (!entry.enabled || problem.kind != data::PluginProblem::None) {
                ImGui::PopStyleColor();
            }
            if (ImGui::IsItemHovered() && problem.kind != data::PluginProblem::None) {
                ImGui::SetTooltip("%s", problem.message.c_str());
            }
            // Порядок загрузки — перетаскиванием (плагины игры).
            if (!editorKind && ImGui::BeginDragDropSource()) {
                const int from = static_cast<int>(i);
                ImGui::SetDragDropPayload(kDragPayload, &from, sizeof(from));
                ImGui::TextUnformatted(label.c_str());
                ImGui::EndDragDropSource();
            }
            bool moved = false;
            if (!editorKind && ImGui::BeginDragDropTarget()) {
                if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(kDragPayload)) {
                    int from = 0;
                    std::memcpy(&from, payload->Data, sizeof(from));
                    movePluginEntry(entries, static_cast<std::size_t>(from), i);
                    writePlugins(entries, tr("history.pluginsOrder"));
                    moved = true;
                }
                ImGui::EndDragDropTarget();
            }
            ImGui::PopID();
            if (moved) {
                break;
            }
        }
    }
    hintText(tr("plugins.listHint"));
    ImGui::EndChild();
    ImGui::TableSetColumnIndex(1);
    ImGui::BeginChild("details");
    const auto selected = std::find_if(entries.begin(), entries.end(),
                                       [&](const PluginEntry& entry) { return entry.id == m_pluginSelected; });
    if (selected == entries.end()) {
        hintText(tr("plugins.selectHint"));
    } else {
        const auto index = static_cast<std::size_t>(selected - entries.begin());
        drawPluginDetails(entries, index, problemOf(index));
    }
    ImGui::EndChild();
    ImGui::EndTable();
    ImGui::End();
}

void EditorApp::drawPluginDetails(std::vector<PluginEntry>& entries, std::size_t index,
                                  const data::PluginListProblem& problem) {
    PluginEntry& entry = entries[index];
    std::string error;
    const data::PluginDef* def = pluginManifest(entry.id, &error);
    ImGui::PushFont(nullptr, ImGui::GetFontSize() * 1.25f);
    ImGui::TextUnformatted(def != nullptr ? def->name.c_str() : entry.id.c_str());
    ImGui::PopFont();
    ImGui::SameLine();
    ImGui::TextDisabled("%s", ("plugins/" + entry.id + "/").c_str());
    if (def == nullptr) {
        ImGui::PushStyleColor(ImGuiCol_Text, kErrorColor);
        ImGui::TextWrapped("%s", error.c_str());
        ImGui::PopStyleColor();
        return;
    }
    // Версия, автор, уровень API, движок, вид.
    std::string facts = trf("plugins.version", def->version.empty() ? std::string("—") : def->version);
    if (!def->author.empty()) {
        facts += " · " + trf("plugins.author", def->author);
    }
    facts += " · " + trf("plugins.api", std::to_string(def->api));
    if (!def->engine.any()) {
        facts += " · " + trf("plugins.engine", def->engine.text);
    }
    ImGui::TextUnformatted(facts.c_str());
    if (def->manifestVersion < 2) {
        hintText(tr("plugins.manifestV1"));
    }
    if (def->kind == data::PluginKind::Editor) {
        ImGui::TextColored(ImVec4(0.6f, 0.75f, 1.0f, 1.0f), "%s", tr("plugins.editorKind"));
    }
    if (!def->description.empty()) {
        ImGui::Spacing();
        ImGui::TextWrapped("%s", def->description.c_str());
    }
    if (entry.enabled && problem.kind != data::PluginProblem::None) {
        ImGui::Spacing();
        ImGui::PushStyleColor(ImGuiCol_Text, kErrorColor);
        ImGui::TextWrapped("%s", problem.message.c_str());
        ImGui::PopStyleColor();
        if (problem.kind == data::PluginProblem::DependencyOrder && ImGui::Button(tr("plugins.fixOrder"))) {
            const data::PluginManifests manifests = [this](std::string_view id) { return pluginManifest(std::string(id)); };
            if (fixPluginOrder(entries, manifests)) {
                writePlugins(entries, tr("history.pluginsOrder"));
                return;
            }
        }
    } else if (!entry.enabled) {
        hintText(tr("plugins.disabled"));
    }
    if (def->kind == data::PluginKind::Editor) {
        drawEditorPluginDetails(*def, entry); // состояние, пункты, «Собрать», «Перезапустить» (M6f)
    }
    if (ImGui::Button(tr("plugins.openFolder"))) {
        const std::filesystem::path folder =
            std::filesystem::absolute(std::filesystem::path(m_project->paths().resolve("plugins/" + entry.id)));
        std::string url = folder.generic_string();
        url = (url.starts_with("/") ? "file://" : "file:///") + url;
        if (!SDL_OpenURL(url.c_str())) {
            RCCFRG_LOG_WARN("editor", "Не удалось открыть папку %s: %s", url.c_str(), SDL_GetError());
        }
    }

    // Разрешения: объявленные и (у плагина уровня 1) — без объявления.
    ImGui::SeparatorText(tr("plugins.permissions"));
    const std::vector<std::string> implicit = data::implicitPluginPermissions(def->api);
    if (def->permissions.empty() && implicit.empty()) {
        ImGui::TextDisabled("%s", tr("plugins.noPermissions"));
    }
    for (const data::PluginPermissionInfo& info : data::pluginPermissions()) {
        const std::string key(info.key);
        const bool declared = std::find(def->permissions.begin(), def->permissions.end(), key) != def->permissions.end();
        const bool free = std::find(implicit.begin(), implicit.end(), key) != implicit.end();
        if (!declared && !free) {
            continue;
        }
        ImGui::BulletText("%s — %.*s%s", key.c_str(), static_cast<int>(info.description.size()), info.description.data(),
                          declared ? "" : tr("plugins.implicitPermission"));
    }
    hintText(tr(def->kind == data::PluginKind::Editor ? "plugins.permissionsEditorHint" : "plugins.permissionsHint"));

    // Зависимости.
    if (!def->dependencies.empty()) {
        ImGui::SeparatorText(tr("plugins.requires"));
        for (const data::PluginDependency& dependency : def->dependencies) {
            const auto found = std::find_if(entries.begin(), entries.end(),
                                            [&](const PluginEntry& other) { return other.id == dependency.id; });
            const data::PluginDef* other = found != entries.end() ? pluginManifest(dependency.id) : nullptr;
            const std::string name = other != nullptr ? other->name + " (" + dependency.id + ")" : dependency.id;
            const bool ok = other != nullptr && found->enabled && found->listed;
            ImGui::BulletText("%s%s", name.c_str(), dependency.version.any() ? "" : (" " + dependency.version.text).c_str());
            ImGui::SameLine();
            ImGui::TextColored(ok ? kOkColor : kErrorColor, "%s", tr(ok ? "plugins.depOk" : "plugins.depMissing"));
        }
    }

    // Команды событий.
    if (!def->commands.empty()) {
        ImGui::SeparatorText(tr("plugins.commands"));
        for (const data::PluginCommandDef& command : def->commands) {
            ImGui::BulletText("%s", command.label.c_str());
            ImGui::SameLine();
            ImGui::TextDisabled("%s", command.id.c_str());
            if (!command.description.empty()) {
                ImGui::Indent();
                hintText(command.description.c_str());
                ImGui::Unindent();
            }
        }
    }

    // Параметры: значения — в game.rccfrg (значение по умолчанию не пишется).
    if (!def->params.empty()) {
        ImGui::SeparatorText(tr("plugins.params"));
        ImGui::PushItemWidth(std::min(ImGui::GetFontSize() * 16.0f, ImGui::GetContentRegionAvail().x * 0.55f));
        std::vector<std::string> errors;
        (void)data::resolvePluginParams(*def, entry.params, &errors);
        for (const data::PluginField& field : def->params) {
            JsonDocument value = entry.params.is_object() && entry.params.contains(field.id) ? entry.params[field.id]
                                                                                             : field.defaultValue;
            if (drawPluginField(field, value)) {
                setPluginParam(entry, field, value);
                if (!entry.listed) {
                    entry.listed = true; // параметры выключенного плагина папки — тоже в список проекта
                    entry.enabled = false;
                }
                writePlugins(entries, trf("history.pluginParams", def->name));
                break;
            }
        }
        ImGui::PopItemWidth();
        for (const std::string& message : errors) {
            ImGui::TextColored(kErrorColor, "%s", message.c_str());
        }
        ImGui::BeginDisabled(entry.params.empty());
        if (ImGui::Button(tr("plugins.defaults"))) {
            entry.params = JsonDocument::object();
            writePlugins(entries, trf("history.pluginParams", def->name));
        }
        ImGui::EndDisabled();
    }
}

// ---------------------------------------------------------------------------------------------
// «Новый плагин…»

void EditorApp::drawNewPluginModal() {
    if (m_newPlugin.open) {
        ImGui::OpenPopup("###newPlugin");
        m_newPlugin.open = false;
        m_newPlugin.focus = true;
    }
    ImGui::SetNextWindowSize(ImVec2(ImGui::GetFontSize() * 40.0f, 0.0f), ImGuiCond_Always);
    const std::string title = std::string(tr("plugins.newTitle")) + "###newPlugin";
    if (!ImGui::BeginPopupModal(title.c_str(), nullptr)) {
        return;
    }
    if (m_newPlugin.focus) {
        ImGui::SetKeyboardFocusHere();
        m_newPlugin.focus = false;
    }
    // Вид: плагин игры (JavaScript) или плагин редактора (C++, WebAssembly — план M6f).
    if (ImGui::RadioButton(tr("plugins.newGame"), !m_newPlugin.editorKind)) {
        m_newPlugin.editorKind = false;
    }
    ImGui::SameLine();
    if (ImGui::RadioButton(tr("plugins.newEditor"), m_newPlugin.editorKind)) {
        m_newPlugin.editorKind = true;
    }
    ImGui::InputText(tr("plugins.newId"), &m_newPlugin.id);
    ImGui::InputText(tr("plugins.newName"), &m_newPlugin.name);
    ImGui::InputText(tr("plugins.newAuthor"), &m_newPlugin.author);
    hintText(tr(m_newPlugin.editorKind ? "plugins.newEditorHint" : "plugins.newHint"));
    const std::string problem = newPluginIdProblem(m_newPlugin.id, m_pluginFolders);
    if (!problem.empty() && !m_newPlugin.id.empty()) {
        ImGui::TextColored(kErrorColor, "%s", problem.c_str());
    }
    if (!m_newPlugin.error.empty()) {
        ImGui::TextColored(kErrorColor, "%s", m_newPlugin.error.c_str());
    }
    ImGui::Separator();
    ImGui::BeginDisabled(!problem.empty());
    if (ImGui::Button(tr("plugins.create"), ImVec2(ImGui::GetFontSize() * 7.0f, 0.0f))) {
        if (createPlugin()) {
            ImGui::CloseCurrentPopup();
        }
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button(tr("modal.cancel"), ImVec2(ImGui::GetFontSize() * 7.0f, 0.0f)) ||
        (ImGui::IsKeyPressed(ImGuiKey_Escape) && !ImGui::GetIO().WantTextInput)) {
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

bool EditorApp::createPlugin() {
    NewPluginDialog& dialog = m_newPlugin;
    const std::string name = dialog.name.empty() ? dialog.id : dialog.name;
    const data::PluginKind kind = dialog.editorKind ? data::PluginKind::Editor : data::PluginKind::Game;
    const std::filesystem::path templateDir =
        std::filesystem::path(m_resourceDir) / (dialog.editorKind ? "editor-plugin-template" : "plugin-template");
    std::string error;
    const std::vector<NewPluginFile> files =
        newPluginFiles(templateDir, templateDir / "rccfrg.d.ts", dialog.id, name, dialog.author, error, kind);
    if (files.empty()) {
        dialog.error = error;
        return false;
    }
    for (const NewPluginFile& file : files) {
        const std::filesystem::path path(m_project->paths().resolve(file.path));
        std::error_code ec;
        std::filesystem::create_directories(path.parent_path(), ec);
        std::ofstream out(path, std::ios::binary);
        out << file.content;
        if (!out) {
            dialog.error = path.generic_string() + ": не удалось записать файл";
            return false;
        }
    }
    // Новый плагин сразу включён — в конце списка проекта (шаг истории; папка остаётся и после отмены).
    std::vector<PluginEntry> entries = pluginEntries(*m_project->document(m_project->projectFileName()));
    entries.push_back({dialog.id});
    writePlugins(entries, trf("history.newPlugin", name));
    m_pluginSelected = dialog.id;
    m_pluginFoldersTime = -1.0;
    m_settings.pluginAuthor = dialog.author;
    if (dialog.editorKind) {
        // Плагин редактора создан в этом редакторе — его проекту можно доверять (решение 10 плана M6f);
        // сразу собрать, если wasi-sdk есть (иначе — «Не собран» с подсказкой в панели).
        RCCFRG_LOG_INFO("editor", "Новый плагин редактора «%s»: plugins/%s/ (plugin.json, src/main.cpp)", name.c_str(),
                        dialog.id.c_str());
        m_settings.editorPluginTrust[projectSettingsKey()] = true;
        saveSettings(m_settingsDir, m_settings);
        if (!m_editorPlugins || !m_editorPlugins->started()) {
            setEditorPluginTrust(true);
        }
        if (findWasiSdk(m_settings.wasiSdk)) {
            buildEditorPlugin(dialog.id);
        }
        return true;
    }
    RCCFRG_LOG_INFO("editor", "Новый плагин «%s»: plugins/%s/ (plugin.json, main.js, rccfrg.d.ts, jsconfig.json)",
                    name.c_str(), dialog.id.c_str());
    return true;
}

// ---------------------------------------------------------------------------------------------
// Форма команды плагина (решение 4): аргументы — по манифесту

void EditorApp::drawPluginCommandForm(const data::PluginDef& plugin, const data::PluginCommandDef& command) {
    if (!command.description.empty()) {
        ImGui::TextDisabled("%s", command.description.c_str());
    }
    ImGui::TextDisabled("%s", trf("plugins.commandOf", plugin.name, command.id).c_str());
    ImGui::Spacing();
    const CommandDesc* pluginDesc = findCommand("plugin");
    if (!m_form.command.contains("args") || !m_form.command["args"].is_object()) {
        setOrdered(m_form.command, "args", JsonDocument::object(),
                   pluginDesc != nullptr ? pluginDesc->keyOrder : std::span<const std::string_view>{});
    }
    JsonDocument& args = m_form.command["args"];
    ImGui::PushItemWidth(std::min(ImGui::GetFontSize() * 18.0f, ImGui::GetContentRegionAvail().x * 0.6f));
    for (const data::PluginField& field : command.args) {
        JsonDocument value = args.contains(field.id) ? args[field.id] : field.defaultValue;
        if (drawPluginField(field, value)) {
            args[field.id] = std::move(value);
        }
    }
    if (command.args.empty()) {
        ImGui::TextDisabled("%s", tr("form.noFields"));
    }
    // Говорящий — для сообщения, если обработчик вернул строку.
    if (pluginDesc != nullptr) {
        for (const FieldDesc& field : pluginDesc->fields) {
            if (field.key == "speaker") {
                drawField(field, m_form.command, JsonPointer("/speaker"));
            }
        }
    }
    ImGui::PopItemWidth();
    if (std::string problem = data::checkPluginArgs(command, args); !problem.empty()) {
        ImGui::TextColored(kErrorColor, "%s", problem.c_str());
    }
}

} // namespace rccfrg::editor
