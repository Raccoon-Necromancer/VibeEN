// Формы боя (M6a, решения 1–3 плана M6a): урон навыка с формулой и «Проверкой» на бойцах проекта,
// анимация навыка, ходы и урон «каждый ход» состояния, изображение врага на фоне боя, параметры,
// добыча и действия врага (условия во всплывающей форме, шанс — в положении боя), «Тестовый бой».
// Все виджеты правят рабочую копию записи и возвращают true, если она изменилась.

#include "db_widgets.hpp"
#include "editor_app.hpp"

#include <rccfrg/editor/terms.hpp>
#include <rccfrg/ui/screens.hpp>

#include <imgui.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <cmath>

namespace rccfrg::editor {

namespace {

constexpr const char* kDamageTypes[] = {"none", "hp-damage", "hp-recover", "mp-damage", "mp-recover"};
constexpr const char* kDropKinds[] = {"item", "weapon", "armor", "accessory"};
constexpr const char* kTargeting[] = {"random", "weakest"};
constexpr int kMaxParam = 999'999;
// Кадр предпросмотра врага — как экран боя на телефоне и в окне по умолчанию.
constexpr float kFrameWidth = 1280.0f;
constexpr float kFrameHeight = 720.0f;
// Сколько разных формул компилирует один движок: каждое нажатие клавиши в формуле — новый текст, а
// скомпилированные функции движок хранит до конца жизни.
constexpr std::size_t kFormulaEngineLimit = 200;

const ImVec4 kErrorColor(1.0f, 0.51f, 0.45f, 1.0f);
const ImVec4 kWarnColor(1.0f, 0.78f, 0.35f, 1.0f);
const ImVec4 kValueColor(0.65f, 0.85f, 1.0f, 1.0f);

data::DamageType damageTypeOf(std::string_view type) {
    if (type == "hp-damage") {
        return data::DamageType::HpDamage;
    }
    if (type == "hp-recover") {
        return data::DamageType::HpRecover;
    }
    if (type == "mp-damage") {
        return data::DamageType::MpDamage;
    }
    if (type == "mp-recover") {
        return data::DamageType::MpRecover;
    }
    return data::DamageType::None;
}

// Длина символа UTF-8 по первому байту.
std::size_t utf8Length(char lead) {
    const auto byte = static_cast<unsigned char>(lead);
    return byte < 0x80 ? 1u : (byte >> 5) == 0x6 ? 2u : (byte >> 4) == 0xE ? 3u : (byte >> 3) == 0x1E ? 4u : 1u;
}

// Целое поле с пределами, которое пишет значение, только если оно не равно fallback (иначе убирает ключ).
template <typename IntField>
void optionalInt(IntField&& intField, const char* label, JsonDocument& object, const char* key, int min, int max,
                 int fallback, std::span<const std::string_view> order) {
    int value = intOr(object, key, fallback);
    if (intField(label, value, value)) {
        value = std::clamp(value, min, max);
        if (value == fallback) {
            object.erase(key);
        } else {
            setOrdered(object, key, value, order);
        }
    }
}

std::string percentText(double fraction) {
    const int percent = static_cast<int>(std::lround(fraction * 100.0));
    return std::to_string(percent) + " %";
}

} // namespace

// ---------------------------------------------------------------------------------------------
// Урон навыка: формула с «Проверкой»

std::vector<FormulaWord> EditorApp::formulaWords() {
    std::vector<FormulaWord> words;
    const JsonDocument* system = m_project->document(sectionPath(DbSection::System));
    const JsonDocument* battle = system != nullptr ? fieldOf(*system, "battle") : nullptr;
    const JsonDocument* params = battle != nullptr ? fieldOf(*battle, "params") : nullptr;
    if (params != nullptr && params->is_array()) {
        for (const JsonDocument& entry : *params) {
            const std::string name = stringOr(entry, "name");
            const std::string stat = stringOr(entry, "stat", "attack");
            words.push_back({stringOr(entry, "key"),
                             name.empty() ? std::string(tr(("stat." + stat).c_str())) : m_project->text(name)});
        }
        return words;
    }
    for (const data::FormulaParam& param : data::defaultFormulaParams()) {
        const std::string stat(data::formulaStatKey(param.stat));
        words.push_back({param.key, tr(("stat." + stat).c_str())});
    }
    return words;
}

script::ExpressionEngine& EditorApp::formulaEngine() {
    std::vector<std::string> keys = formulaKeys(m_project->game().database);
    if (!m_formulaEngine || keys != m_formulaEngineKeys || m_formulaSeen.size() > kFormulaEngineLimit) {
        m_formulaEngine = std::make_unique<script::ExpressionEngine>(keys);
        m_formulaEngineKeys = std::move(keys);
        m_formulaSeen.clear();
    }
    return *m_formulaEngine;
}

bool EditorApp::formulaField(const char* label, const std::string& current, std::string& result, std::string& live) {
    FieldBuffer& field = m_fields[ImGui::GetID(label)];
    if (!field.editing) {
        field.text = current;
    }
    ImGui::InputText(label, &field.text);
    field.editing = ImGui::IsItemActive();
    live = field.editing ? field.text : current;
    if (ImGui::IsItemDeactivatedAfterEdit() && field.text != current) {
        result = field.text;
        live = result;
        return true;
    }
    return false;
}

// Ошибка формулы сразу под полем: текст движка и формула с выделенным местом ошибки.
void EditorApp::drawFormulaError(const std::string& formula, const script::ExpressionError& error) {
    ImGui::PushStyleColor(ImGuiCol_Text, kErrorColor);
    ImGui::TextWrapped("%s", trf("db.formulaError", error.message).c_str());
    ImGui::PopStyleColor();
    if (!error.offset) {
        return;
    }
    const std::size_t at = std::min(*error.offset, formula.size());
    ImGui::Indent(ImGui::GetFontSize() * 0.5f);
    ImGui::TextUnformatted(formula.data(), formula.data() + at);
    ImGui::SameLine(0.0f, 0.0f);
    if (at < formula.size()) {
        const std::size_t length = std::min(utf8Length(formula[at]), formula.size() - at);
        const ImVec2 min = ImGui::GetCursorScreenPos();
        ImGui::PushStyleColor(ImGuiCol_Text, kErrorColor);
        ImGui::TextUnformatted(formula.data() + at, formula.data() + at + length);
        ImGui::PopStyleColor();
        const ImVec2 size = ImGui::GetItemRectSize();
        ImGui::GetWindowDrawList()->AddLine(ImVec2(min.x, min.y + size.y), ImVec2(min.x + size.x, min.y + size.y),
                                            ImGui::GetColorU32(kErrorColor), 2.0f);
        ImGui::SameLine(0.0f, 0.0f);
        ImGui::TextUnformatted(formula.data() + at + length, formula.data() + formula.size());
    } else {
        ImGui::TextColored(kErrorColor, "%s", tr("db.formulaErrorEnd"));
    }
    ImGui::Unindent(ImGui::GetFontSize() * 0.5f);
}

bool EditorApp::drawDamage(JsonDocument& skill, const std::string& key, std::span<const std::string_view> order) {
    JsonDocument damage = skill.value(key, JsonDocument::object());
    if (!damage.is_object()) {
        damage = JsonDocument::object();
    }
    const JsonDocument before = damage;
    std::string type = skill.contains(key) ? stringOr(damage, "type", "hp-damage") : "none";
    if (valueCombo(tr("db.damageType"), "dbvalue.damage.", kDamageTypes, type)) {
        if (type == "none") {
            skill.erase(key);
            return true;
        }
        setOrdered(damage, "type", type, damageKeyOrder());
        if (stringOr(damage, "formula").empty()) {
            const bool recover = type == "hp-recover" || type == "mp-recover";
            setOrdered(damage, "formula", recover ? "user.mat * 2 + 20" : "user.atk * 4 - target.def * 2",
                       damageKeyOrder());
        }
    }
    if (type == "none") {
        hintText(tr("db.damageNone"));
        return false;
    }

    // Формула: правка — по Enter или уходу фокуса, проверка — по тексту, пока его правят.
    const std::string formula = stringOr(damage, "formula");
    std::string result;
    ImGui::SetNextItemWidth(
        std::min(ImGui::GetContentRegionAvail().x - ImGui::GetFontSize() * 6.0f, ImGui::GetFontSize() * 30.0f));
    if (formulaField(tr("db.formula"), formula, result, m_formulaLive)) {
        setOrdered(damage, "formula", result, damageKeyOrder());
    }
    const std::string live = m_formulaLive;

    // Урон, как его посчитает бой: из полей формы (с формулой, которую правят сейчас).
    data::SkillDamage check;
    check.type = damageTypeOf(stringOr(damage, "type", "hp-damage"));
    check.formula = live;
    check.variance = std::clamp(intOr(damage, "variance", 20), 0, 100);
    check.critical = boolOr(damage, "critical", false);
    check.element = stringOr(damage, "element");
    FormulaCheckState& state = m_formulaCheck;
    const std::optional<Fighter> user = checkFighter(state.userEnemy, state.userId, state.userLevel, state.userEdits);
    const std::optional<Fighter> target =
        checkFighter(state.targetEnemy, state.targetId, state.targetLevel, state.targetEdits);
    script::ExpressionEngine& engine = formulaEngine();
    m_formulaSeen.insert(live);
    DamageEstimate estimate;
    if (live.empty()) {
        estimate.error.message = tr("db.formulaEmpty");
    } else {
        // Без бойцов в проекте формула проверяется на нулях: синтаксис и имена.
        estimate = estimateDamage(engine, m_project->game().database, check, user.value_or(Fighter{}),
                                  target.value_or(Fighter{}));
    }
    if (!estimate.ok()) {
        drawFormulaError(live, estimate.error);
    }
    const std::vector<std::string> unknown = unknownFormulaNames(live, m_project->game().database.system.battle.params);
    if (!unknown.empty()) {
        std::string names;
        for (const std::string& name : unknown) {
            names += (names.empty() ? "" : ", ") + name;
        }
        ImGui::PushStyleColor(ImGuiCol_Text, kWarnColor);
        ImGui::TextWrapped("%s", trf("db.formulaUnknownNames", names).c_str());
        ImGui::PopStyleColor();
    }
    if (!live.empty()) {
        const std::vector<FormulaWord> words = formulaWords();
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ImGui::TextWrapped(
            "= %s",
            explainFormula(live, words, tr("db.formulaUser"), tr("db.formulaTarget"), tr("db.formulaUnknown")).c_str());
        ImGui::PopStyleColor();
    }

    // Разброс по умолчанию — 20 %: поле без ключа показывает 20.
    optionalInt([this](const char* l, int c, int& r) { return intField(l, c, r); }, tr("db.variance"), damage,
                "variance", 0, 100, 20, damageKeyOrder());
    bool critical = boolOr(damage, "critical", false);
    if (ImGui::Checkbox(tr("db.critical"), &critical)) {
        if (critical) {
            setOrdered(damage, "critical", true, damageKeyOrder());
        } else {
            damage.erase("critical");
        }
    }
    // Стихия: нет, стихия атаки бойца или стихия из system.json.
    std::string element = stringOr(damage, "element");
    std::vector<std::pair<std::string, std::string>> elements{{"", tr("db.none")}, {"attack", tr("db.attackElement")}};
    if (const JsonDocument* system = m_project->document(sectionPath(DbSection::System))) {
        if (const JsonDocument* list = fieldOf(*system, "elements"); list != nullptr && list->is_array()) {
            for (const JsonDocument& entry : *list) {
                const std::string id = stringOr(entry, "id");
                elements.emplace_back(id, m_project->text(stringOr(entry, "name", id)));
            }
        }
    }
    std::string elementLabel = element;
    for (const auto& [id, name] : elements) {
        elementLabel = id == element ? name : elementLabel;
    }
    if (ImGui::BeginCombo(tr("db.element"), elementLabel.c_str())) {
        for (const auto& [id, name] : elements) {
            if (ImGui::Selectable(name.c_str(), id == element) && id != element) {
                if (id.empty()) {
                    damage.erase("element");
                } else {
                    setOrdered(damage, "element", id, damageKeyOrder());
                }
            }
        }
        ImGui::EndCombo();
    }

    drawFormulaCheck(check, estimate, user, target);

    if (damage == before) {
        return false;
    }
    setOrdered(skill, key, std::move(damage), order);
    return true;
}

std::optional<Fighter> EditorApp::checkFighter(bool enemy, int recordId, int level,
                                               const std::map<std::string, int>& edits) {
    const data::Database& db = m_project->game().database;
    int id = recordId;
    if (id <= 0) {
        id = enemy ? (db.enemies.empty() ? 0 : db.enemies.front().id)
                   : (!db.system.party.empty() ? db.system.party.front()
                                               : (db.actors.empty() ? 0 : db.actors.front().id));
    }
    // Боец считается заново только при смене выбора или данных проекта (персонаж собирается правилами
    // партии — они пишут в лог).
    const std::string cacheKey = (enemy ? "e" : "a") + std::to_string(id) + ":" + std::to_string(level);
    auto cached = m_fighterCache.find(cacheKey);
    if (cached == m_fighterCache.end() || cached->second.first != m_project->checkCount()) {
        std::optional<Fighter> computed;
        if (enemy) {
            computed = enemyFighter(db, id);
        } else {
            const data::ActorDef* actor = db.actor(id);
            computed = actorFighter(db, id, level > 0 ? level : (actor != nullptr ? actor->initialLevel : 1));
        }
        if (m_fighterCache.size() > 64) {
            m_fighterCache.clear();
        }
        cached = m_fighterCache.insert_or_assign(cacheKey, std::make_pair(m_project->checkCount(), std::move(computed)))
                     .first;
    }
    std::optional<Fighter> fighter = cached->second.second;
    if (!fighter) {
        return fighter;
    }
    // Числа, поправленные руками, — поверх посчитанных.
    for (const data::FormulaParam& param : db.system.battle.params) {
        const auto it = edits.find(param.key);
        if (it == edits.end()) {
            continue;
        }
        switch (param.stat) {
        case data::FormulaStat::Hp:
            fighter->hp = it->second;
            break;
        case data::FormulaStat::Mp:
            fighter->mp = it->second;
            break;
        case data::FormulaStat::Level:
            fighter->level = it->second;
            break;
        default:
            fighter->params[static_cast<std::size_t>(param.stat)] = it->second;
            break;
        }
    }
    return fighter;
}

bool EditorApp::fighterPicker(const char* id, const char* label, bool& enemy, int& recordId, int& level) {
    bool changed = false;
    ImGui::PushID(id);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(label);
    ImGui::SameLine(ImGui::GetFontSize() * 6.0f);
    int kind = enemy ? 1 : 0;
    if (ImGui::RadioButton(tr("db.checkActor"), &kind, 0)) {
        changed = enemy;
    }
    ImGui::SameLine();
    if (ImGui::RadioButton(tr("db.checkEnemy"), &kind, 1)) {
        changed = !enemy;
    }
    if (changed) {
        enemy = kind == 1;
        recordId = 0;
        level = 0;
    }
    ImGui::SameLine();
    const data::Database& db = m_project->game().database;
    int shown = recordId;
    if (shown <= 0) {
        shown = enemy ? (db.enemies.empty() ? 0 : db.enemies.front().id)
                      : (!db.system.party.empty() ? db.system.party.front()
                                                  : (db.actors.empty() ? 0 : db.actors.front().id));
    }
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 11.0f);
    if (dbRecordCombo("##record", enemy ? DbSection::Enemies : DbSection::Actors, shown, false)) {
        recordId = shown;
        level = 0;
        changed = true;
    }
    if (!enemy) {
        const data::ActorDef* actor = db.actor(shown);
        int current = level > 0 ? level : (actor != nullptr ? actor->initialLevel : 1);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 6.0f);
        if (intField(tr("db.checkLevel"), current, current)) {
            level = std::clamp(current, 1, data::kMaxLevel);
            changed = true;
        }
    }
    ImGui::PopID();
    return changed;
}

