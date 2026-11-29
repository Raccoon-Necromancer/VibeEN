#include <rccfrg/ai/battle_ai.hpp>

#include <vector>

namespace rccfrg::ai {

namespace {

// Случайный живой; -1 — живых нет.
int randomAlive(std::span<const BattlerView> side, core::Random& random) {
    std::vector<int> alive;
    for (std::size_t i = 0; i < side.size(); ++i) {
        if (side[i].alive) {
            alive.push_back(static_cast<int>(i));
        }
    }
    if (alive.empty()) {
        return -1;
    }
    return alive[static_cast<std::size_t>(random.range(0, static_cast<int>(alive.size()) - 1))];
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

EnemyDecision chooseEnemyAction(const data::EnemyDef& enemy, const data::Database& database,
                                std::span<const BattlerView> allies, std::size_t self,
                                std::span<const BattlerView> opponents, core::Random& random) {
    const int mp = self < allies.size() ? allies[self].mp : 0;
    // Навыки, на которые хватает MP, и сумма весов.
    std::vector<const data::EnemyAction*> usable;
    int total = 0;
    for (const data::EnemyAction& action : enemy.actions) {
        const data::SkillDef* skill = database.skill(action.skill);
        if (skill != nullptr && skill->mpCost <= mp) {
            usable.push_back(&action);
            total += action.weight;
        }
    }
    EnemyDecision decision;
    decision.skill = database.system.battle.attackSkill;
    if (!usable.empty()) {
        int roll = random.range(1, total);
        for (const data::EnemyAction* action : usable) {
            roll -= action->weight;
            if (roll <= 0) {
                decision.skill = action->skill;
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
        decision.target = randomAlive(opponents, random);
    } else if (skill->scope == data::SkillScope::Ally) {
        const bool recover = skill->damage.type == data::DamageType::HpRecover;
        decision.target = recover ? mostWounded(allies) : randomAlive(allies, random);
    }
    return decision;
}

} // namespace rccfrg::ai
