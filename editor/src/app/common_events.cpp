// Общие события (решение 6 плана M5b): список из data/common-events/index.json, создание и удаление
// (файл события вместе с записью в списке — одним шагом истории). Открытое общее событие правится
// в панели «Событие» тем же редактором команд, что события карты.

#include "editor_app.hpp"

#include <rccfrg/editor/terms.hpp>

#include <imgui.h>

#include <algorithm>

namespace rccfrg::editor {

void EditorApp::drawCommonEvents() {
    if (!ImGui::Begin(windowTitle("panel.common", "common").c_str(), &m_showCommon)) {
        ImGui::End();
        return;
    }
    // Список с ошибкой JSON — не «событий нет»: «Новое» заменило бы его новым списком (и событие 1 — новым).
    const std::string indexPath(kCommonIndexPath);
    const JsonDocument* index = m_project->document(indexPath);
    const bool brokenIndex = index == nullptr && m_project->broken(indexPath);
    // Выбор — только из списка, который панель показывает: после правки вне редактора или отмены (список
    // сломался, событие из него ушло) «Удалить» по старому выбору удаляло файл события, которого в панели уже
    // нет, а запись о нём оставалась в списке с ошибкой. Ядро (removeCommonEvent) такое тоже отвергает.
    if (const std::vector<int> listed = index != nullptr ? commonEventIds(*index) : std::vector<int>{};
        std::find(listed.begin(), listed.end(), m_commonSelected) == listed.end()) {
        m_commonSelected = 0;
    }
    ImGui::BeginDisabled(brokenIndex);
    if (ImGui::Button(tr("common.new"))) {
        createCommonEvent();
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(m_commonSelected == 0);
    if (ImGui::Button(tr("common.delete"))) {
        deleteCommonEvent(m_commonSelected);
    }
    ImGui::EndDisabled();
    ImGui::Separator();
    if (brokenIndex) {
        drawBrokenFile(indexPath);
    }
    // Новое и удаление могли сменить документ списка.
    index = m_project->document(indexPath);
    const std::vector<int> ids = index != nullptr ? commonEventIds(*index) : std::vector<int>{};
    if (ids.empty() && !brokenIndex) {
        ImGui::TextDisabled("%s", tr("common.none"));
    }
    // Выбранное событие, файл которого не разбирается как JSON, — как другие такие файлы: что с ним и «Открыть
    // файл» (окно «JSON файла»). Панель «Событие» его не откроет: документа у него нет.
    if (m_commonSelected != 0) {
        drawBrokenFile(commonEventPath(m_commonSelected));
    }
    ImGui::BeginChild("list");
    for (const int id : ids) {
        const std::string path = commonEventPath(id);
        const JsonDocument* event = m_project->document(path);
        // Файл с ошибкой JSON — не «файла нет» (раньше — так): файл есть, его нужно исправить.
        const bool broken = event == nullptr && m_project->broken(path);
        std::string label = "#" + std::to_string(id);
        if (event != nullptr) {
            label += " " + stringOr(*event, "name");
            const std::string trigger = stringOr(*event, "trigger", "none");
            if (trigger != "none") {
                const std::string key = "value.commonTrigger." + trigger;
                label += "  · " + std::string(tr(key.c_str()));
            }
        } else {
            label += " " + std::string(tr(broken ? "common.broken" : "common.missing"));
        }
        ImGui::PushID(id);
        const bool open = m_event.kind == EventTarget::Kind::Common && m_event.id == id;
        if (ImGui::Selectable(label.c_str(), open || m_commonSelected == id, ImGuiSelectableFlags_AllowDoubleClick)) {
            m_commonSelected = id;
            // Событие с ошибкой JSON панель «Событие» не откроет: выбор — для «Удалить» и «Открыть файл» над списком.
            if (!broken) {
                if (!open) {
                    m_event = {EventTarget::Kind::Common, {}, id, 0};
                    m_commandSelection = {};
                    m_commandCursor = -1;
                }
                m_showEvent = true;
                m_focusEvent = 3;
            }
        }
        ImGui::PopID();
    }
    ImGui::EndChild();
    ImGui::End();
}

void EditorApp::createCommonEvent() {
    // Номер и создание — в ядре (event_documents.hpp): список с ошибкой JSON и файлы событий без записи в
    // списке не затираются.
    std::string error;
    const int id = newCommonEventId(*m_project, error);
    if (id <= 0) {
        showError(error);
        return;
    }
    Transaction create(*m_project, trf("history.newCommon", std::to_string(id)),
                       {std::string(kCommonIndexPath), commonEventPath(id)});
    if (!addCommonEvent(*m_project, id, trf("common.defaultName", std::to_string(id)), error)) {
        create.cancel();
        showError(error);
        return;
    }
    create.commit(m_history);
    m_commonSelected = id;
    m_event = {EventTarget::Kind::Common, {}, id, 0};
    m_commandSelection = {};
    m_showEvent = true;
    m_focusEvent = 3;
}

void EditorApp::deleteCommonEvent(int id) {
    // Удаление — в ядре (event_documents.hpp): список с ошибкой JSON и событие не из списка не трогаются.
    Transaction remove(*m_project, trf("history.deleteCommon", std::to_string(id)),
                       {std::string(kCommonIndexPath), commonEventPath(id)});
    std::string error;
    if (!removeCommonEvent(*m_project, id, error)) {
        remove.cancel();
        showError(error);
        return;
    }
    remove.commit(m_history);
    if (m_event.kind == EventTarget::Kind::Common && m_event.id == id) {
        m_event = {};
    }
    m_commonSelected = 0;
}

} // namespace rccfrg::editor
