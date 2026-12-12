// Проверка проекта (решения 4 и 5 плана M5c): панель «Проверка» — ошибки проекта по одной на файл
// (EditorProject::issues), щелчок открывает место ошибки: событие и команду карты или общего события,
// запись базы данных и поле, тайлсет, строку, иначе — JSON файла целиком. Проверка — при открытии,
// после правок (с задержкой), при сохранении и кнопкой; плейтест при ошибках — с вопросом.

#include "editor_app.hpp"

#include <rccfrg/core/file.hpp>
#include <rccfrg/core/log.hpp>
#include <rccfrg/core/message.hpp>
#include <rccfrg/editor/terms.hpp>
#include <rccfrg/editor/tilemap_documents.hpp>

#include <SDL3/SDL.h>
#include <imgui.h>
#include <imgui_internal.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <cstdlib>
#include <set>

namespace rccfrg::editor {

namespace {

// Предупреждения «Проверки» (M14b) — янтарным, ошибки — красным.
constexpr ImVec4 kWarningColor{1.0f, 0.8f, 0.4f, 1.0f};

} // namespace

namespace {

// Ключи, под которыми в команде лежат вложенные списки команд.
const std::set<std::string, std::less<>> kListKeys = {"commands", "then", "else", "win", "escape", "lose"};

bool isNumber(const std::string& token) {
    return !token.empty() && std::all_of(token.begin(), token.end(), [](char c) { return c >= '0' && c <= '9'; });
}

// Самая глубокая команда на пути: список и номер в нём.
std::optional<std::pair<JsonPointer, std::size_t>> innermostCommand(const std::vector<std::string>& tokens) {
    std::optional<std::pair<JsonPointer, std::size_t>> found;
    for (std::size_t i = 0; i + 1 < tokens.size(); ++i) {
        if (kListKeys.contains(tokens[i]) && isNumber(tokens[i + 1])) {
            found = std::make_pair(pointerFromTokens(std::span(tokens).first(i + 1)),
                                   static_cast<std::size_t>(std::atoi(tokens[i + 1].c_str())));
        } else if (tokens[i] == "branches" && i + 2 < tokens.size() && isNumber(tokens[i + 1]) &&
                   isNumber(tokens[i + 2])) {
            found = std::make_pair(pointerFromTokens(std::span(tokens).first(i + 2)),
                                   static_cast<std::size_t>(std::atoi(tokens[i + 2].c_str())));
        }
    }
    return found;
}

} // namespace

// ---------------------------------------------------------------------------------------------
// Проверка после правок

void EditorApp::checkAfterEdits() {
    if (!m_project) {
        return;
    }
    // Итог фоновой проверки — в начале кадра: данные игры и ошибки меняются до того, как их читают панели.
    (void)m_project->finishCheck();
    const std::uint64_t edits = m_project->editCount();
    if (edits == m_project->checkedEdit()) {
        return;
    }
    const std::uint64_t now = SDL_GetTicks();
    if (edits != m_lastEdit) {
        m_lastEdit = edits;
        m_lastEditTime = now;
        return;
    }
    // Пока идёт мазок, данные проверяются позже: проверка перечитывает всё. Проверка — в фоне (M7b): после её
    // конца правки, сделанные во время неё, проверит следующая.
    if (now - m_lastEditTime >= 400 && !m_stroke.active() && !m_tilemapper.stroke.active()) {
        (void)m_project->startCheck();
    }
}

// ---------------------------------------------------------------------------------------------
// Переход к месту

std::string EditorApp::mapIdByFile(const std::string& file) {
    if (!file.starts_with(kMapsDir)) {
        return {};
    }
    const std::string name = file.substr(kMapsDir.size());
    for (const data::MapIndexEntry& entry : mapIndex().maps) {
        if (entry.file == name) {
            return entry.id;
        }
    }
    return {};
}

std::string EditorApp::siteLabel(const std::string& file, const JsonPointer& pointer) {
    const std::vector<std::string> tokens = pointerTokens(pointer);
    const JsonDocument* document = m_project->document(file);
    // Название команды, в которой место.
    std::string command;
    if (document != nullptr) {
        if (const auto inner = innermostCommand(tokens)) {
            if (const JsonDocument* value = resolve(*document, inner->first / inner->second)) {
                const std::string key = "cmd." + stringOr(*value, "cmd");
                command = trf("site.command", tr(key.c_str()));
            }
        }
    }
    if (const std::string mapId = mapIdByFile(file); !mapId.empty()) {
        std::string label = trf("site.map", mapDisplayName(mapId));
        if (tokens.size() >= 2 && tokens[0] == "events" && document != nullptr) {
            const JsonDocument* event = resolve(*document, JsonPointer("/events/" + tokens[1]));
            if (event != nullptr) {
                label += " · " + trf("site.event", std::to_string(intOr(*event, "id", 0)), stringOr(*event, "name"));
            }
            if (tokens.size() >= 4 && tokens[2] == "pages") {
                label += " · " + trf("site.page", std::to_string(std::atoi(tokens[3].c_str()) + 1));
            }
        } else if (!tokens.empty() && tokens[0] == "encounters") {
            label += " · " + std::string(tr("site.encounters"));
        }
        return label + command;
    }
    if (file.starts_with("data/common-events/") && file != kCommonIndexPath) {
        const int id = std::atoi(file.substr(std::string_view("data/common-events/").size()).c_str());
        const std::string name = document != nullptr ? stringOr(*document, "name") : std::string();
        return trf("site.common", std::to_string(id), name) + command;
    }
    if (const std::optional<DbSection> section = sectionByPath(file)) {
        const DbSectionDesc& desc = sectionDesc(*section);
        const std::string sectionKey = "db.section." + std::string(desc.id);
        std::string label = tr(sectionKey.c_str());
        if (desc.isList() && tokens.size() >= 2 && tokens[0] == desc.listKey && document != nullptr) {
            if (const JsonDocument* record = resolve(*document, pointerFromTokens(std::span(tokens).first(2)))) {
                label +=
                    " · " + recordLabel(*record, [this](std::string_view value) { return m_project->text(value); });
            }
        }
        return label + command + " · " + enginePath(pointer);
    }
    return file + (pointer.empty() ? std::string() : " · " + enginePath(pointer));
}

void EditorApp::openSite(const std::string& file, const JsonPointer& pointer) {
    const std::vector<std::string> tokens = pointerTokens(pointer);
    const JsonDocument* document = m_project->document(file);
    // Команда на пути — выделена в списке команд (список этого события и страницы — уже «текущий»,
    // иначе список сбросил бы выделение при первой отрисовке).
    const auto selectCommand = [&](const JsonPointer& root) {
        m_listPath = file;
        m_listRoot = root;
        m_commandSelection = {};
        m_commandCursor = -1;
        if (const auto inner = innermostCommand(tokens)) {
            m_commandSelection = {inner->first, inner->second, inner->second, true};
            m_selectionAnchor = inner->second;
            m_scrollToCursor = true;
        }
    };
    if (const std::string mapId = mapIdByFile(file); !mapId.empty()) {
        selectMap(mapId);
        if (tokens.size() >= 2 && tokens[0] == "events" && document != nullptr) {
            const JsonDocument* event = resolve(*document, JsonPointer("/events/" + tokens[1]));
            if (event != nullptr) {
                const int page = tokens.size() >= 4 && tokens[2] == "pages" ? std::atoi(tokens[3].c_str()) : 0;
                m_event = {EventTarget::Kind::Map, mapId, intOr(*event, "id", 0), page};
                m_selectedEvent = m_event.id;
                m_layer = kEventsLayer;
                m_showEvent = true;
                m_focusEvent = 3;
                m_selectPage = true;
                selectCommand(JsonPointer("/events/" + tokens[1] + "/pages/" + std::to_string(page) + "/commands"));
            }
        }
        return;
    }
    if (file.starts_with("data/common-events/") && file != kCommonIndexPath) {
        // Запись в разделе «Общие события» базы данных; ошибка в команде — ещё и окно «Событие» с командой
        // (решение 3 плана M10: название, запуск и переключатель — в форме раздела, команды — в окне события).
        const int id = std::atoi(file.substr(std::string_view("data/common-events/").size()).c_str());
        openCommonEventRecord(id);
        if (!tokens.empty() && tokens[0] == "commands") {
            openCommonEvent(id);
            m_selectPage = true;
            selectCommand(JsonPointer("/commands"));
        }
        return;
    }
    // Ошибка в странице боевого события группы — в панели «Событие» (решение 1 плана M6b).
    if (sectionByPath(file) == DbSection::Troops && tokens.size() >= 4 && tokens[0] == "troops" &&
        tokens[2] == "pages" && document != nullptr) {
        if (const JsonDocument* troop = resolve(*document, JsonPointer("/troops/" + tokens[1]))) {
            const int page = std::atoi(tokens[3].c_str());
            openTroopEvents(intOr(*troop, "id", 0), page);
            selectCommand(JsonPointer("/troops/" + tokens[1] + "/pages/" + std::to_string(page) + "/commands"));
            return;
        }
    }
    // «Система» (M14a): поле — в разделе окна, который его правит (блок "time" поделён: кривая — «Графика»).
    if (sectionByPath(file) == DbSection::System) {
        (void)openField(FieldFile::System, tokens.empty() ? std::string() : tokens[0],
                        tokens.size() >= 2 ? tokens[1] : std::string(), enginePath(pointer));
        return;
    }
    if (const std::optional<DbSection> section = sectionByPath(file)) {
        const DbSectionDesc& desc = sectionDesc(*section);
        int id = 0;
        if (desc.isList() && tokens.size() >= 2 && tokens[0] == desc.listKey && document != nullptr) {
            if (const JsonDocument* record = resolve(*document, pointerFromTokens(std::span(tokens).first(2)))) {
                id = intOr(*record, "id", 0);
            }
        }
        openRecord(*section, id, enginePath(pointer));
        return;
    }
    // Файл проекта (M14a): поле — его форма в окне разделов; список плагинов — окно «Плагины».
    if (file == m_project->projectFileName() && document != nullptr) {
        if (!tokens.empty() && tokens[0] == "plugins") {
            m_showPlugins = true;
            m_focusPlugins = 3;
            if (tokens.size() >= 2) {
                if (const JsonDocument* entry = resolve(*document, pointerFromTokens(std::span(tokens).first(2)))) {
                    m_pluginSelected = entry->is_string() ? entry->get<std::string>() : stringOr(*entry, "id");
                }
            }
            return;
        }
        const std::string key = tokens.empty() ? std::string() : tokens[0];
        if (!key.empty() && fieldPage(FieldFile::Project, key) != nullptr) {
            (void)openField(FieldFile::Project, key, {}, enginePath(pointer));
            return;
        }
    }
    if (file.starts_with(kTilemapsDir) && file.ends_with(".json")) {
        // Тайлмап (M11a): окно «Тайлмаппер», раздел ошибки (тайлсет — его вкладка).
        const std::string id = file == kTilemapIndexPath
                                   ? std::string()
                                   : file.substr(kTilemapsDir.size(), file.size() - kTilemapsDir.size() - 5);
        openTilemapper(id);
        if (!tokens.empty()) {
            const int section = tokens[0] == "autotiles"     ? 1
                                : tokens[0] == "anitiles"    ? 2
                                : tokens[0] == "shadowtiles" ? 3
                                                             : 0;
            m_tilemapper.section = section;
            m_tilemapper.selectSection = true;
            if (section == 0 && tokens[0] == "tilesets" && tokens.size() >= 2 && document != nullptr) {
                if (const JsonDocument* tileset = resolve(*document, pointerFromTokens(std::span(tokens).first(2)))) {
                    m_tilemapper.tileset = intOr(*tileset, "id", m_tilemapper.tileset);
                }
            }
        }
        return;
    }
    if (file.starts_with("data/strings/")) {
        openStrings(tokens.size() >= 2 && tokens[0] == "strings" ? tokens[1] : std::string());
        return;
    }
    openJsonFile(file);
}

void EditorApp::openIssue(const gameplay::ProjectIssue& issue) {
    // Ошибка шейдера плагина (M13e) — исходник открывается в редакторе кода системы.
    if (std::any_of(m_shaderWatch.statuses.begin(), m_shaderWatch.statuses.end(),
                    [&](const shaders::PluginShaderStatus& status) { return status.source == issue.file; })) {
        (void)core::openInSystem(m_project->paths().resolve(issue.file));
        return;
    }
    // Снаряжение и тайлсеты в старом формате — окно перевода.
    if (issue.file == kLegacyEquipmentPath || issue.file == kLegacyTilesetsPath ||
        (m_project != nullptr && hasLegacyTilesets(*m_project) &&
         issue.message.find(data::legacyProjectMessage()) != std::string::npos)) {
        openMigration();
        return;
    }
    const std::optional<JsonPointer> pointer =
        issue.field.empty() ? std::optional<JsonPointer>(JsonPointer()) : pointerFromEnginePath(issue.field);
    // Файл не разбирается как JSON — только окно файла с текстом.
    if (m_project->document(issue.file) == nullptr) {
        openJsonFile(issue.file);
        return;
    }
    openSite(issue.file, pointer.value_or(JsonPointer()));
}

// ---------------------------------------------------------------------------------------------
// Панель «Проверка»

void EditorApp::drawCheckPanel() {
    focusWindowFrames(m_focusCheck, "###check");
    if (!m_project) {
        if (ImGui::Begin((std::string(tr("panel.check")) + "###check").c_str(), &m_showCheck)) {
            ImGui::TextDisabled("%s", tr("welcome.subtitle"));
        }
        ImGui::End();
        return;
    }
    // Ошибки данных и (M13e) шейдеров плагинов.
    std::vector<gameplay::ProjectIssue> withShaders;
    const std::vector<gameplay::ProjectIssue>* shown = &m_project->issues();
    if (std::vector<gameplay::ProjectIssue> shaderProblems = shaderIssues(); !shaderProblems.empty()) {
        withShaders = *shown;
        withShaders.insert(withShaders.end(), shaderProblems.begin(), shaderProblems.end());
        shown = &withShaders;
    }
    const std::vector<gameplay::ProjectIssue>& issues = *shown;
    // Предупреждения (M14b: выключенные возможности) — после ошибок, другим цветом; сборку и плейтест не держат.
    const std::vector<gameplay::ProjectIssue>& warnings = m_project->warnings();
    const std::string title = !issues.empty()     ? trf("panel.checkCount", std::to_string(issues.size()))
                              : !warnings.empty() ? trf("panel.checkWarnings", std::to_string(warnings.size()))
                                                  : std::string(tr("panel.check"));
    if (!ImGui::Begin((title + "###check").c_str(), &m_showCheck)) {
        ImGui::End();
        return;
    }
    if (ImGui::Button(tr("check.now"))) {
        m_project->refresh();
    }
    ImGui::SameLine();
    const bool pending = m_project->editCount() != m_project->checkedEdit();
    if (issues.empty()) {
        ImGui::TextColored(ImVec4(0.55f, 0.9f, 0.65f, 1.0f), "%s", tr(pending ? "check.pending" : "check.ok"));
    } else {
        ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.45f, 1.0f), "%s",
                           trf("check.count", std::to_string(issues.size())).c_str());
        ImGui::SameLine();
        ImGui::TextDisabled("%s", tr(pending ? "check.pending" : "check.hint"));
    }
    if (!warnings.empty()) {
        ImGui::SameLine();
        ImGui::TextColored(kWarningColor, "%s", trf("check.warningCount", std::to_string(warnings.size())).c_str());
    }
    if (ImGui::BeginTable("issues", 3,
                          ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_ScrollY |
                              ImGuiTableFlags_Resizable)) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn(tr("check.file"), ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 14.0f);
        ImGui::TableSetupColumn(tr("check.where"), ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 18.0f);
        ImGui::TableSetupColumn(tr("check.message"), ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableHeadersRow();
        const gameplay::ProjectIssue* open = nullptr;
        for (std::size_t i = 0; i < issues.size() + warnings.size(); ++i) {
            const bool warning = i >= issues.size();
            const gameplay::ProjectIssue& issue = warning ? warnings[i - issues.size()] : issues[i];
            ImGui::PushID(static_cast<int>(i));
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            if (ImGui::Selectable(issue.file.c_str(), false, ImGuiSelectableFlags_SpanAllColumns)) {
                open = &issue;
            }
            ImGui::TableNextColumn();
            const std::optional<JsonPointer> pointer = pointerFromEnginePath(issue.field);
            ImGui::TextUnformatted(issue.field.empty() || !pointer || m_project->document(issue.file) == nullptr
                                       ? issue.field.c_str()
                                       : siteLabel(issue.file, *pointer).c_str());
            ImGui::TableNextColumn();
            // Сообщение без «файл: поле «…»: » — они уже в первых столбцах. Начало собирается по тем же
            // шаблонам, что и сообщение (data::fieldIssue), на языке редактора: проверка после смены языка
            // запускается заново.
            std::string message = issue.message;
            for (const std::string& prefix :
                 {core::msg("data.inFileField", "{0}: поле «{1}»: {2}", issue.file, issue.field, ""),
                  core::msg("data.inField", "поле «{0}»: {1}", issue.field, ""),
                  core::msg("data.inFile", "{0}: {1}", issue.file, "")}) {
                if (prefix.size() > 2 && message.starts_with(prefix)) {
                    message.erase(0, prefix.size());
                    break;
                }
            }
            if (warning) {
                ImGui::PushStyleColor(ImGuiCol_Text, kWarningColor);
                ImGui::TextWrapped("%s", trf("check.warning", message).c_str());
                ImGui::PopStyleColor();
            } else {
                ImGui::TextWrapped("%s", message.c_str());
            }
            ImGui::PopID();
        }
        ImGui::EndTable();
        if (open != nullptr) {
            openIssue(*open);
        }
    }
    ImGui::End();
}

