// Формы команд (решение 3 плана M5b): поля по таблице описаний (command_table.hpp) и свои формы
// сложных команд — сообщение с предпросмотром, выбор, перенос с мини-картой, маршрут, магазин.
// Формы правят рабочую копию команды (m_form.command); тексты с ключами "str:" — отдельно
// (m_form.texts), в таблицу строк они попадают при «OK».

#include "editor_app.hpp"
#include "tile_images.hpp"

#include <rccfrg/anim/sprite_sheet.hpp>
#include <rccfrg/data/window_skin.hpp>
#include <rccfrg/editor/terms.hpp>

#include <imgui.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <system_error>

namespace rccfrg::editor {

namespace {

constexpr std::string_view kConditionOrder[] = {"switch", "variable",  "selfSwitch", "item", "weapon",
                                                "armor",  "accessory", "gold",       "actor"};
constexpr const char* kCompareOps[] = {"==", "!=", "<", "<=", ">", ">="};
constexpr const char* kRouteDirections[] = {"down",    "left",   "right",         "up",
                                            "forward", "random", "toward-player", "away-from-player"};
constexpr std::string_view kRouteOrder[] = {"type", "speed", "frequency", "target", "route", "repeat", "skip", "wait"};

// Поле команды на своё место по порядку ключей команды.
void setField(JsonDocument& command, std::string_view key, JsonDocument value) {
    const CommandDesc* desc = findCommand(stringOr(command, "cmd"));
    if (desc != nullptr) {
        setOrdered(command, key, std::move(value), desc->keyOrder);
    } else {
        command[std::string(key)] = std::move(value);
    }
}

bool onOffCombo(const char* label, bool& value) {
    bool changed = false;
    if (ImGui::BeginCombo(label, tr(value ? "value.on" : "value.off"))) {
        if (ImGui::Selectable(tr("value.on"), value) && !value) {
            value = true;
            changed = true;
        }
        if (ImGui::Selectable(tr("value.off"), !value) && value) {
            value = false;
            changed = true;
        }
        ImGui::EndCombo();
    }
    return changed;
}

bool stringCombo(const char* label, std::span<const char* const> values, std::string& value, const char* termPrefix) {
    bool changed = false;
    const auto name = [&](const char* candidate) {
        if (termPrefix == nullptr) {
            return std::string(candidate);
        }
        const std::string key = std::string(termPrefix) + candidate;
        return std::string(tr(key.c_str()));
    };
    if (ImGui::BeginCombo(label, name(value.c_str()).c_str())) {
        for (const char* candidate : values) {
            if (ImGui::Selectable(name(candidate).c_str(), value == candidate) && value != candidate) {
                value = candidate;
                changed = true;
            }
        }
        ImGui::EndCombo();
    }
    return changed;
}

float fieldWidth() {
    return ImGui::GetFontSize() * 14.0f;
}

// Первая запись вида kind (новая команда, товар, часть условия); нет записей — 1.
int firstItemId(const data::Database& db, data::ItemKind kind) {
    if (kind == data::ItemKind::Item) {
        return db.items.empty() ? 1 : db.items.front().id;
    }
    const std::vector<data::EquipmentDef>& list = db.equipmentList(kind);
    return list.empty() ? 1 : list.front().id;
}

// Вид вещи переключателем «Предмет · Оружие · Экипировка · Аксессуар». true — вид сменён.
bool itemKindRadio(data::ItemKind& kind) {
    int value = static_cast<int>(kind);
    bool changed = false;
    for (std::size_t k = 0; k < data::kItemKindCount; ++k) {
        if (k > 0) {
            ImGui::SameLine();
        }
        const std::string term = "form.goodKind." + std::string(data::itemKindKey(static_cast<data::ItemKind>(k)));
        changed = ImGui::RadioButton(tr(term.c_str()), &value, static_cast<int>(k)) || changed;
    }
    kind = static_cast<data::ItemKind>(value);
    return changed;
}

} // namespace

// ---------------------------------------------------------------------------------------------
// Выбор записей

std::string EditorApp::recordName(Record kind, int id) {
    const data::Database& db = m_project->game().database;
    std::string name;
    switch (kind) {
    case Record::Actor:
        if (const data::ActorDef* actor = db.actor(id)) {
            name = actor->name;
        }
        break;
    case Record::Item:
        if (const data::ItemDef* item = db.item(id)) {
            name = item->name;
        }
        break;
    case Record::Weapon:
    case Record::Armor:
    case Record::Accessory: {
        const data::ItemKind item = kind == Record::Weapon  ? data::ItemKind::Weapon
                                    : kind == Record::Armor ? data::ItemKind::Armor
                                                            : data::ItemKind::Accessory;
        if (const data::EquipmentDef* equipment = db.equipmentDef(item, id)) {
            name = equipment->name;
        }
        break;
    }
    case Record::Troop:
        if (const data::TroopDef* troop = db.troop(id)) {
            name = troop->name;
        }
        break;
    case Record::State:
        if (const data::StateDef* state = db.state(id)) {
            name = state->name;
        }
        break;
    case Record::Skill:
        if (const data::SkillDef* skill = db.skill(id)) {
            name = skill->name;
        }
        break;
    case Record::Enemy:
        if (const data::EnemyDef* enemy = db.enemy(id)) {
            name = enemy->name;
        }
        break;
    case Record::Particle:
        if (const data::ParticleEffectDef* effect = db.particleEffect(id)) {
            name = effect->name;
        }
        break;
    case Record::CommonEvent: {
        // Общие события — как они сейчас в редакторе (могли появиться после открытия проекта).
        const std::string path = commonEventPath(id);
        if (const JsonDocument* event = m_project->document(path)) {
            name = stringOr(*event, "name");
        }
        break;
    }
    }
    return "#" + std::to_string(id) + (name.empty() ? std::string() : " " + m_project->text(name));
}

bool EditorApp::recordCombo(const char* label, Record kind, int& id) {
    const data::Database& db = m_project->game().database;
    std::vector<int> ids;
    switch (kind) {
    case Record::Actor:
        for (const data::ActorDef& record : db.actors) {
            ids.push_back(record.id);
        }
        break;
    case Record::Item:
        for (const data::ItemDef& record : db.items) {
            ids.push_back(record.id);
        }
        break;
    case Record::Weapon:
    case Record::Armor:
    case Record::Accessory: {
        const data::ItemKind item = kind == Record::Weapon  ? data::ItemKind::Weapon
                                    : kind == Record::Armor ? data::ItemKind::Armor
                                                            : data::ItemKind::Accessory;
        for (const data::EquipmentDef& record : db.equipmentList(item)) {
            ids.push_back(record.id);
        }
        break;
    }
    case Record::Troop:
        for (const data::TroopDef& record : db.troops) {
            ids.push_back(record.id);
        }
        break;
    case Record::State:
        for (const data::StateDef& record : db.states) {
            ids.push_back(record.id);
        }
        break;
    case Record::Skill:
        for (const data::SkillDef& record : db.skills) {
            ids.push_back(record.id);
        }
        break;
    case Record::Enemy:
        for (const data::EnemyDef& record : db.enemies) {
            ids.push_back(record.id);
        }
        break;
    case Record::Particle:
        for (const data::ParticleEffectDef& record : db.particles) {
            ids.push_back(record.id);
        }
        break;
    case Record::CommonEvent:
        if (const JsonDocument* index = m_project->document(kCommonIndexPath)) {
            ids = commonEventIds(*index);
        }
        break;
    }
    bool changed = false;
    if (ImGui::BeginCombo(label, recordName(kind, id).c_str())) {
        for (const int candidate : ids) {
            ImGui::PushID(candidate);
            if (ImGui::Selectable(recordName(kind, candidate).c_str(), candidate == id) && candidate != id) {
                id = candidate;
                changed = true;
            }
            ImGui::PopID();
        }
        if (ids.empty()) {
            ImGui::TextDisabled("%s", tr("form.noRecords"));
        }
        ImGui::EndCombo();
    }
    return changed;
}

bool EditorApp::switchCombo(const char* label, JsonDocument& value) {
    const SummaryContext context = summaryContext();
    const data::NameTable& names = m_project->game().database.names;
    bool changed = false;
    ImGui::PushID(label);
    ImGui::BeginGroup();
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 9.0f);
    if (ImGui::BeginCombo("##named", switchLabel(value, context).c_str())) {
        for (const auto& [id, name] : names.switches) {
            const std::string item = "#" + std::to_string(id) + " " + name;
            if (ImGui::Selectable(item.c_str())) {
                value = name;
                changed = true;
            }
        }
        if (names.switches.empty()) {
            ImGui::TextDisabled("%s", tr("form.noNames"));
        }
        ImGui::EndCombo();
    }
    ImGui::SameLine();
    int number = value.is_number_integer() ? value.get<int>() : 0;
    if (value.is_string()) {
        number = names.switchId(value.get<std::string>()).value_or(0);
    }
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 6.5f);
    int edited = number;
    if (intField("##number", number, edited)) {
        value = std::clamp(edited, 1, data::kMaxSwitchId);
        changed = true;
    }
    if (label[0] != '#' || label[1] != '#') {
        ImGui::SameLine();
        ImGui::TextUnformatted(label);
    }
    ImGui::EndGroup();
    ImGui::PopID();
    return changed;
}

