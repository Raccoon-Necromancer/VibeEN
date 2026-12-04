// Окно «База данных» (решения 1–3 плана M5c; отдельное окно — решение 2 плана M10): слева — разделы и список
// записей (поиск, новая, копия, удалить со списком мест использования), справа — форма записи по описаниям полей
// (editor_core: database_documents.hpp). Разделы без форм — JSON записи с проверкой движком. Разделы
// «Тайлсеты» (tileset_panel.cpp) и «Общие события» (common_events.cpp) — свои списки и формы.
//
// Форма правит рабочую копию записи; если копия изменилась, она пишется в документ одним шагом
// истории. Тексты по ключам "str:" — в таблицу строк в том же шаге.

#include "db_widgets.hpp"
#include "editor_app.hpp"

#include <rccfrg/core/log.hpp>
#include <rccfrg/core/profiler.hpp>
#include <rccfrg/editor/references.hpp>
#include <rccfrg/editor/terms.hpp>

#include <imgui.h>
#include <imgui_internal.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <cctype>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace rccfrg::editor {

namespace {

// Строка поиска входит в надпись (латиница — без учёта регистра).
bool matches(const std::string& label, const std::string& search) {
    if (search.empty()) {
        return true;
    }
    const auto lower = [](std::string text) {
        std::transform(text.begin(), text.end(), text.begin(),
                       [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; });
        return text;
    };
    return lower(label).find(lower(search)) != std::string::npos;
}

} // namespace

// ---------------------------------------------------------------------------------------------
// Записи разделов (из документов — как они сейчас в редакторе)

const std::vector<std::pair<int, std::string>>& EditorApp::dbRecords(DbSection section) {
    DbRecordCache& cache = m_dbRecordCache.at(static_cast<std::size_t>(section));
    if (cache.valid && cache.change == m_project->changeCount() && cache.check == m_project->checkCount()) {
        return cache.records;
    }
    // Чтение документа и таблицы строк с диска тоже меняет changeCount: он запоминается после сборки.
    cache.records.clear();
    const JsonDocument* document = m_project->document(sectionPath(section));
    const JsonDocument* list = document != nullptr ? fieldOf(*document, sectionDesc(section).listKey) : nullptr;
    if (list != nullptr && list->is_array()) {
        cache.records.reserve(list->size());
        for (const JsonDocument& record : *list) {
            cache.records.emplace_back(intOr(record, "id", 0), recordLabel(record, [this](std::string_view value) {
                                           return m_project->text(value);
                                       }));
        }
    }
    cache.valid = true;
    cache.change = m_project->changeCount();
    cache.check = m_project->checkCount();
    return cache.records;
}

std::string EditorApp::dbRecordName(DbSection section, int id) {
    for (const auto& [candidate, label] : dbRecords(section)) {
        if (candidate == id) {
            return label;
        }
    }
    return "#" + std::to_string(id) + " ?";
}

bool EditorApp::dbRecordCombo(const char* label, DbSection section, int& id, bool allowNone) {
    const std::vector<std::pair<int, std::string>>& records = dbRecords(section);
    const bool none = allowNone && id <= 0;
    const bool missing =
        !none && std::none_of(records.begin(), records.end(), [&](const auto& r) { return r.first == id; });
    const std::string current = none ? std::string(tr("db.none")) : dbRecordName(section, id);
    bool changed = false;
    if (missing) {
        ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(255, 150, 120, 255));
    }
    const bool open = ImGui::BeginCombo(label, current.c_str(), ImGuiComboFlags_HeightLarge);
    if (missing) {
        ImGui::PopStyleColor();
    }
    if (open) {
        if (allowNone && ImGui::Selectable(tr("db.none"), none) && !none) {
            id = 0;
            changed = true;
        }
        for (const auto& [candidate, text] : records) {
            ImGui::PushID(candidate);
            if (ImGui::Selectable(text.c_str(), candidate == id) && candidate != id) {
                id = candidate;
                changed = true;
            }
            ImGui::PopID();
        }
        if (records.empty()) {
            ImGui::TextDisabled("%s", tr("form.noRecords"));
        }
        ImGui::EndCombo();
    }
    if (missing && ImGui::IsItemHovered()) {
        ImGui::SetTooltip("%s", tr("db.missingRecord"));
    }
    return changed;
}

