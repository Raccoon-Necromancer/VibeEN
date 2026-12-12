// Поля форм базы данных (решение 2 плана M5c): простые — по описаниям (database_documents.hpp),
// сложные — свои виджеты: кривые параметров с графиком по уровням, эффекты, особенности, навыки по
// уровням, начальное снаряжение по слотам, вещи набора, слоты и стихии системы, имена характеристик
// в формулах (с примером формулы — решение 1б плана M5d).
// Все виджеты правят рабочую копию объекта (object) и возвращают true, если она изменилась.

#include "db_widgets.hpp"
#include "editor_app.hpp"

#include <rccfrg/editor/terms.hpp>

#include <imgui.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <cmath>

namespace rccfrg::editor {

namespace {

constexpr std::string_view kEffectOrder[] = {"type",  "value", "percent", "id",   "state",
                                             "param", "turns", "chance",  "skill"};
constexpr std::string_view kTraitOrder[] = {"type", "param", "element", "state", "percent", "value"};
constexpr std::string_view kLearningOrder[] = {"level", "skill"};
constexpr std::string_view kSlotOrder[] = {"id", "name", "kind"};
constexpr const char* kSlotKinds[] = {"weapon", "armor", "accessory"};
constexpr const char* kSetItemKinds[] = {"armor", "accessory"};
constexpr std::string_view kFormulaOrder[] = {"key", "stat", "name"};
constexpr std::string_view kCurveOrder[] = {"base", "growth"};
constexpr const char* kEffectTypes[] = {"recover-hp", "recover-mp", "common-event", "add-state",  "remove-state",
                                        "buff",       "debuff",     "grow",         "learn-skill"};
constexpr const char* kTraitTypes[] = {"param-rate", "element-rate", "attack-element", "state-rate", "state-resist",
                                       "hit",        "evasion",      "critical",       "initiative", "target-rate"};
constexpr const char* kFormulaStats[] = {"maxHp",   "maxMp", "attack", "defense", "magicAttack", "magicDefense",
                                         "agility", "luck",  "hp",     "mp",      "level"};

// Вид слота: поле "kind" или по ID слота (data::defaultSlotKind).
data::ItemKind slotKindOf(const JsonDocument& slot) {
    const std::string kind = stringOr(slot, "kind");
    if (const std::optional<data::ItemKind> parsed = data::itemKindByKey(kind); parsed && data::isEquipment(*parsed)) {
        return *parsed;
    }
    return data::defaultSlotKind(stringOr(slot, "id"));
}

} // namespace

// Число в JSON: целое, если без дробной части (файлы остаются как написанные руками: 18, а не 18.0).
JsonDocument numberValue(double value) {
    if (std::abs(value - std::round(value)) < 1e-9 && std::abs(value) < 1e9) {
        return static_cast<int>(std::lround(value));
    }
    return std::round(value * 1000.0) / 1000.0;
}

double numberOr(const JsonDocument& object, std::string_view key, double fallback) {
    const JsonDocument* value = fieldOf(object, key);
    return value != nullptr && value->is_number() ? value->get<double>() : fallback;
}

// Список строк-значений с надписями по терминам prefix + значение.
bool valueCombo(const char* label, const char* prefix, std::span<const char* const> values, std::string& value) {
    bool changed = false;
    const auto name = [&](const std::string& candidate) {
        const std::string key = std::string(prefix) + candidate;
        const char* text = tr(key.c_str());
        return key == text ? candidate : std::string(text);
    };
    if (ImGui::BeginCombo(label, name(value).c_str())) {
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

bool paramCombo(const char* label, std::string& param) {
    std::vector<const char*> keys;
    for (const std::string_view key : paramKeys()) {
        keys.push_back(key.data());
    }
    return valueCombo(label, "param.", keys, param);
}

bool removeButton() {
    return ImGui::SmallButton("×");
}

// Подсказка бледным текстом с переносом по ширине окна.
void hintText(const char* text) {
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::TextWrapped("%s", text);
    ImGui::PopStyleColor();
}

bool beginScrollArea(const char* id, ImVec2 size, ImGuiChildFlags flags) {
    const bool open = ImGui::BeginChild(id, size, flags, ImGuiWindowFlags_HorizontalScrollbar);
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x);
    return open;
}

void endScrollArea() {
    ImGui::PopTextWrapPos();
    ImGui::EndChild();
}

bool hasTerm(const char* key) {
    return std::string_view(tr(key)) != key;
}

void helpMarker(const char* text) {
    ImGui::SameLine();
    ImGui::TextDisabled("(?)");
    if (ImGui::IsItemHovered()) {
        ImGui::BeginTooltip();
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 30.0f);
        ImGui::TextUnformatted(text);
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }
}

// Целое поле объекта: применяется по окончании ввода (Enter, уход фокуса, кнопки ±).
bool EditorApp::intInput(const char* label, JsonDocument& object, std::string_view key, int min, int max, int fallback,
                         std::span<const std::string_view> order, int step) {
    int value = 0;
    if (intField(label, intOr(object, key, fallback), value, step)) {
        setOrdered(object, key, std::clamp(value, min, max), order);
        return true;
    }
    return false;
}

bool EditorApp::doubleField(const char* label, double current, double& result) {
    FieldBuffer& field = m_fields[ImGui::GetID(label)];
    if (!field.editing) {
        field.real = current;
    }
    ImGui::InputDouble(label, &field.real, 0.0, 0.0, "%.2f");
    field.editing = ImGui::IsItemActive();
    if (ImGui::IsItemDeactivatedAfterEdit() && field.real != current) {
        result = field.real;
        return true;
    }
    return false;
}

bool EditorApp::textAreaField(const char* label, const std::string& current, std::string& result) {
    FieldBuffer& field = m_fields[ImGui::GetID(label)];
    if (!field.editing) {
        field.text = current;
    }
    ImGui::InputTextMultiline(
        label, &field.text,
        ImVec2(ImGui::CalcItemWidth(), ImGui::GetTextLineHeight() * 3.0f + ImGui::GetStyle().FramePadding.y * 2.0f));
    field.editing = ImGui::IsItemActive();
    if (ImGui::IsItemDeactivatedAfterEdit() && field.text != current) {
        result = field.text;
        return true;
    }
    return false;
}

// Текст: ключ "str:…" — правка строки в таблице (в том же шаге истории), иначе — сам текст в данных.
bool EditorApp::dbTextField(const char* label, JsonDocument& object, std::string_view key, bool multiline,
                            bool optional, std::span<const std::string_view> order) {
    const std::string value = stringOr(object, key);
    const bool isKey = value.starts_with(data::kStringKeyPrefix);
    std::string result;
    const bool edited = multiline ? textAreaField(label, m_project->text(value), result)
                                  : textField(label, m_project->text(value), result);
    if (edited) {
        if (isKey) {
            m_dbTextWrites.emplace_back(value, result);
        } else if (result.empty() && optional) {
            object.erase(std::string(key));
        } else {
            setOrdered(object, key, result, order);
        }
    }
    if (isKey && ImGui::IsItemHovered()) {
        ImGui::SetTooltip("%s", trf("form.stringKey", value).c_str());
    }
    return edited;
}

bool EditorApp::drawDbFields(std::span<const DbField> fields, std::span<const std::string_view> order,
                             JsonDocument& object) {
    bool changed = false;
    for (const DbField& field : fields) {
        ImGui::PushID(field.key.data(), field.key.data() + field.key.size());
        changed = drawDbField(field, object, order) || changed;
        ImGui::PopID();
    }
    return changed;
}

bool EditorApp::drawDbField(const DbField& field, JsonDocument& object, std::span<const std::string_view> order) {
    const std::string labelKey = "dbfield." + std::string(field.label);
    const char* label = tr(labelKey.c_str());
    const std::string key(field.key);
    // Подсветка поля из ошибки (переход из панели «Проверка»).
    const std::string& focus = m_win->focusField;
    const bool focused =
        !focus.empty() && (focus.ends_with("." + key) || focus.find("." + key + "[") != std::string::npos ||
                           focus.find("." + key + ".") != std::string::npos);
    if (focused) {
        ImGui::PushStyleColor(ImGuiCol_FrameBg, IM_COL32(120, 50, 45, 255));
    }
    bool changed = false;
    const auto set = [&](JsonDocument value) {
        setOrdered(object, key, std::move(value), order);
        changed = true;
    };
    switch (field.kind) {
    case DbFieldKind::Id:
        ImGui::LabelText(label, "%d", intOr(object, key, 0));
        break;
    case DbFieldKind::Text:
    case DbFieldKind::Multiline:
        changed = dbTextField(label, object, key, field.kind == DbFieldKind::Multiline, field.optional, order);
        break;
    case DbFieldKind::Int: {
        int value = 0;
        if (intField(label, intOr(object, key, field.fallback), value)) {
            set(std::clamp(value, field.min, field.max));
        }
        break;
    }
    case DbFieldKind::Bool: {
        bool value = boolOr(object, key, field.fallback != 0);
        if (ImGui::Checkbox(label, &value)) {
            set(value);
        }
        break;
    }
    case DbFieldKind::Choice: {
        const std::vector<std::string_view> values = dbChoiceValues(field);
        std::string value = stringOr(object, key, values.empty() ? std::string_view() : values.front());
        std::vector<std::string> owned(values.begin(), values.end());
        std::vector<const char*> pointers;
        pointers.reserve(owned.size());
        for (const std::string& candidate : owned) {
            pointers.push_back(candidate.c_str());
        }
        const std::string prefix = "dbvalue." + std::string(field.label) + ".";
        if (valueCombo(label, prefix.c_str(), pointers, value)) {
            set(value);
        }
        break;
    }
    case DbFieldKind::Ref: {
        int id = intOr(object, key, field.optional ? 0 : field.fallback);
        if (dbRecordCombo(label, field.ref, id, field.optional)) {
            if (field.optional && id <= 0) {
                object.erase(key);
                changed = true;
            } else {
                set(id);
            }
        }
        break;
    }
    case DbFieldKind::RefList:
    case DbFieldKind::Party:
        changed =
            drawRefList(label, object, key, field.kind == DbFieldKind::Party ? DbSection::Actors : field.ref, order);
        break;
    case DbFieldKind::Icon: {
        int icon = intOr(object, key, -1);
        if (iconPicker(label, icon)) {
            if (icon < 0 && field.optional) {
                object.erase(key);
                changed = true;
            } else {
                set(icon);
            }
        }
        break;
    }
    case DbFieldKind::Image:
    case DbFieldKind::Music:
    case DbFieldKind::Sound:
    case DbFieldKind::Sheet: {
        std::string file = stringOr(object, key);
        bool edited = false;
        if (field.kind == DbFieldKind::Image) {
            edited = imageCombo(label, std::string(field.folder), file, field.optional);
        } else if (field.kind == DbFieldKind::Sheet) {
            edited = sheetCombo(label, file, field.optional);
        } else {
            // Своя папка у поля (джинглы M15a) — или по виду: музыка, звуки.
            const std::string folder = !field.folder.empty()              ? std::string(field.folder)
                                       : field.kind == DbFieldKind::Music ? "assets/audio/music"
                                                                          : "assets/audio/sounds";
            edited = audioCombo(label, folder, file, field.optional);
        }
        if (edited) {
            if (file.empty() && field.optional) {
                object.erase(key);
                changed = true;
            } else {
                set(file);
            }
        }
        break;
    }
    case DbFieldKind::Slot: {
        std::string slot = stringOr(object, key);
        if (slotCombo(label, slot, sectionItemKind(drawnRecordSection().value_or(DbSection::Actors)))) {
            set(slot);
        }
        break;
    }
    case DbFieldKind::SetItems:
        ImGui::SeparatorText(label);
        changed = drawSetItems(object, key, order);
        break;
    case DbFieldKind::Curve:
        ImGui::SeparatorText(label);
        changed = drawExpCurve(object, key, order);
        break;
    case DbFieldKind::ParamCurves:
        ImGui::SeparatorText(label);
        changed = drawParamCurves(object, key, order);
        break;
    case DbFieldKind::Params:
        ImGui::SeparatorText(label);
        changed = drawParamBonuses(object, key, order);
        break;
    case DbFieldKind::Effects:
        ImGui::SeparatorText(label);
        changed = drawEffects(object, key, order);
        break;
    case DbFieldKind::Traits:
        ImGui::SeparatorText(label);
        changed = drawTraits(object, key, order);
        break;
    case DbFieldKind::Learnings:
        ImGui::SeparatorText(label);
        changed = drawLearnings(object, key, order);
        break;
    case DbFieldKind::StartEquipment:
        ImGui::SeparatorText(label);
        changed = drawStartEquipment(object, key, order);
        break;
    case DbFieldKind::EquipSlots:
    case DbFieldKind::Elements:
        ImGui::SeparatorText(label);
        changed = drawIdNameList(object, key, order, field.kind == DbFieldKind::Elements);
        break;
    case DbFieldKind::Footsteps:
        ImGui::SeparatorText(label);
        changed = drawFootsteps(object, key, order);
        break;
    case DbFieldKind::SoundEffects:
        ImGui::SeparatorText(label);
        changed = drawSoundEffects(object, key, order);
        break;
    case DbFieldKind::Acoustics:
        changed = drawProjectAcoustics(label, object, key, order);
        break;
    case DbFieldKind::SoundFont:
        ImGui::SeparatorText(label);
        ImGui::Indent(ImGui::GetFontSize() * 0.5f); // как поля вложенного объекта («Джинглы», «Громкость»)
        changed = drawSoundFontField(label, object, key, order);
        ImGui::Unindent(ImGui::GetFontSize() * 0.5f);
        break;
    case DbFieldKind::FormulaParams:
        ImGui::SeparatorText(label);
        changed = drawFormulaParams(object, key, order);
        break;
    case DbFieldKind::Damage:
        ImGui::SeparatorText(label);
        changed = drawDamage(object, key, order);
        break;
    case DbFieldKind::SkillAnimation:
        changed = drawSkillAnimation(label, object, key, order);
        break;
    case DbFieldKind::StateTurns:
        ImGui::SeparatorText(label);
        changed = drawStateTurns(object, key, order);
        break;
    case DbFieldKind::Slip:
        ImGui::SeparatorText(label);
        changed = drawSlip(object, key, order);
        break;
    case DbFieldKind::EnemyImage:
        changed = drawEnemyImage(label, object, key, order);
        break;
    case DbFieldKind::EnemyParams:
        ImGui::SeparatorText(label);
        changed = drawEnemyParams(object, key, order);
        break;
    case DbFieldKind::Drops:
        ImGui::SeparatorText(label);
        changed = drawDrops(object, key, order);
        break;
    case DbFieldKind::EnemyActions:
        ImGui::SeparatorText(label);
        changed = drawEnemyActions(object, key, order);
        break;
    case DbFieldKind::BattleBack:
        changed = drawBattleBack(label, object, key, order);
        break;
    case DbFieldKind::TroopMembers:
        ImGui::SeparatorText(label);
        changed = drawTroopMembers(object, key, order);
        break;
    case DbFieldKind::TroopPages:
        ImGui::SeparatorText(label);
        changed = drawTroopPages(object, key, order);
        break;
    case DbFieldKind::CellSize:
        changed = drawCellSize(label, object, order);
        break;
    case DbFieldKind::AnimationFrames:
        ImGui::SeparatorText(label);
        changed = drawAnimationFrames(object, order);
        break;
    case DbFieldKind::Emitter:
        ImGui::SeparatorText(label);
        changed = drawParticleEmitter(object, order);
        break;
    case DbFieldKind::DayClock:
    case DbFieldKind::DayCurve:
        ImGui::SeparatorText(label);
        changed = drawDayTime(object, key, order, field.kind == DbFieldKind::DayClock);
        break;
    case DbFieldKind::ProjectId:
    case DbFieldKind::Language:
    case DbFieldKind::StartPoint:
    case DbFieldKind::Font:
    case DbFieldKind::WindowSkin:
    case DbFieldKind::GameIcon:
    case DbFieldKind::Build:
    case DbFieldKind::Features:
    case DbFieldKind::LetterPages:
    case DbFieldKind::KeyBindings:
    case DbFieldKind::ButtonPrompts:
        changed = drawProjectField(field, label, object, order);
        break;
    case DbFieldKind::Object: {
        ImGui::SeparatorText(label);
        JsonDocument child = object.value(key, JsonDocument::object());
        if (!child.is_object()) {
            child = JsonDocument::object();
        }
        const JsonDocument before = child;
        ImGui::Indent(ImGui::GetFontSize() * 0.5f);
        drawDbFields(field.children, field.childOrder, child);
        ImGui::Unindent(ImGui::GetFontSize() * 0.5f);
        if (child != before) {
            if (child.empty() && field.optional) {
                object.erase(key);
                changed = true;
            } else {
                set(std::move(child));
            }
        }
        break;
    }
    }
    if (focused) {
        ImGui::PopStyleColor();
    }
    // Подсказка к простому полю (термин "dbhint.<label>"): что значат числа и подстановки в тексте.
    const std::string hintKey = "dbhint." + std::string(field.label);
    if (hasTerm(hintKey.c_str()) &&
        (field.kind == DbFieldKind::Text || field.kind == DbFieldKind::Multiline || field.kind == DbFieldKind::Int ||
         field.kind == DbFieldKind::Bool || field.kind == DbFieldKind::Choice || field.kind == DbFieldKind::Ref)) {
        helpMarker(tr(hintKey.c_str()));
    }
    return changed;
}

// ---------------------------------------------------------------------------------------------
// Списки и сложные поля

bool EditorApp::drawRefList(const char* label, JsonDocument& object, const std::string& key, DbSection section,
                            std::span<const std::string_view> order) {
    JsonDocument list = object.value(key, JsonDocument::array());
    if (!list.is_array()) {
        list = JsonDocument::array();
    }
    const JsonDocument before = list;
    ImGui::TextUnformatted(label);
    ImGui::Indent(ImGui::GetFontSize() * 0.5f);
    std::optional<std::size_t> remove;
    for (std::size_t i = 0; i < list.size(); ++i) {
        ImGui::PushID(static_cast<int>(i));
        int id = list[i].is_number_integer() ? list[i].get<int>() : 0;
        if (dbRecordCombo("##ref", section, id, false)) {
            list[i] = id;
        }
        ImGui::SameLine();
        if (removeButton()) {
            remove = i;
        }
        ImGui::PopID();
    }
    if (remove) {
        list.erase(*remove);
    }
    if (ImGui::SmallButton(tr("db.addRef"))) {
        // Первая запись раздела, которой ещё нет в списке.
        for (const auto& [id, text] : dbRecords(section)) {
            if (std::find(list.begin(), list.end(), JsonDocument(id)) == list.end()) {
                list.push_back(id);
                break;
            }
        }
    }
    ImGui::Unindent(ImGui::GetFontSize() * 0.5f);
    if (list == before) {
        return false;
    }
    if (list.empty()) {
        object.erase(key);
    } else {
        setOrdered(object, key, std::move(list), order);
    }
    return true;
}

bool EditorApp::slotCombo(const char* label, std::string& slot, std::optional<data::ItemKind> kind) {
    bool changed = false;
    std::vector<std::pair<std::string, std::string>> slots; // ID → имя
    if (const JsonDocument* system = m_project->document(sectionPath(DbSection::System))) {
        if (const JsonDocument* list = fieldOf(*system, "equipSlots"); list != nullptr && list->is_array()) {
            for (const JsonDocument& entry : *list) {
                const std::string id = stringOr(entry, "id");
                if (kind && slotKindOf(entry) != *kind && id != slot) {
                    continue;
                }
                slots.emplace_back(id, m_project->text(stringOr(entry, "name", id)));
            }
        }
    }
    std::string current = slot;
    for (const auto& [id, name] : slots) {
        current = id == slot ? name + " (" + id + ")" : current;
    }
    if (ImGui::BeginCombo(label, current.c_str())) {
        for (const auto& [id, name] : slots) {
            const std::string text = name + " (" + id + ")";
            if (ImGui::Selectable(text.c_str(), id == slot) && id != slot) {
                slot = id;
                changed = true;
            }
        }
        if (slots.empty()) {
            ImGui::TextDisabled("%s", tr("db.noSlots"));
        }
        ImGui::EndCombo();
    }
    return changed;
}

bool EditorApp::elementCombo(const char* label, std::string& element, bool attack) {
    std::vector<std::pair<std::string, std::string>> elements;
    if (attack) {
        elements.emplace_back("attack", tr("db.attackElement"));
    }
    if (const JsonDocument* system = m_project->document(sectionPath(DbSection::System))) {
        if (const JsonDocument* list = fieldOf(*system, "elements"); list != nullptr && list->is_array()) {
            for (const JsonDocument& entry : *list) {
                const std::string id = stringOr(entry, "id");
                elements.emplace_back(id, m_project->text(stringOr(entry, "name", id)));
            }
        }
    }
    std::string current = element;
    for (const auto& [id, name] : elements) {
        current = id == element ? name : current;
    }
    bool changed = false;
    if (ImGui::BeginCombo(label, current.c_str())) {
        for (const auto& [id, name] : elements) {
            if (ImGui::Selectable(name.c_str(), id == element) && id != element) {
                element = id;
                changed = true;
            }
        }
        ImGui::EndCombo();
    }
    return changed;
}

bool EditorApp::drawExpCurve(JsonDocument& object, const std::string& key, std::span<const std::string_view> order) {
    JsonDocument curve = object.value(key, JsonDocument::object({{"base", 30}, {"growth", 20}}));
    const JsonDocument before = curve;
    int base = intOr(curve, "base", 30);
    double growth = numberOr(curve, "growth", 0.0);
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 8.0f);
    if (intField(tr("db.curveBase"), base, base)) {
        setOrdered(curve, "base", std::clamp(base, 1, 999'999), kCurveOrder);
    }
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 8.0f);
    if (doubleField(tr("db.curveGrowth"), growth, growth)) {
        setOrdered(curve, "growth", numberValue(std::clamp(growth, -100000.0, 100000.0)), kCurveOrder);
    }
    // Сколько опыта всего к уровню (как ClassDef::expForLevel).
    data::ClassDef def;
    def.exp = {intOr(curve, "base", 30), numberOr(curve, "growth", 0.0)};
    ImGui::TextDisabled("%s", trf("db.expTotals", std::to_string(def.expForLevel(2)),
                                  std::to_string(def.expForLevel(10)), std::to_string(def.expForLevel(data::kMaxLevel)))
                                  .c_str());
    if (curve == before) {
        return false;
    }
    setOrdered(object, key, std::move(curve), order);
    return true;
}

bool EditorApp::drawParamCurves(JsonDocument& object, const std::string& key, std::span<const std::string_view> order) {
    JsonDocument params = object.value(key, JsonDocument::object());
    if (!params.is_object()) {
        params = JsonDocument::object();
    }
    const JsonDocument before = params;
    const std::span<const std::string_view> keys = paramKeys();
    m_paramCurve = std::clamp(m_paramCurve, 0, static_cast<int>(keys.size()) - 1);
    if (ImGui::BeginTable("curves", 6, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingFixedFit)) {
        ImGui::TableSetupColumn(tr("db.param"));
        ImGui::TableSetupColumn(tr("db.curveBase"));
        ImGui::TableSetupColumn(tr("db.curveGrowth"));
        ImGui::TableSetupColumn(trf("db.atLevel", "10").c_str());
        ImGui::TableSetupColumn(trf("db.atLevel", "50").c_str());
        ImGui::TableSetupColumn(trf("db.atLevel", std::to_string(data::kMaxLevel)).c_str());
        ImGui::TableHeadersRow();
        for (std::size_t i = 0; i < keys.size(); ++i) {
            const std::string param(keys[i]);
            JsonDocument curve = params.value(param, JsonDocument::object({{"base", 0}}));
            ImGui::PushID(static_cast<int>(i));
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            const std::string name = "param." + param;
            if (ImGui::Selectable(tr(name.c_str()), m_paramCurve == static_cast<int>(i), ImGuiSelectableFlags_None,
                                  ImVec2(ImGui::GetFontSize() * 8.0f, 0.0f))) {
                m_paramCurve = static_cast<int>(i);
            }
            ImGui::TableNextColumn();
            int base = intOr(curve, "base", 0);
            ImGui::SetNextItemWidth(ImGui::GetFontSize() * 6.0f);
            if (intField("##base", base, base, 0)) {
                setOrdered(curve, "base", std::clamp(base, -999'999, 999'999), kCurveOrder);
                params[param] = curve;
                m_paramCurve = static_cast<int>(i);
            }
            ImGui::TableNextColumn();
            double growth = numberOr(curve, "growth", 0.0);
            ImGui::SetNextItemWidth(ImGui::GetFontSize() * 6.0f);
            if (doubleField("##growth", growth, growth)) {
                setOrdered(curve, "growth", numberValue(std::clamp(growth, -100000.0, 100000.0)), kCurveOrder);
                params[param] = curve;
                m_paramCurve = static_cast<int>(i);
            }
            const data::Curve values{intOr(curve, "base", 0), numberOr(curve, "growth", 0.0)};
            for (const int level : {10, 50, data::kMaxLevel}) {
                ImGui::TableNextColumn();
                ImGui::Text("%d", values.at(level));
            }
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    // График выбранного параметра по уровням 1…99 (меняется сразу с правкой).
    const std::string param(keys[static_cast<std::size_t>(m_paramCurve)]);
    const JsonDocument curve = params.value(param, JsonDocument::object({{"base", 0}}));
    const data::Curve values{intOr(curve, "base", 0), numberOr(curve, "growth", 0.0)};
    std::vector<float> points;
    for (int level = 1; level <= data::kMaxLevel; ++level) {
        points.push_back(static_cast<float>(values.at(level)));
    }
    const std::string name = "param." + param;
    const std::string overlay = std::string(tr(name.c_str())) + ": " + std::to_string(values.at(1)) + " → " +
                                std::to_string(values.at(data::kMaxLevel));
    ImGui::PlotLines(
        "##plot", points.data(), static_cast<int>(points.size()), 0, overlay.c_str(), FLT_MAX, FLT_MAX,
        ImVec2(std::min(ImGui::GetContentRegionAvail().x, ImGui::GetFontSize() * 36.0f), ImGui::GetFontSize() * 6.0f));
    if (params == before) {
        return false;
    }
    setOrdered(object, key, std::move(params), order);
    return true;
}

bool EditorApp::drawParamBonuses(JsonDocument& object, const std::string& key,
                                 std::span<const std::string_view> order) {
    JsonDocument params = object.value(key, JsonDocument::object());
    if (!params.is_object()) {
        params = JsonDocument::object();
    }
    const JsonDocument before = params;
    const std::span<const std::string_view> keys = paramKeys();
    if (ImGui::BeginTable("bonuses", 4, ImGuiTableFlags_SizingFixedFit)) {
        for (std::size_t i = 0; i < keys.size(); ++i) {
            const std::string param(keys[i]);
            ImGui::PushID(static_cast<int>(i));
            ImGui::TableNextColumn();
            const std::string name = "param." + param;
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(tr(name.c_str()));
            ImGui::TableNextColumn();
            int value = intOr(params, param, 0);
            ImGui::SetNextItemWidth(ImGui::GetFontSize() * 6.0f);
            if (intField("##v", value, value, 0)) {
                value = std::clamp(value, -999'999, 999'999);
                if (value == 0) {
                    params.erase(param);
                } else {
                    // Ключи — в порядке параметров.
                    JsonDocument rebuilt = JsonDocument::object();
                    for (const std::string_view other : keys) {
                        if (other == param) {
                            rebuilt[param] = value;
                        } else if (params.contains(std::string(other))) {
                            rebuilt[std::string(other)] = params[std::string(other)];
                        }
                    }
                    params = std::move(rebuilt);
                }
            }
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    if (params == before) {
        return false;
    }
    if (params.empty()) {
        object.erase(key);
    } else {
        setOrdered(object, key, std::move(params), order);
    }
    return true;
}

bool EditorApp::drawEffects(JsonDocument& object, const std::string& key, std::span<const std::string_view> order) {
    JsonDocument list = object.value(key, JsonDocument::array());
    if (!list.is_array()) {
        list = JsonDocument::array();
    }
    const JsonDocument before = list;
    std::optional<std::size_t> remove;
    for (std::size_t i = 0; i < list.size(); ++i) {
        JsonDocument& effect = list[i];
        ImGui::PushID(static_cast<int>(i));
        std::string type = stringOr(effect, "type", "recover-hp");
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 11.0f);
        if (valueCombo("##type", "dbvalue.effect.", kEffectTypes, type)) {
            // Новый вид — значения по умолчанию, чтобы эффект сразу разбирался.
            effect = JsonDocument::object({{"type", type}});
            if (type == "recover-hp" || type == "recover-mp") {
                effect["value"] = 50;
            } else if (type == "common-event") {
                effect["id"] = 1;
            } else if (type == "add-state" || type == "remove-state") {
                effect["state"] = 1;
            } else if (type == "buff" || type == "debuff") {
                effect["param"] = "attack";
                effect["turns"] = 3;
            } else if (type == "grow") {
                effect["param"] = "maxHp";
                effect["value"] = 5;
            } else if (type == "learn-skill") {
                effect["skill"] = 1;
            }
        }
        ImGui::SameLine();
        if (removeButton()) {
            remove = i;
        }
        ImGui::Indent(ImGui::GetFontSize());
        ImGui::PushItemWidth(ImGui::GetFontSize() * 10.0f);
        const auto optionalInt = [&](const char* label, const char* field, int min, int max, int fallback) {
            int value = intOr(effect, field, fallback);
            if (intField(label, value, value)) {
                value = std::clamp(value, min, max);
                if (value == fallback) {
                    effect.erase(field);
                } else {
                    setOrdered(effect, field, value, kEffectOrder);
                }
            }
        };
        if (type == "recover-hp" || type == "recover-mp") {
            optionalInt(tr("db.effectValue"), "value", 0, 999'999, 0);
            optionalInt(tr("db.effectPercent"), "percent", 0, 100, 0);
        } else if (type == "common-event") {
            int id = intOr(effect, "id", 1);
            if (recordCombo(tr("db.commonEvent"), Record::CommonEvent, id)) {
                setOrdered(effect, "id", id, kEffectOrder);
            }
        } else if (type == "add-state" || type == "remove-state") {
            int state = intOr(effect, "state", 1);
            if (dbRecordCombo(tr("db.state"), DbSection::States, state, false)) {
                setOrdered(effect, "state", state, kEffectOrder);
            }
            if (type == "add-state") {
                optionalInt(tr("db.chance"), "chance", 0, 100, 100);
            }
        } else if (type == "buff" || type == "debuff") {
            std::string param = stringOr(effect, "param", "attack");
            if (paramCombo(tr("db.param"), param)) {
                setOrdered(effect, "param", param, kEffectOrder);
            }
            optionalInt(tr("db.turns"), "turns", 1, 99, 3);
            optionalInt(tr("db.chance"), "chance", 0, 100, 100);
        } else if (type == "grow") {
            std::string param = stringOr(effect, "param", "maxHp");
            if (paramCombo(tr("db.param"), param)) {
                setOrdered(effect, "param", param, kEffectOrder);
            }
            intInput(tr("db.effectValue"), effect, "value", -9999, 9999, 0, kEffectOrder);
        } else if (type == "learn-skill") {
            int skill = intOr(effect, "skill", 1);
            if (dbRecordCombo(tr("db.skill"), DbSection::Skills, skill, false)) {
                setOrdered(effect, "skill", skill, kEffectOrder);
            }
        }
        ImGui::PopItemWidth();
        ImGui::Unindent(ImGui::GetFontSize());
        ImGui::PopID();
    }
    if (remove) {
        list.erase(*remove);
    }
    if (ImGui::SmallButton(tr("db.addEffect"))) {
        list.push_back(JsonDocument::object({{"type", "recover-hp"}, {"value", 50}}));
    }
    if (list == before) {
        return false;
    }
    if (list.empty()) {
        object.erase(key);
    } else {
        setOrdered(object, key, std::move(list), order);
    }
    return true;
}

bool EditorApp::drawTraits(JsonDocument& object, const std::string& key, std::span<const std::string_view> order) {
    JsonDocument list = object.value(key, JsonDocument::array());
    if (!list.is_array()) {
        list = JsonDocument::array();
    }
    const JsonDocument before = list;
    std::optional<std::size_t> remove;
    for (std::size_t i = 0; i < list.size(); ++i) {
        JsonDocument& trait = list[i];
        ImGui::PushID(static_cast<int>(i));
        std::string type = stringOr(trait, "type", "param-rate");
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 11.0f);
        if (valueCombo("##type", "dbvalue.trait.", kTraitTypes, type)) {
            trait = JsonDocument::object({{"type", type}});
            if (type == "param-rate") {
                trait["param"] = "attack";
                trait["percent"] = 110;
            } else if (type == "element-rate" || type == "attack-element") {
                std::string element = "physical";
                if (const JsonDocument* system = m_project->document(sectionPath(DbSection::System))) {
                    if (const JsonDocument* elements = fieldOf(*system, "elements");
                        elements != nullptr && elements->is_array() && !elements->empty()) {
                        element = stringOr(elements->front(), "id", element);
                    }
                }
                trait["element"] = element;
                if (type == "element-rate") {
                    trait["percent"] = 50;
                }
            } else if (type == "state-rate" || type == "state-resist") {
                trait["state"] = 1;
                if (type == "state-rate") {
                    trait["percent"] = 50;
                }
            } else if (type == "target-rate") {
                trait["percent"] = 200;
            } else {
                trait["value"] = 5;
            }
        }
        ImGui::SameLine();
        if (removeButton()) {
            remove = i;
        }
        ImGui::Indent(ImGui::GetFontSize());
        ImGui::PushItemWidth(ImGui::GetFontSize() * 10.0f);
        if (type == "param-rate") {
            std::string param = stringOr(trait, "param", "attack");
            if (paramCombo(tr("db.param"), param)) {
                setOrdered(trait, "param", param, kTraitOrder);
            }
        }
        if (type == "element-rate" || type == "attack-element") {
            std::string element = stringOr(trait, "element");
            if (elementCombo(tr("db.element"), element, false)) {
                setOrdered(trait, "element", element, kTraitOrder);
            }
        }
        if (type == "state-rate" || type == "state-resist") {
            int state = intOr(trait, "state", 1);
            if (dbRecordCombo(tr("db.state"), DbSection::States, state, false)) {
                setOrdered(trait, "state", state, kTraitOrder);
            }
        }
        if (type == "param-rate" || type == "element-rate" || type == "state-rate" || type == "target-rate") {
            intInput(tr("db.percent"), trait, "percent", 0, 1000, 100, kTraitOrder);
        }
        if (type == "hit" || type == "evasion" || type == "critical" || type == "initiative") {
            intInput(tr("db.points"), trait, "value", -100, 100, 0, kTraitOrder);
        }
        ImGui::PopItemWidth();
        ImGui::Unindent(ImGui::GetFontSize());
        ImGui::PopID();
    }
    if (remove) {
        list.erase(*remove);
    }
    if (ImGui::SmallButton(tr("db.addTrait"))) {
        list.push_back(JsonDocument::object({{"type", "param-rate"}, {"param", "attack"}, {"percent", 110}}));
    }
    if (list == before) {
        return false;
    }
    if (list.empty()) {
        object.erase(key);
    } else {
        setOrdered(object, key, std::move(list), order);
    }
    return true;
}

bool EditorApp::drawLearnings(JsonDocument& object, const std::string& key, std::span<const std::string_view> order) {
    JsonDocument list = object.value(key, JsonDocument::array());
    if (!list.is_array()) {
        list = JsonDocument::array();
    }
    const JsonDocument before = list;
    std::optional<std::size_t> remove;
    for (std::size_t i = 0; i < list.size(); ++i) {
        JsonDocument& learning = list[i];
        ImGui::PushID(static_cast<int>(i));
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 6.0f);
        intInput(tr("db.learnLevel"), learning, "level", 1, data::kMaxLevel, 1, kLearningOrder);
        ImGui::SameLine();
        int skill = intOr(learning, "skill", 1);
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 12.0f);
        if (dbRecordCombo("##skill", DbSection::Skills, skill, false)) {
            setOrdered(learning, "skill", skill, kLearningOrder);
        }
        ImGui::SameLine();
        if (removeButton()) {
            remove = i;
        }
        ImGui::PopID();
    }
    if (remove) {
        list.erase(*remove);
    }
    if (ImGui::SmallButton(tr("db.addLearning"))) {
        const std::vector<std::pair<int, std::string>>& skills = dbRecords(DbSection::Skills);
        list.push_back(JsonDocument::object({{"level", 2}, {"skill", skills.empty() ? 1 : skills.front().first}}));
    }
    if (list == before) {
        return false;
    }
    // Пустой список не убирается: так пишет и шаблон проекта ("learnings": []).
    setOrdered(object, key, std::move(list), order);
    return true;
}

bool EditorApp::drawStartEquipment(JsonDocument& object, const std::string& key,
                                   std::span<const std::string_view> order) {
    JsonDocument equipment = object.value(key, JsonDocument::object());
    if (!equipment.is_object()) {
        equipment = JsonDocument::object();
    }
    const JsonDocument before = equipment;
    const int classId = intOr(object, "class", 0);
    // Слоты системы и снаряжение каждого слота (из документов — как сейчас в редакторе).
    const JsonDocument* system = m_project->document(sectionPath(DbSection::System));
    const JsonDocument* slots = system != nullptr ? fieldOf(*system, "equipSlots") : nullptr;
    if (slots == nullptr || !slots->is_array() || slots->empty()) {
        ImGui::TextDisabled("%s", tr("db.noSlots"));
    }
    const auto allowed = [&](const JsonDocument& record) {
        const JsonDocument* classes = fieldOf(record, "classes");
        return classes == nullptr || !classes->is_array() || classes->empty() ||
               std::find(classes->begin(), classes->end(), JsonDocument(classId)) != classes->end();
    };
    if (slots != nullptr && slots->is_array()) {
        for (const JsonDocument& slotEntry : *slots) {
            const std::string slot = stringOr(slotEntry, "id");
            const std::string slotName = m_project->text(stringOr(slotEntry, "name", slot));
            // Вещи слота — из раздела его вида (оружие, экипировка, аксессуары).
            const DbSection section = itemKindSection(slotKindOf(slotEntry));
            const JsonDocument* sectionDoc = m_project->document(sectionPath(section));
            const JsonDocument* records =
                sectionDoc != nullptr ? fieldOf(*sectionDoc, sectionDesc(section).listKey) : nullptr;
            ImGui::PushID(slot.c_str());
            const int current = intOr(equipment, slot, 0);
            const std::string currentLabel = current > 0 ? dbRecordName(section, current) : tr("db.none");
            if (ImGui::BeginCombo(slotName.c_str(), currentLabel.c_str())) {
                if (ImGui::Selectable(tr("db.none"), current <= 0) && current > 0) {
                    equipment.erase(slot);
                }
                if (records != nullptr && records->is_array()) {
                    for (const JsonDocument& record : *records) {
                        if (stringOr(record, "slot") != slot) {
                            continue;
                        }
                        const int id = intOr(record, "id", 0);
                        const bool fits = allowed(record);
                        std::string text =
                            recordLabel(record, [this](std::string_view value) { return m_project->text(value); });
                        if (!fits) {
                            text += " — " + std::string(tr("db.notForClass"));
                        }
                        ImGui::PushID(id);
                        ImGui::BeginDisabled(!fits);
                        if (ImGui::Selectable(text.c_str(), id == current) && id != current) {
                            equipment[slot] = id;
                        }
                        ImGui::EndDisabled();
                        ImGui::PopID();
                    }
                }
                ImGui::EndCombo();
            }
            ImGui::PopID();
        }
    }
    if (equipment == before) {
        return false;
    }
    if (equipment.empty()) {
        object.erase(key);
    } else {
        setOrdered(object, key, std::move(equipment), order);
    }
    return true;
}

// Слоты снаряжения или стихии: ID (латиница) и имя.
bool EditorApp::drawIdNameList(JsonDocument& object, const std::string& key, std::span<const std::string_view> order,
                               bool elements) {
    JsonDocument list = object.value(key, JsonDocument::array());
    if (!list.is_array()) {
        list = JsonDocument::array();
    }
    const JsonDocument before = list;
    std::optional<std::size_t> remove;
    for (std::size_t i = 0; i < list.size(); ++i) {
        JsonDocument& entry = list[i];
        ImGui::PushID(static_cast<int>(i));
        std::string id = stringOr(entry, "id");
        std::string result;
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 7.0f);
        if (textField("##id", id, result) && !result.empty()) {
            setOrdered(entry, "id", result, kSlotOrder);
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("%s", tr("db.idHint"));
        }
        ImGui::SameLine();
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 10.0f);
        dbTextField("##name", entry, "name", false, true, kSlotOrder);
        if (!elements) {
            // Вид слота: какие вещи в него надеваются (решение 2б плана M5d).
            ImGui::SameLine();
            std::string kind(data::itemKindKey(slotKindOf(entry)));
            ImGui::SetNextItemWidth(ImGui::GetFontSize() * 7.0f);
            if (valueCombo("##kind", "db.slotKind.", kSlotKinds, kind)) {
                setOrdered(entry, "kind", kind, kSlotOrder);
            }
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("%s", tr("db.slotKindHint"));
            }
        }
        ImGui::SameLine();
        if (removeButton()) {
            remove = i;
        }
        ImGui::PopID();
    }
    if (remove) {
        list.erase(*remove);
    }
    if (ImGui::SmallButton(tr(elements ? "db.addElement" : "db.addSlot"))) {
        std::string id;
        for (int n = static_cast<int>(list.size()) + 1;; ++n) {
            id = (elements ? "element" : "slot") + std::to_string(n);
            if (std::none_of(list.begin(), list.end(),
                             [&](const JsonDocument& e) { return stringOr(e, "id") == id; })) {
                break;
            }
        }
        JsonDocument entry =
            JsonDocument::object({{"id", id}, {"name", tr(elements ? "db.newElement" : "db.newSlot")}});
        if (!elements) {
            entry["kind"] = "armor";
        }
        list.push_back(std::move(entry));
    }
    if (list == before) {
        return false;
    }
    if (list.empty()) {
        object.erase(key);
    } else {
        setOrdered(object, key, std::move(list), order);
    }
    return true;
}

