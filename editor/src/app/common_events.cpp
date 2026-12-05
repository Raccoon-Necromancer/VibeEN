// Общие события (решение 6 плана M5b) — раздел «Общие события» окна «База данных» (решение 3 плана M10):
// слева — список из data/common-events/index.json с поиском, «Новое» и «Удалить» (файл события вместе с записью
// в списке — одним шагом истории); справа — форма: название, запуск, переключатель и число команд. Команды
// правятся в окне «Событие» тем же редактором, что события карты («Изменить команды…» или двойной щелчок).

#include "editor_app.hpp"

#include <rccfrg/editor/terms.hpp>

#include <imgui.h>
#include <imgui_stdlib.h>

#include <algorithm>

namespace rccfrg::editor {

namespace {

// Строка поиска входит в надпись (латиница — без учёта регистра), как в списках записей базы данных.
bool matchesSearch(std::string label, std::string search) {
    const auto lower = [](std::string& text) {
        std::transform(text.begin(), text.end(), text.begin(),
                       [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; });
    };
    lower(label);
    lower(search);
    return label.find(search) != std::string::npos;
}

} // namespace

void EditorApp::openCommonEventRecord(int id) {
    m_showDatabase = true;
    m_dbSection = kCommonEventsSection;
    m_focusDatabase = 3;
    m_commonSearch.clear();
    if (id > 0) {
        m_commonSelected = id;
    }
}

void EditorApp::openCommonEvent(int id) {
    m_commonSelected = id;
    if (m_event.kind != EventTarget::Kind::Common || m_event.id != id) {
        m_event = {EventTarget::Kind::Common, {}, id, 0};
        m_commandSelection = {};
        m_commandCursor = -1;
    }
    m_showEvent = true;
    m_focusEvent = 3;
}

void EditorApp::drawCommonEventList() {
    // Список с ошибкой JSON — не «событий нет»: «Новое» заменило бы его новым списком (и событие 1 — новым).
    const std::string indexPath(kCommonIndexPath);
    const JsonDocument* index = m_project->document(indexPath);
    const bool brokenIndex = index == nullptr && m_project->broken(indexPath);
    // Выбор — только из списка, который раздел показывает: после правки вне редактора или отмены (список
    // сломался, событие из него ушло) «Удалить» по старому выбору удаляло файл события, которого в списке уже
    // нет, а запись о нём оставалась в списке с ошибкой. Ядро (removeCommonEvent) такое тоже отвергает.
    if (const std::vector<int> listed = index != nullptr ? commonEventIds(*index) : std::vector<int>{};
        std::find(listed.begin(), listed.end(), m_commonSelected) == listed.end()) {
        m_commonSelected = listed.empty() ? 0 : listed.front();
    }
    ImGui::SetNextItemWidth(-1.0f);
    ImGui::InputTextWithHint("##commonSearch", tr("db.search"), &m_commonSearch);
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
    if (brokenIndex) {
        drawBrokenFile(indexPath);
    }
    // Новое и удаление могли сменить документ списка.
    index = m_project->document(indexPath);
    const std::vector<int> ids = index != nullptr ? commonEventIds(*index) : std::vector<int>{};
    if (ids.empty() && !brokenIndex) {
        ImGui::TextDisabled("%s", tr("common.none"));
    }
    ImGui::BeginChild("commonList");
    for (const int id : ids) {
        const std::string path = commonEventPath(id);
        const JsonDocument* event = m_project->document(path);
        // Файл с ошибкой JSON — не «файла нет»: файл есть, его нужно исправить (форма справа — «Открыть файл»).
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
        if (!matchesSearch(label, m_commonSearch)) {
            continue;
        }
        ImGui::PushID(id);
        if (event == nullptr) {
            ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(255, 140, 120, 255));
        }
        if (ImGui::Selectable(label.c_str(), m_commonSelected == id, ImGuiSelectableFlags_AllowDoubleClick)) {
            m_commonSelected = id;
            // Открытое окно «Событие» с общим событием идёт за выбором; двойной щелчок открывает его.
            const bool follow = m_showEvent && m_event.kind == EventTarget::Kind::Common;
            if (event != nullptr && (follow || ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))) {
                openCommonEvent(id);
            }
        }
        if (event == nullptr) {
            ImGui::PopStyleColor();
        }
        ImGui::PopID();
    }
    ImGui::EndChild();
}

void EditorApp::drawCommonEventForm() {
    if (m_commonSelected == 0) {
        ImGui::TextDisabled("%s", tr("common.select"));
        return;
    }
    const int id = m_commonSelected;
    const std::string path = commonEventPath(id);
    // Файл события, который не разбирается как JSON, — как другие такие файлы: что с ним и «Открыть файл»
    // (окно «JSON файла»). Окно «Событие» его не откроет: документа у него нет.
    if (drawBrokenFile(path)) {
        return;
    }
    const JsonDocument* event = m_project->document(path);
    if (event == nullptr || !event->is_object()) {
        ImGui::TextDisabled("%s", tr("common.missing"));
        return;
    }
    ImGui::TextDisabled("%s", trf("panel.commonNamed", std::to_string(id)).c_str());
    drawObjectIssues(path, {});
    drawCommonEventHeader(id, *event);
    ImGui::Spacing();
    ImGui::SeparatorText(tr("common.commands"));
    // Строки списка — из кэша редактора команд: число команд вместе с вложенными (ветви, варианты, циклы).
    const std::vector<CommandRow>& rows = cachedCommandRows(path, JsonPointer("/commands"), *event);
    const auto count = std::count_if(rows.begin(), rows.end(),
                                     [](const CommandRow& row) { return row.kind == CommandRow::Kind::Command; });
    ImGui::TextUnformatted(trf("common.commandCount", std::to_string(count)).c_str());
    if (ImGui::Button(tr("common.editCommands"))) {
        openCommonEvent(id);
    }
    ImGui::SameLine();
    ImGui::TextDisabled("%s", tr("common.editHint"));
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
    m_commonSearch.clear();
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
