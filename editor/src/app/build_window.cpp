// Окно «Проект → Собрать игру…» (решения 4–7 плана M6d): настройки сборки, платформы, ключ подписи
// APK, запуск rccfrg-build отдельным процессом, ход и итог сборки.

#include "db_widgets.hpp"
#include "editor_app.hpp"
#include "imgui_backend.hpp"

#include <rccfrg/build/android_tools.hpp>
#include <rccfrg/build/pipeline.hpp>
#include <rccfrg/core/file.hpp>
#include <rccfrg/core/log.hpp>
#include <rccfrg/data/project.hpp>
#include <rccfrg/editor/terms.hpp>

#include <imgui_stdlib.h>

#include <SDL3/SDL.h>

#include <algorithm>
#include <cstdint>
#include <filesystem>

namespace rccfrg::editor {

namespace {

// Значок сборщика rccfrg-build: PNG 128 из appicons/BuilderIconLinux.png (tools/make_app_icons.py). На Windows тот
// же значок (BuilderIconWindows.ico) — у rccfrg-build.exe; у консольной программы Linux значка нет, поэтому он — здесь.
constexpr std::uint8_t kBuilderIconPng[] = {
#include "build_icon.png.inc"
};

const ImVec4 kErrorColor(1.0f, 0.51f, 0.45f, 1.0f);
const ImVec4 kWarningColor(1.0f, 0.82f, 0.4f, 1.0f);
const ImVec4 kOkColor(0.55f, 0.85f, 0.55f, 1.0f);

constexpr build::Platform kPlatforms[] = {build::Platform::Windows, build::Platform::Linux, build::Platform::Android};

// Путь в UTF-8 (generic_string() на Windows — в кодировке ANSI и портит кириллицу).
std::string utf8(const std::filesystem::path& path) {
    const std::u8string text = path.generic_u8string();
    return std::string(text.begin(), text.end());
}

// Значение по умолчанию у поля "build" — убрать (проект остаётся коротким); пустой "build" — убрать.
void setBuildField(JsonDocument& project, const char* key, const JsonDocument& value, const JsonDocument& fallback) {
    if (!project.contains("build") || !project["build"].is_object()) {
        project["build"] = JsonDocument::object();
    }
    JsonDocument& build = project["build"];
    if (value == fallback) {
        build.erase(key);
    } else {
        build[key] = value;
    }
    if (build.empty()) {
        project.erase("build");
    }
}

} // namespace

EditorSettings::BuildPrefs& EditorApp::buildPrefs() {
    // Ключ — полный путь к файлу проекта (как в «Недавних проектах»).
    std::error_code ec;
    const std::string& file = m_project->projectFile();
    const std::string absolute =
        utf8(std::filesystem::absolute(std::filesystem::path(std::u8string(file.begin(), file.end())), ec)
                 .lexically_normal());
    EditorSettings::BuildPrefs& prefs = m_settings.build[ec ? file : absolute];
    if (prefs.platforms.empty()) {
        prefs.platforms.emplace_back(build::platformKey(build::hostPlatform()));
    }
    return prefs;
}

void EditorApp::openBuildWindow() {
    m_build.show = true;
    m_build.focus = 2;
    if (!m_build.toolsScanned) {
        m_build.tools = build::findAndroidTools(m_settings.jdk, m_settings.androidSdk);
        m_build.toolsScanned = true;
    }
}

void EditorApp::startBuild() {
    if (!m_project || m_buildRunner.running() || !save()) {
        return;
    }
    // Сохранение проверило проект заново: с ошибками сборщик откажется — показываем их сразу.
    if (!m_project->issues().empty()) {
        m_showCheck = true;
        m_buildRunner.clear();
        m_build.message = trf("build.hasIssues", std::to_string(m_project->issues().size()));
        return;
    }
    const EditorSettings::BuildPrefs& prefs = buildPrefs();
    // Язык сборки — язык редактора: ход сборки и отчёт на нём (решение 6 плана M7).
    std::vector<std::string> args = {BuildRunner::toolPath(), "--lang", currentLanguage(), "--project",
                                     m_project->projectFile()};
    // Сборщику — путь на диске: схемы project:// в нём нет.
    m_build.outDir = build::buildOutDir(m_project->paths(), prefs.outDir);
    args.insert(args.end(), {"--out", m_build.outDir});
    // Лог сборки — в папку логов редактора (M12a), рядом с его собственным.
    if (const std::string logFile = core::logFilePath(); !logFile.empty()) {
        args.insert(args.end(), {"--log-dir", core::utf8Path(core::fsPath(logFile).parent_path())});
    }
    for (const std::string& platform : prefs.platforms) {
        args.insert(args.end(), {"--platform", platform});
    }
    const bool android = std::find(prefs.platforms.begin(), prefs.platforms.end(), "android") != prefs.platforms.end();
    std::vector<std::pair<std::string, std::string>> env;
    if (android) {
        if (prefs.androidX86) {
            args.emplace_back("--android-x86_64");
        }
        if (prefs.ownKey) {
            args.insert(args.end(), {"--keystore", prefs.keystore, "--key-alias", prefs.keyAlias});
            env.emplace_back("RCCFRG_KS_PASS", m_build.password);
            if (!m_build.keyPassword.empty()) {
                env.emplace_back("RCCFRG_KEY_PASS", m_build.keyPassword);
            }
        }
        if (!m_settings.jdk.empty()) {
            args.insert(args.end(), {"--jdk", m_settings.jdk});
        }
        if (!m_settings.androidSdk.empty()) {
            args.insert(args.end(), {"--android-sdk", m_settings.androidSdk});
        }
    }
    saveSettings(m_settingsDir, m_settings);
    m_build.message.clear();
    m_build.scroll = true;
    if (!core::fileExists(args.front())) {
        m_buildRunner.clear();
        m_build.message = trf("build.noTool", args.front());
        return;
    }
    m_buildRunner.start(args, env);
}

void EditorApp::drawBuilderHeader() {
    // Текстура значка — при первом показе окна; удаляет её ~EditorApp.
    if (!m_build.iconLoaded) {
        m_build.iconLoaded = true;
        if (const std::optional<render::Image> image = render::decodePng(kBuilderIconPng)) {
            m_build.icon = m_renderer.createTexture(*image, render::TextureFilter::Linear);
        }
    }
    const float side = ImGui::GetFontSize() * 3.5f;
    if (m_build.icon.valid()) {
        ImGui::Image(ImTextureRef(static_cast<ImTextureID>(ImGuiRenderer::textureId(m_build.icon))),
                     ImVec2(side, side));
        ImGui::SameLine();
    }
    ImGui::BeginGroup();
    ImGui::TextUnformatted(tr("build.builder"));
    hintText(tr("build.builderHint"));
    ImGui::EndGroup();
}

bool EditorApp::drawGameIcon(const char* label, JsonDocument& project, std::span<const std::string_view> order) {
    std::string icon = stringOr(project, "icon");
    if (!imageCombo(label, "assets", icon, true, true, /*recursive=*/true)) {
        hintText(tr("build.iconHint"));
        return false;
    }
    hintText(tr("build.iconHint"));
    if (icon.empty()) {
        project.erase("icon");
    } else {
        setOrdered(project, "icon", icon, order);
    }
    return true;
}

bool EditorApp::drawBuildFields(JsonDocument& project, bool android) {
    // Значения — из рабочей копии файла проекта (как их разберёт data::parseProject), по умолчанию — как у
    // BuildSettings.
    static const JsonDocument kEmpty = JsonDocument::object();
    const JsonDocument& build = project.contains("build") && project["build"].is_object() ? project["build"] : kEmpty;
    const data::BuildSettings defaults;
    bool changed = false;
    const auto edit = [&](const char* key, const JsonDocument& value, const JsonDocument& fallback) {
        setBuildField(project, key, value, fallback);
        changed = true;
    };
    std::string text;
    if (android) {
        const std::string appId = stringOr(build, "appId", data::defaultAppId(stringOr(project, "id")));
        if (textField(tr("build.appId"), appId, text)) {
            if (data::validAppId(text)) {
                m_build.badAppId.clear();
                edit("appId", text, data::defaultAppId(stringOr(project, "id")));
            } else {
                m_build.badAppId = text;
            }
        }
        helpMarker(tr("build.appIdHint"));
        if (!m_build.badAppId.empty()) {
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextColored(kWarningColor, "%s", trf("build.badAppId", m_build.badAppId, appId).c_str());
            ImGui::PopTextWrapPos();
        }
        const int versionCode = intOr(build, "versionCode", defaults.versionCode);
        int code = versionCode;
        if (intField(tr("build.versionCode"), versionCode, code)) {
            edit("versionCode", std::clamp(code, 1, 2100000000), 1);
        }
        helpMarker(tr("build.versionCodeHint"));
        return changed;
    }
    const std::string version = stringOr(build, "version", defaults.version);
    if (textField(tr("build.version"), version, text)) {
        // Правило — как у data::parseProject: части до 65535, иначе game.rccfrg перестал бы разбираться.
        if (data::validGameVersion(text)) {
            m_build.badVersion.clear();
            edit("version", text, defaults.version);
        } else {
            m_build.badVersion = text;
        }
    }
    if (!m_build.badVersion.empty()) {
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextColored(kWarningColor, "%s", trf("build.badVersion", m_build.badVersion, version).c_str());
        ImGui::PopTextWrapPos();
    }
    if (textField(tr("build.author"), stringOr(build, "author"), text)) {
        edit("author", text, "");
    }

    // Файлы игры (решение 1 плана M6d): только нужные или весь проект; «всегда включать».
    ImGui::SeparatorText(tr("build.files"));
    const bool allFiles = stringOr(build, "files", "used") == "all";
    int files = allFiles ? 1 : 0;
    if (ImGui::RadioButton(tr("build.filesUsed"), &files, 0) && allFiles) {
        edit("files", "used", "used");
    }
    ImGui::SameLine();
    if (ImGui::RadioButton(tr("build.filesAll"), &files, 1) && !allFiles) {
        edit("files", "all", "used");
    }
    hintText(tr(allFiles ? "build.filesAllHint" : "build.filesUsedHint"));
    if (allFiles) {
        return changed;
    }
    ImGui::TextUnformatted(tr("build.include"));
    helpMarker(tr("build.includeHint"));
    std::vector<std::string> include;
    if (const JsonDocument* list = fieldOf(build, "include"); list != nullptr && list->is_array()) {
        for (const JsonDocument& entry : *list) {
            if (entry.is_string()) {
                include.push_back(entry.get<std::string>());
            }
        }
    }
    int remove = -1;
    for (std::size_t i = 0; i < include.size(); ++i) {
        ImGui::PushID(static_cast<int>(i));
        ImGui::BulletText("%s", include[i].c_str());
        ImGui::SameLine();
        if (removeButton()) {
            remove = static_cast<int>(i);
        }
        ImGui::PopID();
    }
    if (remove >= 0) {
        include.erase(include.begin() + remove);
        edit("include", include, JsonDocument::array());
    }
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 16.0f);
    ImGui::InputTextWithHint("##include", "assets/extra/", &m_build.include);
    ImGui::SameLine();
    // Путь — как его примет движок (data::parseProject): «\» из проводника Windows — в «/», без «..»,
    // «:» и «/» в начале. Иначе game.rccfrg переставал разбираться, строку не было видно, и сборка
    // отказывала «в проекте ошибки».
    std::string entry = m_build.include;
    std::replace(entry.begin(), entry.end(), '\\', '/');
    const bool validEntry = !entry.empty() && !entry.starts_with('/') && entry.find("..") == std::string::npos &&
                            entry.find(':') == std::string::npos;
    ImGui::BeginDisabled(!validEntry);
    if (ImGui::Button(tr("build.includeAdd"))) {
        include.push_back(entry);
        m_build.include.clear();
        edit("include", include, JsonDocument::array());
    }
    ImGui::EndDisabled();
    if (!m_build.include.empty() && !validEntry) {
        hintText(tr("build.includeInvalid"));
    }
    return changed;
}

