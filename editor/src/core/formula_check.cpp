#include <rccfrg/editor/formula_check.hpp>

#include <rccfrg/ai/battle_ai.hpp>
#include <rccfrg/data/json_writer.hpp>
#include <rccfrg/gameplay/formula.hpp>
#include <rccfrg/gameplay/game_state.hpp>
#include <rccfrg/gameplay/party.hpp>
#include <rccfrg/gameplay/traits.hpp>

#include <algorithm>
#include <cmath>

namespace rccfrg::editor {

namespace {

// Как в бою (battle.cpp): крит — урон ×2, округление до целого с пределом.
constexpr int kCriticalMultiplier = 2;

int roundToInt(double value) noexcept {
    constexpr double kLimit = 1'000'000'000.0;
    return static_cast<int>(std::lround(std::clamp(value, -kLimit, kLimit)));
}

gameplay::FormulaValues valuesOf(const data::Database& database, const Fighter& fighter) {
    return gameplay::formulaValues(database.system.battle.params, [&fighter](data::FormulaStat stat) -> double {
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
    });
}

// Множитель стихии цели (BattleManager::elementRate): "attack" — стихии атаки бьющего, из нескольких —
// самая сильная против цели.
double elementRate(const data::SkillDamage& damage, const gameplay::TraitSet& user, const gameplay::TraitSet& target) {
    if (damage.element != "attack") {
        return target.elementRate(damage.element);
    }
    const std::vector<std::string> elements = user.attackElements();
    if (elements.empty()) {
        return 1.0;
    }
    double rate = 0.0;
    for (const std::string& element : elements) {
        rate = std::max(rate, target.elementRate(element));
    }
    return rate;
}

// Диапазон после разброса (как в бою: ± round(|value| × variance %), урон не меньше 0).
std::pair<int, int> spreadRange(double value, int variance, bool clampZero) {
    const int spread = roundToInt(std::abs(value) * variance / 100.0);
    int low = roundToInt(value) - spread;
    int high = roundToInt(value) + spread;
    if (clampZero) {
        low = std::max(0, low);
        high = std::max(0, high);
    }
    return {low, high};
}

template <typename T, typename Parse>
std::optional<T> parseOne(const JsonDocument& record, std::string_view format, std::string_view listKey, Parse parse,
                          std::string& error) {
    JsonDocument document = JsonDocument::object();
    document["format"] = format;
    document["version"] = 1;
    document[std::string(listKey)] = JsonDocument::array({record});
    const std::string text = data::writeJson(document, data::JsonStyle::Compact);
    auto result = parse(std::span(reinterpret_cast<const std::uint8_t*>(text.data()), text.size()));
    if (!result.ok() || result.value->empty()) {
        error = result.ok() ? std::string("нет записи") : result.error;
        return std::nullopt;
    }
    error.clear();
    return std::move(result.value->front());
}

} // namespace

std::optional<Fighter> actorFighter(const data::Database& database, int actorId, int level) {
    const data::ActorDef* def = database.actor(actorId);
    if (def == nullptr || database.classDef(def->classId) == nullptr) {
        return std::nullopt;
    }
    // Как тестовый бой плеера (PlayerFlow::startTestBattle): персонаж как в начале игры, уровень — сдвигом.
    gameplay::GameState state;
    gameplay::Party rules(state, database);
    if (!rules.add(actorId, true)) {
        return std::nullopt;
    }
    const gameplay::ActorState* actor = state.actor(actorId);
    if (actor == nullptr) {
        return std::nullopt;
    }
    const int target = std::clamp(level, 1, def->maxLevel);
    if (target != actor->level) {
        rules.changeLevel(actorId, target - actor->level);
    }
    rules.recoverAll(actorId);
    Fighter fighter;
    fighter.name = def->name;
    fighter.level = actor->level;
    fighter.params = rules.params(*actor);
    fighter.hp = actor->hp;
    fighter.mp = actor->mp;
    const gameplay::TraitSet traits = rules.traits(*actor);
    for (const data::Trait* trait : traits.list()) {
        fighter.traits.push_back(*trait);
    }
    return fighter;
}

std::optional<Fighter> enemyFighter(const data::Database& database, int enemyId) {
    const data::EnemyDef* def = database.enemy(enemyId);
    if (def == nullptr) {
        return std::nullopt;
    }
    Fighter fighter;
    fighter.name = def->name;
    fighter.level = def->level;
    fighter.traits = def->traits;
    gameplay::TraitSet traits;
    traits.add(fighter.traits);
    // Как BattleManager::refreshParams для врага (без состояний и усилений).
    for (std::size_t i = 0; i < data::kParamCount; ++i) {
        const int value = roundToInt(def->params[i] * traits.paramRate(static_cast<data::Param>(i)));
        fighter.params[i] = std::max(i == static_cast<std::size_t>(data::Param::MaxHp) ? 1 : 0, value);
    }
    fighter.hp = fighter.params[static_cast<std::size_t>(data::Param::MaxHp)];
    fighter.mp = fighter.params[static_cast<std::size_t>(data::Param::MaxMp)];
    return fighter;
}

std::vector<std::string> formulaKeys(const data::Database& database) {
    std::vector<std::string> keys;
    keys.reserve(database.system.battle.params.size());
    for (const data::FormulaParam& param : database.system.battle.params) {
        keys.push_back(param.key);
    }
    return keys;
}

DamageEstimate estimateDamage(script::ExpressionEngine& engine, const data::Database& database,
                              const data::SkillDamage& damage, const Fighter& user, const Fighter& target) {
    DamageEstimate estimate;
    estimate.recover = damage.type == data::DamageType::HpRecover || damage.type == data::DamageType::MpRecover;
    const gameplay::FormulaValues userValues = valuesOf(database, user);
    const gameplay::FormulaValues targetValues = valuesOf(database, target);
    const gameplay::FormulaScope scope{&userValues, &targetValues, nullptr, {}};
    const std::optional<double> value = engine.evaluateChecked(damage.formula, scope, estimate.error);
    if (!value) {
        if (estimate.error.message.empty()) {
            estimate.error.message = "формула не вычисляется";
        }
        return estimate;
    }
    estimate.formula = *value;
    gameplay::TraitSet userTraits;
    userTraits.add(user.traits);
    gameplay::TraitSet targetTraits;
    targetTraits.add(target.traits);
    estimate.elementRate = elementRate(damage, userTraits, targetTraits);
    const double scaled = *value * estimate.elementRate;
    estimate.base = roundToInt(scaled);
    std::tie(estimate.min, estimate.max) = spreadRange(scaled, damage.variance, true);
    estimate.critical = !estimate.recover && damage.critical;
    if (estimate.critical) {
        estimate.criticalChance =
            std::clamp(database.system.battle.criticalRate + userTraits.sum(data::TraitType::Critical), 0, 100);
        std::tie(estimate.criticalMin, estimate.criticalMax) =
            spreadRange(scaled * kCriticalMultiplier, damage.variance, true);
    }
    return estimate;
}

std::vector<std::string> unknownFormulaNames(std::string_view formula, std::span<const data::FormulaParam> params) {
    const auto identChar = [](char c, bool first) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == '$' ||
               (!first && c >= '0' && c <= '9');
    };
    std::vector<std::string> unknown;
    std::size_t i = 0;
    while (i < formula.size()) {
        const char c = formula[i];
        // Строки и комментарии пропускаются.
        if (c == '"' || c == '\'' || c == '`') {
            std::size_t end = i + 1;
            while (end < formula.size() && formula[end] != c) {
                end += formula[end] == '\\' ? 2u : 1u;
            }
            i = end + 1;
            continue;
        }
        if (c == '/' && i + 1 < formula.size() && (formula[i + 1] == '/' || formula[i + 1] == '*')) {
            const std::size_t end = formula[i + 1] == '/' ? formula.find('\n', i) : formula.find("*/", i + 2);
            i = end == std::string_view::npos ? formula.size() : end + (formula[i + 1] == '/' ? 1 : 2);
            continue;
        }
        if (!identChar(c, true)) {
            ++i;
            continue;
        }
        std::size_t end = i;
        while (end < formula.size() && identChar(formula[end], false)) {
            ++end;
        }
        const std::string_view word = formula.substr(i, end - i);
        // Только «user.» и «target.», которые не продолжают другое имя (obj.user.x).
        const bool member = i > 0 && formula[i - 1] == '.';
        if (!member && (word == "user" || word == "target") && end + 1 < formula.size() && formula[end] == '.' &&
            identChar(formula[end + 1], true)) {
            std::size_t keyEnd = end + 1;
            while (keyEnd < formula.size() && identChar(formula[keyEnd], false)) {
                ++keyEnd;
            }
            const std::string key(formula.substr(end + 1, keyEnd - end - 1));
            const bool known =
                std::any_of(params.begin(), params.end(), [&](const data::FormulaParam& p) { return p.key == key; });
            const std::string name = std::string(word) + "." + key;
            if (!known && std::find(unknown.begin(), unknown.end(), name) == unknown.end()) {
                unknown.push_back(name);
            }
            i = keyEnd;
            continue;
        }
        i = end;
    }
    return unknown;
}

