// Панель «База данных» (решения 1–3 плана M5c): слева — разделы и список записей (поиск, новая,
// копия, удалить со списком мест использования), справа — форма записи по описаниям полей
// (editor_core: database_documents.hpp). Разделы без форм — JSON записи с проверкой движком.
//
// Форма правит рабочую копию записи; если копия изменилась, она пишется в документ одним шагом
// истории. Тексты по ключам "str:" — в таблицу строк в том же шаге.

#include "editor_app.hpp"
#include "terms.hpp"

#include <rccfrg/core/log.hpp>
#include <rccfrg/editor/references.hpp>

#include <imgui.h>
#include <imgui_internal.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <cctype>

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

std::vector<std::pair<int, std::string>> EditorApp::dbRecords(DbSection section) {
    std::vector<std::pair<int, std::string>> records;
    const JsonDocument* document = m_project->document(sectionPath(section));
    const JsonDocument* list = document != nullptr ? fieldOf(*document, sectionDesc(section).listKey) : nullptr;
    if (list == nullptr || !list->is_array()) {
        return records;
    }
    for (const JsonDocument& record : *list) {
        records.emplace_back(intOr(record, "id", 0),
                             recordLabel(record, [this](std::string_view value) { return m_project->text(value); }));
    }
    return records;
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
    const std::vector<std::pair<int, std::string>> records = dbRecords(section);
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
}

void EditorApp::drawDatabasePanel() {
    if (m_focusDatabase > 0) {
        --m_focusDatabase;
        if (ImGui::FindWindowByName("###database") != nullptr) {
            ImGui::SetWindowFocus("###database");
        } else {
            ImGui::SetNextWindowFocus();
        }
    }
    if (!ImGui::Begin(windowTitle("panel.database", "database").c_str(), &m_showDatabase)) {
        ImGui::End();
        return;
    }
    const float left = ImGui::GetFontSize() * 15.0f;
    ImGui::BeginChild("sections", ImVec2(left, 0.0f), ImGuiChildFlags_ResizeX | ImGuiChildFlags_Borders);
    for (const DbSectionDesc& desc : databaseSections()) {
        const std::string key = "db.section." + std::string(desc.id);
        if (ImGui::Selectable(tr(key.c_str()), m_dbSection == static_cast<int>(desc.section))) {
            m_dbSection = static_cast<int>(desc.section);
            m_dbSearch.clear();
        }
    }
    if (ImGui::Selectable(tr("db.section.tilesets"), m_dbSection == kTilesetsSection)) {
        m_dbSection = kTilesetsSection;
    }
    ImGui::Separator();
    if (m_dbSection == kTilesetsSection) {
        drawTilesetList();
    } else {
        const DbSection section = static_cast<DbSection>(m_dbSection);
        if (sectionDesc(section).isList()) {
            drawRecordList(section);
        }
    }
    ImGui::EndChild();
    ImGui::SameLine();
    ImGui::BeginChild("form", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None);
    if (m_dbSection == kTilesetsSection) {
        drawTilesetForm();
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
    ImGui::EndChild();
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
    const std::vector<std::pair<int, std::string>> records = dbRecords(section);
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
    if (!selected && !records.empty()) {
        m_dbRecord = records.front().first;
    }
    ImGui::BeginChild("records");
    for (const auto& [id, label] : records) {
        if (!matches(label, m_dbSearch)) {
            continue;
        }
        ImGui::PushID(id);
        // Запись с ошибкой — красным.
        const bool broken = recordHasIssue(path, section, id);
        if (broken) {
            ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(255, 140, 120, 255));
        }
        if (ImGui::Selectable(label.c_str(), id == m_dbRecord)) {
            m_dbRecord = id;
        }
        if (broken) {
            ImGui::PopStyleColor();
        }
        ImGui::PopID();
    }
    if (records.empty()) {
        ImGui::TextDisabled("%s", tr("form.noRecords"));
    }
    ImGui::EndChild();
}

bool EditorApp::recordHasIssue(const std::string& path, DbSection section, int id) {
    const JsonDocument* document = m_project->document(path);
    const int index = document != nullptr ? recordIndex(*document, section, id) : -1;
    if (index < 0) {
        return false;
    }
    const std::string prefix = std::string(sectionDesc(section).listKey) + "[" + std::to_string(index) + "]";
    return std::any_of(
        m_project->issues().begin(), m_project->issues().end(), [&](const gameplay::ProjectIssue& issue) {
            return issue.file == path && (issue.field == prefix || issue.field.starts_with(prefix + "."));
        });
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
        error = checkSection(section, changed, path, &m_project->game().database);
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
            const std::string_view tableKey = kind == NameKind::Variable ? "variables" : "switches";
            std::vector<std::pair<int, std::string>> rows;
            if (const JsonDocument* names = m_project->document(kNamesPath)) {
                if (const JsonDocument* table = fieldOf(*names, tableKey); table != nullptr && table->is_object()) {
                    for (auto it = table->begin(); it != table->end(); ++it) {
                        rows.emplace_back(std::atoi(it.key().c_str()),
                                          it->is_string() ? it->get<std::string>() : std::string());
                    }
                }
            }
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
                renameName(kind, id, (kind == NameKind::Variable ? "var" : "switch") + std::to_string(id));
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
                for (const auto& [id, name] : rows) {
                    ImGui::PushID(id);
                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    ImGui::AlignTextToFramePadding();
                    ImGui::Text("%d", id);
                    ImGui::TableNextColumn();
                    std::string edited;
                    ImGui::SetNextItemWidth(-1.0f);
                    if (textField("##name", name, edited)) {
                        renameName(kind, id, edited);
                    }
                    ImGui::TableNextColumn();
                    const std::size_t uses = nameUseCount(kind, name);
                    ImGui::TextDisabled("%s", trf("names.useCount", std::to_string(uses)).c_str());
                    ImGui::TableNextColumn();
                    if (ImGui::SmallButton(tr("names.remove"))) {
                        renameName(kind, id, {});
                    }
                    if (ImGui::IsItemHovered()) {
                        ImGui::SetTooltip("%s", tr("names.removeHint"));
                    }
                    ImGui::PopID();
                }
                ImGui::EndTable();
            }
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
}

std::size_t EditorApp::nameUseCount(NameKind kind, const std::string& name) {
    if (m_nameUsesRevision != m_project->editCount()) {
        m_nameUses.clear();
        m_nameUsesRevision = m_project->editCount();
    }
    const std::string key = (kind == NameKind::Variable ? "v:" : "s:") + name;
    if (const auto it = m_nameUses.find(key); it != m_nameUses.end()) {
        return it->second;
    }
    const std::size_t count = nameUses(*m_project, kind, name).size();
    m_nameUses.emplace(key, count);
    return count;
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