void EditorApp::drawFormulaCheck(const data::SkillDamage& damage, const DamageEstimate& estimate,
                                 const std::optional<Fighter>& user, const std::optional<Fighter>& target) {
    ImGui::SeparatorText(tr("db.check"));
    FormulaCheckState& state = m_formulaCheck;
    if (fighterPicker("user", tr("db.checkUser"), state.userEnemy, state.userId, state.userLevel)) {
        state.userEdits.clear();
    }
    if (fighterPicker("target", tr("db.checkTarget"), state.targetEnemy, state.targetId, state.targetLevel)) {
        state.targetEdits.clear();
    }
    if (!user || !target) {
        hintText(tr("db.checkNoFighters"));
        return;
    }
    // Числа бойцов в формуле — по таблице имён; их можно поправить руками.
    const data::Database& db = m_project->game().database;
    if (ImGui::TreeNode(tr("db.checkNumbers"))) {
        const auto valueOf = [](const Fighter& fighter, data::FormulaStat stat) {
            switch (stat) {
            case data::FormulaStat::Hp:
                return fighter.hp;
            case data::FormulaStat::Mp:
                return fighter.mp;
            case data::FormulaStat::Level:
                return fighter.level;
            default:
                return fighter.params[static_cast<std::size_t>(stat)];
            }
        };
        constexpr ImGuiTableFlags kFlags = ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_RowBg;
        if (ImGui::BeginTable("numbers", 3, kFlags)) {
            ImGui::TableSetupColumn(tr("db.formulaName"), ImGuiTableColumnFlags_WidthFixed,
                                    ImGui::GetFontSize() * 10.0f);
            ImGui::TableSetupColumn(m_project->text(user->name).c_str(), ImGuiTableColumnFlags_WidthFixed,
                                    ImGui::GetFontSize() * 7.0f);
            ImGui::TableSetupColumn(m_project->text(target->name).c_str(), ImGuiTableColumnFlags_WidthFixed,
                                    ImGui::GetFontSize() * 7.0f);
            ImGui::TableHeadersRow();
            const std::vector<FormulaWord> words = formulaWords();
            for (const data::FormulaParam& param : db.system.battle.params) {
                ImGui::PushID(param.key.c_str());
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::AlignTextToFramePadding();
                const auto word =
                    std::find_if(words.begin(), words.end(), [&](const FormulaWord& w) { return w.key == param.key; });
                ImGui::TextUnformatted((word != words.end() ? word->name : param.key).c_str());
                ImGui::SameLine();
                ImGui::TextDisabled("%s", param.key.c_str());
                for (int side = 0; side < 2; ++side) {
                    ImGui::TableNextColumn();
                    const Fighter& fighter = side == 0 ? *user : *target;
                    std::map<std::string, int>& edits = side == 0 ? state.userEdits : state.targetEdits;
                    int value = valueOf(fighter, param.stat);
                    const bool edited = edits.contains(param.key);
                    if (edited) {
                        ImGui::PushStyleColor(ImGuiCol_FrameBg, IM_COL32(70, 60, 25, 255));
                    }
                    ImGui::SetNextItemWidth(-FLT_MIN);
                    if (intField(side == 0 ? "##user" : "##target", value, value, 0)) {
                        edits[param.key] = std::clamp(value, -kMaxParam, kMaxParam);
                    }
                    if (edited) {
                        ImGui::PopStyleColor();
                    }
                }
                ImGui::PopID();
            }
            ImGui::EndTable();
        }
        ImGui::BeginDisabled(state.userEdits.empty() && state.targetEdits.empty());
        if (ImGui::SmallButton(tr("db.checkReset"))) {
            state.userEdits.clear();
            state.targetEdits.clear();
        }
        ImGui::EndDisabled();
        ImGui::TreePop();
    }
    if (!estimate.ok()) {
        hintText(tr("db.checkBroken"));
        return;
    }
    // Итог: значение формулы, стихия, диапазон с разбросом, крит.
    char number[32];
    std::snprintf(number, sizeof number, "%.2f", estimate.formula);
    std::string formulaLine = trf("db.checkFormula", number);
    if (!damage.element.empty()) {
        std::snprintf(number, sizeof number, "%.2f", estimate.elementRate);
        formulaLine += " · " + trf("db.checkElement", number);
    }
    ImGui::TextUnformatted(formulaLine.c_str());
    const bool mp = damage.type == data::DamageType::MpDamage || damage.type == data::DamageType::MpRecover;
    const std::string resultKey =
        std::string(estimate.recover ? "db.checkRecover" : "db.checkDamage") + (mp ? "Mp" : "Hp");
    const std::string range = estimate.min == estimate.max
                                  ? std::to_string(estimate.min)
                                  : std::to_string(estimate.min) + "–" + std::to_string(estimate.max);
    ImGui::TextColored(
        kValueColor, "%s",
        trf(resultKey.c_str(), range, std::to_string(estimate.base), std::to_string(damage.variance)).c_str());
    if (estimate.critical) {
        const std::string critical = std::to_string(estimate.criticalMin) + "–" + std::to_string(estimate.criticalMax);
        ImGui::TextColored(kValueColor, "%s",
                           trf("db.checkCritical", critical, std::to_string(estimate.criticalChance)).c_str());
    }
    // Сколько ударов нужно, чтобы цель упала (урон HP).
    if (damage.type == data::DamageType::HpDamage && target->hp > 0) {
        if (estimate.max <= 0) {
            hintText(tr("db.checkNoDamage"));
        } else {
            const int most = estimate.min > 0 ? (target->hp + estimate.min - 1) / estimate.min : 0;
            const int least = (target->hp + estimate.max - 1) / estimate.max;
            const std::string hits = most == 0       ? std::to_string(least) + "+"
                                     : most == least ? std::to_string(least)
                                                     : std::to_string(least) + "–" + std::to_string(most);
            hintText(trf("db.checkHits", m_project->text(target->name), std::to_string(target->hp), hits).c_str());
        }
    }
    hintText(tr("db.checkHint"));
}