std::optional<data::SkillDef> parseSkillRecord(const JsonDocument& record, std::string& error) {
    return parseOne<data::SkillDef>(
        record, "rccfrg.skills", "skills",
        [](std::span<const std::uint8_t> bytes) { return data::parseSkills(bytes, "skills.json"); }, error);
}

std::optional<data::EnemyDef> parseEnemyRecord(const JsonDocument& record, const data::Database* database,
                                               std::string& error) {
    return parseOne<data::EnemyDef>(
        record, "rccfrg.enemies", "enemies",
        [database](std::span<const std::uint8_t> bytes) { return data::parseEnemies(bytes, "enemies.json", database); },
        error);
}

ActionChances enemyActionChances(const data::EnemyDef& enemy, const data::Database& database,
                                 const EnemySituation& situation) {
    // Враг глазами ИИ: HP и MP — доли максимумов (параметры — с множителями особенностей).
    const std::optional<Fighter> fighter = enemyFighter(database, enemy.id);
    data::ParamArray params = enemy.params;
    if (fighter) {
        params = fighter->params;
    }
    ai::BattlerView self;
    self.maxHp = std::max(1, params[static_cast<std::size_t>(data::Param::MaxHp)]);
    self.maxMp = params[static_cast<std::size_t>(data::Param::MaxMp)];
    self.hp = std::clamp(roundToInt(self.maxHp * situation.hpPercent / 100.0), 0, self.maxHp);
    self.mp = std::clamp(roundToInt(self.maxMp * situation.mpPercent / 100.0), 0, self.maxMp);
    ai::AiContext context;
    context.turn = std::max(0, situation.turn);
    context.partyLevel = situation.assumeOther ? data::kMaxLevel : 1;
    if (situation.assumeOther) {
        context.switchOn = [](int) { return true; };
    }

    ActionChances result;
    int total = 0;
    for (const data::EnemyAction& action : enemy.actions) {
        ActionChance chance;
        const data::SkillDef* skill = database.skill(action.skill);
        chance.missingSkill = skill == nullptr;
        chance.enoughMp = skill == nullptr || skill->mpCost <= self.mp;
        // Состояние врага в условии — как будто есть (assumeOther) или нет.
        ai::BattlerView view = self;
        if (situation.assumeOther && action.condition.state != 0) {
            view.states.push_back(action.condition.state);
        }
        chance.conditionMet = ai::conditionMet(action.condition, view, context);
        if (chance.usable()) {
            total += action.weight;
        }
        result.actions.push_back(chance);
    }
    for (std::size_t i = 0; i < enemy.actions.size(); ++i) {
        ActionChance& chance = result.actions[i];
        if (chance.usable() && total > 0) {
            chance.chance = static_cast<double>(enemy.actions[i].weight) / total;
        }
    }
    result.fallbackAttack = total == 0;
    return result;
}

} // namespace rccfrg::editor
