// Окна разделов строки engineer (шаг M14a): «База данных», «Геймплей», «Технологии» и «Графика» — один каркас.
// Слева — разделы (у окон с разделами полей — ещё поиск по разделам и надписям их полей), у раздела записей под
// ними — список записей; справа — форма раздела. Какие разделы в каком окне — section_windows.hpp (editor_core).
//
// Раздел полей правит «Систему» (data/database/system.json) и файл проекта (game.rccfrg) по описаниям полей прежних
// форм: рабочая копия файла, изменилась — пишется в документ одним шагом истории; незнакомые ключи файла остаются.

#include "db_widgets.hpp"
#include "editor_app.hpp"

#include <rccfrg/core/file.hpp>
#include <rccfrg/editor/terms.hpp>

#include <imgui.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <string>

namespace rccfrg::editor {

namespace {

// Строка для поиска без учёта регистра: латиница и кириллица (UTF-8) — строчными.
std::string foldCase(std::string_view text) {
    std::string result;
    result.reserve(text.size());
    for (std::size_t i = 0; i < text.size(); ++i) {
        const auto c = static_cast<unsigned char>(text[i]);
        if (c >= 'A' && c <= 'Z') {
            result.push_back(static_cast<char>(c - 'A' + 'a'));
            continue;
        }
        if (c == 0xD0 && i + 1 < text.size()) {
            const auto next = static_cast<unsigned char>(text[i + 1]);
            if (next >= 0x90 && next <= 0x9F) { // А–П → а–п
                result.push_back(static_cast<char>(0xD0));
                result.push_back(static_cast<char>(next + 0x20));
                ++i;
                continue;
            }
            if (next >= 0xA0 && next <= 0xAF) { // Р–Я → р–я
                result.push_back(static_cast<char>(0xD1));
                result.push_back(static_cast<char>(next - 0x20));
                ++i;
                continue;
            }
            if (next == 0x81) { // Ё → ё
                result.push_back(static_cast<char>(0xD1));
                result.push_back(static_cast<char>(0x91));
                ++i;
                continue;
            }
        }
        result.push_back(static_cast<char>(c));
    }
    return result;
}

bool fieldsMatch(std::span<const DbField> fields, const std::string& search) {
    return std::any_of(fields.begin(), fields.end(), [&](const DbField& field) {
        const std::string key = "dbfield." + std::string(field.label);
        return foldCase(tr(key.c_str())).find(search) != std::string::npos || fieldsMatch(field.children, search);
    });
}

} // namespace

// ---------------------------------------------------------------------------------------------
// Навигация (решение 8 плана M14)

bool EditorApp::openSection(SectionWindow window, std::string_view page, int id, std::string field) {
    const WindowPage* target = findPage(window, page);
    if (target == nullptr) {
        return false;
    }
    SectionWindowState& state = windowState(window);
    state.show = true;
    state.focus = 3;
    if (state.page != target->id) {
        state.json.clear();
    }
    state.page = std::string(target->id);
    state.pageSearch.clear();
    if (target->kind == PageKind::Records) {
        state.record = id;
        state.search.clear();
        state.scrollToRecord = true;
    }
    // Поле подсвечивается по «.<ключ>» в пути (drawDbField): у поля верхнего уровня («gold», «font») точки нет — она
    // дописывается; у вложенного («battle.attackSkill») подсвечивается само поле, а не весь объект.
    const bool topLevel = !field.empty() && field.find_first_of(".[") == std::string::npos;
    state.focusField = topLevel ? "." + field : std::move(field);
    return true;
}

void EditorApp::openRecord(DbSection section, int id, std::string field) {
    if (const WindowPage* page = sectionPage(section)) {
        (void)openSection(page->window, page->id, id, std::move(field));
    } else if (section == DbSection::System) {
        (void)openField(FieldFile::System, {}, {}, std::move(field));
    }
}

bool EditorApp::openField(FieldFile file, const std::string& key, const std::string& subkey, std::string field) {
    const WindowPage* page = key.empty() ? nullptr : fieldPage(file, key, subkey);
    if (page == nullptr) {
        // Поле без раздела (ошибка о файле целиком): «Система» — первый раздел «Геймплея», проект — «Технологии».
        page = &windowPages(file == FieldFile::System ? SectionWindow::Gameplay : SectionWindow::Technology).front();
    }
    return openSection(page->window, page->id, 0, std::move(field));
}

const WindowPage& EditorApp::currentPage(SectionWindow window) {
    const SectionWindowState& state = windowState(window);
    if (const WindowPage* page = findPage(window, state.page)) {
        return *page;
    }
    return windowPages(window).front();
}

std::optional<DbSection> EditorApp::drawnRecordSection() {
    for (std::size_t i = 0; i < kSectionWindowCount; ++i) {
        if (&m_windows[i] == m_win) {
            const WindowPage& page = currentPage(static_cast<SectionWindow>(i));
            if (page.kind == PageKind::Records) {
                return page.records;
            }
        }
    }
    return std::nullopt;
}

std::string EditorApp::fieldFilePath(FieldFile file) const {
    return file == FieldFile::System ? sectionPath(DbSection::System) : m_project->projectFileName();
}

// ---------------------------------------------------------------------------------------------
// Окно

void EditorApp::drawSectionWindow(SectionWindow window) {
    SectionWindowState& state = windowState(window);
    m_win = &state;
    const std::string id(windowId(window));
    const std::string titleKey = "panel." + id;
    focusWindowFrames(state.focus, ("###" + id).c_str());
    // Окна возможностей — чуть меньше и сдвинуты: открытые вместе, они не закрывают друг друга целиком.
    const float shift = 0.03f * static_cast<float>(static_cast<int>(window));
    defaultWindowRect(0.12f + shift, 0.04f + shift, 0.76f - shift, 0.88f - shift);
    if (!ImGui::Begin(windowTitle(titleKey.c_str(), id.c_str()).c_str(), &state.show)) {
        ImGui::End();
        m_win = &m_windows[0];
        return;
    }
    const WindowPage& page = currentPage(window);
    drawPageList(window, page);
    ImGui::SameLine();
    beginScrollArea("form", ImVec2(0.0f, 0.0f));
    // Раздел сменился в списке — форма этого кадра уже нового.
    drawPageForm(currentPage(window));
    endScrollArea();
    ImGui::End();
    m_win = &m_windows[0];
}

bool EditorApp::pageMatches(const WindowPage& page, const std::string& search) {
    if (search.empty()) {
        return true;
    }
    const std::string folded = foldCase(search);
    if (foldCase(tr(pageTitleKey(page).c_str())).find(folded) != std::string::npos) {
        return true;
    }
    return std::any_of(page.groups.begin(), page.groups.end(),
                       [&](const FieldGroup& group) { return fieldsMatch(group.fields, folded); });
}

void EditorApp::drawPageList(SectionWindow window, const WindowPage& current) {
    SectionWindowState& state = *m_win;
    const float left = ImGui::GetFontSize() * 15.0f;
    ImGui::BeginChild("sections", ImVec2(left, 0.0f), ImGuiChildFlags_ResizeX | ImGuiChildFlags_Borders);
    // Поиск по разделам — в окнах возможностей; в «Базе данных» — только поиск записей, как прежде.
    if (window != SectionWindow::Database) {
        ImGui::SetNextItemWidth(-1.0f);
        ImGui::InputTextWithHint("##pageSearch", tr("section.search"), &state.pageSearch);
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("%s", tr("section.searchHint"));
        }
    }
    bool any = false;
    for (const WindowPage& page : windowPages(window)) {
        if (!pageMatches(page, state.pageSearch)) {
            continue;
        }
        any = true;
        // Раздел выключенной возможности (M14b) — бледный.
        const bool off = !page.feature.empty() && !featureOn(page.feature);
        if (off) {
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        }
        const bool clicked = ImGui::Selectable(tr(pageTitleKey(page).c_str()), &page == &current);
        if (off) {
            ImGui::PopStyleColor();
            if (ImGui::IsItemHovered()) {
                const data::FeatureInfo* feature = data::findFeature(page.feature);
                ImGui::SetTooltip(
                    "%s",
                    trf("features.off", data::featureTitle(*feature), data::featureAreaTitle(feature->area)).c_str());
            }
        }
        if (clicked && &page != &current) {
            state.page = std::string(page.id);
            state.json.clear();
            if (page.kind == PageKind::Records) {
                state.search.clear();
            }
        }
    }
    if (!any) {
        ImGui::TextDisabled("%s", tr("section.notFound"));
    }
    ImGui::Separator();
    if (current.kind == PageKind::Records) {
        drawRecordList(current.records);
    } else if (current.kind == PageKind::CommonEvents) {
        drawCommonEventList();
    }
    ImGui::EndChild();
}