bool EditorApp::variableCombo(const char* label, JsonDocument& value) {
    const SummaryContext context = summaryContext();
    const data::NameTable& names = m_project->game().database.names;
    bool changed = false;
    ImGui::PushID(label);
    ImGui::BeginGroup();
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 9.0f);
    if (ImGui::BeginCombo("##named", variableLabel(value, context).c_str())) {
        for (const auto& [id, name] : names.variables) {
            const std::string item = "#" + std::to_string(id) + " " + name;
            if (ImGui::Selectable(item.c_str())) {
                value = name;
                changed = true;
            }
        }
        if (names.variables.empty()) {
            ImGui::TextDisabled("%s", tr("form.noNames"));
        }
        ImGui::EndCombo();
    }
    ImGui::SameLine();
    int number = value.is_number_integer() ? value.get<int>() : 0;
    if (value.is_string()) {
        number = names.variableId(value.get<std::string>()).value_or(0);
    }
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 6.5f);
    int edited = number;
    if (intField("##number", number, edited)) {
        value = std::clamp(edited, 1, data::kMaxVariableId);
        changed = true;
    }
    if (label[0] != '#' || label[1] != '#') {
        ImGui::SameLine();
        ImGui::TextUnformatted(label);
    }
    ImGui::EndGroup();
    ImGui::PopID();
    return changed;
}

bool EditorApp::mapCombo(const char* label, std::string& mapId) {
    bool changed = false;
    const std::string current = mapDisplayName(mapId) + " (" + mapId + ")";
    if (ImGui::BeginCombo(label, current.c_str())) {
        const data::MapIndex index = mapIndex();
        for (const data::MapIndexEntry& entry : index.maps) {
            const std::string item = mapDisplayName(entry.id) + " (" + entry.id + ")";
            if (ImGui::Selectable(item.c_str(), entry.id == mapId) && entry.id != mapId) {
                mapId = entry.id;
                changed = true;
            }
        }
        ImGui::EndCombo();
    }
    return changed;
}

// ---------------------------------------------------------------------------------------------
// Тексты

void EditorApp::refreshStringUses() {
    if (m_stringUsesRevision != m_project->changeCount()) {
        m_stringUses = m_project->stringKeyUses();
        m_stringUsesRevision = m_project->changeCount();
    }
}

std::string EditorApp::formText(const JsonPointer& at, const std::string& value) {
    const auto it = m_form.texts.find(at.to_string());
    return it != m_form.texts.end() ? it->second : m_project->text(value);
}

bool EditorApp::drawTextField(const char* label, JsonDocument& object, std::string_view key, const JsonPointer& at,
                              bool multiline, bool markup) {
    const std::string value = stringOr(object, key);
    const std::string id = at.to_string();
    auto it = m_form.texts.find(id);
    if (it == m_form.texts.end()) {
        it = m_form.texts.emplace(id, m_project->text(value)).first;
    }
    std::string& buffer = it->second;
    const bool isKey = value.starts_with(data::kStringKeyPrefix);
    bool changed = false;
    if (multiline) {
        ImGui::TextUnformatted(label);
        const std::string hidden = std::string("##") + label;
        changed = ImGui::InputTextMultiline(hidden.c_str(), &buffer,
                                            ImVec2(-1.0f, ImGui::GetTextLineHeight() * (markup ? 5.0f : 4.0f) +
                                                              ImGui::GetStyle().FramePadding.y * 2.0f));
    } else {
        changed = ImGui::InputText(label, &buffer);
    }
    if (changed && !isKey) {
        setField(object, key, buffer);
    }
    if (isKey) {
        // Решение 7 плана M5b: общий ключ меняет текст во всех местах — об этом видно сразу.
        const auto uses = m_stringUses.find(value);
        const int count = uses != m_stringUses.end() ? uses->second : 1;
        ImGui::TextDisabled("%s", trf("form.stringKey", value).c_str());
        if (count > 1) {
            ImGui::SameLine();
            ImGui::TextColored(ImVec4(1.0f, 0.78f, 0.35f, 1.0f), "%s",
                               trf("form.stringShared", std::to_string(count)).c_str());
            ImGui::SameLine();
            const std::string button = std::string(tr("form.detach")) + "##" + id;
            if (ImGui::SmallButton(button.c_str())) {
                setField(object, key, buffer);
            }
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("%s", tr("form.detachHint"));
            }
        }
    }
    if (markup) {
        ImGui::TextDisabled("%s", tr("form.markupHint"));
    }
    return changed;
}

void EditorApp::drawMessagePreview(const gameplay::MessageRequest& request) {
    if (!m_preview) {
        m_preview = std::make_unique<MessagePreview>(m_renderer, *m_registry, m_project->game());
    }
    ImGui::SeparatorText(tr("form.preview"));
    if (!m_preview->ready()) {
        ImGui::TextDisabled("%s", tr("form.previewNoFont"));
        return;
    }
    // Ошибки разметки — здесь, а не в консоли: пока автор печатает, тег ещё не закрыт.
    std::vector<std::string> warnings = m_preview->markupWarnings(request.text);
    for (const std::string& choice : request.choices) {
        const std::vector<std::string> more = m_preview->markupWarnings(choice);
        warnings.insert(warnings.end(), more.begin(), more.end());
    }
    for (const std::string& warning : warnings) {
        ImGui::TextColored(ImVec4(1.0f, 0.78f, 0.35f, 1.0f), "%s", trf("form.markupWarning", warning).c_str());
    }
    float width = ImGui::GetContentRegionAvail().x;
    float height = width * 9.0f / 16.0f;
    const float maxHeight = ImGui::GetFontSize() * 16.0f;
    if (height > maxHeight) {
        height = maxHeight;
        width = height * 16.0f / 9.0f;
    }
    const ImVec2 min = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("preview", ImVec2(width, height));
    m_preview->draw(*ImGui::GetWindowDrawList(), min.x, min.y, min.x + width, min.y + height, request);
}

void EditorApp::drawNameInputPreview(const JsonDocument& command) {
    if (!m_preview) {
        m_preview = std::make_unique<MessagePreview>(m_renderer, *m_registry, m_project->game());
    }
    ImGui::SeparatorText(tr("form.preview"));
    if (!m_preview->ready()) {
        ImGui::TextDisabled("%s", tr("form.previewNoFont"));
        return;
    }
    // В поле — имя персонажа из базы данных (в игре — нынешнее, у героя после ввода — заданное игроком).
    const data::Database& db = m_project->game().database;
    const data::ActorDef* actor = db.actor(intOr(command, "actor", 0));
    const std::string name = actor != nullptr ? m_project->text(actor->name) : std::string();
    std::optional<render::Texture> portrait;
    if (actor != nullptr && !actor->portrait.empty()) {
        if (const data::LoadResult<render::Texture> texture = textureFor(actor->portrait); texture) {
            portrait = *texture.value;
        }
    }
    float width = ImGui::GetContentRegionAvail().x;
    float height = width * 9.0f / 16.0f;
    const float maxHeight = ImGui::GetFontSize() * 16.0f;
    if (height > maxHeight) {
        height = maxHeight;
        width = height * 16.0f / 9.0f;
    }
    const ImVec2 min = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("preview", ImVec2(width, height));
    m_preview->drawNameInput(*ImGui::GetWindowDrawList(), min.x, min.y, min.x + width, min.y + height, name,
                             intOr(command, "maxLength", data::kDefaultNameLength), portrait ? &*portrait : nullptr);
}