void EditorApp::drawBuildWindow() {
    if (!m_build.show || !m_project) {
        m_build.badVersion.clear();
        m_build.badAppId.clear();
        return;
    }
    ImGui::SetNextWindowSize(ImVec2(ImGui::GetFontSize() * 40.0f, ImGui::GetFontSize() * 44.0f),
                             ImGuiCond_FirstUseEver);
    if (m_build.focus > 0) {
        ImGui::SetNextWindowFocus();
        --m_build.focus;
    }
    if (!ImGui::Begin(windowTitle("build.title", "build").c_str(), &m_build.show)) {
        ImGui::End();
        return;
    }
    drawBuilderHeader();
    const gameplay::GameData& game = m_project->game();
    const data::ProjectDef& project = game.project;
    const std::string label = tr("history.buildSettings");
    const std::string projectPath = m_project->projectFileName();
    // Поля игры — общие с разделом «Технологии → Сборка» (M14a): рабочая копия файла проекта, правка — шаг истории.
    const JsonDocument* projectDocument = m_project->document(projectPath);
    JsonDocument working = projectDocument != nullptr ? *projectDocument : JsonDocument::object();
    const bool busy = m_buildRunner.running();
    ImGui::BeginDisabled(busy);

    // Игра: название, значок, версия, автор.
    ImGui::SeparatorText(tr("build.game"));
    ImGui::TextUnformatted(trf("build.titleLine", game.text(project.title), build::gameFileName(project)).c_str());
    helpMarker(tr("build.titleHint"));
    if (projectDocument != nullptr) {
        drawGameIcon(tr("build.icon"), working, projectKeyOrder());
        drawBuildFields(working, false);
    }

    // Платформы.
    ImGui::SeparatorText(tr("build.platforms"));
    EditorSettings::BuildPrefs& prefs = buildPrefs();
    const build::BuildResources resources = build::defaultBuildResources();
    for (const build::Platform platform : kPlatforms) {
        const std::string key(build::platformKey(platform));
        const std::string& need = platform == build::Platform::Windows ? resources.windowsPlayer
                                  : platform == build::Platform::Linux ? resources.linuxPlayer
                                                                       : resources.androidTemplate;
        const bool available = core::fileExists(need);
        bool checked = std::find(prefs.platforms.begin(), prefs.platforms.end(), key) != prefs.platforms.end();
        ImGui::BeginDisabled(!available);
        if (ImGui::Checkbox(tr(("build.platform." + key).c_str()), &checked)) {
            if (checked) {
                prefs.platforms.push_back(key);
            } else {
                std::erase(prefs.platforms, key);
            }
        }
        ImGui::EndDisabled();
        if (!available) {
            ImGui::SameLine();
            ImGui::TextDisabled("%s", tr("build.noPlayerShort"));
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
                ImGui::SetTooltip("%s", trf("build.noPlayer", need).c_str());
            }
            std::erase(prefs.platforms, key);
        }
    }

    // Android: ID пакета, номер версии, x86_64, ключ, JDK и SDK.
    if (std::find(prefs.platforms.begin(), prefs.platforms.end(), "android") != prefs.platforms.end()) {
        ImGui::SeparatorText(tr("build.android"));
        if (projectDocument != nullptr) {
            drawBuildFields(working, true);
        }
        ImGui::Checkbox(tr("build.x86"), &prefs.androidX86);
        int key = prefs.ownKey ? 1 : 0;
        if (ImGui::RadioButton(tr("build.keyDebug"), &key, 0)) {
            prefs.ownKey = false;
        }
        ImGui::SameLine();
        if (ImGui::RadioButton(tr("build.keyOwn"), &key, 1)) {
            prefs.ownKey = true;
        }
        if (!prefs.ownKey) {
            hintText(tr("build.keyDebugHint"));
        } else {
            ImGui::InputText(tr("build.keystore"), &prefs.keystore);
            ImGui::InputText(tr("build.keyAlias"), &prefs.keyAlias);
            ImGui::InputText(tr("build.keyPassword"), &m_build.password, ImGuiInputTextFlags_Password);
            ImGui::InputText(tr("build.keyPassword2"), &m_build.keyPassword, ImGuiInputTextFlags_Password);
            hintText(tr("build.keyOwnHint"));
            if (ImGui::Button(tr("build.createKey"))) {
                m_build.createKey = {};
                m_build.createKey.open = true;
                m_build.createKey.alias = "release";
                m_build.createKey.name = game.text(project.title);
                m_build.createKey.path = m_settingsDir + "keys/" + build::gameFileName(project) + ".keystore";
            }
        }
        // JDK и Build-Tools.
        const build::AndroidTools& tools = m_build.tools;
        if (tools.java.empty()) {
            ImGui::TextColored(kErrorColor, "%s", tr("build.noJdk"));
        } else {
            ImGui::TextColored(kOkColor, "%s", trf("build.jdk", std::to_string(tools.javaVersion), tools.java).c_str());
        }
        if (tools.apksignerJar.empty()) {
            ImGui::TextColored(kErrorColor, "%s", tr("build.noSdk"));
        } else {
            ImGui::TextColored(kOkColor, "%s", trf("build.sdk", tools.buildTools, tools.sdk).c_str());
        }
        for (const std::string& note : tools.notes) {
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextDisabled("— %s", note.c_str());
            ImGui::PopTextWrapPos();
        }
        if (ImGui::TreeNode(tr("build.toolPaths"))) {
            ImGui::InputTextWithHint(tr("build.jdkPath"), tr("build.auto"), &m_settings.jdk);
            ImGui::InputTextWithHint(tr("build.sdkPath"), tr("build.auto"), &m_settings.androidSdk);
            ImGui::TreePop();
        }
        if (ImGui::Button(tr("build.rescan"))) {
            m_build.tools = build::findAndroidTools(m_settings.jdk, m_settings.androidSdk);
            saveSettings(m_settingsDir, m_settings);
        }
    }

    // Папка сборки и запуск.
    ImGui::SeparatorText(tr("build.output"));
    ImGui::InputTextWithHint(tr("build.outDir"), build::buildOutDir(m_project->paths(), {}).c_str(), &prefs.outDir);
    ImGui::EndDisabled();
    if (projectDocument != nullptr && working != *projectDocument) {
        commitObject(projectPath, JsonPointer(), working, label);
    }
    const bool keyMissing =
        std::find(prefs.platforms.begin(), prefs.platforms.end(), "android") != prefs.platforms.end() && prefs.ownKey &&
        (prefs.keystore.empty() || prefs.keyAlias.empty() || m_build.password.empty());
    if (busy) {
        if (ImGui::Button(tr("build.stop"), ImVec2(ImGui::GetFontSize() * 9.0f, 0.0f))) {
            m_buildRunner.stop();
        }
        ImGui::SameLine();
        ImGui::TextDisabled("%s", tr("build.running"));
    } else {
        ImGui::BeginDisabled(prefs.platforms.empty() || keyMissing);
        if (ImGui::Button(tr("build.start"), ImVec2(ImGui::GetFontSize() * 9.0f, 0.0f))) {
            startBuild();
        }
        ImGui::EndDisabled();
        if (keyMissing) {
            ImGui::SameLine();
            ImGui::TextColored(kWarningColor, "%s", tr("build.keyMissing"));
        }
    }
    const std::string outDir =
        m_build.outDir.empty() ? build::buildOutDir(m_project->paths(), prefs.outDir) : m_build.outDir;
    ImGui::SameLine();
    if (ImGui::Button(tr("build.openFolder"))) {
        (void)core::createDirectories(outDir);
        core::openInSystem(outDir);
    }
    if (m_buildRunner.finished() && m_buildRunner.exitCode() == 0) {
        ImGui::SameLine();
        if (ImGui::Button(tr("build.openReport"))) {
            core::openInSystem(outDir + "/build-report.md");
        }
    }
    if (!m_build.message.empty()) {
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextColored(kWarningColor, "%s", m_build.message.c_str());
        ImGui::PopTextWrapPos();
    }
    if (m_buildRunner.finished()) {
        if (m_buildRunner.exitCode() == 0) {
            ImGui::TextColored(kOkColor, "%s", tr("build.done"));
        } else {
            ImGui::TextColored(kErrorColor, "%s", tr("build.failed"));
        }
    }

    // Ход сборки.
    if (!m_buildRunner.lines().empty()) {
        ImGui::BeginChild("##buildLog", ImVec2(0.0f, 0.0f), ImGuiChildFlags_Borders);
        ImGui::PushTextWrapPos(0.0f);
        for (const std::string& line : m_buildRunner.lines()) {
            const BuildLineKind kind = buildLineKind(line);
            if (kind == BuildLineKind::Error) {
                ImGui::TextColored(kErrorColor, "%s", line.c_str());
            } else if (kind == BuildLineKind::Warning) {
                ImGui::TextColored(kWarningColor, "%s", line.c_str());
            } else if (line.starts_with("[")) {
                ImGui::TextUnformatted(line.c_str());
            } else {
                ImGui::TextDisabled("%s", line.c_str());
            }
        }
        ImGui::PopTextWrapPos();
        if (busy || m_build.scroll) {
            ImGui::SetScrollHereY(1.0f);
            m_build.scroll = busy;
        }
        ImGui::EndChild();
    }
    ImGui::End();
    drawCreateKeyModal();
}

