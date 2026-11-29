#include <rccfrg/ai/battle_ai.hpp>

#include <algorithm>
#include <cmath>
#include <vector>

namespace rccfrg::ai {

namespace {

int percentOf(int value, int maximum) {
    return maximum > 0 ? value * 100 / maximum : 0;
}

// Случайный живой с весом "target-rate"; -1 — живых нет.
int weightedAlive(std::span<const BattlerView> side, core::Random& random) {
    // Веса — в сотых долях, чтобы обойтись целыми числами (повторяемо на всех платформах).
    std::vector<int> weights;
    int total = 0;
    for (const BattlerView& battler : side) {
        const int weight = battler.alive ? std::max(1, static_cast<int>(std::lround(battler.targetRate * 100.0))) : 0;
        weights.push_back(weight);
        total += weight;
    }
    if (total <= 0) {
        return -1;
    }
    int roll = random.range(1, total);
    for (std::size_t i = 0; i < weights.size(); ++i) {
        roll -= weights[i];
        if (weights[i] > 0 && roll <= 0) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

// Живой с наименьшей долей HP; -1 — живых нет.
int mostWounded(std::span<const BattlerView> side) {
    int best = -1;
    double bestRatio = 2.0;
    for (std::size_t i = 0; i < side.size(); ++i) {
        if (!side[i].alive) {
            continue;
        }
        const double ratio = static_cast<double>(side[i].hp) / static_cast<double>(side[i].maxHp > 0 ? side[i].maxHp : 1);
        if (ratio < bestRatio) {
            bestRatio = ratio;
            best = static_cast<int>(i);
        }
    }
    return best;
}

} // namespace

bool conditionMet(const data::EnemyActionCondition& condition, const BattlerView& self, const AiContext& context) {
    if (condition.turn && !condition.turn->matches(context.turn)) {
        return false;
    }
    const int hp = percentOf(self.hp, self.maxHp);
    if (hp < condition.hpMin || hp > condition.hpMax) {
        return false;
    }
    if (condition.mpMin > 0 || condition.mpMax < 100) {
        const int mp = percentOf(self.mp, self.maxMp);
        if (mp < condition.mpMin || mp > condition.mpMax) {
            return false;
        }
    }
    if (condition.state != 0 && std::find(self.states.begin(), self.states.end(), condition.state) == self.states.end()) {
        return false;
    }
    if (condition.partyLevel > 0 && context.partyLevel < condition.partyLevel) {
        return false;
    }
    if (condition.switchId != 0 && !(context.switchOn && context.switchOn(condition.switchId))) {
        return false;
    }
    return true;
}

EnemyDecision chooseEnemyAction(const data::EnemyDef& enemy, const data::Database& database,
                                std::span<const BattlerView> allies, std::size_t self,
                                std::span<const BattlerView> opponents, const AiContext& context,
                                core::Random& random) {
    const BattlerView me = self < allies.size() ? allies[self] : BattlerView{};
    // Действия с выполненными условиями, на которые хватает MP, и сумма весов.
    std::vector<const data::EnemyAction*> usable;
    int total = 0;
    for (const data::EnemyAction& action : enemy.actions) {
        const data::SkillDef* skill = database.skill(action.skill);
        if (skill != nullptr && skill->mpCost <= me.mp && conditionMet(action.condition, me, context)) {
            usable.push_back(&action);
            total += action.weight;
        }
    }
    EnemyDecision decision;
    decision.skill = database.system.battle.attackSkill;
    data::EnemyTargeting targeting = data::EnemyTargeting::Random;
    if (!usable.empty()) {
        int roll = random.range(1, total);
        for (const data::EnemyAction* action : usable) {
            roll -= action->weight;
            if (roll <= 0) {
                decision.skill = action->skill;
                targeting = action->targeting;
                break;
            }
        }
    }
    const data::SkillDef* skill = database.skill(decision.skill);
    if (skill == nullptr) {
        decision.skill = 0;
        return decision;
    }
    if (skill->scope == data::SkillScope::Enemy) {
        decision.target = targeting == data::EnemyTargeting::Weakest ? mostWounded(opponents)
                                                                      : weightedAlive(opponents, random);
    } else if (skill->scope == data::SkillScope::Ally) {
        const bool recover = skill->damage.type == data::DamageType::HpRecover;
        decision.target = recover ? mostWounded(allies) : weightedAlive(allies, random);
    }
    return decision;
}

} // namespace rccfrg::ai