bool EditorApp::drawFootsteps(JsonDocument& object, const std::string& key, std::span<const std::string_view> order) {
    static constexpr std::string_view kStepOrder[] = {"tag", "file", "volume", "pitch"};
    JsonDocument list = object.value(key, JsonDocument::array());
    if (!list.is_array()) {
        list = JsonDocument::array();
    }
    const JsonDocument before = list;
    hintText(tr("footstep.hint"));
    std::optional<std::size_t> remove;
    std::set<int> tags;
    for (std::size_t i = 0; i < list.size(); ++i) {
        JsonDocument& entry = list[i];
        if (!entry.is_object()) {
            continue;
        }
        ImGui::PushID(static_cast<int>(i));
        int tag = intOr(entry, "tag", 0);
        const bool repeated = !tags.insert(tag).second;
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 5.0f);
        if (ImGui::InputInt("##tag", &tag, 0)) {
            setOrdered(entry, "tag", std::clamp(tag, -data::kMaxTerrainTag, data::kMaxTerrainTag), kStepOrder);
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("%s", tr("footstep.tagHint"));
        }
        ImGui::SameLine();
        std::string file = stringOr(entry, "file");
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 22.0f);
        if (audioCombo("##file", "assets/audio/sounds", file, false) && !file.empty()) {
            setOrdered(entry, "file", file, kStepOrder);
        }
        ImGui::SameLine();
        int volume = intOr(entry, "volume", 100);
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 6.0f);
        if (ImGui::SliderInt("##volume", &volume, 0, 100, "%d%%")) {
            setOrdered(entry, "volume", std::clamp(volume, 0, 100), kStepOrder);
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("%s", tr("footstep.volume"));
        }
        ImGui::SameLine();
        int pitch = intOr(entry, "pitch", 100);
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 6.0f);
        if (ImGui::SliderInt("##pitch", &pitch, data::kMinSoundPitch, data::kMaxSoundPitch, "%d%%")) {
            setOrdered(entry, "pitch", std::clamp(pitch, data::kMinSoundPitch, data::kMaxSoundPitch), kStepOrder);
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("%s", tr("footstep.pitch"));
        }
        ImGui::SameLine();
        if (removeButton()) {
            remove = i;
        }
        if (repeated) {
            ImGui::TextColored(ImVec4(1.0f, 0.51f, 0.45f, 1.0f), "%s", trf("footstep.repeated", tag).c_str());
        }
        // Громкость и высота по умолчанию — поля нет (как пишет движок).
        if (intOr(entry, "volume", 100) == 100) {
            entry.erase("volume");
        }
        if (intOr(entry, "pitch", 100) == 100) {
            entry.erase("pitch");
        }
        ImGui::PopID();
    }
    if (remove) {
        list.erase(*remove);
    }
    // Строка без файла не разбирается: новая — сразу с первым звуком проекта.
    const std::vector<std::string> sounds = assetFiles("assets/audio/sounds", true);
    ImGui::BeginDisabled(sounds.empty());
    if (ImGui::SmallButton(tr("footstep.add")) && !sounds.empty()) {
        int tag = 1;
        while (tags.contains(tag)) {
            ++tag;
        }
        list.push_back(JsonDocument::object({{"tag", tag}, {"file", sounds.front()}}));
    }
    ImGui::EndDisabled();
    if (list == before) {
        return false;
    }
    if (list.empty()) {
        object.erase(key);
    } else {
        setOrdered(object, key, std::move(list), order);
    }
    return true;
}