// ---------------------------------------------------------------------------------------------
// Поля по таблице

void EditorApp::drawFields(const CommandDesc& desc, JsonDocument& command) {
    if (desc.fields.empty()) {
        ImGui::TextDisabled("%s", tr("form.noFields"));
        return;
    }
    ImGui::PushItemWidth(fieldWidth());
    for (const FieldDesc& field : desc.fields) {
        // Эффект погоды — только у вида «эффект частиц»; у других видов поля нет и в данных.
        if (field.kind == FieldKind::WeatherEffect && stringOr(command, "kind", "none") != "effect") {
            command.erase(std::string(field.key));
            continue;
        }
        // Поле режима (прокрутка карты, M13c; время суток и свет, M13d): скрытое — не в данных, появившееся — со
        // значением по умолчанию.
        if (!field.visibleWhen.empty()) {
            const std::string key(field.key);
            if (!fieldVisible(field, command)) {
                command.erase(key);
                continue;
            }
            if (!command.contains(key)) {
                const std::vector<std::string_view> values = choiceValues(field);
                if (JsonDocument value = defaultField(desc.id, field.key); !value.is_null()) {
                    setField(command, key, std::move(value));
                } else if (field.kind == FieldKind::Choice && !values.empty()) {
                    setField(command, key, std::string(values.front()));
                } else if (field.kind == FieldKind::Int) {
                    setField(command, key, field.min);
                }
            }
        }
        ImGui::PushID(field.key.data(), field.key.data() + field.key.size());
        drawField(field, command, JsonPointer("/" + std::string(field.key)));
        ImGui::PopID();
    }
    ImGui::PopItemWidth();
}