// ---------------------------------------------------------------------------------------------
// JSON файла целиком (файл проекта, дерево карт и всё, у чего нет своей панели)

void EditorApp::openJsonFile(const std::string& file) {
    m_jsonFile = {};
    m_jsonFile.open = true;
    m_jsonFile.path = file;
    if (std::optional<std::string> text = m_project->jsonText(file, m_jsonFile.parsedOnOpen)) {
        m_jsonFile.text = std::move(*text);
        m_jsonFile.fromFile = true;
    }
    m_jsonFile.revision = m_project->revision(file);
    m_jsonFile.focus = true;
}

bool EditorApp::drawBrokenFile(const std::string& path) {
    if (!m_project->broken(path)) {
        return false;
    }
    ImGui::PushID(path.c_str());
    ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(255, 130, 115, 255));
    ImGui::TextWrapped("%s", trf("check.brokenFile", path).c_str());
    ImGui::PopStyleColor();
    if (ImGui::Button(tr("check.openFile"))) {
        openJsonFile(path);
    }
    ImGui::PopID();
    return true;
}

void EditorApp::drawJsonFileWindow() {
    if (!m_jsonFile.open) {
        return;
    }
    if (m_jsonFile.focus) {
        ImGui::SetNextWindowFocus();
        m_jsonFile.focus = false;
    }
    ImGui::SetNextWindowSize(ImVec2(ImGui::GetFontSize() * 44.0f, ImGui::GetFontSize() * 30.0f),
                             ImGuiCond_FirstUseEver);
    const std::string title = trf("panel.jsonFile", m_jsonFile.path) + "###jsonFile";
    if (!ImGui::Begin(title.c_str(), &m_jsonFile.open)) {
        ImGui::End();
        return;
    }
    for (const gameplay::ProjectIssue& issue : m_project->issues()) {
        if (issue.file == m_jsonFile.path) {
            ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(255, 130, 115, 255));
            ImGui::TextWrapped("%s", issue.message.c_str());
            ImGui::PopStyleColor();
        }
    }
    // Документ правили не здесь (отмена, окно сборки, панель «Плагины»): текст окна устарел. Без правок в
    // окне — перечитать; с правками — «Применить» вернуло бы чужие изменения назад, поэтому выключено.
    // Перенос файла (отмена или повтор переименования) меняет номер правки и у файла с ошибкой JSON.
    const bool stale = m_project->revision(m_jsonFile.path) != m_jsonFile.revision;
    if (stale && !m_jsonFile.dirty) {
        // Текст — документа или байты, которые не разбираются как JSON (их могла вернуть отмена).
        bool parsed = false;
        if (std::optional<std::string> text = m_project->jsonText(m_jsonFile.path, parsed)) {
            m_jsonFile.text = std::move(*text);
            m_jsonFile.parsedOnOpen = parsed;
            m_jsonFile.fromFile = true;
            m_jsonFile.gone = false;
        } else {
            // Файл ушёл: «Применить» создало бы новый файл под этим именем, а исправляемый (и тот, на
            // который ссылаются данные) остался бы с ошибкой под другим.
            m_jsonFile.gone = m_jsonFile.fromFile;
        }
        m_jsonFile.revision = m_project->revision(m_jsonFile.path);
    } else if (stale) {
        ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.35f, 1.0f), "%s", tr("check.jsonStale"));
    }
    if (m_jsonFile.gone) {
        ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.35f, 1.0f), "%s", trf("check.jsonGone", m_jsonFile.path).c_str());
    }
    const float height = std::max(ImGui::GetFontSize() * 8.0f,
                                  ImGui::GetContentRegionAvail().y - ImGui::GetFrameHeightWithSpacing() * 2.5f);
    if (ImGui::InputTextMultiline("##json", &m_jsonFile.text, ImVec2(-1.0f, height),
                                  ImGuiInputTextFlags_AllowTabInput)) {
        m_jsonFile.dirty = true;
    }
    std::string error;
    std::optional<JsonDocument> parsed = data::parseJsonDocument(
        {reinterpret_cast<const std::uint8_t*>(m_jsonFile.text.data()), m_jsonFile.text.size()}, error);
    if (!parsed) {
        ImGui::TextColored(ImVec4(1.0f, 0.5f, 0.45f, 1.0f), "%s", error.c_str());
    }
    ImGui::BeginDisabled(!m_jsonFile.dirty || !parsed || stale || m_jsonFile.gone);
    if (ImGui::Button(tr("db.apply"))) {
        if (m_jsonFile.parsedOnOpen) {
            editDocument(m_jsonFile.path, trf("history.editFile", m_jsonFile.path),
                         [&](JsonDocument& document) { document = *parsed; });
        } else {
            // Файл не разбирался как JSON: «до» шага — его байты, отмена вернёт их (раньше шага не было —
            // отмена с «файла нет» удалила бы файл при сохранении).
            Transaction replace(*m_project, trf("history.editFile", m_jsonFile.path), {m_jsonFile.path});
            m_project->setDocument(m_jsonFile.path, std::move(parsed));
            replace.commit(m_history);
            m_jsonFile.parsedOnOpen = true;
        }
        m_jsonFile.dirty = false;
        m_jsonFile.revision = m_project->revision(m_jsonFile.path);
    }
    ImGui::EndDisabled();
    if (stale) {
        ImGui::SameLine();
        if (ImGui::Button(tr("check.jsonReload"))) {
            m_jsonFile.dirty = false; // следующий кадр перечитает документ
        }
    }
    ImGui::SameLine();
    ImGui::TextDisabled("%s", tr("check.jsonHint"));
    ImGui::End();
}