bool EditorApp::drawSetItems(JsonDocument& object, const std::string& key, std::span<const std::string_view> order) {
    JsonDocument list = object.value(key, JsonDocument::array());
    if (!list.is_array()) {
        list = JsonDocument::array();
    }
    const JsonDocument before = list;
    hintText(tr("db.setItemsHint"));
    std::optional<std::size_t> remove;
    for (std::size_t i = 0; i < list.size(); ++i) {
        JsonDocument& entry = list[i];
        if (!entry.is_object()) {
            entry = JsonDocument::object({{"armor", 1}});
        }
        ImGui::PushID(static_cast<int>(i));
        const data::ItemKind kind = itemKindOf(entry);
        std::string kindName(data::itemKindKey(kind));
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 7.0f);
        if (valueCombo("##kind", "db.slotKind.", kSetItemKinds, kindName)) {
            const DbSection section = itemKindSection(data::itemKindByKey(kindName).value_or(data::ItemKind::Armor));
            const std::vector<std::pair<int, std::string>>& records = dbRecords(section);
            entry = JsonDocument::object({{kindName, records.empty() ? 1 : records.front().first}});
        }
        ImGui::SameLine();
        const data::ItemKind current = itemKindOf(entry);
        const std::string currentKey(data::itemKindKey(current));
        int id = intOr(entry, currentKey, 0);
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 12.0f);
        if (dbRecordCombo("##item", itemKindSection(current), id, false)) {
            entry[currentKey] = id;
        }
        ImGui::SameLine();
        if (removeButton()) {
            remove = i;
        }
        ImGui::PopID();
    }
    if (remove) {
        list.erase(*remove);
    }
    if (ImGui::SmallButton(tr("db.addSetItem"))) {
        // Первая вещь экипировки (затем аксессуаров), которой ещё нет в наборе.
        bool added = false;
        for (const char* kindName : kSetItemKinds) {
            const data::ItemKind kind = data::itemKindByKey(kindName).value_or(data::ItemKind::Armor);
            for (const auto& [id, text] : dbRecords(itemKindSection(kind))) {
                const JsonDocument candidate = JsonDocument::object({{kindName, id}});
                if (std::find(list.begin(), list.end(), candidate) == list.end()) {
                    list.push_back(candidate);
                    added = true;
                    break;
                }
            }
            if (added) {
                break;
            }
        }
    }
    if (list == before) {
        return false;
    }
    setOrdered(object, key, std::move(list), order);
    return true;
}