bool EditorApp::drawField(const FieldDesc& field, JsonDocument& command, const JsonPointer& at) {
    const std::string labelKey = "field." + std::string(field.label);
    const char* label = tr(labelKey.c_str());
    const std::string key(field.key);
    bool changed = false;
    switch (field.kind) {
    case FieldKind::Text:
    case FieldKind::Multiline:
    case FieldKind::Markup:
        changed =
            drawTextField(label, command, key, at, field.kind != FieldKind::Text, field.kind == FieldKind::Markup);
        if (changed && field.removeWhenEmpty && stringOr(command, key).empty()) {
            command.erase(key);
        }
        break;
    case FieldKind::Code: {
        std::string code = stringOr(command, key);
        ImGui::TextUnformatted(label);
        if (ImGui::InputTextMultiline("##code", &code, ImVec2(-1.0f, ImGui::GetFontSize() * 8.0f))) {
            setField(command, key, code);
            changed = true;
        }
        break;
    }
    case FieldKind::Int: {
        int value = intOr(command, key, field.min);
        if (ImGui::InputInt(label, &value)) {
            setField(command, key, std::clamp(value, field.min, field.max));
            changed = true;
        }
        break;
    }
    case FieldKind::Bool: {
        bool value = boolOr(command, key, key == "canEscape" || key == "value");
        if (ImGui::Checkbox(label, &value)) {
            setField(command, key, value);
            changed = true;
            // Ветвь побега или поражения без своего флажка движок не принимает (не выполнится).
            if (!value && key == "canEscape") {
                command.erase("escape");
            }
            if (!value && key == "canLose") {
                command.erase("lose");
            }
        }
        break;
    }
    case FieldKind::Choice: {
        const std::vector<std::string_view> values = choiceValues(field);
        std::string value = stringOr(command, key, values.empty() ? std::string_view() : values.front());
        const auto name = [&](std::string_view candidate) {
            const std::string termKey = "value." + std::string(field.label) + "." + std::string(candidate);
            const char* text = tr(termKey.c_str());
            return termKey == text ? std::string(candidate) : std::string(text);
        };
        if (ImGui::BeginCombo(label, name(value).c_str())) {
            for (const std::string_view candidate : values) {
                if (ImGui::Selectable(name(candidate).c_str(), candidate == value) && candidate != value) {
                    setField(command, key, std::string(candidate));
                    changed = true;
                }
            }
            ImGui::EndCombo();
        }
        break;
    }
    case FieldKind::Switch:
    case FieldKind::Variable: {
        JsonDocument value = command.value(key, JsonDocument(1));
        if (field.kind == FieldKind::Switch ? switchCombo(label, value) : variableCombo(label, value)) {
            setField(command, key, value);
            changed = true;
        }
        break;
    }
    case FieldKind::SelfSwitch: {
        static constexpr const char* kLetters[] = {"A", "B", "C", "D"};
        std::string value = stringOr(command, key, "A");
        if (stringCombo(label, kLetters, value, nullptr)) {
            setField(command, key, value);
            changed = true;
        }
        break;
    }
    case FieldKind::Actor:
    case FieldKind::Troop:
    case FieldKind::State:
    case FieldKind::CommonEvent: {
        const Record kind = field.kind == FieldKind::Actor   ? Record::Actor
                            : field.kind == FieldKind::Troop ? Record::Troop
                            : field.kind == FieldKind::State ? Record::State
                                                             : Record::CommonEvent;
        int id = intOr(command, key, 1);
        if (recordCombo(label, kind, id)) {
            setField(command, key, id);
            changed = true;
        }
        break;
    }
    case FieldKind::ActorOrParty: {
        // Значение — до списка: «Партия» перезаписывает поле строкой в том же кадре, и указатель на поле
        // дал бы get<int>() от строки (исключение — редактор закрывался).
        const JsonDocument* value = fieldOf(command, key);
        const bool party = value == nullptr || value->is_string();
        const int currentId = party ? 0 : intOr(command, key, 0);
        const std::string current = party ? std::string(tr("value.party")) : recordName(Record::Actor, currentId);
        if (ImGui::BeginCombo(label, current.c_str())) {
            if (ImGui::Selectable(tr("value.party"), party) && !party) {
                setField(command, key, "party");
                changed = true;
            }
            for (const data::ActorDef& actor : m_project->game().database.actors) {
                ImGui::PushID(actor.id);
                if (ImGui::Selectable(recordName(Record::Actor, actor.id).c_str(), !party && currentId == actor.id)) {
                    setField(command, key, actor.id);
                    changed = true;
                }
                ImGui::PopID();
            }
            ImGui::EndCombo();
        }
        break;
    }
    case FieldKind::ItemOrEquipment: {
        data::ItemKind kind = itemKindOf(command);
        const data::ItemKind before = kind;
        if (itemKindRadio(kind) && kind != before) {
            command.erase(std::string(data::itemKindKey(before)));
            setField(command, data::itemKindKey(kind), firstItemId(m_project->game().database, kind));
            changed = true;
        }
        const std::string current(data::itemKindKey(kind));
        int id = intOr(command, current, 1);
        if (recordCombo(label, itemRecord(kind), id)) {
            setField(command, current, id);
            changed = true;
        }
        break;
    }
    case FieldKind::BattlerTarget: {
        int kind = command.contains("enemy") ? 1 : 0;
        const int before = kind;
        ImGui::RadioButton(tr("form.targetActor"), &kind, 0);
        ImGui::SameLine();
        ImGui::RadioButton(tr("form.targetEnemy"), &kind, 1);
        if (kind != before) {
            command.erase(before == 1 ? "enemy" : "actor");
            setField(command, kind == 1 ? "enemy" : "actor", kind == 1 ? JsonDocument("all") : JsonDocument("party"));
            changed = true;
        }
        if (kind == 0) {
            changed =
                drawField({"actor", FieldKind::ActorOrParty, field.label, 0, 0, {}, false, {}}, command, at) || changed;
        } else {
            changed = drawField({"enemy", FieldKind::Enemy, "enemy", 0, 0, {}, false, {}}, command, at) || changed;
        }
        break;
    }
    case FieldKind::Enemy: {
        const JsonDocument* value = fieldOf(command, key);
        const int number = value != nullptr && value->is_number_integer() ? value->get<int>() : -1;
        const std::string current =
            number < 0 ? std::string(tr("value.allEnemies")) : trf("value.enemyNumber", std::to_string(number + 1));
        if (ImGui::BeginCombo(label, current.c_str())) {
            if (ImGui::Selectable(tr("value.allEnemies"), number < 0) && number >= 0) {
                setField(command, key, "all");
                changed = true;
            }
            for (int i = 0; i < 8; ++i) {
                if (ImGui::Selectable(trf("value.enemyNumber", std::to_string(i + 1)).c_str(), i == number) &&
                    i != number) {
                    setField(command, key, i);
                    changed = true;
                }
            }
            ImGui::EndCombo();
        }
        break;
    }
    case FieldKind::Map: {
        std::string map = stringOr(command, key);
        if (mapCombo(label, map)) {
            setField(command, key, map);
            changed = true;
        }
        break;
    }
    case FieldKind::Direction: {
        static constexpr const char* kDirections[] = {"", "down", "left", "right", "up"};
        std::string value = stringOr(command, key);
        const auto name = [](const std::string& direction) {
            const std::string termKey = "value.direction." + (direction.empty() ? std::string("keep") : direction);
            return std::string(tr(termKey.c_str()));
        };
        if (ImGui::BeginCombo(label, name(value).c_str())) {
            for (const char* candidate : kDirections) {
                if (ImGui::Selectable(name(candidate).c_str(), value == candidate) && value != candidate) {
                    if (candidate[0] == '\0') {
                        command.erase(key);
                    } else {
                        setField(command, key, candidate);
                    }
                    changed = true;
                }
            }
            ImGui::EndCombo();
        }
        break;
    }
    case FieldKind::Music:
    case FieldKind::Sound:
    case FieldKind::Ambience:
    case FieldKind::Jingle: {
        std::string file = stringOr(command, key);
        if (fileCombo(label, audioFolder(field.kind), file)) {
            setField(command, key, file);
            changed = true;
        }
        break;
    }
    case FieldKind::EffectPreset: {
        // Пресет эффектов (M15c): стандартные и свои из «Технологии → Звук → Эффекты»; пусто — снять эффект.
        if (const std::optional<std::string> preset =
                effectPresetCombo(label, stringOr(command, key), "value.effectOff")) {
            setField(command, key, *preset);
            changed = true;
        }
        break;
    }
    case FieldKind::Pitch:
    case FieldKind::Pan: {
        // Ползунок; значение по умолчанию (100 % и середина) — поля в данных нет.
        const int fallback = field.kind == FieldKind::Pitch ? 100 : 0;
        int value = intOr(command, key, fallback);
        if (ImGui::SliderInt(label, &value, field.min, field.max, field.kind == FieldKind::Pitch ? "%d %%" : "%d")) {
            value = std::clamp(value, field.min, field.max);
            if (value == fallback) {
                command.erase(std::string(key));
            } else {
                setField(command, key, value);
            }
            changed = true;
        }
        break;
    }
    case FieldKind::Color: {
        // "#rrggbb" — выбор цвета ImGui; прочее (нет поля, ошибка) — белый.
        const std::optional<data::Rgba8> parsed = data::parseHexColor(stringOr(command, key, "#ffffff"));
        const data::Rgba8 rgba = parsed.value_or(data::Rgba8{255, 255, 255, 255});
        float color[3] = {static_cast<float>(rgba.r) / 255.0f, static_cast<float>(rgba.g) / 255.0f,
                          static_cast<float>(rgba.b) / 255.0f};
        if (ImGui::ColorEdit3(label, color)) {
            const auto byte = [](float value) {
                return static_cast<unsigned>(std::lround(std::clamp(value, 0.0f, 1.0f) * 255.0f));
            };
            char hex[8];
            std::snprintf(hex, sizeof(hex), "#%02x%02x%02x", byte(color[0]), byte(color[1]), byte(color[2]));
            setField(command, key, std::string(hex));
            changed = true;
        }
        break;
    }
    case FieldKind::ParticleEffect: {
        // Снять частицы можно и без эффекта: 0 — все частицы цели.
        const bool stop = stringOr(command, "mode", "once") == "stop";
        int id = intOr(command, key, stop ? 0 : 1);
        const std::string current = id == 0 ? std::string(tr("value.particlesAll")) : recordName(Record::Particle, id);
        if (ImGui::BeginCombo(label, current.c_str())) {
            if (stop && ImGui::Selectable(tr("value.particlesAll"), id == 0) && id != 0) {
                setField(command, key, 0);
                changed = true;
            }
            for (const data::ParticleEffectDef& effect : m_project->game().database.particles) {
                ImGui::PushID(effect.id);
                if (ImGui::Selectable(recordName(Record::Particle, effect.id).c_str(), effect.id == id) &&
                    effect.id != id) {
                    setField(command, key, effect.id);
                    changed = true;
                }
                ImGui::PopID();
            }
            if (m_project->game().database.particles.empty()) {
                ImGui::TextDisabled("%s", tr("form.noRecords"));
            }
            ImGui::EndCombo();
        }
        break;
    }
    case FieldKind::WeatherEffect: {
        int id = intOr(command, key, 0);
        if (weatherEffectCombo(label, id)) {
            setField(command, key, id);
            changed = true;
        }
        break;
    }
    case FieldKind::ParticleTarget:
    case FieldKind::CameraTarget:
    case FieldKind::CharacterTarget:
    case FieldKind::SoundTarget: {
        // Цель частиц: это событие, герой, клетка или событие по ID; цель камеры (M13c) — вместо клетки «стоять»;
        // персонаж (свет, M13d) — без третьего пункта; звук (M15b) — ещё «без позиции» (поля нет) и радиус.
        const bool camera = field.kind == FieldKind::CameraTarget;
        const bool character = field.kind == FieldKind::CharacterTarget;
        const bool sound = field.kind == FieldKind::SoundTarget;
        const JsonDocument* target = fieldOf(command, key);
        const std::string fallback = sound ? "none" : camera || character ? "player" : "this";
        const std::string kind = target == nullptr             ? fallback
                                 : target->is_number_integer() ? std::string()
                                 : target->is_string()         ? target->get<std::string>()
                                                               : fallback;
        const auto targetName = [&]() {
            if (kind == "player") {
                return std::string(tr("value.target.player"));
            }
            if (kind == "cell") {
                return std::string(tr("value.target.cellPick"));
            }
            if (kind == "stay") {
                return std::string(tr("value.target.stay"));
            }
            if (kind == "none") {
                return std::string(tr("value.target.none"));
            }
            if (kind.empty()) {
                return trf("value.target.event", std::to_string(target->get<int>()));
            }
            return std::string(tr("value.target.this"));
        };
        const auto setKind = [&](JsonDocument value) {
            setField(command, key, std::move(value));
            const bool cell = command[key].is_string() && command[key].get<std::string>() == "cell";
            if (!cell) {
                command.erase("x"); // у камеры клетки нет
                command.erase("y");
            } else if (!command.contains("x")) {
                setField(command, "x", 0);
                setField(command, "y", 0);
            }
            changed = true;
        };
        if (ImGui::BeginCombo(label, targetName().c_str())) {
            if (sound && ImGui::Selectable(tr("value.target.none"), kind == "none") && kind != "none") {
                for (const char* name : {"target", "x", "y", "radius"}) {
                    command.erase(name);
                }
                changed = true;
            }
            if (ImGui::Selectable(tr("value.target.this"), kind == "this")) {
                setKind("this");
            }
            if (ImGui::Selectable(tr("value.target.player"), kind == "player")) {
                setKind("player");
            }
            if (character) {
                // только «это событие», «герой» и события по ID
            } else if (camera ? ImGui::Selectable(tr("value.target.stay"), kind == "stay")
                              : ImGui::Selectable(tr("value.target.cellPick"), kind == "cell")) {
                setKind(camera ? "stay" : "cell");
            }
            for (const MapSession::EventSprite& event : m_map.events) {
                const std::string text = trf("value.target.event", std::to_string(event.id)) + " " + event.name;
                ImGui::PushID(event.id);
                if (ImGui::Selectable(text.c_str(), kind.empty() && target->get<int>() == event.id)) {
                    setKind(event.id);
                }
                ImGui::PopID();
            }
            ImGui::EndCombo();
        }
        if (kind == "cell") {
            int x = intOr(command, "x", 0);
            int y = intOr(command, "y", 0);
            ImGui::PushItemWidth(ImGui::GetFontSize() * 7.0f);
            if (ImGui::InputInt(tr("field.x"), &x)) {
                setField(command, "x", std::clamp(x, 0, 1023));
                changed = true;
            }
            ImGui::SameLine();
            if (ImGui::InputInt(tr("field.y"), &y)) {
                setField(command, "y", std::clamp(y, 0, 1023));
                changed = true;
            }
            ImGui::PopItemWidth();
        }
        if (sound && fieldOf(command, key) != nullptr) {
            int radius = intOr(command, "radius", data::kDefaultSoundRadius);
            ImGui::SetNextItemWidth(ImGui::GetFontSize() * 7.0f);
            if (ImGui::InputInt(tr("field.soundRadius"), &radius)) {
                radius = std::clamp(radius, data::kMinSoundRadius, data::kMaxSoundRadius);
                if (radius == data::kDefaultSoundRadius) {
                    command.erase("radius");
                } else {
                    setField(command, "radius", radius);
                }
                changed = true;
            }
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("%s", tr("field.soundRadiusHint"));
            }
        }
        break;
    }
    case FieldKind::Number: {
        // Пределы — в сотых; шаг — сотая.
        const double min = field.min / 100.0;
        const double max = field.max / 100.0;
        double value = command.contains(key) && command[key].is_number() ? command[key].get<double>() : 0.0;
        if (ImGui::InputDouble(label, &value, 0.05, 0.5, "%.2f")) {
            setField(command, key, std::round(std::clamp(value, min, max) * 100.0) / 100.0);
            changed = true;
        }
        break;
    }
    case FieldKind::ParallaxImage: {
        std::string image = stringOr(command, key);
        if (imageCombo(label, "assets/parallax", image, true)) {
            setField(command, key, image);
            changed = true;
        }
        break;
    }
    case FieldKind::FilterShader: {
        std::string id = stringOr(command, key);
        if (shaderCombo(label, data::PluginShaderKind::Filter, id, false)) {
            setField(command, key, id);
            command.erase("params"); // параметры другого шейдера ему не подходят
            changed = true;
        }
        break;
    }
    case FieldKind::ShaderParams: {
        const data::PluginShaderDef* def = projectShader(stringOr(command, "shader"));
        ImGui::TextUnformatted(label);
        if (def == nullptr) {
            ImGui::TextDisabled("%s", tr("form.noShaderParams"));
            break;
        }
        JsonDocument params = valueOr(command, key, JsonDocument::object());
        if (drawShaderParams(*def, params)) {
            if (params.empty()) {
                command.erase(key);
            } else {
                setField(command, key, std::move(params));
            }
            changed = true;
        }
        break;
    }
    case FieldKind::Json: {
        std::string& text = m_form.jsonTexts[at.to_string()];
        if (text.empty() && command.contains(key)) {
            text = data::writeJsonLine(command[key]);
        }
        ImGui::TextUnformatted(label);
        if (ImGui::InputTextMultiline("##json", &text, ImVec2(-1.0f, ImGui::GetFontSize() * 4.0f))) {
            std::string error;
            if (text.empty() && field.removeWhenEmpty) {
                command.erase(key);
            } else if (auto parsed = data::parseJsonDocument(
                           {reinterpret_cast<const std::uint8_t*>(text.data()), text.size()}, error)) {
                setField(command, key, std::move(*parsed));
            }
            changed = true;
        }
        std::string error;
        if (!text.empty() &&
            !data::parseJsonDocument({reinterpret_cast<const std::uint8_t*>(text.data()), text.size()}, error)) {
            ImGui::TextColored(ImVec4(1.0f, 0.5f, 0.45f, 1.0f), "%s", error.c_str());
        }
        break;
    }
    }
    return changed;
}