void EditorApp::drawPageForm(const WindowPage& page) {
    // Возможность раздела выключена (M14b): форма серая, сверху — «Включить» и переход к выключателю.
    const bool off = !page.feature.empty() && beginFeatureBlock(page.feature);
    switch (page.kind) {
    case PageKind::Records:
        drawRecordForm(page.records);
        break;
    case PageKind::CommonEvents:
        drawCommonEventForm();
        break;
    case PageKind::Names:
        drawNamesTable();
        break;
    case PageKind::Fields:
        drawFieldsPage(page);
        break;
    case PageKind::PluginShaders:
        drawPluginShadersPage();
        break;
    }
    endFeatureBlock(off);
}

// ---------------------------------------------------------------------------------------------
// Раздел полей

void EditorApp::drawFieldsPage(const WindowPage& page) {
    ImGui::TextUnformatted(tr(pageTitleKey(page).c_str()));
    std::string files;
    for (const FieldGroup& group : page.groups) {
        const std::string path = fieldFilePath(group.file);
        if (files.find(path) == std::string::npos) {
            files += (files.empty() ? "" : " · ") + path;
        }
    }
    ImGui::SameLine();
    ImGui::TextDisabled("%s", files.c_str());
    ImGui::SameLine(ImGui::GetContentRegionAvail().x + ImGui::GetCursorPosX() - ImGui::GetFontSize() * 5.0f);
    ImGui::Checkbox("JSON", &m_win->showJson);
    ImGui::Separator();
    for (std::size_t i = 0; i < page.groups.size(); ++i) {
        ImGui::PushID(static_cast<int>(i));
        drawFieldGroup(page, page.groups[i]);
        ImGui::PopID();
    }
}