// ---------------------------------------------------------------------------------------------
// Анимация навыка, ходы и «каждый ход» состояния

bool EditorApp::drawSkillAnimation(const char* label, JsonDocument& object, const std::string& key,
                                   std::span<const std::string_view> order) {
    const int id = intOr(object, key, 0);
    const std::string current = id == 0  ? std::string(tr("db.none"))
                                : id < 0 ? std::string(tr("db.userAnimation"))
                                         : dbRecordName(DbSection::Animations, id);
    int chosen = id;
    if (ImGui::BeginCombo(label, current.c_str(), ImGuiComboFlags_HeightLarge)) {
        if (ImGui::Selectable(tr("db.none"), id == 0)) {
            chosen = 0;
        }
        if (ImGui::Selectable(tr("db.userAnimation"), id < 0)) {
            chosen = -1;
        }
        for (const auto& [candidate, text] : dbRecords(DbSection::Animations)) {
            ImGui::PushID(candidate);
            if (ImGui::Selectable(text.c_str(), candidate == id)) {
                chosen = candidate;
            }
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    if (hasTerm("dbhint.skillAnimation")) {
        helpMarker(tr("dbhint.skillAnimation"));
    }
    if (chosen == id) {
        return false;
    }
    if (chosen == 0) {
        object.erase(key);
    } else {
        setOrdered(object, key, chosen, order);
    }
    return true;
}

bool EditorApp::drawStateTurns(JsonDocument& object, const std::string& key, std::span<const std::string_view> order) {
    bool on = object.contains(key);
    if (ImGui::Checkbox(tr("db.turnsOn"), &on)) {
        if (on) {
            setOrdered(object, key, JsonDocument::object({{"min", 3}}), order);
        } else {
            object.erase(key);
        }
        return true;
    }
    if (!on) {
        hintText(tr("db.turnsOff"));
        return false;
    }
    JsonDocument turns = object.value(key, JsonDocument::object());
    if (!turns.is_object()) {
        turns = JsonDocument::object();
    }
    const JsonDocument before = turns;
    const int min = std::clamp(intOr(turns, "min", 1), 1, 99);
    int value = min;
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(tr("db.turnsMin"));
    ImGui::SameLine();
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 6.0f);
    if (intField("##min", min, value)) {
        value = std::clamp(value, 1, 99);
        setOrdered(turns, "min", value, rangeKeyOrder());
        if (intOr(turns, "max", value) <= value) {
            turns.erase("max");
        }
    }
    ImGui::SameLine();
    const int newMin = intOr(turns, "min", 1);
    const int max = std::max(newMin, intOr(turns, "max", newMin));
    value = max;
    ImGui::TextUnformatted(tr("db.turnsMax"));
    ImGui::SameLine();
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 6.0f);
    if (intField("##max", max, value)) {
        value = std::clamp(value, newMin, 99);
        if (value == newMin) {
            turns.erase("max"); // только «min» — ровно столько ходов
        } else {
            setOrdered(turns, "max", value, rangeKeyOrder());
        }
    }
    const int shownMax = std::max(newMin, intOr(turns, "max", newMin));
    hintText(shownMax == newMin ? trf("db.turnsExact", std::to_string(newMin)).c_str()
                                : trf("db.turnsRange", std::to_string(newMin), std::to_string(shownMax)).c_str());
    if (turns == before) {
        return false;
    }
    setOrdered(object, key, std::move(turns), order);
    return true;
}