// ---------------------------------------------------------------------------------------------
// Панель

void EditorApp::openDatabase(DbSection section, int id, std::string field) {
    m_showDatabase = true;
    m_dbSection = static_cast<int>(section);
    m_dbRecord = id;
    m_dbFocusField = std::move(field);
    m_dbSearch.clear();
    m_focusDatabase = 3;
    m_dbScrollToRecord = true;
}

void EditorApp::drawDatabasePanel() {
    focusWindowFrames(m_focusDatabase, "###database");
    defaultWindowRect(0.12f, 0.04f, 0.76f, 0.88f);
    if (!ImGui::Begin(windowTitle("panel.database", "database").c_str(), &m_showDatabase)) {
        ImGui::End();
        return;
    }
    const float left = ImGui::GetFontSize() * 15.0f;
    ImGui::BeginChild("sections", ImVec2(left, 0.0f), ImGuiChildFlags_ResizeX | ImGuiChildFlags_Borders);
    // «Тайлсеты» и «Общие события» — после записей, перед «Системой» и «Именами переменных».
    const auto ownSection = [&](const char* key, int section) {
        if (ImGui::Selectable(tr(key), m_dbSection == section)) {
            m_dbSection = section;
        }
    };
    for (const DbSectionDesc& desc : databaseSections()) {
        if (desc.section == DbSection::System) {
            ownSection("db.section.tilesets", kTilesetsSection);
            ownSection("db.section.commonEvents", kCommonEventsSection);
        }
        const std::string key = "db.section." + std::string(desc.id);
        if (ImGui::Selectable(tr(key.c_str()), m_dbSection == static_cast<int>(desc.section))) {
            m_dbSection = static_cast<int>(desc.section);
            m_dbSearch.clear();
        }
    }
    ImGui::Separator();
    if (m_dbSection == kTilesetsSection) {
        drawTilesetList();
    } else if (m_dbSection == kCommonEventsSection) {
        drawCommonEventList();
    } else {
        const DbSection section = static_cast<DbSection>(m_dbSection);
        if (sectionDesc(section).isList()) {
            drawRecordList(section);
        }
    }
    ImGui::EndChild();
    ImGui::SameLine();
    beginScrollArea("form", ImVec2(0.0f, 0.0f));
    if (m_dbSection == kTilesetsSection) {
        drawTilesetForm();
    } else if (m_dbSection == kCommonEventsSection) {
        drawCommonEventForm();
    } else {
        const DbSection section = static_cast<DbSection>(m_dbSection);
        if (section == DbSection::Names) {
            drawNamesTable();
        } else if (section == DbSection::System) {
            drawSystemForm();
        } else {
            drawRecordForm(section);
        }
    }
    endScrollArea();
    ImGui::End();
    drawDeleteRecordModal();
}