void EditorApp::drawFieldGroup(const WindowPage& page, const FieldGroup& group) {
    const std::string path = fieldFilePath(group.file);
    const JsonDocument* current = m_project->document(path);
    // Ошибки проекта в полях группы — над ними.
    for (const DbField& field : group.fields) {
        drawObjectIssues(path, std::string(field.key));
    }
    if (m_win->showJson && page.groups.size() > 1) {
        ImGui::SeparatorText(path.c_str());
    }
    // Файл с ошибкой JSON — не «файла нет»: раздел по умолчанию затёр бы его при сохранении.
    if (current == nullptr && drawBrokenFile(path)) {
        return;
    }
    if (current == nullptr) {
        if (group.file != FieldFile::System) {
            return;
        }
        ImGui::TextDisabled("%s", tr("db.noSection"));
        if (ImGui::Button(tr("db.createSection"))) {
            Transaction create(*m_project, tr("db.section.system"), {path});
            std::string error;
            if (m_project->createDocument(path, newSectionDocument(DbSection::System), error)) {
                create.commit(m_history);
            } else {
                create.cancel();
                showError(error);
            }
        }
        return;
    }
    if (m_win->showJson) {
        drawRecordJson(group.file == FieldFile::System ? std::optional(DbSection::System) : std::nullopt, path,
                       JsonPointer());
        return;
    }
    const std::span<const std::string_view> order =
        group.file == FieldFile::System ? sectionDesc(DbSection::System).keyOrder : projectKeyOrder();
    JsonDocument document = *current;
    m_dbTextWrites.clear();
    ImGui::PushItemWidth(std::min(ImGui::GetFontSize() * 18.0f, ImGui::GetContentRegionAvail().x * 0.6f));
    drawDbFields(group.fields, order, document);
    ImGui::PopItemWidth();
    if (document != *current || !m_dbTextWrites.empty()) {
        commitObject(path, JsonPointer(), document, trf("history.editSection", tr(pageTitleKey(page).c_str())));
    }
}