bool EditorApp::drawSlip(JsonDocument& object, const std::string& key, std::span<const std::string_view> order) {
    JsonDocument slip = object.value(key, JsonDocument::object());
    if (!slip.is_object()) {
        slip = JsonDocument::object();
    }
    const JsonDocument before = slip;
    const auto field = [this](const char* label, int current, int& result) { return intField(label, current, result); };
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 7.0f);
    optionalInt(field, tr("db.slipHp"), slip, "hp", -100, 100, 0, slipKeyOrder());
    ImGui::SameLine();
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 7.0f);
    optionalInt(field, tr("db.slipMp"), slip, "mp", -100, 100, 0, slipKeyOrder());
    hintText(tr("db.slipHint"));
    // Пример: боец со 100 HP и 50 MP.
    const int hp = intOr(slip, "hp", 0);
    const int mp = intOr(slip, "mp", 0);
    if (hp != 0 || mp != 0) {
        const auto signedText = [](int value, const char* what) {
            return (value > 0 ? "+" : "−") + std::to_string(std::abs(value)) + " " + what;
        };
        std::string change;
        if (hp != 0) {
            change = signedText(hp, "HP"); // у бойца со 100 HP процент — это и число HP
        }
        if (mp * 50 / 100 != 0) {
            change += (change.empty() ? "" : ", ") + signedText(mp * 50 / 100, "MP");
        }
        if (!change.empty()) {
            hintText(trf("db.slipExample", change).c_str());
        }
    }
    if (slip == before) {
        return false;
    }
    if (slip.empty()) {
        object.erase(key);
    } else {
        setOrdered(object, key, std::move(slip), order);
    }
    return true;
}