void EditorApp::drawRecordList(DbSection section) {
    const std::string path = sectionPath(section);
    ImGui::SetNextItemWidth(-1.0f);
    ImGui::InputTextWithHint("##search", tr("db.search"), &m_dbSearch);
    if (ImGui::Button(tr("db.new"))) {
        createRecord(section, false);
    }
    ImGui::SameLine();
    const std::vector<std::pair<int, std::string>>& records = dbRecords(section);
    const bool selected =
        std::any_of(records.begin(), records.end(), [&](const auto& r) { return r.first == m_dbRecord; });
    ImGui::BeginDisabled(!selected);
    if (ImGui::Button(tr("db.copy"))) {
        createRecord(section, true);
    }
    ImGui::SameLine();
    if (ImGui::Button(tr("db.delete"))) {
        m_deleteRecord = {true, section, m_dbRecord, recordUses(*m_project, section, m_dbRecord)};
    }
    ImGui::EndDisabled();
    // «Копия» добавила запись — список собирается заново.
    const std::vector<std::pair<int, std::string>>& shown = dbRecords(section);
    if (!selected && !shown.empty()) {
        m_dbRecord = shown.front().first;
    }
    std::vector<std::size_t> rows;
    rows.reserve(shown.size());
    for (std::size_t i = 0; i < shown.size(); ++i) {
        if (matches(shown[i].second, m_dbSearch)) {
            rows.push_back(i);
        }
    }
    const std::vector<bool> broken = brokenRecords(path, section, shown.size());
    ImGui::BeginChild("records");
    // Рисуются только видимые строки (M7b): в разделе бывает тысяча записей.
    ImGuiListClipper clipper;
    clipper.Begin(static_cast<int>(rows.size()));
    const auto target =
        std::find_if(rows.begin(), rows.end(), [&](std::size_t index) { return shown[index].first == m_dbRecord; });
    if (m_dbScrollToRecord && target != rows.end()) {
        clipper.IncludeItemByIndex(static_cast<int>(target - rows.begin()));
    }
    while (clipper.Step()) {
        for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row) {
            const std::size_t index = rows[static_cast<std::size_t>(row)];
            const auto& [id, label] = shown[index];
            ImGui::PushID(id);
            // Запись с ошибкой — красным.
            if (broken[index]) {
                ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(255, 140, 120, 255));
            }
            if (ImGui::Selectable(label.c_str(), id == m_dbRecord)) {
                m_dbRecord = id;
            }
            if (m_dbScrollToRecord && id == m_dbRecord) {
                ImGui::SetScrollHereY();
                m_dbScrollToRecord = false;
            }
            if (broken[index]) {
                ImGui::PopStyleColor();
            }
            ImGui::PopID();
        }
    }
    if (target == rows.end()) {
        m_dbScrollToRecord = false; // записи нет в списке (поиск, удалена)
    }
    if (shown.empty()) {
        ImGui::TextDisabled("%s", tr("form.noRecords"));
    }
    ImGui::EndChild();
}

std::vector<bool> EditorApp::brokenRecords(const std::string& path, DbSection section, std::size_t count) {
    // Поле ошибки записи — "<список>[N]" или "<список>[N].<поле>"; N — номер записи в списке документа.
    std::vector<bool> broken(count, false);
    const std::string prefix = std::string(sectionDesc(section).listKey) + "[";
    for (const gameplay::ProjectIssue& issue : m_project->issues()) {
        if (issue.file != path || !issue.field.starts_with(prefix)) {
            continue;
        }
        std::size_t index = 0;
        std::size_t at = prefix.size();
        bool digits = false;
        while (at < issue.field.size() && issue.field[at] >= '0' && issue.field[at] <= '9') {
            index = index * 10 + static_cast<std::size_t>(issue.field[at] - '0');
            digits = true;
            ++at;
        }
        const bool closed = at < issue.field.size() && issue.field[at] == ']' &&
                            (at + 1 == issue.field.size() || issue.field[at + 1] == '.');
        if (digits && closed && index < count) {
            broken[index] = true;
        }
    }
    return broken;
}

void EditorApp::createRecord(DbSection section, bool copy) {
    const std::string path = sectionPath(section);
    if (m_project->broken(path)) {
        // Новый раздел вместо файла с ошибкой затёр бы все записи при сохранении.
        showError(trf("db.brokenSection", path));
        return;
    }
    const JsonDocument* current = m_project->document(path);
    JsonDocument document = current != nullptr && current->is_object() ? *current : newSectionDocument(section);
    const int id = nextRecordId(document, section);
    if (id <= 0) {
        showError(tr("db.noFreeId"));
        return;
    }
    JsonDocument record;
    if (copy) {
        const int index = recordIndex(document, section, m_dbRecord);
        if (index < 0) {
            return;
        }
        record = copyRecord(document[std::string(sectionDesc(section).listKey)][static_cast<std::size_t>(index)], id,
                            [this](std::string_view value) { return m_project->text(value); });
    } else {
        const std::string nameKey = "db.newName." + std::string(sectionDesc(section).id);
        record = newRecord(section, id, recordDefaults(m_project->game().database, tr(nameKey.c_str())));
    }
    const std::string label = trf(copy ? "history.copyRecord" : "history.newRecord", recordLabel(record, {}));
    Transaction create(*m_project, label, {path});
    if (current == nullptr) {
        m_project->setDocument(path, std::move(document));
    }
    appendRecord(*m_project->edit(path), section, std::move(record));
    create.commit(m_history);
    m_dbRecord = id;
    m_dbSearch.clear();
    m_dbScrollToRecord = true; // новая запись — в конце списка
}