// ---------------------------------------------------------------------------------------------
// Свои формы

void EditorApp::drawTextForm(JsonDocument& command) {
    refreshStringUses();
    ImGui::PushItemWidth(fieldWidth());
    if (drawTextField(tr("field.speaker"), command, "speaker", JsonPointer("/speaker"), false, false) &&
        stringOr(command, "speaker").empty()) {
        command.erase("speaker");
    }
    ImGui::PopItemWidth();
    drawTextField(tr("field.text"), command, "text", JsonPointer("/text"), true, true);
    gameplay::MessageRequest request;
    request.speaker = formText(JsonPointer("/speaker"), stringOr(command, "speaker"));
    request.text = formText(JsonPointer("/text"), stringOr(command, "text"));
    drawMessagePreview(request);
}

void EditorApp::drawChoiceForm(JsonDocument& command) {
    refreshStringUses();
    JsonDocument options = valueOr(command, "options", JsonDocument::array());
    const std::size_t count = options.is_array() ? options.size() : 0;
    std::optional<std::size_t> remove;
    ImGui::PushItemWidth(fieldWidth());
    for (std::size_t i = 0; i < count; ++i) {
        ImGui::PushID(static_cast<int>(i));
        const std::string label = trf("form.option", std::to_string(i + 1));
        JsonDocument& list = command["options"];
        // Поле варианта — элемент массива: правим через объект-обёртку { "v": … }.
        JsonDocument holder = JsonDocument::object({{"v", list[i]}});
        const JsonPointer at = JsonPointer("/options") / i;
        if (drawTextField(label.c_str(), holder, "v", at, false, false) || holder["v"] != list[i]) {
            list[i] = holder["v"];
        }
        ImGui::SameLine();
        ImGui::BeginDisabled(count <= 1);
        if (ImGui::SmallButton(tr("form.removeOption"))) {
            remove = i;
        }
        ImGui::EndDisabled();
        ImGui::PopID();
    }
    ImGui::PopItemWidth();
    if (remove) {
        // Ветвь варианта удаляется вместе с ним; тексты правок сдвигаются за вариантами.
        std::vector<std::string> values;
        for (std::size_t i = 0; i < count; ++i) {
            if (i != *remove) {
                values.push_back(command["options"][i].is_string() ? command["options"][i].get<std::string>()
                                                                   : std::string());
            }
        }
        JsonDocument branches = valueOr(command, "branches", JsonDocument::array());
        if (branches.is_array() && *remove < branches.size()) {
            branches.erase(*remove);
            setField(command, "branches", branches);
        }
        for (std::size_t i = *remove; i + 1 < count; ++i) {
            const std::string to = (JsonPointer("/options") / i).to_string();
            const std::string from = (JsonPointer("/options") / (i + 1)).to_string();
            if (const auto it = m_form.texts.find(from); it != m_form.texts.end()) {
                m_form.texts[to] = it->second;
            } else {
                m_form.texts.erase(to);
            }
        }
        m_form.texts.erase((JsonPointer("/options") / (count - 1)).to_string());
        const int cancel = intOr(command, "cancel", -1);
        setChoiceOptions(command, values);
        if (cancel == static_cast<int>(*remove)) {
            command.erase("cancel");
        } else if (cancel > static_cast<int>(*remove)) {
            setField(command, "cancel", cancel - 1);
        }
    }
    ImGui::BeginDisabled(count >= static_cast<std::size_t>(data::kMaxChoiceOptions));
    if (ImGui::SmallButton(tr("form.addOption"))) {
        std::vector<std::string> values;
        for (const JsonDocument& option : command["options"]) {
            values.push_back(option.is_string() ? option.get<std::string>() : std::string());
        }
        values.push_back(trf("form.optionDefault", std::to_string(values.size() + 1)));
        setChoiceOptions(command, values);
    }
    ImGui::EndDisabled();

    const int cancel = intOr(command, "cancel", -1);
    const auto cancelName = [&](int value) {
        return value < 0 ? std::string(tr("form.cancelNone")) : trf("form.option", std::to_string(value + 1));
    };
    ImGui::SetNextItemWidth(fieldWidth());
    if (ImGui::BeginCombo(tr("form.cancel"), cancelName(cancel).c_str())) {
        for (int value = -1; value < static_cast<int>(command["options"].size()); ++value) {
            if (ImGui::Selectable(cancelName(value).c_str(), value == cancel) && value != cancel) {
                if (value < 0) {
                    command.erase("cancel");
                } else {
                    setField(command, "cancel", value);
                }
            }
        }
        ImGui::EndCombo();
    }
    gameplay::MessageRequest request;
    for (std::size_t i = 0; i < command["options"].size(); ++i) {
        const JsonDocument& option = command["options"][i];
        request.choices.push_back(
            formText(JsonPointer("/options") / i, option.is_string() ? option.get<std::string>() : ""));
    }
    request.cancelChoice = intOr(command, "cancel", -1);
    drawMessagePreview(request);
}