// ---------------------------------------------------------------------------------------------
// Плейтест при ошибках — с вопросом

void EditorApp::drawPlaytestQuestion() {
    if (m_playtestAsk) {
        ImGui::OpenPopup(tr("modal.playtestIssues.title"));
        m_playtestAsk = false;
    }
    if (!ImGui::BeginPopupModal(tr("modal.playtestIssues.title"), nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        return;
    }
    ImGui::PushTextWrapPos(ImGui::GetFontSize() * 34.0f);
    ImGui::TextUnformatted(trf("modal.playtestIssues.text", std::to_string(m_project->issues().size())).c_str());
    if (!m_project->issues().empty()) {
        ImGui::TextDisabled("%s", m_project->issues().front().message.c_str());
    }
    ImGui::PopTextWrapPos();
    if (ImGui::Button(tr("modal.playtestIssues.run"))) {
        ImGui::CloseCurrentPopup();
        launchPlayer(m_pendingPlaytest);
    }
    ImGui::SameLine();
    if (ImGui::Button(tr("modal.playtestIssues.show"))) {
        ImGui::CloseCurrentPopup();
        m_showCheck = true;
        m_focusCheck = 3;
    }
    ImGui::SameLine();
    if (ImGui::Button(tr("modal.cancel")) || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

} // namespace rccfrg::editor