void EditorApp::drawDeleteRecordModal() {
    if (m_deleteRecord.open) {
        ImGui::OpenPopup(tr("modal.deleteRecord.title"));
        m_deleteRecord.open = false;
    }
    ImGui::SetNextWindowSizeConstraints(ImVec2(ImGui::GetFontSize() * 28.0f, 0.0f),
                                        ImVec2(ImGui::GetFontSize() * 60.0f, ImGui::GetIO().DisplaySize.y * 0.8f));
    if (!ImGui::BeginPopupModal(tr("modal.deleteRecord.title"), nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        return;
    }
    const DbSection section = m_deleteRecord.section;
    ImGui::TextUnformatted(trf("modal.deleteRecord.text", dbRecordName(section, m_deleteRecord.id)).c_str());
    if (m_deleteRecord.uses.empty()) {
        ImGui::TextDisabled("%s", tr("modal.deleteRecord.unused"));
    } else {
        ImGui::TextColored(ImVec4(1.0f, 0.78f, 0.35f, 1.0f), "%s",
                           trf("modal.deleteRecord.used", std::to_string(m_deleteRecord.uses.size())).c_str());
        ImGui::BeginChild("uses",
                          ImVec2(0.0f, ImGui::GetTextLineHeightWithSpacing() *
                                           std::min(10.0f, static_cast<float>(m_deleteRecord.uses.size()) + 0.5f)),
                          ImGuiChildFlags_Borders);
        for (std::size_t i = 0; i < m_deleteRecord.uses.size(); ++i) {
            const DataSite& use = m_deleteRecord.uses[i];
            ImGui::PushID(static_cast<int>(i));
            if (ImGui::Selectable(siteLabel(use.file, use.pointer).c_str())) {
                openSite(use.file, use.pointer);
                ImGui::CloseCurrentPopup();
            }
            ImGui::PopID();
        }
        ImGui::EndChild();
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 40.0f);
        ImGui::TextDisabled("%s", tr("modal.deleteRecord.hint"));
        ImGui::PopTextWrapPos();
    }
    if (ImGui::Button(tr("modal.delete"))) {
        const std::string path = sectionPath(section);
        Transaction remove(*m_project, trf("history.deleteRecord", dbRecordName(section, m_deleteRecord.id)), {path});
        if (JsonDocument* document = m_project->edit(path);
            document == nullptr || !removeRecord(*document, section, m_deleteRecord.id)) {
            remove.cancel();
        } else {
            remove.commit(m_history);
        }
        m_deleteRecord = {};
        ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if (ImGui::Button(tr("modal.cancel")) || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        m_deleteRecord = {};
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

// Ошибки проекта в этом объекте (поле начинается с prefix) — сверху формы.
void EditorApp::drawObjectIssues(const std::string& path, const std::string& prefix) {
    for (const gameplay::ProjectIssue& issue : m_project->issues()) {
        if (issue.file != path) {
            continue;
        }
        if (!prefix.empty() && issue.field != prefix && !issue.field.starts_with(prefix + ".") &&
            !issue.field.starts_with(prefix + "[")) {
            continue;
        }
        ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(255, 130, 115, 255));
        ImGui::TextWrapped("%s", issue.message.c_str());
        ImGui::PopStyleColor();
    }
}

void EditorApp::commitObject(const std::string& path, const JsonPointer& pointer, const JsonDocument& value,
                             const std::string& label) {
    std::vector<std::pair<std::string, std::string>> writes = std::move(m_dbTextWrites);
    m_dbTextWrites.clear();
    editDocument(path, label, [&](JsonDocument& document) {
        for (const auto& [key, text] : writes) {
            m_project->setText(key, text);
        }
        if (JsonDocument* target = resolve(document, pointer)) {
            *target = value;
        }
    });
}

void EditorApp::drawRecordForm(DbSection section) {
    const DbSectionDesc& desc = sectionDesc(section);
    const std::string path = sectionPath(section);
    const JsonDocument* document = m_project->document(path);
    const int index = document != nullptr ? recordIndex(*document, section, m_dbRecord) : -1;
    if (index < 0) {
        // Файл с ошибкой JSON — не «файла раздела ещё нет».
        if (document == nullptr && drawBrokenFile(path)) {
            return;
        }
        ImGui::TextDisabled("%s", tr(document == nullptr ? "db.noSection" : "db.noRecord"));
        return;
    }
    const JsonPointer pointer = JsonPointer("/" + std::string(desc.listKey)) / static_cast<std::size_t>(index);
    const JsonDocument& original = *resolve(*document, pointer);
    const std::string title = recordLabel(original, [this](std::string_view value) { return m_project->text(value); });
    ImGui::TextUnformatted(title.c_str());
    ImGui::SameLine();
    ImGui::TextDisabled("%s", (path + " · " + enginePath(pointer)).c_str());
    if (desc.hasForm()) {
        ImGui::SameLine(ImGui::GetContentRegionAvail().x + ImGui::GetCursorPosX() - ImGui::GetFontSize() * 5.0f);
        ImGui::Checkbox("JSON", &m_dbShowJson);
    }
    if (section == DbSection::Enemies) {
        // Враг в бою — сразу из формы (решение 3 плана M6a).
        drawEnemyTestBattle(m_dbRecord);
    } else if (section == DbSection::Troops) {
        // Группа в бою — с расстановкой и боевыми событиями из формы (M6b).
        if (ImGui::Button(tr("db.testBattle"))) {
            openTestBattle(m_dbRecord);
        }
        ImGui::SameLine();
        if (ImGui::Button(tr("troop.openEvents"))) {
            openTroopEvents(m_dbRecord, 0);
        }
    }
    drawObjectIssues(path, enginePath(pointer));
    ImGui::Separator();

    if (!desc.hasForm() || m_dbShowJson) {
        drawRecordJson(section, path, pointer);
        return;
    }
    JsonDocument record = original;
    m_dbTextWrites.clear();
    ImGui::PushID(m_dbRecord);
    ImGui::PushItemWidth(std::min(ImGui::GetFontSize() * 18.0f, ImGui::GetContentRegionAvail().x * 0.6f));
    drawDbFields(desc.fields, desc.keyOrder, record);
    ImGui::PopItemWidth();
    ImGui::PopID();
    if (record != original || !m_dbTextWrites.empty()) {
        commitObject(path, pointer, record, trf("history.editRecord", title));
    }
}

void EditorApp::drawSystemForm() {
    const DbSection section = DbSection::System;
    const std::string path = sectionPath(section);
    const JsonDocument* current = m_project->document(path);
    ImGui::TextUnformatted(tr("db.section.system"));
    ImGui::SameLine();
    ImGui::TextDisabled("%s", path.c_str());
    ImGui::SameLine(ImGui::GetContentRegionAvail().x + ImGui::GetCursorPosX() - ImGui::GetFontSize() * 5.0f);
    ImGui::Checkbox("JSON", &m_dbShowJson);
    drawObjectIssues(path, {});
    ImGui::Separator();
    // Файл с ошибкой JSON — не «файла нет»: раздел по умолчанию затёр бы его при сохранении.
    if (current == nullptr && drawBrokenFile(path)) {
        return;
    }
    if (current == nullptr) {
        ImGui::TextDisabled("%s", tr("db.noSection"));
        if (ImGui::Button(tr("db.createSection"))) {
            Transaction create(*m_project, tr("db.section.system"), {path});
            std::string error;
            if (m_project->createDocument(path, newSectionDocument(section), error)) {
                create.commit(m_history);
            } else {
                create.cancel();
                showError(error);
            }
        }
        return;
    }
    if (m_dbShowJson) {
        drawRecordJson(section, path, JsonPointer());
        return;
    }
    JsonDocument document = *current;
    m_dbTextWrites.clear();
    ImGui::PushItemWidth(std::min(ImGui::GetFontSize() * 18.0f, ImGui::GetContentRegionAvail().x * 0.6f));
    drawDbFields(sectionDesc(section).fields, sectionDesc(section).keyOrder, document);
    ImGui::PopItemWidth();
    if (document != *current || !m_dbTextWrites.empty()) {
        commitObject(path, JsonPointer(), document, tr("history.editSystem"));
    }
}

// JSON записи (или файла раздела целиком): правка текста, «Применить» — если JSON разбирается и
// раздел с ним проходит разборщик движка.
void EditorApp::drawRecordJson(DbSection section, const std::string& path, const JsonPointer& pointer) {
    const JsonDocument* document = m_project->document(path);
    const JsonDocument* value = document != nullptr ? resolve(*document, pointer) : nullptr;
    if (value == nullptr) {
        return;
    }
    const std::string key = path + "#" + pointer.to_string();
    const std::uint64_t revision = m_project->revision(path);
    if (m_dbJson.key != key || (!m_dbJson.dirty && m_dbJson.revision != revision)) {
        m_dbJson = {key, data::writeJson(*value, data::JsonStyle::Expanded), revision, false};
    }
    if (!sectionDesc(section).hasForm()) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ImGui::TextWrapped("%s", tr("db.jsonHint"));
        ImGui::PopStyleColor();
    }
    const float height =
        std::max(ImGui::GetFontSize() * 10.0f, ImGui::GetContentRegionAvail().y - ImGui::GetFontSize() * 6.0f);
    if (ImGui::InputTextMultiline("##json", &m_dbJson.text, ImVec2(-1.0f, height), ImGuiInputTextFlags_AllowTabInput)) {
        m_dbJson.dirty = true;
    }
    std::string error;
    std::optional<JsonDocument> parsed = data::parseJsonDocument(
        {reinterpret_cast<const std::uint8_t*>(m_dbJson.text.data()), m_dbJson.text.size()}, error);
    if (parsed && !parsed->is_object()) {
        parsed.reset();
        error = tr("form.jsonObject");
    }
    if (parsed) {
        JsonDocument changed = *document;
        *resolve(changed, pointer) = *parsed;
        error = checkSection(section, changed, path, &m_project->game().database).message;
    }
    if (!error.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(255, 130, 115, 255));
        ImGui::TextWrapped("%s", error.c_str());
        ImGui::PopStyleColor();
    }
    ImGui::BeginDisabled(!m_dbJson.dirty || !parsed);
    const bool ctrlEnter = ImGui::GetIO().KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_Enter) && m_dbJson.dirty && parsed;
    if (ImGui::Button(tr("db.apply")) || ctrlEnter) {
        // Применяется и с ошибкой разбора: её видно здесь и в панели «Проверка», чинить можно дальше.
        const int id = intOr(*parsed, "id", m_dbRecord);
        commitObject(path, pointer, *parsed, trf("history.editRecord", recordLabel(*parsed, {})));
        m_dbJson.dirty = false;
        if (sectionDesc(section).isList()) {
            m_dbRecord = id;
        }
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(!m_dbJson.dirty);
    if (ImGui::Button(tr("db.revert"))) {
        m_dbJson = {};
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::TextDisabled("%s", tr("db.applyHint"));
}

// ---------------------------------------------------------------------------------------------
// Имена переменных и переключателей (решение 7)

void EditorApp::drawNamesTable() {
    ImGui::TextUnformatted(tr("db.section.names"));
    ImGui::SameLine();
    ImGui::TextDisabled("%s", std::string(kNamesPath).c_str());
    drawObjectIssues(std::string(kNamesPath), {});
    ImGui::TextWrapped("%s", tr("names.hint"));
    ImGui::Separator();
    if (ImGui::BeginTabBar("names")) {
        for (const NameKind kind : {NameKind::Variable, NameKind::Switch}) {
            const char* tabLabel = tr(kind == NameKind::Variable ? "names.variables" : "names.switches");
            if (!ImGui::BeginTabItem(tabLabel)) {
                continue;
            }
            // Правка имени меняет строки — она применяется после таблицы, когда строки уже не нужны.
            std::optional<std::pair<int, std::string>> rename;
            const std::vector<std::pair<int, std::string>>& rows = nameRows(kind);
            int nextId = 1;
            for (const auto& [id, name] : rows) {
                nextId = std::max(nextId, id + 1);
            }
            ImGui::SetNextItemWidth(ImGui::GetFontSize() * 6.0f);
            ImGui::InputInt("##newId", &m_namesNewId);
            m_namesNewId = std::clamp(m_namesNewId, 1, data::kMaxRecordId);
            ImGui::SameLine();
            if (ImGui::Button(tr("names.add"))) {
                const int id =
                    std::any_of(rows.begin(), rows.end(), [&](const auto& r) { return r.first == m_namesNewId; })
                        ? nextId
                        : m_namesNewId;
                rename.emplace(id, (kind == NameKind::Variable ? "var" : "switch") + std::to_string(id));
                m_namesNewId = id + 1;
            }
            if (ImGui::BeginTable("table", 4,
                                  ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_ScrollY)) {
                ImGui::TableSetupColumn(tr("names.id"), ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 4.0f);
                ImGui::TableSetupColumn(tr("names.name"), ImGuiTableColumnFlags_WidthStretch);
                ImGui::TableSetupColumn(tr("names.uses"), ImGuiTableColumnFlags_WidthFixed,
                                        ImGui::GetFontSize() * 8.0f);
                ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 5.0f);
                ImGui::TableHeadersRow();
                // Только видимые строки (M7b): в большом проекте имён — тысячи.
                ImGuiListClipper clipper;
                clipper.Begin(static_cast<int>(rows.size()));
                while (clipper.Step()) {
                    for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row) {
                        const auto& [id, name] = rows[static_cast<std::size_t>(row)];
                        ImGui::PushID(id);
                        ImGui::TableNextRow();
                        ImGui::TableNextColumn();
                        ImGui::AlignTextToFramePadding();
                        ImGui::Text("%d", id);
                        ImGui::TableNextColumn();
                        std::string edited;
                        ImGui::SetNextItemWidth(-1.0f);
                        if (textField("##name", name, edited)) {
                            rename.emplace(id, edited);
                        }
                        ImGui::TableNextColumn();
                        const std::size_t uses = nameUseCount(kind, name);
                        ImGui::TextDisabled("%s", trf("names.useCount", std::to_string(uses)).c_str());
                        ImGui::TableNextColumn();
                        if (ImGui::SmallButton(tr("names.remove"))) {
                            rename.emplace(id, std::string());
                        }
                        if (ImGui::IsItemHovered()) {
                            ImGui::SetTooltip("%s", tr("names.removeHint"));
                        }
                        ImGui::PopID();
                    }
                }
                ImGui::EndTable();
            }
            if (rename) {
                renameName(kind, rename->first, rename->second);
            }
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
}

const std::vector<std::pair<int, std::string>>& EditorApp::nameRows(NameKind kind) {
    if (!m_namesCache.valid || m_namesCache.change != m_project->changeCount()) {
        m_namesCache = {};
        m_namesCache.valid = true;
        m_namesCache.change = m_project->changeCount();
        if (const JsonDocument* names = m_project->document(kNamesPath)) {
            for (const NameKind each : {NameKind::Variable, NameKind::Switch}) {
                const JsonDocument* table = fieldOf(*names, each == NameKind::Variable ? "variables" : "switches");
                if (table == nullptr || !table->is_object()) {
                    continue;
                }
                auto& rows = m_namesCache.rows[static_cast<std::size_t>(each)];
                rows.reserve(table->size());
                for (auto it = table->begin(); it != table->end(); ++it) {
                    rows.emplace_back(std::atoi(it.key().c_str()),
                                      it->is_string() ? it->get<std::string>() : std::string());
                }
            }
        }
    }
    return m_namesCache.rows[static_cast<std::size_t>(kind)];
}

std::size_t EditorApp::nameUseCount(NameKind kind, const std::string& name) {
    (void)nameRows(kind); // кэш — по текущей правке проекта
    std::optional<NameUseCounts>& uses = m_namesCache.uses[static_cast<std::size_t>(kind)];
    if (!uses) {
        const core::ScopedTiming timing("name-use-counts");
        uses = nameUseCounts(*m_project, kind);
        // Подсчёт мог дочитать файлы с диска — это не правка: кэш остаётся верным.
        m_namesCache.change = m_project->changeCount();
    }
    const auto it = uses->find(name);
    return it == uses->end() ? 0 : it->second;
}

void EditorApp::renameName(NameKind kind, int id, const std::string& name) {
    Transaction edit(*m_project, trf("history.renameName", std::to_string(id)), {});
    std::string error;
    if (!setName(*m_project, edit, kind, id, name, error)) {
        edit.cancel();
        showError(error);
        return;
    }
    edit.commit(m_history);
}

} // namespace rccfrg::editor