void EditorApp::drawMiniMap(const std::string& mapId, int& x, int& y) {
    const std::string path = m_project->mapPath(mapId);
    if (path.empty()) {
        return;
    }
    // Карта, её таблица тайлов (только нарисованное) и атлас — заново при правке карты или тайлмапов.
    if (m_miniMap.id != mapId || m_miniMap.revision != m_project->revision(path) ||
        m_miniMap.tilemaps != m_project->tilemapsRevision()) {
        m_miniMap = {};
        m_miniMap.id = mapId;
        m_miniMap.revision = m_project->revision(path);
        m_miniMap.tilemaps = m_project->tilemapsRevision();
        data::LoadResult<data::MapDef> parsed = m_project->parseMap(mapId);
        if (parsed) {
            m_miniMap.def = std::move(*parsed.value);
            m_miniMap.table =
                data::MapTileTable(*m_miniMap.def, m_project->tilemaps(), data::MapTileTable::Scope::Used);
            std::vector<std::string> warnings; // их показывает окно карты и проверка проекта
            m_miniMap.atlas = OwnedAtlas(m_resources->buildTileAtlas(m_miniMap.table, warnings), &m_retiredTextures);
        }
    }
    if (!m_miniMap.def) {
        ImGui::TextDisabled("%s", tr("form.miniMapError"));
        return;
    }
    const data::MapDef& def = *m_miniMap.def;
    const float available = ImGui::GetContentRegionAvail().x;
    const float cell = std::clamp(std::floor(available / static_cast<float>(def.width)), 8.0f, 24.0f);
    const ImVec2 full(cell * static_cast<float>(def.width), cell * static_cast<float>(def.height));
    const float height = std::min(full.y, ImGui::GetFontSize() * 18.0f);
    ImGui::BeginChild("minimap", ImVec2(std::min(available, full.x + ImGui::GetStyle().ScrollbarSize), height + 2.0f),
                      ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar);
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("cells", full);
    const bool hovered = ImGui::IsItemHovered();
    ImDrawList& list = *ImGui::GetWindowDrawList();
    // Только видимые клетки.
    const ImVec2 clipMin = ImGui::GetWindowPos();
    const ImVec2 clipMax(clipMin.x + ImGui::GetWindowWidth(), clipMin.y + ImGui::GetWindowHeight());
    const int x0 = std::max(0, static_cast<int>((clipMin.x - origin.x) / cell));
    const int y0 = std::max(0, static_cast<int>((clipMin.y - origin.y) / cell));
    const int x1 = std::min(def.width - 1, static_cast<int>((clipMax.x - origin.x) / cell));
    const int y1 = std::min(def.height - 1, static_cast<int>((clipMax.y - origin.y) / cell));
    list.AddRectFilled(origin, ImVec2(origin.x + full.x, origin.y + full.y), IM_COL32(16, 16, 20, 255));
    for (std::size_t layer = 0; layer < def.layers.size(); ++layer) {
        for (int cy = y0; cy <= y1; ++cy) {
            for (int cx = x0; cx <= x1; ++cx) {
                const int code = def.tileAt(layer, cx, cy);
                const int tile = m_miniMap.table.tileOf(layer, code);
                if (tile < 0) {
                    continue;
                }
                // Тайл, анитайл или клетка автотайла по соседям.
                drawTableTile(
                    list, m_miniMap.atlas.get(), m_miniMap.table, tile,
                    data::cellKind(code) == data::CellKind::Autotile ? data::autotileNeighbors(def, layer, cx, cy)
                                                                     : std::uint8_t{0},
                    ImVec2(origin.x + static_cast<float>(cx) * cell, origin.y + static_cast<float>(cy) * cell), cell,
                    m_time);
            }
        }
    }
    for (const data::MapEventDef& event : def.events) {
        const ImVec2 a(origin.x + static_cast<float>(event.x) * cell, origin.y + static_cast<float>(event.y) * cell);
        list.AddRect(a, ImVec2(a.x + cell, a.y + cell), IM_COL32(120, 190, 255, 200), 0.0f, 1.0f);
    }
    const ImVec2 mark(origin.x + static_cast<float>(x) * cell, origin.y + static_cast<float>(y) * cell);
    list.AddRect(mark, ImVec2(mark.x + cell, mark.y + cell), IM_COL32(255, 220, 80, 255), 0.0f, 2.5f);
    if (hovered) {
        const ImVec2 mouse = ImGui::GetIO().MousePos;
        const int cx = std::clamp(static_cast<int>((mouse.x - origin.x) / cell), 0, def.width - 1);
        const int cy = std::clamp(static_cast<int>((mouse.y - origin.y) / cell), 0, def.height - 1);
        const ImVec2 a(origin.x + static_cast<float>(cx) * cell, origin.y + static_cast<float>(cy) * cell);
        list.AddRect(a, ImVec2(a.x + cell, a.y + cell), IM_COL32(255, 255, 255, 200), 0.0f, 1.5f);
        ImGui::SetTooltip("(%d, %d)", cx, cy);
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
            x = cx;
            y = cy;
        }
    }
    ImGui::EndChild();
}

void EditorApp::drawTransferForm(JsonDocument& command) {
    const CommandDesc& desc = *findCommand("transfer");
    std::string map = stringOr(command, "map");
    ImGui::SetNextItemWidth(fieldWidth());
    if (mapCombo(tr("field.map"), map)) {
        setField(command, "map", map);
    }
    int x = intOr(command, "x", 0);
    int y = intOr(command, "y", 0);
    ImGui::TextDisabled("%s", tr("form.transferHint"));
    drawMiniMap(map, x, y);
    const int width = m_miniMap.def ? m_miniMap.def->width : 1024;
    const int height = m_miniMap.def ? m_miniMap.def->height : 1024;
    ImGui::PushItemWidth(ImGui::GetFontSize() * 7.0f);
    ImGui::InputInt(tr("field.x"), &x);
    ImGui::SameLine();
    ImGui::InputInt(tr("field.y"), &y);
    ImGui::PopItemWidth();
    x = std::clamp(x, 0, width - 1);
    y = std::clamp(y, 0, height - 1);
    if (x != intOr(command, "x", -1)) {
        setField(command, "x", x);
    }
    if (y != intOr(command, "y", -1)) {
        setField(command, "y", y);
    }
    // Прежняя команда с "fade" (до M13a): поле вида перехода показывает её значение и заменяет его.
    if (const JsonDocument* fade = fieldOf(command, "fade"); fade != nullptr && !command.contains("transition")) {
        const std::string transition = transitionOf(command);
        command.erase("fade");
        setField(command, "transition", transition);
    }
    ImGui::PushItemWidth(fieldWidth());
    for (const FieldDesc& field : desc.fields) {
        if (field.key == "direction" || field.key == "transition") {
            ImGui::PushID(field.key.data(), field.key.data() + field.key.size());
            drawField(field, command, JsonPointer("/" + std::string(field.key)));
            ImGui::PopID();
        }
    }
    ImGui::PopItemWidth();
}

