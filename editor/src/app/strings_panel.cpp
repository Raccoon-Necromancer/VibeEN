// Строки проекта (M5c): таблица «ключ → текст» языка проекта (data/strings/<язык>.json) с поиском по
// ключу и тексту, места использования с переходом, правка текста, новый ключ, переименование ключа
// со всеми ссылками (references.hpp), удаление неиспользуемых.

#include "editor_app.hpp"

#include <rccfrg/editor/references.hpp>
#include <rccfrg/editor/terms.hpp>

#include <imgui.h>
#include <imgui_internal.h>
#include <imgui_stdlib.h>

#include <algorithm>

namespace rccfrg::editor {

namespace {

bool contains(const std::string& text, const std::string& search) {
    const auto lower = [](std::string value) {
        std::transform(value.begin(), value.end(), value.begin(),
                       [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; });
        return value;
    };
    return search.empty() || lower(text).find(lower(search)) != std::string::npos;
}

} // namespace

void EditorApp::openStrings(const std::string& key) {
    m_showStrings = true;
    m_stringsSearch = key;
    m_stringsSelected = key;
    m_focusStrings = 3;
}

void EditorApp::drawStringsPanel() {
    if (m_focusStrings > 0) {
        --m_focusStrings;
        if (ImGui::FindWindowByName("###strings") != nullptr) {
            ImGui::SetWindowFocus("###strings");
        } else {
            ImGui::SetNextWindowFocus();
        }
    }
    if (!ImGui::Begin(windowTitle("panel.strings", "strings").c_str(), &m_showStrings)) {
        ImGui::End();
        return;
    }
    const std::string path = m_project->stringsPath();
    const JsonDocument* document = m_project->document(path);
    const JsonDocument* table = document != nullptr ? fieldOf(*document, "strings") : nullptr;
    ImGui::TextDisabled("%s", path.c_str());
    drawObjectIssues(path, {});
    if (table == nullptr || !table->is_object()) {
        ImGui::TextDisabled("%s", tr("strings.noTable"));
        ImGui::End();
        return;
    }
    refreshStringUses();
    const auto uses = [&](const std::string& key) {
        const auto it = m_stringUses.find(std::string(data::kStringKeyPrefix) + key);
        return it == m_stringUses.end() ? 0 : it->second;
    };

    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 16.0f);
    ImGui::InputTextWithHint("##search", tr("strings.search"), &m_stringsSearch);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 12.0f);
    ImGui::InputTextWithHint("##newKey", tr("strings.newKeyHint"), &m_stringsNewKey);
    ImGui::SameLine();
    const bool newValid = validStringKey(m_stringsNewKey) && !table->contains(m_stringsNewKey);
    ImGui::BeginDisabled(!newValid);
    if (ImGui::Button(tr("strings.add"))) {
        const std::string key = m_stringsNewKey;
        editDocument(path, trf("history.newString", key), [&](JsonDocument& target) { target["strings"][key] = ""; });
        m_stringsSelected = key;
        m_stringsSearch = key;
        m_stringsNewKey.clear();
    }
    ImGui::EndDisabled();
    if (!m_stringsNewKey.empty() && !newValid && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        ImGui::SetTooltip("%s", tr("strings.badKey"));
    }
    ImGui::SameLine();
    // Неиспользуемые: ни одного "str:ключ" в данных (и {t:ключ} в текстах — проверяется при удалении).
    // Список считается заново только после правок (поиск по всем файлам проекта). Термины движка и
    // строки плагинов используются кодом — они не «неиспользуемые».
    if (m_unusedStringsEdit != m_project->editCount() + 1) {
        m_unusedStringsEdit = m_project->editCount() + 1;
        m_unusedStrings.clear();
        m_pluginStrings = pluginStringKeys(*m_project);
        for (auto it = table->begin(); it != table->end(); ++it) {
            if (uses(it.key()) == 0 && !engineTermKey(it.key()) && !m_pluginStrings.contains(it.key()) &&
                stringKeyUses(*m_project, it.key()).empty()) {
                m_unusedStrings.push_back(it.key());
            }
        }
    }
    const std::vector<std::string> unused = m_unusedStrings;
    ImGui::BeginDisabled(unused.empty());
    if (ImGui::Button(trf("strings.removeUnused", std::to_string(unused.size())).c_str())) {
        editDocument(path, tr("history.removeUnusedStrings"), [&](JsonDocument& target) {
            for (const std::string& key : unused) {
                target["strings"].erase(key);
            }
        });
    }
    ImGui::EndDisabled();
    if (!unused.empty() && ImGui::IsItemHovered()) {
        ImGui::SetTooltip("%s", tr("strings.removeUnusedHint"));
    }

    std::string renameFrom;
    std::string removeKey;
    if (ImGui::BeginTable("strings", 4,
                          ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_ScrollY |
                              ImGuiTableFlags_Resizable)) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn(tr("strings.key"), ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 14.0f);
        ImGui::TableSetupColumn(tr("strings.text"), ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn(tr("strings.uses"), ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 5.0f);
        ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 6.0f);
        ImGui::TableHeadersRow();
        for (auto it = table->begin(); it != table->end(); ++it) {
            const std::string& key = it.key();
            const std::string text = it->is_string() ? it->get<std::string>() : std::string();
            if (!contains(key, m_stringsSearch) && !contains(text, m_stringsSearch)) {
                continue;
            }
            ImGui::PushID(key.c_str());
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::AlignTextToFramePadding();
            if (ImGui::Selectable(key.c_str(), key == m_stringsSelected)) {
                m_stringsSelected = key;
            }
            if (ImGui::BeginPopupContextItem()) {
                if (ImGui::MenuItem(tr("strings.rename"))) {
                    renameFrom = key;
                }
                ImGui::EndPopup();
            }
            ImGui::TableNextColumn();
            std::string edited;
            ImGui::SetNextItemWidth(-1.0f);
            if (textField("##text", text, edited)) {
                editDocument(path, trf("history.editString", key),
                             [&](JsonDocument& target) { target["strings"][key] = edited; });
            }
            ImGui::TableNextColumn();
            const int count = uses(key);
            const bool code = engineTermKey(key) || m_pluginStrings.contains(key);
            const std::string countText =
                (code && count == 0 ? std::string(tr(engineTermKey(key) ? "strings.engine" : "strings.plugin"))
                                    : std::to_string(count)) +
                "##uses";
            if (ImGui::SmallButton(countText.c_str())) {
                m_stringsSitesKey = key;
                m_stringsSites = stringKeyUses(*m_project, key);
                ImGui::OpenPopup("sites");
            }
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("%s", tr("strings.usesHint"));
            }
            if (ImGui::BeginPopup("sites")) {
                if (m_stringsSites.empty()) {
                    ImGui::TextDisabled("%s", tr("strings.unused"));
                }
                for (std::size_t i = 0; i < m_stringsSites.size(); ++i) {
                    ImGui::PushID(static_cast<int>(i));
                    if (ImGui::Selectable(siteLabel(m_stringsSites[i].file, m_stringsSites[i].pointer).c_str())) {
                        openSite(m_stringsSites[i].file, m_stringsSites[i].pointer);
                    }
                    ImGui::PopID();
                }
                ImGui::EndPopup();
            }
            ImGui::TableNextColumn();
            if (ImGui::SmallButton(tr("strings.renameShort"))) {
                renameFrom = key;
            }
            ImGui::SameLine();
            ImGui::BeginDisabled(count > 0 || code);
            if (ImGui::SmallButton("×")) {
                removeKey = key;
            }
            ImGui::EndDisabled();
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
                ImGui::SetTooltip("%s", tr(count > 0 || code ? "strings.removeUsed" : "strings.remove"));
            }
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    if (!removeKey.empty() && stringKeyUses(*m_project, removeKey).empty()) {
        editDocument(path, trf("history.removeString", removeKey),
                     [&](JsonDocument& target) { target["strings"].erase(removeKey); });
    }
    if (!renameFrom.empty()) {
        m_stringsRenameFrom = renameFrom;
        m_stringsRenameTo = renameFrom;
        ImGui::OpenPopup(tr("strings.renameTitle"));
    }
    if (ImGui::BeginPopupModal(tr("strings.renameTitle"), nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextUnformatted(trf("strings.renameText", m_stringsRenameFrom,
                                   std::to_string(stringKeyUses(*m_project, m_stringsRenameFrom).size()))
                                   .c_str());
        if (ImGui::IsWindowAppearing()) {
            ImGui::SetKeyboardFocusHere();
        }
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 20.0f);
        const bool enter = ImGui::InputText("##to", &m_stringsRenameTo, ImGuiInputTextFlags_EnterReturnsTrue);
        if (ImGui::Button(tr("modal.ok")) || enter) {
            Transaction rename(*m_project, trf("history.renameString", m_stringsRenameFrom), {});
            std::string error;
            if (renameStringKey(*m_project, rename, m_stringsRenameFrom, m_stringsRenameTo, error)) {
                rename.commit(m_history);
                m_stringsSelected = m_stringsRenameTo;
                if (m_stringsSearch == m_stringsRenameFrom) {
                    m_stringsSearch = m_stringsRenameTo;
                }
            } else {
                rename.cancel();
                showError(error);
            }
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button(tr("modal.cancel")) || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    ImGui::End();
}

} // namespace rccfrg::editor