// Имена характеристик в формулах (решение 1б плана M5d): таблица видна всегда — без "params" в файле
// показывается таблица по умолчанию, первая правка записывает её в файл. Под таблицей — пример: формула
// навыка «Атака» проекта с расшифровкой. Формулы при смене ключа не переписываются — сломанные
// показывает «Проверка».
bool EditorApp::drawFormulaParams(JsonDocument& object, const std::string& key,
                                  std::span<const std::string_view> order) {
    JsonDocument list = object.value(key, JsonDocument::array());
    if (!object.contains(key) || !list.is_array()) {
        list = JsonDocument::array();
        for (const data::FormulaParam& param : data::defaultFormulaParams()) {
            JsonDocument entry =
                JsonDocument::object({{"key", param.key}, {"stat", std::string(data::formulaStatKey(param.stat))}});
            if (!param.name.empty()) {
                entry["name"] = param.name;
            }
            list.push_back(std::move(entry));
        }
    }
    const JsonDocument before = list;
    hintText(tr("db.formulaHint"));
    if (!object.contains(key)) {
        hintText(tr("db.formulaDefault"));
    }
    std::optional<std::size_t> remove;
    constexpr ImGuiTableFlags kFlags =
        ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV;
    if (ImGui::BeginTable("formulaParams", 4, kFlags)) {
        ImGui::TableSetupColumn(tr("db.formulaName"), ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 10.0f);
        ImGui::TableSetupColumn(tr("db.formulaKey"), ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 6.0f);
        ImGui::TableSetupColumn(tr("db.formulaStat"), ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 9.0f);
        ImGui::TableSetupColumn("##remove", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 1.5f);
        ImGui::TableHeadersRow();
        for (std::size_t i = 0; i < list.size(); ++i) {
            JsonDocument& entry = list[i];
            ImGui::PushID(static_cast<int>(i));
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::SetNextItemWidth(-FLT_MIN);
            dbTextField("##name", entry, "name", false, true, kFormulaOrder);
            ImGui::TableNextColumn();
            std::string result;
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (textField("##key", stringOr(entry, "key"), result) && !result.empty()) {
                setOrdered(entry, "key", result, kFormulaOrder);
            }
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("%s", tr("db.formulaKeyHint"));
            }
            ImGui::TableNextColumn();
            std::string stat = stringOr(entry, "stat", "attack");
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (valueCombo("##stat", "stat.", kFormulaStats, stat)) {
                setOrdered(entry, "stat", stat, kFormulaOrder);
            }
            ImGui::TableNextColumn();
            if (removeButton()) {
                remove = i;
            }
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    if (remove) {
        list.erase(*remove);
    }
    if (ImGui::SmallButton(tr("db.addFormulaParam"))) {
        list.push_back(JsonDocument::object({{"key", "x" + std::to_string(list.size() + 1)}, {"stat", "attack"}}));
    }

    // Пример: формула навыка «Атака» (battle.attackSkill) с расшифровкой по текущей таблице.
    const int attackSkill = intOr(object, "attackSkill", 1);
    const JsonDocument* skills = m_project->document(sectionPath(DbSection::Skills));
    const JsonDocument* records = skills != nullptr ? fieldOf(*skills, "skills") : nullptr;
    std::string skillName;
    std::string formula;
    if (records != nullptr && records->is_array()) {
        for (const JsonDocument& record : *records) {
            if (intOr(record, "id", 0) == attackSkill) {
                skillName = m_project->text(stringOr(record, "name"));
                if (const JsonDocument* damage = fieldOf(record, "damage")) {
                    formula = stringOr(*damage, "formula");
                }
            }
        }
    }
    ImGui::Spacing();
    if (formula.empty()) {
        hintText(tr("db.formulaNoExample"));
    } else {
        std::vector<FormulaWord> words;
        for (const JsonDocument& entry : list) {
            const std::string name = stringOr(entry, "name");
            const std::string stat = stringOr(entry, "stat", "attack");
            words.push_back({stringOr(entry, "key"),
                             name.empty() ? std::string(tr(("stat." + stat).c_str())) : m_project->text(name)});
        }
        ImGui::TextUnformatted(trf("db.formulaExample", skillName).c_str());
        ImGui::Indent(ImGui::GetFontSize() * 0.5f);
        ImGui::TextColored(ImVec4(0.65f, 0.85f, 1.0f, 1.0f), "%s", formula.c_str());
        const std::string explained =
            explainFormula(formula, words, tr("db.formulaUser"), tr("db.formulaTarget"), tr("db.formulaUnknown"));
        ImGui::TextWrapped("= %s", explained.c_str());
        ImGui::Unindent(ImGui::GetFontSize() * 0.5f);
    }
    hintText(tr("db.formulaSyntax"));

    if (list == before) {
        return false;
    }
    setOrdered(object, key, std::move(list), order);
    return true;
}

} // namespace rccfrg::editor