bool EditorApp::drawRouteEditor(JsonDocument& owner, int& selected, bool command) {
    bool changed = false;
    const auto set = [&](std::string_view key, JsonDocument value) {
        if (command) {
            setField(owner, key, std::move(value));
        } else {
            setOrdered(owner, key, std::move(value), kRouteOrder);
        }
    };
    if (!owner.contains("route") || !owner["route"].is_array()) {
        set("route", JsonDocument::array());
    }
    JsonDocument& route = owner["route"];
    selected = std::min(selected, static_cast<int>(route.size()) - 1);
    const auto insert = [&](JsonDocument step) {
        const std::size_t at = selected >= 0 ? static_cast<std::size_t>(selected) + 1 : route.size();
        route.insert(route.begin() + static_cast<std::ptrdiff_t>(at), std::move(step));
        selected = static_cast<int>(at);
        changed = true;
    };
    const SummaryContext context = summaryContext();
    ImGui::BeginChild("steps", ImVec2(ImGui::GetFontSize() * 15.0f, ImGui::GetFontSize() * 16.0f),
                      ImGuiChildFlags_Borders);
    for (std::size_t i = 0; i < route.size(); ++i) {
        ImGui::PushID(static_cast<int>(i));
        const std::string text = std::to_string(i + 1) + ". " + routeStepSummary(route[i], context);
        if (ImGui::Selectable(text.c_str(), static_cast<int>(i) == selected)) {
            selected = static_cast<int>(i);
        }
        ImGui::PopID();
    }
    if (route.empty()) {
        ImGui::TextDisabled("%s", tr("route.empty"));
    }
    ImGui::EndChild();
    ImGui::SameLine();
    ImGui::BeginGroup();
    ImGui::TextUnformatted(tr("route.move"));
    for (std::size_t i = 0; i < std::size(kRouteDirections); ++i) {
        const std::string key = std::string("value.route.") + kRouteDirections[i];
        const std::string button = std::string(tr(key.c_str())) + "##move" + std::to_string(i);
        if (i % 4 != 0) {
            ImGui::SameLine();
        }
        if (ImGui::SmallButton(button.c_str())) {
            insert(JsonDocument::object({{"move", kRouteDirections[i]}}));
        }
    }
    ImGui::TextUnformatted(tr("route.turn"));
    int column = 0;
    for (std::size_t i = 0; i < std::size(kRouteDirections); ++i) {
        if (std::string_view(kRouteDirections[i]) == "forward") {
            continue; // повернуться «вперёд» нельзя
        }
        const std::string key = std::string("value.route.") + kRouteDirections[i];
        const std::string button = std::string(tr(key.c_str())) + "##turn" + std::to_string(i);
        if (column++ % 4 != 0) {
            ImGui::SameLine();
        }
        if (ImGui::SmallButton(button.c_str())) {
            insert(JsonDocument::object({{"turn", kRouteDirections[i]}}));
        }
    }
    static int waitFrames = 30;
    static int speed = 4;
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 7.0f);
    ImGui::InputInt("##wait", &waitFrames);
    waitFrames = std::clamp(waitFrames, 1, 60 * 60 * 10);
    ImGui::SameLine();
    if (ImGui::SmallButton(tr("route.addWait"))) {
        insert(JsonDocument::object({{"wait", waitFrames}}));
    }
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 7.0f);
    ImGui::SliderInt("##speed", &speed, 1, 6);
    ImGui::SameLine();
    if (ImGui::SmallButton(tr("route.addSpeed"))) {
        insert(JsonDocument::object({{"speed", speed}}));
    }
    if (ImGui::SmallButton(tr("route.throughOn"))) {
        insert(JsonDocument::object({{"through", true}}));
    }
    ImGui::SameLine();
    if (ImGui::SmallButton(tr("route.throughOff"))) {
        insert(JsonDocument::object({{"through", false}}));
    }
    ImGui::Separator();
    const bool has = selected >= 0 && selected < static_cast<int>(route.size());
    ImGui::BeginDisabled(!has);
    if (ImGui::SmallButton(tr("route.delete")) && has) {
        route.erase(static_cast<std::size_t>(selected));
        selected = std::min(selected, static_cast<int>(route.size()) - 1);
        changed = true;
    }
    ImGui::SameLine();
    if (ImGui::ArrowButton("##up", ImGuiDir_Up) && has && selected > 0) {
        std::swap(route[static_cast<std::size_t>(selected)], route[static_cast<std::size_t>(selected - 1)]);
        --selected;
        changed = true;
    }
    ImGui::SameLine();
    if (ImGui::ArrowButton("##down", ImGuiDir_Down) && has && selected + 1 < static_cast<int>(route.size())) {
        std::swap(route[static_cast<std::size_t>(selected)], route[static_cast<std::size_t>(selected) + 1]);
        ++selected;
        changed = true;
    }
    ImGui::EndDisabled();
    ImGui::EndGroup();

    bool repeat = boolOr(owner, "repeat", !command);
    if (ImGui::Checkbox(tr("route.repeat"), &repeat)) {
        set("repeat", repeat);
        changed = true;
    }
    ImGui::SameLine();
    bool skip = boolOr(owner, "skip", true);
    if (ImGui::Checkbox(tr("route.skip"), &skip)) {
        set("skip", skip);
        changed = true;
    }
    return changed;
}

void EditorApp::drawMoveRouteForm(JsonDocument& command) {
    const JsonDocument* target = fieldOf(command, "target");
    const auto targetName = [&](const JsonDocument* value) {
        if (value == nullptr || (value->is_string() && value->get<std::string>() == "this")) {
            return std::string(tr("value.target.this"));
        }
        if (value->is_string()) {
            return std::string(tr("value.target.player"));
        }
        return trf("value.target.event", std::to_string(value->is_number_integer() ? value->get<int>() : 0));
    };
    ImGui::SetNextItemWidth(fieldWidth());
    if (ImGui::BeginCombo(tr("field.target"), targetName(target).c_str())) {
        if (ImGui::Selectable(tr("value.target.player"))) {
            setField(command, "target", "player");
        }
        if (ImGui::Selectable(tr("value.target.this"))) {
            setField(command, "target", "this");
        }
        for (const MapSession::EventSprite& event : m_map.events) {
            const std::string label = trf("value.target.event", std::to_string(event.id)) + " " + event.name;
            ImGui::PushID(event.id);
            if (ImGui::Selectable(label.c_str())) {
                setField(command, "target", event.id);
            }
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    drawRouteEditor(command, m_form.routeStep, true);
    ImGui::SameLine();
    bool wait = boolOr(command, "wait", true);
    if (ImGui::Checkbox(tr("route.wait"), &wait)) {
        setField(command, "wait", wait);
    }
}

void EditorApp::drawShopForm(JsonDocument& command) {
    if (!command.contains("goods") || !command["goods"].is_array()) {
        setField(command, "goods", JsonDocument::array());
    }
    JsonDocument& goods = command["goods"];
    std::optional<std::size_t> remove;
    ImGui::SeparatorText(tr("form.goods"));
    for (std::size_t i = 0; i < goods.size(); ++i) {
        ImGui::PushID(static_cast<int>(i));
        JsonDocument& good = goods[i];
        data::ItemKind kind = itemKindOf(good);
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 7.0f);
        static constexpr const char* kKinds[] = {"item", "weapon", "armor", "accessory"};
        std::string kindName(data::itemKindKey(kind));
        if (stringCombo("##kind", kKinds, kindName, "form.goodKind.")) {
            kind = data::itemKindByKey(kindName).value_or(data::ItemKind::Item);
            JsonDocument replaced = JsonDocument::object({{kindName, firstItemId(m_project->game().database, kind)}});
            if (good.contains("price")) {
                replaced["price"] = good["price"];
            }
            good = std::move(replaced);
        }
        ImGui::SameLine();
        const std::string key(data::itemKindKey(kind));
        int id = intOr(good, key, 1);
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 11.0f);
        if (recordCombo("##record", itemRecord(kind), id)) {
            good[key] = id;
        }
        ImGui::SameLine();
        bool ownPrice = good.contains("price");
        if (ImGui::Checkbox(tr("form.ownPrice"), &ownPrice)) {
            if (ownPrice) {
                good["price"] = 0;
            } else {
                good.erase("price");
            }
        }
        if (ownPrice) {
            ImGui::SameLine();
            int price = intOr(good, "price", 0);
            ImGui::SetNextItemWidth(ImGui::GetFontSize() * 7.0f);
            if (ImGui::InputInt("##price", &price, 0, 0)) {
                good["price"] = std::clamp(price, 0, data::kMaxGold);
            }
        }
        ImGui::SameLine();
        if (ImGui::SmallButton(tr("form.removeGood"))) {
            remove = i;
        }
        ImGui::PopID();
    }
    if (remove) {
        goods.erase(*remove);
    }
    if (ImGui::SmallButton(tr("form.addGood"))) {
        const data::Database& db = m_project->game().database;
        goods.push_back(JsonDocument::object({{"item", db.items.empty() ? 1 : db.items.front().id}}));
    }
    ImGui::Spacing();
    drawFields(*findCommand("shop"), command);
}

// ---------------------------------------------------------------------------------------------
// Условие страницы или команды "if"