// ---------------------------------------------------------------------------------------------
// «Графика → Шейдеры плагинов» (M13e)

void EditorApp::drawPluginShadersPage() {
    ImGui::TextUnformatted(tr("section.shaders"));
    ImGui::Separator();
    hintText(tr("section.shadersHint"));
    const auto shaders = projectShaders(std::nullopt);
    if (shaders.empty()) {
        ImGui::TextDisabled("%s", tr("section.shadersNone"));
    }
    if (!shaders.empty() && ImGui::BeginTable("shaders", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH)) {
        ImGui::TableSetupColumn(tr("section.shaderName"), ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn(tr("section.shaderKind"), ImGuiTableColumnFlags_WidthFixed,
                                ImGui::GetFontSize() * 9.0f);
        ImGui::TableSetupColumn(tr("section.shaderPlugin"), ImGuiTableColumnFlags_WidthFixed,
                                ImGui::GetFontSize() * 9.0f);
        ImGui::TableSetupColumn(tr("section.shaderState"), ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableHeadersRow();
        for (const auto& [plugin, shader] : shaders) {
            ImGui::PushID(shader->id.c_str());
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(shader->title().c_str());
            ImGui::TextDisabled("%s", shader->id.c_str());
            ImGui::TableNextColumn();
            const char* kind = shader->kind == data::PluginShaderKind::Material
                                   ? tr("plugins.shaderMaterial")
                                   : tr(shader->target == data::PluginShaderTarget::Screen ? "plugins.shaderScreen"
                                                                                           : "plugins.shaderWorld");
            ImGui::TextWrapped("%s", kind);
            ImGui::TableNextColumn();
            if (ImGui::SmallButton(plugin->id.c_str())) {
                m_showPlugins = true;
                m_focusPlugins = 3;
                m_pluginSelected = plugin->id;
            }
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("%s", tr("section.shaderOpenPlugin"));
            }
            ImGui::TableNextColumn();
            const shaders::PluginShaderStatus* status = shaderStatus(shader->id);
            if (status == nullptr) {
                ImGui::TextDisabled("%s", tr("plugins.shaderPending"));
            } else if (status->ok()) {
                ImGui::TextColored(ImVec4(0.55f, 0.85f, 0.55f, 1.0f), "%s",
                                   trf("plugins.shaderOk", status->spv).c_str());
            } else {
                ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(255, 130, 115, 255));
                if (!status->fileError.empty()) {
                    ImGui::TextWrapped("%s", status->fileError.c_str());
                }
                for (const shaders::ShaderError& error : status->errors) {
                    ImGui::TextWrapped("%s", shaders::formatShaderError(status->source, error).c_str());
                }
                ImGui::PopStyleColor();
            }
            if (ImGui::SmallButton(tr("plugins.shaderOpen"))) {
                (void)core::openInSystem(
                    m_project->paths().resolve("plugins/" + plugin->id + "/" + std::string(shader->file)));
            }
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
}

} // namespace rccfrg::editor
