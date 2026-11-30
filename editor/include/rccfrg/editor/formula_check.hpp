#pragma once

// Проверки в формах боя (M6a). Урон навыка (решение 1 плана M6a): бойцы — персонажи и враги проекта с
// параметрами как в игре, расчёт — тем же движком выражений, что в бою (script::ExpressionEngine), и по
// тем же правилам (BattleManager::applyDamage): множитель стихии цели, крит ×2, разброс ±variance %.
// Действия врага (решение 2): какие действия доступны в положении боя (ход, HP %, MP %) и шанс каждого —
// вес / сумма весов доступных, как выбирает ИИ (ai::chooseEnemyAction).

#include <rccfrg/editor/json_utils.hpp>

#include <rccfrg/data/database.hpp>
#include <rccfrg/script/expression_engine.hpp>

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace rccfrg::editor {

// Боец для проверки формулы.
struct Fighter {
    std::string name; // имя из данных (ключ "str:…" или текст)
    int level = 1;
    data::ParamArray params{};
    int hp = 0;
    int mp = 0;
    std::vector<data::Trait> traits; // все особенности бойца: стихии атаки и урона, крит
};

// Персонаж actorId на уровне level — как в тестовом бою: начальное снаряжение, навыки и рост класса,
// полные HP и MP. nullopt — персонажа или его класса нет.
[[nodiscard]] std::optional<Fighter> actorFighter(const data::Database& database, int actorId, int level);
// Враг enemyId: параметры × множители его особенностей, полные HP и MP. nullopt — врага нет.
[[nodiscard]] std::optional<Fighter> enemyFighter(const data::Database& database, int enemyId);

// Имена характеристик в формулах по порядку таблицы "battle.params" — ключи для ExpressionEngine.
[[nodiscard]] std::vector<std::string> formulaKeys(const data::Database& database);

struct DamageEstimate {
    script::ExpressionError error; // message пусто — формула вычислилась
    bool recover = false;          // лечение (крита нет)
    double formula = 0.0;          // значение формулы
    double elementRate = 1.0;      // множитель стихии цели
    int base = 0;                  // формула × стихия, округлено
    int min = 0;                   // с разбросом (урон не меньше 0)
    int max = 0;
    bool critical = false;         // у навыка может быть крит
    int criticalChance = 0;        // шанс крита, % ("battle.criticalRate" + особенности бьющего)
    int criticalMin = 0;
    int criticalMax = 0;

    [[nodiscard]] bool ok() const noexcept { return error.message.empty(); }
};

// Расчёт урона навыка с уроном damage: user бьёт target. engine — с ключами formulaKeys(database);
// переменные игры в формуле — 0, Math.random() — 0.5.
[[nodiscard]] DamageEstimate estimateDamage(script::ExpressionEngine& engine, const data::Database& database,
                                            const data::SkillDamage& damage, const Fighter& user,
                                            const Fighter& target);

// Имена user.<ключ> и target.<ключ> формулы, которых нет в таблице "battle.params" (без повторов).
[[nodiscard]] std::vector<std::string> unknownFormulaNames(std::string_view formula,
                                                           std::span<const data::FormulaParam> params);

// Запись раздела (рабочая копия формы) — разобранная движком; nullopt — не разбирается (error).
[[nodiscard]] std::optional<data::SkillDef> parseSkillRecord(const JsonDocument& record, std::string& error);
[[nodiscard]] std::optional<data::EnemyDef> parseEnemyRecord(const JsonDocument& record, const data::Database* database,
                                                             std::string& error);

// Положение боя для шансов действий врага. Условия «состояние», «уровень партии» и «переключатель»
// считаются выполненными, если assumeOther (иначе — не выполненными).
struct EnemySituation {
    int turn = 1;
    int hpPercent = 100;
    int mpPercent = 100;
    bool assumeOther = true;
};

struct ActionChance {
    bool conditionMet = false; // условия выполнены
    bool enoughMp = true;      // MP хватает на навык (у врага — maxMp × mpPercent)
    bool missingSkill = false; // навыка нет в БД
    double chance = 0.0;       // 0…1: вес / сумма весов доступных действий
    [[nodiscard]] bool usable() const noexcept { return conditionMet && enoughMp && !missingSkill; }
};

// Шансы действий врага enemy по порядку "actions". Ни одно не доступно — враг атакует (навык
// "battle.attackSkill"): fallbackAttack = true.
struct ActionChances {
    std::vector<ActionChance> actions;
    bool fallbackAttack = false;
};
[[nodiscard]] ActionChances enemyActionChances(const data::EnemyDef& enemy, const data::Database& database,
                                               const EnemySituation& situation);

} // namespace rccfrg::editor