bool EditorApp::drawConditionEditor(JsonDocument& condition, bool /*page*/) {
    if (!condition.is_object()) {
        condition = JsonDocument::object();
    }
    bool changed = false;
    const float indent = ImGui::GetFontSize() * 1.2f;
    // Флажок части условия; с ним — поля части ниже, с отступом.
    const auto part = [&](const char* key, const char* termKey, JsonDocument fallback) -> JsonDocument* {
        bool has = condition.contains(key);
        if (ImGui::Checkbox(tr(termKey), &has)) {
            if (has) {
                setOrdered(condition, key, std::move(fallback), kConditionOrder);
            } else {
                condition.erase(key);
            }
            changed = true;
        }
        return condition.contains(key) ? &condition[key] : nullptr;
    };
    ImGui::PushID("condition");
    ImGui::PushItemWidth(ImGui::GetFontSize() * 9.0f);
    const data::Database& db = m_project->game().database;

    ImGui::PushID("switch");
    if (JsonDocument* value = part("switch", "cond.part.switch", 1)) {
        ImGui::Indent(indent);
        JsonDocument id = value->is_object() ? value->value("id", JsonDocument(1)) : *value;
        bool on = value->is_object() ? boolOr(*value, "value", true) : true;
        bool edited = switchCombo("##id", id);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 5.0f);
        edited = onOffCombo("##on", on) || edited;
        if (edited) {
            *value = on ? id : JsonDocument::object({{"id", id}, {"value", false}});
            changed = true;
        }
        ImGui::Unindent(indent);
    }
    ImGui::PopID();

    ImGui::PushID("variable");
    if (JsonDocument* value =
            part("variable", "cond.part.variable", JsonDocument::object({{"id", 1}, {"op", ">="}, {"value", 1}}))) {
        ImGui::Indent(indent);
        JsonDocument id = value->is_object() ? value->value("id", JsonDocument(1)) : JsonDocument(1);
        std::string op = stringOr(*value, "op", ">=");
        bool edited = variableCombo("##id", id);
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 4.0f);
        edited = stringCombo("##op", kCompareOps, op, nullptr) || edited;
        ImGui::SameLine();
        int number = intOr(*value, "value", 0);
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 7.0f);
        int result = number;
        if (intField("##value", number, result)) {
            number = result;
            edited = true;
        }
        if (edited) {
            *value = JsonDocument::object({{"id", id}, {"op", op}, {"value", number}});
            changed = true;
        }
        ImGui::Unindent(indent);
    }
    ImGui::PopID();

    ImGui::PushID("self");
    if (JsonDocument* value = part("selfSwitch", "cond.part.selfSwitch", "A")) {
        ImGui::Indent(indent);
        static constexpr const char* kLetters[] = {"A", "B", "C", "D"};
        std::string letter =
            value->is_object() ? stringOr(*value, "id", "A") : (value->is_string() ? value->get<std::string>() : "A");
        bool on = value->is_object() ? boolOr(*value, "value", true) : true;
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 4.0f);
        bool edited = stringCombo("##letter", kLetters, letter, nullptr);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 5.0f);
        edited = onOffCombo("##on", on) || edited;
        if (edited) {
            *value = on ? JsonDocument(letter) : JsonDocument::object({{"id", letter}, {"value", false}});
            changed = true;
        }
        ImGui::Unindent(indent);
    }
    ImGui::PopID();

    for (std::size_t k = 0; k < data::kItemKindCount; ++k) {
        const auto kind = static_cast<data::ItemKind>(k);
        const bool equipment = data::isEquipment(kind);
        const std::string key(data::itemKindKey(kind));
        const std::string term = "cond.part." + key;
        ImGui::PushID(key.c_str());
        const int first = firstItemId(db, kind);
        if (JsonDocument* value = part(key.c_str(), term.c_str(), first)) {
            ImGui::Indent(indent);
            int id = value->is_object() ? intOr(*value, "id", first)
                                        : (value->is_number_integer() ? value->get<int>() : first);
            int count = value->is_object() ? intOr(*value, "count", 1) : 1;
            bool equipped = value->is_object() ? boolOr(*value, "includeEquipped", true) : true;
            bool edited = recordCombo("##id", itemRecord(kind), id);
            ImGui::SameLine();
            ImGui::SetNextItemWidth(ImGui::GetFontSize() * 6.0f);
            int result = count;
            if (intField(tr("cond.count"), count, result)) {
                count = std::clamp(result, 1, data::kMaxItemCount);
                edited = true;
            }
            if (equipment) {
                edited = ImGui::Checkbox(tr("cond.includeEquipped"), &equipped) || edited;
            }
            if (edited) {
                if (count == 1 && equipped) {
                    *value = id;
                } else {
                    JsonDocument object = JsonDocument::object({{"id", id}, {"count", count}});
                    if (equipment && !equipped) {
                        object["includeEquipped"] = false;
                    }
                    *value = std::move(object);
                }
                changed = true;
            }
            ImGui::Unindent(indent);
        }
        ImGui::PopID();
    }

    ImGui::PushID("gold");
    if (JsonDocument* value = part("gold", "cond.part.gold", 100)) {
        ImGui::Indent(indent);
        std::string op = value->is_object() ? stringOr(*value, "op", ">=") : ">=";
        int amount =
            value->is_object() ? intOr(*value, "value", 0) : (value->is_number_integer() ? value->get<int>() : 0);
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 4.0f);
        bool edited = stringCombo("##op", kCompareOps, op, nullptr);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 8.0f);
        int result = amount;
        if (intField("##amount", amount, result)) {
            amount = std::clamp(result, 0, data::kMaxGold);
            edited = true;
        }
        if (edited) {
            *value = op == ">=" ? JsonDocument(amount) : JsonDocument::object({{"op", op}, {"value", amount}});
            changed = true;
        }
        ImGui::Unindent(indent);
    }
    ImGui::PopID();

    ImGui::PushID("actor");
    if (JsonDocument* value = part("actor", "cond.part.actor", db.actors.empty() ? 1 : db.actors.front().id)) {
        ImGui::Indent(indent);
        int id = value->is_object() ? intOr(*value, "id", 1) : (value->is_number_integer() ? value->get<int>() : 1);
        bool inParty = value->is_object() ? boolOr(*value, "inParty", true) : true;
        bool edited = recordCombo("##id", Record::Actor, id);
        ImGui::SameLine();
        edited = ImGui::Checkbox(tr("cond.inParty"), &inParty) || edited;
        if (edited) {
            *value = inParty ? JsonDocument(id) : JsonDocument::object({{"id", id}, {"inParty", false}});
            changed = true;
        }
        ImGui::Unindent(indent);
    }
    ImGui::PopID();

    ImGui::PopItemWidth();
    ImGui::PopID();
    return changed;
}

// ---------------------------------------------------------------------------------------------
// Маршрут страницы

void EditorApp::drawRouteForm() {
    if (!m_routeForm.open) {
        return;
    }
    ImGui::OpenPopup("###routeForm", ImGuiPopupFlags_NoOpenOverExistingPopup); // см. drawPalette
    const std::string title = std::string(tr("route.title")) + "###routeForm";
    if (!ImGui::BeginPopupModal(title.c_str(), nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        return;
    }
    drawRouteEditor(m_routeForm.value, m_routeForm.step, false);
    const JsonDocument* route = fieldOf(m_routeForm.value, "route");
    if (route == nullptr || route->empty()) {
        ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.4f, 1.0f), "%s", tr("route.emptyError"));
    }
    ImGui::Separator();
    if (ImGui::Button(tr("modal.ok"), ImVec2(ImGui::GetFontSize() * 6.0f, 0.0f))) {
        const RouteForm form = m_routeForm;
        editDocument(form.path, tr("history.route"), [&](JsonDocument& document) {
            if (JsonDocument* movement = resolve(document, form.movement)) {
                *movement = form.value;
            } else if (JsonDocument* page = resolve(document, form.movement.parent_pointer())) {
                setOrdered(*page, "movement", form.value, kPageKeyOrder);
            }
        });
        m_routeForm = {};
        ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if (ImGui::Button(tr("modal.cancel"), ImVec2(ImGui::GetFontSize() * 6.0f, 0.0f)) ||
        ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        m_routeForm = {};
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

} // namespace rccfrg::editor