void EditorApp::drawCreateKeyModal() {
    CreateKeyDialog& dialog = m_build.createKey;
    if (dialog.open) {
        ImGui::OpenPopup("###createKey");
        dialog.open = false;
    }
    ImGui::SetNextWindowSize(ImVec2(ImGui::GetFontSize() * 32.0f, 0.0f), ImGuiCond_Appearing);
    const std::string title = std::string(tr("build.createKeyTitle")) + "###createKey";
    if (!ImGui::BeginPopupModal(title.c_str(), nullptr)) {
        return;
    }
    ImGui::InputText(tr("build.keystore"), &dialog.path);
    ImGui::InputText(tr("build.keyAlias"), &dialog.alias);
    ImGui::InputText(tr("build.keyName"), &dialog.name);
    ImGui::InputText(tr("build.keyPassword"), &dialog.password, ImGuiInputTextFlags_Password);
    ImGui::InputText(tr("build.keyRepeat"), &dialog.repeat, ImGuiInputTextFlags_Password);
    hintText(tr("build.createKeyHint"));
    const bool ready = !dialog.path.empty() && !dialog.alias.empty() && dialog.password.size() >= 6 &&
                       dialog.password == dialog.repeat;
    if (dialog.password.size() > 0 && dialog.password.size() < 6) {
        ImGui::TextColored(kErrorColor, "%s", tr("build.keyShort"));
    } else if (dialog.password != dialog.repeat && !dialog.repeat.empty()) {
        ImGui::TextColored(kErrorColor, "%s", tr("build.keyMismatch"));
    }
    if (!dialog.error.empty()) {
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextColored(kErrorColor, "%s", dialog.error.c_str());
        ImGui::PopTextWrapPos();
    }
    ImGui::Separator();
    ImGui::BeginDisabled(!ready);
    if (ImGui::Button(tr("build.create"), ImVec2(ImGui::GetFontSize() * 7.0f, 0.0f))) {
        // Имя — значение CN в -dname keytool (X.500, RFC 2253): спецсимволы «, + = " \ ; < >», «#» в начале
        // и пробелы по краям экранируются «\», иначе keytool не разбирает имя («Кошки + собаки»).
        std::string name;
        const std::string& source = dialog.name;
        for (std::size_t i = 0; i < source.size(); ++i) {
            const char c = source[i];
            const bool special = std::string_view(",+=\"\\;<>").find(c) != std::string_view::npos;
            const bool edge = (c == '#' && i == 0) || (c == ' ' && (i == 0 || i + 1 == source.size()));
            if (special || edge) {
                name += '\\';
            }
            name += c;
        }
        const std::size_t slash = dialog.path.find_last_of("/\\");
        if (slash != std::string::npos) {
            (void)core::createDirectories(dialog.path.substr(0, slash));
        }
        if (build::createKeystore(m_build.tools, dialog.path, dialog.alias, "CN=" + name, dialog.password,
                                  dialog.error)) {
            EditorSettings::BuildPrefs& prefs = buildPrefs();
            prefs.ownKey = true;
            prefs.keystore = dialog.path;
            prefs.keyAlias = dialog.alias;
            m_build.password = dialog.password;
            m_build.keyPassword.clear();
            saveSettings(m_settingsDir, m_settings);
            RCCFRG_LOG_INFO("editor", "Ключ подписи создан: %s («%s»)", dialog.path.c_str(), dialog.alias.c_str());
            dialog = {};
            ImGui::CloseCurrentPopup();
        }
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button(tr("modal.cancel"), ImVec2(ImGui::GetFontSize() * 7.0f, 0.0f)) ||
        (ImGui::IsKeyPressed(ImGuiKey_Escape) && !ImGui::GetIO().WantTextInput)) {
        dialog = {};
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

} // namespace rccfrg::editor
