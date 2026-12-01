// Плагины редактора в окне редактора (план M6f): запуск с вопросом о доверии (решение 10), меню
// «Плагины», окна-формы и сообщения плагинов, их строка состояния, подробности в панели «Плагины»
// (состояние, пункты, проверки, «Собрать», «Перезапустить»), сборка плагина wasi-sdk (решение 5).

#include "db_widgets.hpp"
#include "editor_app.hpp"
#include "terms.hpp"

#include <rccfrg/build/android_tools.hpp>
#include <rccfrg/core/file.hpp>
#include <rccfrg/core/log.hpp>
#include <rccfrg/editor/plugin_build.hpp>

#include <SDL3/SDL.h>
#include <imgui.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <system_error>

namespace rccfrg::editor {

namespace {

const ImVec4 kErrorColor(1.0f, 0.51f, 0.45f, 1.0f);
const ImVec4 kOkColor(0.55f, 0.9f, 0.65f, 1.0f);
const ImVec4 kWarnColor(0.95f, 0.82f, 0.35f, 1.0f);

std::string utf8Path(const std::filesystem::path& path) {
    const std::u8string text = path.generic_u8string();
    return {text.begin(), text.end()};
}

// Папка SDK плагинов рядом с программой: <папка программы>/editor/plugin-sdk.
std::filesystem::path sdkDirectory() {
    const char* base = SDL_GetBasePath();
    return std::filesystem::path(base != nullptr ? base : "") / "editor" / "plugin-sdk";
}

bool writeText(const std::filesystem::path& path, const std::string& text) {
    std::ofstream file(path, std::ios::binary);
    file.write(text.data(), static_cast<std::streamsize>(text.size()));
    return static_cast<bool>(file);
}

std::optional<data::PluginDef> readPluginManifest(const EditorProject& project, const std::string& id, std::string& error) {
    const std::string path = project.paths().pluginDir(id) + "plugin.json";
    const std::optional<std::vector<std::uint8_t>> bytes = core::fileExists(path) ? core::readFile(path) : std::nullopt;
    if (!bytes) {
        error = "нет plugins/" + id + "/plugin.json";
        return std::nullopt;
    }
    auto parsed = data::parsePlugin(*bytes, "plugins/" + id + "/plugin.json");
    if (!parsed.ok()) {
        error = parsed.error;
        return std::nullopt;
    }
    return std::move(*parsed.value);
}

const char* stateKey(EditorPluginState state) {
    switch (state) {
    case EditorPluginState::Running:
        return "plugins.state.running";
    case EditorPluginState::Error:
        return "plugins.state.error";
    case EditorPluginState::NotBuilt:
        return "plugins.state.notBuilt";
    case EditorPluginState::Problem:
        return "plugins.state.problem";
    case EditorPluginState::Disabled:
        break;
    }
    return "plugins.state.disabled";
}

} // namespace

// ---------------------------------------------------------------------------------------------
// --build-plugin (без окна)

int buildPluginCommandLine(const EditorOptions& options) {
    std::string projectFile = options.project;
    if (!projectFile.ends_with(".rccfrg")) {
        projectFile += projectFile.ends_with('/') || projectFile.ends_with('\\') ? "game.rccfrg" : "/game.rccfrg";
    }
    auto opened = EditorProject::open(projectFile);
    if (!opened) {
        std::fprintf(stderr, "%s\n", opened.error.c_str());
        return 1;
    }
    const EditorProject& project = **opened.value;
    std::string error;
    const std::optional<data::PluginDef> def = readPluginManifest(project, options.buildPlugin, error);
    if (!def) {
        std::fprintf(stderr, "%s\n", error.c_str());
        return 1;
    }
    if (def->kind != data::PluginKind::Editor) {
        std::fprintf(stderr, "%s — плагин игры (JavaScript): собирать его не нужно\n", options.buildPlugin.c_str());
        return 1;
    }
    const std::optional<WasiSdk> sdk = findWasiSdk();
    if (!sdk) {
        std::fprintf(stderr, "wasi-sdk не найден: укажите папку переменной WASI_SDK_PATH "
                             "(https://github.com/WebAssembly/wasi-sdk/releases)\n");
        return 1;
    }
    const std::filesystem::path pluginDir = project.paths().pluginDir(options.buildPlugin);
    const PluginBuildCommand command = pluginBuildCommand(*sdk, sdkDirectory(), pluginDir, *def);
    if (!command.error.empty()) {
        std::fprintf(stderr, "%s\n", command.error.c_str());
        return 1;
    }
    (void)writeText(pluginDir / "compile_flags.txt", command.compileFlags);
    std::printf("Сборка плагина %s: %s\n", options.buildPlugin.c_str(), utf8Path(sdk->compiler).c_str());
    const build::ProcessResult result = build::runProcess(command.args);
    if (!result.output.empty()) {
        std::printf("%s%s", result.output.c_str(), result.output.ends_with('\n') ? "" : "\n");
    }
    if (!result.started || result.exitCode != 0) {
        std::fprintf(stderr, "Сборка плагина не удалась (код %d)\n", result.exitCode);
        return 1;
    }
    std::error_code ec;
    std::printf("Плагин собран: plugins/%s/%s (%ju байт)\n", options.buildPlugin.c_str(), def->main.c_str(),
                static_cast<std::uintmax_t>(std::filesystem::file_size(command.output, ec)));
    return 0;
}

// ---------------------------------------------------------------------------------------------
// Запуск и доверие

std::string EditorApp::projectSettingsKey() const {
    // Ключ — полный путь к файлу проекта (как в «Недавних проектах» и настройках сборки).
    std::error_code ec;
    const std::string& file = m_project->projectFile();
    const std::filesystem::path absolute =
        std::filesystem::absolute(std::filesystem::path(std::u8string(file.begin(), file.end())), ec).lexically_normal();
    if (ec) {
        return file;
    }
    const std::u8string text = absolute.u8string();
    return {text.begin(), text.end()};
}

std::optional<bool> EditorApp::editorPluginTrust() const {
    const auto it = m_settings.editorPluginTrust.find(projectSettingsKey());
    return it != m_settings.editorPluginTrust.end() ? std::optional<bool>(it->second) : std::nullopt;
}

std::vector<const data::PluginDef*> EditorApp::enabledEditorPlugins() {
    std::vector<const data::PluginDef*> result;
    const JsonDocument* document = m_project->document(m_project->projectFileName());
    if (document == nullptr) {
        return result;
    }
    for (const PluginEntry& entry : pluginEntries(*document)) {
        const data::PluginDef* def = entry.enabled ? pluginManifest(entry.id) : nullptr;
        if (def != nullptr && def->kind == data::PluginKind::Editor) {
            result.push_back(def);
        }
    }
    return result;
}

JsonDocument EditorApp::editorSelection() const {
    JsonDocument selection = JsonDocument::object();
    if (!m_currentMap.empty()) {
        selection["map"] = m_currentMap;
    }
    if (m_event.kind == EventTarget::Kind::Map && m_event.mapId == m_currentMap && m_event.id > 0) {
        selection["event"] = m_event.id;
        selection["page"] = m_event.page;
    } else if (m_event.kind == EventTarget::Kind::Common && m_event.id > 0) {
        selection["commonEvent"] = m_event.id;
        selection["page"] = m_event.page;
    }
    for (const DbSectionDesc& desc : databaseSections()) {
        if (static_cast<int>(desc.section) == m_dbSection) {
            selection["section"] = std::string(desc.id);
            if (m_dbRecord > 0) {
                selection["record"] = m_dbRecord;
            }
        }
    }
    return selection;
}

void EditorApp::startEditorPlugins() {
    stopEditorPlugins();
    if (!m_project || m_options.noEditorPlugins) {
        return;
    }
    m_editorPlugins = std::make_unique<EditorPluginHost>(*m_project, m_history);
    m_editorPlugins->setSelectionSource([this] { return editorSelection(); });
    m_project->setWarningSource([this] {
        return m_editorPlugins && m_editorPlugins->started() ? m_editorPlugins->runChecks()
                                                             : std::vector<gameplay::ProjectIssue>{};
    });
    // Доверие (решение 10): ответ — в настройках по проекту; новый ответ нужен, только если есть что запускать.
    const std::optional<bool> trusted = editorPluginTrust();
    if (m_options.trustEditorPlugins || trusted.value_or(false)) {
        runEditorPlugins();
    } else if (!trusted.has_value() && !enabledEditorPlugins().empty() && m_options.frames > 0) {
        // Автоматический прогон (--frames): вопросов нет (как о сохранении) — плагины не запускаются.
        RCCFRG_LOG_INFO("editor", "Плагины редактора не запущены: автоматический прогон без --trust-editor-plugins");
    } else if (!trusted.has_value() && !enabledEditorPlugins().empty()) {
        m_askPluginTrust = true;
    } else if (!trusted.has_value()) {
        runEditorPlugins(); // плагинов редактора нет — включённые потом в этом редакторе запустятся сами
    } else {
        RCCFRG_LOG_INFO("editor", "Плагины редактора проекта не запущены: нет доверия (панель «Плагины»)");
    }
}

void EditorApp::runEditorPlugins() {
    if (!m_editorPlugins) {
        return;
    }
    m_editorPlugins->start();
    m_project->refresh(); // предупреждения проверок плагинов
    if (!m_options.pluginAction.empty() && !m_pluginActionDone) {
        // Проверки CI: пункт меню плагина (например, форма «Цены…»).
        m_pluginActionDone = true;
        const std::size_t dot = m_options.pluginAction.find('.');
        std::string error;
        if (dot == std::string::npos ||
            !m_editorPlugins->runMenuItem(m_options.pluginAction.substr(0, dot), m_options.pluginAction.substr(dot + 1), &error)) {
            RCCFRG_LOG_WARN("plugin", "--plugin-action %s: %s", m_options.pluginAction.c_str(),
                            error.empty() ? "ожидалось «плагин.пункт»" : error.c_str());
        }
    }
}

void EditorApp::stopEditorPlugins() {
    if (m_project) {
        m_project->setWarningSource({});
    }
    m_editorPlugins.reset();
    m_askPluginTrust = false;
    m_pluginForms.clear();
    m_pluginMessages.clear();
    m_pluginFormShown = 0;
}

void EditorApp::setEditorPluginTrust(bool trusted) {
    if (!m_project) {
        return;
    }
    m_settings.editorPluginTrust[projectSettingsKey()] = trusted;
    saveSettings(m_settingsDir, m_settings);
    if (!m_editorPlugins) {
        startEditorPlugins();
        return;
    }
    if (trusted) {
        runEditorPlugins();
    } else {
        m_editorPlugins->stop();
        m_pluginForms.clear();
        m_project->refresh();
    }
}

void EditorApp::updateEditorPlugins() {
    m_pluginBuild.poll();
    if (m_pluginBuild.finished() && !m_pluginBuildId.empty()) {
        if (m_pluginBuild.exitCode() == 0) {
            m_console.add(ConsoleLevel::Info, trf("plugins.built", m_pluginBuildId));
        } else {
            m_console.add(ConsoleLevel::Error, trf("plugins.buildFailed", m_pluginBuildId, std::to_string(m_pluginBuild.exitCode())));
            m_showConsole = true;
        }
        m_pluginBuildId.clear();
        m_pluginManifests.clear();
    }
    if (!m_editorPlugins || !m_editorPlugins->started()) {
        return;
    }
    if (m_editorPlugins->poll()) {
        m_project->refresh();
    }
    for (EditorPluginForm& form : m_editorPlugins->takeForms()) {
        m_pluginForms.push_back(std::move(form));
    }
    for (EditorPluginNotice& message : m_editorPlugins->takeMessages()) {
        m_pluginMessages.push_back(std::move(message));
    }
}

void EditorApp::buildEditorPlugin(const std::string& id) {
    if (!m_project || m_pluginBuild.running()) {
        return;
    }
    std::string error;
    const std::optional<data::PluginDef> def = readPluginManifest(*m_project, id, error);
    const std::optional<WasiSdk> sdk = findWasiSdk(m_settings.wasiSdk);
    if (!def || !sdk) {
        m_console.add(ConsoleLevel::Error, def ? std::string(tr("plugins.noWasiSdk")) : error);
        m_showConsole = true;
        return;
    }
    const std::filesystem::path pluginDir = m_project->paths().pluginDir(id);
    const PluginBuildCommand command = pluginBuildCommand(*sdk, sdkDirectory(), pluginDir, *def);
    if (!command.error.empty()) {
        m_console.add(ConsoleLevel::Error, command.error);
        m_showConsole = true;
        return;
    }
    (void)writeText(pluginDir / "compile_flags.txt", command.compileFlags);
    if (m_pluginBuild.start(command.args, {})) {
        m_pluginBuildId = id;
    }
}

// ---------------------------------------------------------------------------------------------
// Меню «Плагины»

void EditorApp::drawPluginsMenu() {
    if (!ImGui::BeginMenu(tr("menu.plugins"), m_project != nullptr)) {
        return;
    }
    const bool running = m_editorPlugins && m_editorPlugins->started();
    bool any = false;
    if (running) {
        for (const EditorPluginInfo& info : m_editorPlugins->plugins()) {
            if (info.menu.empty()) {
                continue;
            }
            any = true;
            const bool ok = info.state == EditorPluginState::Running;
            if (ImGui::BeginMenu((info.name + "###menu-" + info.id).c_str(), ok)) {
                for (const EditorPluginAction& action : info.menu) {
                    if (ImGui::MenuItem((action.label + "###" + action.id).c_str())) {
                        std::string error;
                        if (!m_editorPlugins->runMenuItem(info.id, action.id, &error)) {
                            m_console.add(ConsoleLevel::Error, error);
                            m_showConsole = true;
                        }
                    }
                }
                ImGui::EndMenu();
            }
            if (!ok && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
                ImGui::SetTooltip("%s", info.error.c_str());
            }
        }
    }
    if (!any) {
        ImGui::TextDisabled("%s", tr(running ? "menu.plugins.empty" : "menu.plugins.notRunning"));
    }
    ImGui::Separator();
    if (ImGui::MenuItem(tr("menu.plugins.panel"))) {
        m_showPlugins = true;
        m_focusPlugins = 3;
    }
    ImGui::EndMenu();
}

// ---------------------------------------------------------------------------------------------
// Окна плагинов: вопрос о доверии, форма, сообщение

void EditorApp::drawEditorPluginWindows() {
    drawEditorPluginTrust();
    drawEditorPluginForm();
    drawEditorPluginMessage();
}

void EditorApp::drawEditorPluginTrust() {
    if (m_askPluginTrust) {
        ImGui::OpenPopup("###pluginTrust");
        m_askPluginTrust = false;
    }
    ImGui::SetNextWindowSize(ImVec2(ImGui::GetFontSize() * 36.0f, 0.0f), ImGuiCond_Appearing);
    const std::string title = std::string(tr("plugins.trustTitle")) + "###pluginTrust";
    if (!ImGui::BeginPopupModal(title.c_str(), nullptr)) {
        return;
    }
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextUnformatted(tr("plugins.trustText"));
    ImGui::PopTextWrapPos();
    ImGui::Spacing();
    for (const data::PluginDef* def : enabledEditorPlugins()) {
        ImGui::BulletText("%s%s", def->name.c_str(), def->author.empty() ? "" : (" · " + trf("plugins.author", def->author)).c_str());
        ImGui::Indent();
        for (const std::string& permission : def->permissions) {
            const data::PluginPermissionInfo* info = data::findPluginPermission(permission, data::PluginKind::Editor);
            ImGui::TextDisabled("%s — %s", permission.c_str(),
                                info != nullptr ? std::string(info->description).c_str() : "");
        }
        ImGui::Unindent();
    }
    ImGui::Spacing();
    hintText(tr("plugins.trustHint"));
    if (ImGui::Button(tr("plugins.trustRun"))) {
        ImGui::CloseCurrentPopup();
        setEditorPluginTrust(true);
    }
    ImGui::SameLine();
    if (ImGui::Button(tr("plugins.trustSkip"))) {
        ImGui::CloseCurrentPopup();
        setEditorPluginTrust(false);
    }
    ImGui::EndPopup();
}

void EditorApp::drawEditorPluginForm() {
    if (m_pluginForms.empty()) {
        return;
    }
    EditorPluginForm& form = m_pluginForms.front();
    if (m_pluginFormShown != form.id && !ImGui::IsPopupOpen("###pluginTrust")) {
        ImGui::OpenPopup("###pluginForm");
        m_pluginFormShown = form.id;
    }
    ImGui::SetNextWindowSize(ImVec2(ImGui::GetFontSize() * 30.0f, 0.0f), ImGuiCond_Appearing);
    const std::string title = form.title + " — " + form.pluginName + "###pluginForm";
    if (!ImGui::BeginPopupModal(title.c_str(), nullptr)) {
        return;
    }
    ImGui::PushItemWidth(ImGui::GetFontSize() * 14.0f);
    for (const data::PluginField& field : form.fields) {
        JsonDocument value = form.values.contains(field.id) ? form.values[field.id] : field.defaultValue;
        if (drawPluginField(field, value)) {
            form.values[field.id] = value;
        }
    }
    ImGui::PopItemWidth();
    ImGui::Spacing();
    std::optional<std::optional<JsonDocument>> answer;
    if (ImGui::Button(tr("modal.ok"))) {
        answer = form.values;
    }
    ImGui::SameLine();
    if (ImGui::Button(tr("modal.cancel")) || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        answer = std::optional<JsonDocument>();
    }
    if (answer) {
        ImGui::CloseCurrentPopup();
        const std::uint64_t id = form.id;
        m_pluginForms.erase(m_pluginForms.begin());
        if (m_editorPlugins) {
            m_editorPlugins->answerForm(id, *answer);
        }
    }
    ImGui::EndPopup();
}

void EditorApp::drawEditorPluginMessage() {
    if (m_pluginMessages.empty() || !m_pluginForms.empty()) {
        return;
    }
    if (!ImGui::IsPopupOpen("###pluginMessage") && !ImGui::IsPopupOpen("###pluginTrust")) {
        ImGui::OpenPopup("###pluginMessage");
    }
    const EditorPluginNotice& message = m_pluginMessages.front();
    const std::string title = message.pluginName + "###pluginMessage";
    if (!ImGui::BeginPopupModal(title.c_str(), nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        return;
    }
    ImGui::PushTextWrapPos(ImGui::GetFontSize() * 32.0f);
    ImGui::TextUnformatted(message.text.c_str());
    ImGui::PopTextWrapPos();
    if (ImGui::Button(tr("modal.ok")) || ImGui::IsKeyPressed(ImGuiKey_Enter) || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        ImGui::CloseCurrentPopup();
        m_pluginMessages.erase(m_pluginMessages.begin());
    }
    ImGui::EndPopup();
}

// ---------------------------------------------------------------------------------------------
// Панель «Плагины»: плагин редактора

void EditorApp::drawEditorPluginDetails(const data::PluginDef& def, const PluginEntry& entry) {
    ImGui::SeparatorText(tr("plugins.editorSection"));
    const bool started = m_editorPlugins && m_editorPlugins->started();
    const EditorPluginInfo* info = started ? m_editorPlugins->plugin(entry.id) : nullptr;
    // Состояние.
    if (!started) {
        ImGui::TextColored(kWarnColor, "%s", tr(m_editorPlugins ? "plugins.state.untrusted" : "plugins.state.off"));
    } else if (info == nullptr) {
        ImGui::TextDisabled("%s", tr(entry.enabled ? "plugins.state.pending" : "plugins.state.disabled"));
    } else {
        const ImVec4 color = info->state == EditorPluginState::Running ? kOkColor
                             : info->state == EditorPluginState::Disabled ? ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled)
                                                                          : kErrorColor;
        ImGui::TextColored(color, "%s", tr(stateKey(info->state)));
        if (!info->error.empty()) {
            ImGui::PushStyleColor(ImGuiCol_Text, kErrorColor);
            ImGui::TextWrapped("%s", info->error.c_str());
            ImGui::PopStyleColor();
        }
        if (!info->menu.empty()) {
            ImGui::TextUnformatted(tr("plugins.menuItems"));
            for (const EditorPluginAction& action : info->menu) {
                ImGui::BulletText("%s", action.label.c_str());
            }
        }
        if (!info->checks.empty()) {
            ImGui::TextUnformatted(tr("plugins.checks"));
            for (const EditorPluginAction& action : info->checks) {
                ImGui::BulletText("%s", action.label.c_str());
            }
        }
    }
    // Кнопки.
    const std::optional<WasiSdk> sdk = findWasiSdk(m_settings.wasiSdk);
    ImGui::BeginDisabled(!sdk || m_pluginBuild.running());
    if (ImGui::Button(m_pluginBuild.running() && m_pluginBuildId == entry.id ? tr("plugins.building") : tr("plugins.build"))) {
        buildEditorPlugin(entry.id);
    }
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        ImGui::SetTooltip("%s", sdk ? trf("plugins.buildHint", utf8Path(sdk->root)).c_str() : tr("plugins.noWasiSdk"));
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(!started || !entry.enabled);
    if (ImGui::Button(tr("plugins.restart"))) {
        m_editorPlugins->restart(entry.id);
        m_project->refresh();
    }
    ImGui::EndDisabled();
    // Доверие и wasi-sdk.
    bool trusted = m_options.trustEditorPlugins || editorPluginTrust().value_or(false) || (started && !editorPluginTrust());
    if (ImGui::Checkbox(tr("plugins.trust"), &trusted)) {
        setEditorPluginTrust(trusted);
    }
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 18.0f);
    ImGui::InputTextWithHint(tr("plugins.wasiSdk"), sdk ? utf8Path(sdk->root).c_str() : tr("plugins.wasiSdkAuto"),
                             &m_settings.wasiSdk);
    if (ImGui::IsItemDeactivatedAfterEdit()) {
        saveSettings(m_settingsDir, m_settings);
    }
    if (!sdk) {
        hintText(tr("plugins.noWasiSdk"));
    }
    (void)def;
}

} // namespace rccfrg::editor