// ---------------------------------------------------------------------------------------------
// Враг: изображение на фоне боя, параметры, добыча, действия

bool EditorApp::drawEnemyImage(const char* label, JsonDocument& object, const std::string& key,
                               std::span<const std::string_view> order) {
    std::string file = stringOr(object, key);
    bool changed = false;
    if (imageCombo(label, "assets/enemies", file, true, false)) {
        if (file.empty()) {
            object.erase(key);
        } else {
            setOrdered(object, key, file, order);
        }
        changed = true;
    }
    drawBattlePreview(file);
    return changed;
}

void EditorApp::drawBattlePreview(const std::string& image) {
    const float width = std::min(ImGui::GetContentRegionAvail().x, ImGui::GetFontSize() * 30.0f);
    if (width < 32.0f) {
        return;
    }
    const float scale = width / kFrameWidth;
    const ImVec2 size(width, kFrameHeight * scale);
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    ImGui::Dummy(size);
    ImDrawList& draw = *ImGui::GetWindowDrawList();
    const ImVec2 end(origin.x + size.x, origin.y + size.y);
    draw.PushClipRect(origin, end, true);
    draw.AddRectFilled(origin, end, IM_COL32(10, 13, 20, 255));
    // Фон — как в бою: заполняет кадр, лишнее по краям обрезается.
    const std::string& background = m_project->game().database.system.battle.background;
    if (!background.empty()) {
        if (const data::LoadResult<render::Texture> texture = m_resources->texture(background); texture) {
            const auto w = static_cast<float>(texture.value->width);
            const auto h = static_cast<float>(texture.value->height);
            if (w > 0.0f && h > 0.0f) {
                const float cover = std::max(kFrameWidth / w, kFrameHeight / h);
                const float u = (1.0f - kFrameWidth / cover / w) / 2.0f;
                const float v = (1.0f - kFrameHeight / cover / h) / 2.0f;
                draw.AddImage(ImTextureRef(static_cast<ImTextureID>(ImGuiRenderer::textureId(*texture.value))), origin,
                              end, ImVec2(u, v), ImVec2(1.0f - u, 1.0f - v));
            }
        }
    }
    // Поле боя (партия — одна строка) и враг посередине, низом на 0.85 высоты поля — как в группе по умолчанию.
    const render::RectF field = ui::battleFieldRect(kFrameWidth, kFrameHeight, 1);
    draw.AddRect(ImVec2(origin.x + field.x * scale, origin.y + field.y * scale),
                 ImVec2(origin.x + (field.x + field.width) * scale, origin.y + (field.y + field.height) * scale),
                 IM_COL32(255, 255, 255, 40));
    std::string sizeText;
    if (!image.empty()) {
        if (const data::LoadResult<render::Texture> texture = m_resources->texture(image); texture) {
            const render::RectF rect =
                ui::battleEnemyRect(field, kFrameHeight, 0.5, 0.85, texture.value->width, texture.value->height);
            draw.AddImage(ImTextureRef(static_cast<ImTextureID>(ImGuiRenderer::textureId(*texture.value))),
                          ImVec2(origin.x + rect.x * scale, origin.y + rect.y * scale),
                          ImVec2(origin.x + (rect.x + rect.width) * scale, origin.y + (rect.y + rect.height) * scale));
            sizeText = trf(
                "db.previewSize", std::to_string(texture.value->width) + "×" + std::to_string(texture.value->height),
                std::to_string(static_cast<int>(rect.width)) + "×" + std::to_string(static_cast<int>(rect.height)));
        } else {
            sizeText = texture.error;
        }
    }
    draw.PopClipRect();
    draw.AddRect(origin, end, IM_COL32(255, 255, 255, 60));
    hintText(tr("db.previewHint"));
    if (!sizeText.empty()) {
        hintText(sizeText.c_str());
    }
}

std::string EditorApp::paramName(std::string_view key) {
    const std::string stringKey = std::string(data::kStringKeyPrefix) + "param." + std::string(key);
    std::string text = m_project->text(stringKey);
    if (text.starts_with(data::kStringKeyPrefix)) {
        text = tr(("param." + std::string(key)).c_str());
    }
    return text;
}

