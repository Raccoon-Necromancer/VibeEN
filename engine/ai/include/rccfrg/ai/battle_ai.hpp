#pragma once

#include <rccfrg/core/random.hpp>
#include <rccfrg/data/database.hpp>

#include <functional>
#include <span>
#include <vector>

namespace rccfrg::ai {

// Решения врагов в бою (docs/architecture/08-ai.md). Логика боя (4.6) отдаёт ИИ представление
// боя только для чтения и исполняет решение — сам ИИ ничего не меняет.

// Боец глазами ИИ.
struct BattlerView {
    int hp = 0;
    int maxHp = 1;
    int mp = 0;
    int maxMp = 0;
    bool alive = true;
    std::vector<int> states;  // ID состояний
    double targetRate = 1.0;  // вес «быть целью» (особенность "target-rate")
};

// Что ещё нужно для условий действий.
struct AiContext {
    int turn = 1;                       // номер хода боя (раунда), с 1
    int partyLevel = 1;                 // наибольший уровень в партии
    std::function<bool(int)> switchOn;  // переключатель включён; пусто — все выключены
};

struct EnemyDecision {
    int skill = 0;   // ID навыка (0 — врагу нечего делать)
    int target = -1; // индекс цели в стороне, на которую действует навык; -1 — без выбора цели
};

// Выполнено ли условие действия для врага self (индекс среди allies).
[[nodiscard]] bool conditionMet(const data::EnemyActionCondition& condition, const BattlerView& self,
                                const AiContext& context);

// Действие врага: навык выбирается случайно по весам среди действий с выполненными условиями, на
// которые хватает MP (нет ни одного — навык атаки из system.json). Цель-противник — по "target"
// действия: случайный живой с весом "target-rate" или слабейший (меньшая доля HP); цель-союзник
// для лечения — самый раненый живой.
[[nodiscard]] EnemyDecision chooseEnemyAction(const data::EnemyDef& enemy, const data::Database& database,
                                              std::span<const BattlerView> allies, std::size_t self,
                                              std::span<const BattlerView> opponents, const AiContext& context,
                                              core::Random& random);

// Решение бойца партии в автобое (решение 3 M4c).
struct ActorDecision {
    int skill = 0;   // ID навыка (0 — нечего делать)
    int target = -1; // индекс цели в стороне навыка; -1 — без выбора цели
};

// Автобой: usableSkills — навыки бойца, которые можно применить сейчас (хватает MP, разрешены
// состояниями), навык атаки — первым или среди них. По порядку:
// 0) союзник «Без сил» и есть навык на союзника, снимающий "battle.knockoutState", — поднять его;
// 1) союзник ранен (HP не больше 40 %) и есть лечение HP — лечит самого раненого (или всех);
// 2) навык, накладывающий состояние без урона, — с шансом 30 % на цель, у которой этого состояния
//    ещё нет (усиление — своим, сон и яд — врагам, если живых врагов двое и больше);
// 3) атакующий навык с ценой MP, пока MP не меньше половины, — с шансом 50 % (на всех — если врагов
//    двое и больше);
// 4) иначе — атака (навык "battle.attackSkill") по слабейшему врагу.
[[nodiscard]] ActorDecision chooseActorAction(std::span<const int> usableSkills, const data::Database& database,
                                              std::span<const BattlerView> allies, std::size_t self,
                                              std::span<const BattlerView> opponents, core::Random& random);

} // namespace rccfrg::ai