bool EditorApp::drawEnemyParams(JsonDocument& object, const std::string& key, std::span<const std::string_view> order) {
    JsonDocument params = object.value(key, JsonDocument::object());
    if (!params.is_object()) {
        params = JsonDocument::object();
    }
    const std::span<const std::string_view> keys = paramKeys();
    bool edited = false;
    if (ImGui::BeginTable("enemyParams", 4, ImGuiTableFlags_SizingFixedFit)) {
        for (std::size_t i = 0; i < keys.size(); ++i) {
            const std::string param(keys[i]);
            ImGui::PushID(static_cast<int>(i));
            ImGui::TableNextColumn();
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(paramName(param).c_str());
            ImGui::TableNextColumn();
            const int min = param == "maxHp" ? 1 : 0;
            int value = intOr(params, param, min);
            ImGui::SetNextItemWidth(ImGui::GetFontSize() * 7.0f);
            if (intField("##v", value, value, 0)) {
                params[param] = std::clamp(value, min, kMaxParam);
                edited = true;
            }
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    if (!edited) {
        return false;
    }
    // Все восемь — по порядку параметров (без любого из них враг не разбирается).
    JsonDocument rebuilt = JsonDocument::object();
    for (const std::string_view param : keys) {
        const std::string name(param);
        const int min = param == "maxHp" ? 1 : 0;
        rebuilt[name] = std::clamp(intOr(params, name, min), min, kMaxParam);
    }
    setOrdered(object, key, std::move(rebuilt), order);
    return true;
}

bool EditorApp::drawDrops(JsonDocument& object, const std::string& key, std::span<const std::string_view> order) {
    JsonDocument list = object.value(key, JsonDocument::array());
    if (!list.is_array()) {
        list = JsonDocument::array();
    }
    const JsonDocument before = list;
    std::optional<std::size_t> remove;
    for (std::size_t i = 0; i < list.size(); ++i) {
        JsonDocument& entry = list[i];
        if (!entry.is_object()) {
            entry = JsonDocument::object({{"item", 1}});
        }
        ImGui::PushID(static_cast<int>(i));
        const data::ItemKind kind = itemKindOf(entry);
        std::string kindName(data::itemKindKey(kind));
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 7.0f);
        if (valueCombo("##kind", "db.slotKind.", kDropKinds, kindName)) {
            const data::ItemKind chosen = data::itemKindByKey(kindName).value_or(data::ItemKind::Item);
            const std::vector<std::pair<int, std::string>>& records = dbRecords(itemKindSection(chosen));
            JsonDocument replaced = JsonDocument::object({{kindName, records.empty() ? 1 : records.front().first}});
            if (entry.contains("chance")) {
                replaced["chance"] = entry["chance"];
            }
            entry = std::move(replaced);
        }
        ImGui::SameLine();
        const data::ItemKind current = itemKindOf(entry);
        const std::string currentKey(data::itemKindKey(current));
        int id = intOr(entry, currentKey, 0);
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 11.0f);
        if (dbRecordCombo("##item", itemKindSection(current), id, false)) {
            setOrdered(entry, currentKey, id, dropKeyOrder());
        }
        ImGui::SameLine();
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 3.0f);
        optionalInt([this](const char* l, int c, int& r) { return intField(l, c, r, 0); }, tr("db.dropChance"), entry,
                    "chance", 1, 100, 100, dropKeyOrder());
        ImGui::SameLine();
        if (removeButton()) {
            remove = i;
        }
        ImGui::PopID();
    }
    if (remove) {
        list.erase(*remove);
    }
    if (ImGui::SmallButton(tr("db.addDrop"))) {
        const std::vector<std::pair<int, std::string>>& items = dbRecords(DbSection::Items);
        list.push_back(JsonDocument::object({{"item", items.empty() ? 1 : items.front().first}, {"chance", 50}}));
    }
    if (list.empty() && before.empty()) {
        hintText(tr("db.dropsNone"));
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

std::string EditorApp::actionConditionSummary(const JsonDocument& condition) {
    std::vector<std::string> parts;
    if (const JsonDocument* turn = fieldOf(condition, "turn"); turn != nullptr && turn->is_object()) {
        const int a = intOr(*turn, "a", 1);
        const int b = intOr(*turn, "b", 0);
        parts.push_back(b == 0 ? trf("db.condSumTurn", std::to_string(a))
                               : trf("db.condSumTurnEvery", std::to_string(a), std::to_string(b)));
    }
    for (const char* key : {"hp", "mp"}) {
        const JsonDocument* range = fieldOf(condition, key);
        if (range == nullptr || !range->is_object()) {
            continue;
        }
        const std::string name = key[0] == 'h' ? "HP" : "MP";
        const int min = intOr(*range, "min", 0);
        const int max = intOr(*range, "max", 100);
        if (min > 0 && max < 100) {
            parts.push_back(trf("db.condSumRange", name, std::to_string(min), std::to_string(max)));
        } else if (max < 100) {
            parts.push_back(trf("db.condSumMax", name, std::to_string(max)));
        } else if (min > 0) {
            parts.push_back(trf("db.condSumMin", name, std::to_string(min)));
        }
    }
    if (const int state = intOr(condition, "state", 0); state > 0) {
        parts.push_back(trf("db.condSumState", dbRecordName(DbSection::States, state)));
    }
    if (const int level = intOr(condition, "partyLevel", 0); level > 0) {
        parts.push_back(trf("db.condSumPartyLevel", std::to_string(level)));
    }
    if (const JsonDocument* sw = fieldOf(condition, "switch")) {
        parts.push_back(trf("db.condSumSwitch", switchLabel(*sw, summaryContext())));
    }
    if (parts.empty()) {
        return tr("db.condAlways");
    }
    std::string text;
    for (const std::string& part : parts) {
        text += (text.empty() ? "" : ", ") + part;
    }
    return text;
}

bool EditorApp::drawActionCondition(JsonDocument& action) {
    JsonDocument condition = valueOr(action, "condition", JsonDocument::object());
    if (!condition.is_object()) {
        condition = JsonDocument::object();
    }
    const JsonDocument before = condition;
    const std::span<const std::string_view> order = conditionKeyOrder();
    const auto field = [this](const char* label, int current, int& result) {
        return intField(label, current, result, 0);
    };
    const float numberWidth = ImGui::GetFontSize() * 3.5f;
    // Поля условий — в одну колонку правее самой длинной подписи флажка.
    float column = 0.0f;
    for (const char* label :
         {"db.condTurn", "db.condHp", "db.condMp", "db.condState", "db.condPartyLevel", "db.condSwitch"}) {
        column = std::max(column, ImGui::CalcTextSize(tr(label)).x);
    }
    column += ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x + ImGui::GetStyle().ItemSpacing.x * 2.0f;
    // Ход: a, a + b, a + 2b…
    bool turnOn = condition.contains("turn");
    if (ImGui::Checkbox(tr("db.condTurn"), &turnOn)) {
        if (turnOn) {
            setOrdered(condition, "turn", JsonDocument::object({{"a", 1}}), order);
        } else {
            condition.erase("turn");
        }
    }
    if (turnOn && condition.contains("turn")) {
        JsonDocument turn = condition["turn"].is_object() ? condition["turn"] : JsonDocument::object({{"a", 1}});
        ImGui::SameLine(column);
        int a = intOr(turn, "a", 1);
        ImGui::SetNextItemWidth(numberWidth);
        if (field("##a", a, a)) {
            setOrdered(turn, "a", std::clamp(a, 0, 9999), turnKeyOrder());
        }
        ImGui::SameLine();
        ImGui::TextUnformatted("+");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(numberWidth);
        optionalInt(field, "##b", turn, "b", 0, 9999, 0, turnKeyOrder());
        ImGui::SameLine();
        ImGui::TextUnformatted("× n");
        helpMarker(tr("db.condTurnHint"));
        if (!turn.contains("a")) {
            setOrdered(turn, "a", 1, turnKeyOrder());
        }
        condition["turn"] = std::move(turn);
    }
    // HP и MP — доли у самого врага.
    for (const char* key : {"hp", "mp"}) {
        ImGui::PushID(key);
        bool on = condition.contains(key);
        if (ImGui::Checkbox(tr(key[0] == 'h' ? "db.condHp" : "db.condMp"), &on)) {
            if (on) {
                setOrdered(condition, key, JsonDocument::object({{"max", 50}}), order);
            } else {
                condition.erase(key);
            }
        }
        if (on && condition.contains(key)) {
            JsonDocument range = condition[key].is_object() ? condition[key] : JsonDocument::object();
            ImGui::SameLine(column);
            ImGui::TextUnformatted(tr("db.condFrom"));
            ImGui::SameLine();
            ImGui::SetNextItemWidth(numberWidth);
            optionalInt(field, "##min", range, "min", 0, intOr(range, "max", 100), 0, rangeKeyOrder());
            ImGui::SameLine();
            ImGui::TextUnformatted(tr("db.condTo"));
            ImGui::SameLine();
            ImGui::SetNextItemWidth(numberWidth);
            optionalInt(field, "##max", range, "max", intOr(range, "min", 0), 100, 100, rangeKeyOrder());
            condition[key] = std::move(range);
        }
        ImGui::PopID();
    }
    // Состояние у врага.
    bool stateOn = condition.contains("state");
    if (ImGui::Checkbox(tr("db.condState"), &stateOn)) {
        if (stateOn) {
            const std::vector<std::pair<int, std::string>>& states = dbRecords(DbSection::States);
            setOrdered(condition, "state", states.empty() ? 1 : states.front().first, order);
        } else {
            condition.erase("state");
        }
    }
    if (stateOn && condition.contains("state")) {
        ImGui::SameLine(column);
        int state = intOr(condition, "state", 1);
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 12.0f);
        if (dbRecordCombo("##state", DbSection::States, state, false)) {
            setOrdered(condition, "state", state, order);
        }
    }
    // Уровень партии.
    bool levelOn = condition.contains("partyLevel");
    if (ImGui::Checkbox(tr("db.condPartyLevel"), &levelOn)) {
        if (levelOn) {
            setOrdered(condition, "partyLevel", 5, order);
        } else {
            condition.erase("partyLevel");
        }
    }
    if (levelOn && condition.contains("partyLevel")) {
        ImGui::SameLine(column);
        ImGui::SetNextItemWidth(numberWidth);
        int level = intOr(condition, "partyLevel", 1);
        if (field("##level", level, level)) {
            setOrdered(condition, "partyLevel", std::clamp(level, 1, data::kMaxLevel), order);
        }
    }
    // Переключатель включён.
    bool switchOn = condition.contains("switch");
    if (ImGui::Checkbox(tr("db.condSwitch"), &switchOn)) {
        if (switchOn) {
            setOrdered(condition, "switch", 1, order);
        } else {
            condition.erase("switch");
        }
    }
    if (switchOn && condition.contains("switch")) {
        ImGui::SameLine(column);
        JsonDocument value = condition["switch"];
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 12.0f);
        if (switchCombo("##switch", value)) {
            condition["switch"] = std::move(value);
        }
    }
    if (condition == before) {
        return false;
    }
    if (condition.empty()) {
        action.erase("condition");
    } else {
        setOrdered(action, "condition", std::move(condition), actionKeyOrder());
    }
    return true;
}

bool EditorApp::drawEnemyActions(JsonDocument& enemy, const std::string& key, std::span<const std::string_view> order) {
    JsonDocument list = enemy.value(key, JsonDocument::array());
    if (!list.is_array()) {
        list = JsonDocument::array();
    }
    const JsonDocument before = list;
    const data::Database& db = m_project->game().database;

    // Шансы — по рабочей копии записи, разобранной движком (как её увидит бой).
    std::string parseError;
    const std::optional<data::EnemyDef> parsed = parseEnemyRecord(enemy, &db, parseError);
    const std::optional<ActionChances> chances =
        parsed ? std::optional<ActionChances>(enemyActionChances(*parsed, db, m_enemySituation)) : std::nullopt;

    std::optional<std::size_t> remove;
    constexpr ImGuiTableFlags kFlags =
        ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV;
    if (!list.empty() && ImGui::BeginTable("actions", 6, kFlags)) {
        // Навык и условия растягиваются по ширине панели, числа — узкие.
        ImGui::TableSetupColumn(tr("db.actionSkill"), ImGuiTableColumnFlags_WidthStretch, 1.1f);
        ImGui::TableSetupColumn(tr("db.actionWeight"), ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 3.0f);
        ImGui::TableSetupColumn(tr("db.actionTarget"), ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 6.0f);
        ImGui::TableSetupColumn(tr("db.actionCondition"), ImGuiTableColumnFlags_WidthStretch, 1.0f);
        ImGui::TableSetupColumn(tr("db.actionChance"), ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 3.5f);
        ImGui::TableSetupColumn("##remove", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 1.5f);
        ImGui::TableHeadersRow();
        for (std::size_t i = 0; i < list.size(); ++i) {
            JsonDocument& action = list[i];
            if (!action.is_object()) {
                action = JsonDocument::object({{"skill", db.system.battle.attackSkill}});
            }
            ImGui::PushID(static_cast<int>(i));
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            int skill = intOr(action, "skill", 1);
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (dbRecordCombo("##skill", DbSection::Skills, skill, false)) {
                setOrdered(action, "skill", skill, actionKeyOrder());
            }
            ImGui::TableNextColumn();
            ImGui::SetNextItemWidth(-FLT_MIN);
            int weight = intOr(action, "weight", 5);
            if (intField("##weight", weight, weight, 0)) {
                setOrdered(action, "weight", std::clamp(weight, 1, 100), actionKeyOrder());
            }
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("%s", tr("db.actionWeightHint"));
            }
            ImGui::TableNextColumn();
            std::string targeting = stringOr(action, "target", "random");
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (valueCombo("##target", "dbvalue.target.", kTargeting, targeting)) {
                if (targeting == "random") {
                    action.erase("target");
                } else {
                    setOrdered(action, "target", targeting, actionKeyOrder());
                }
            }
            ImGui::TableNextColumn();
            const JsonDocument condition = valueOr(action, "condition", JsonDocument::object());
            const std::string summary = actionConditionSummary(condition);
            if (ImGui::Button((summary + "###condition").c_str(), ImVec2(-FLT_MIN, 0.0f))) {
                ImGui::OpenPopup("condition");
            }
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("%s", tr("db.actionConditionHint"));
            }
            if (ImGui::BeginPopup("condition")) {
                ImGui::TextUnformatted(trf("db.conditionTitle", dbRecordName(DbSection::Skills, skill)).c_str());
                ImGui::Separator();
                drawActionCondition(action);
                ImGui::Separator();
                hintText(tr("db.conditionHint"));
                ImGui::EndPopup();
            }
            ImGui::TableNextColumn();
            if (chances && i < chances->actions.size()) {
                const ActionChance& chance = chances->actions[i];
                if (chance.usable()) {
                    ImGui::TextColored(kValueColor, "%s", percentText(chance.chance).c_str());
                } else {
                    ImGui::TextDisabled("—");
                }
                if (ImGui::IsItemHovered()) {
                    const char* why = chance.missingSkill    ? "db.chanceNoSkill"
                                      : !chance.conditionMet ? "db.chanceCondition"
                                      : !chance.enoughMp     ? "db.chanceMp"
                                                             : "db.chanceUsable";
                    ImGui::SetTooltip("%s", tr(why));
                }
            } else {
                ImGui::TextDisabled("?");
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
    if (ImGui::SmallButton(tr("db.addAction"))) {
        list.push_back(JsonDocument::object({{"skill", db.system.battle.attackSkill}, {"weight", 5}}));
    }
    if (list.empty()) {
        hintText(tr("db.actionsNone"));
    }

    // Положение боя для шансов: ход, HP и MP врага.
    if (!list.empty()) {
        EnemySituation& situation = m_enemySituation;
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(tr("db.situation"));
        const float numberWidth = ImGui::GetFontSize() * 6.0f;
        ImGui::SameLine();
        ImGui::SetNextItemWidth(numberWidth);
        if (ImGui::InputInt(tr("db.situationTurn"), &situation.turn)) {
            situation.turn = std::clamp(situation.turn, 0, 9999);
        }
        ImGui::SameLine();
        ImGui::SetNextItemWidth(numberWidth);
        ImGui::SliderInt(tr("db.situationHp"), &situation.hpPercent, 0, 100, "%d %%");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(numberWidth);
        ImGui::SliderInt(tr("db.situationMp"), &situation.mpPercent, 0, 100, "%d %%");
        ImGui::Checkbox(tr("db.situationOther"), &situation.assumeOther);
        helpMarker(tr("db.situationHint"));
        if (chances && chances->fallbackAttack) {
            hintText(trf("db.situationAttack", dbRecordName(DbSection::Skills, db.system.battle.attackSkill)).c_str());
        }
        if (!parsed) {
            ImGui::PushStyleColor(ImGuiCol_Text, kErrorColor);
            ImGui::TextWrapped("%s", parseError.c_str());
            ImGui::PopStyleColor();
        }
    }

    if (list == before) {
        return false;
    }
    if (list.empty()) {
        enemy.erase(key);
    } else {
        setOrdered(enemy, key, std::move(list), order);
    }
    return true;
}

void EditorApp::drawEnemyTestBattle(int enemyId) {
    // Первая группа, где есть этот враг (по документу — с несохранёнными правками).
    int troop = 0;
    std::string troopName;
    if (const JsonDocument* troops = m_project->document(sectionPath(DbSection::Troops))) {
        if (const JsonDocument* list = fieldOf(*troops, "troops"); list != nullptr && list->is_array()) {
            for (const JsonDocument& record : *list) {
                const JsonDocument* members = fieldOf(record, "members");
                if (troop != 0 || members == nullptr || !members->is_array()) {
                    continue;
                }
                for (const JsonDocument& member : *members) {
                    if (intOr(member, "enemy", 0) == enemyId) {
                        troop = intOr(record, "id", 0);
                        troopName =
                            recordLabel(record, [this](std::string_view value) { return m_project->text(value); });
                        break;
                    }
                }
            }
        }
    }
    ImGui::BeginDisabled(troop == 0);
    if (ImGui::Button(tr("db.testBattle"))) {
        openTestBattle(troop);
    }
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        ImGui::SetTooltip("%s", troop == 0 ? tr("db.testBattleNoTroop") : trf("db.testBattleTroop", troopName).c_str());
    }
}

} // namespace rccfrg::editor
