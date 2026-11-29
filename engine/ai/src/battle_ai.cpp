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

namespace {

bool hasState(const BattlerView& battler, int state) {
    return std::find(battler.states.begin(), battler.states.end(), state) != battler.states.end();
}

int aliveCount(std::span<const BattlerView> side) {
    return static_cast<int>(std::count_if(side.begin(), side.end(), [](const BattlerView& b) { return b.alive; }));
}

// Первый живой без хотя бы одного из состояний навыка; -1 — у всех уже есть.
int lacksStates(std::span<const BattlerView> side, const std::vector<int>& states) {
    for (std::size_t i = 0; i < side.size(); ++i) {
        if (!side[i].alive) {
            continue;
        }
        for (const int state : states) {
            if (!hasState(side[i], state)) {
                return static_cast<int>(i);
            }
        }
    }
    return -1;
}

} // namespace

ActorDecision chooseActorAction(std::span<const int> usableSkills, const data::Database& database,
                                std::span<const BattlerView> allies, std::size_t self,
                                std::span<const BattlerView> opponents, core::Random& random) {
    const BattlerView me = self < allies.size() ? allies[self] : BattlerView{};
    const int attack = database.system.battle.attackSkill;
    const int enemiesAlive = aliveCount(opponents);
    const auto decide = [](int skill, int target) {
        ActorDecision decision;
        decision.skill = skill;
        decision.target = target;
        return decision;
    };

    // 0) Поднять выбывшего союзника.
    if (const int knockout = database.system.battle.knockoutState; knockout != 0) {
        for (std::size_t i = 0; i < allies.size(); ++i) {
            if (allies[i].alive) {
                continue;
            }
            for (const int id : usableSkills) {
                const data::SkillDef* skill = database.skill(id);
                const bool revive = skill != nullptr && skill->scope == data::SkillScope::Ally &&
                                    std::any_of(skill->effects.begin(), skill->effects.end(), [&](const data::ItemEffect& e) {
                                        return e.type == data::EffectType::RemoveState && e.state == knockout;
                                    });
                if (revive) {
                    return decide(id, static_cast<int>(i));
                }
            }
        }
    }

    // 1) Лечение раненого союзника.
    const int wounded = mostWounded(allies);
    if (wounded >= 0 && percentOf(allies[static_cast<std::size_t>(wounded)].hp,
                                  allies[static_cast<std::size_t>(wounded)].maxHp) <= 40) {
        for (const int id : usableSkills) {
            const data::SkillDef* skill = database.skill(id);
            if (skill == nullptr || skill->damage.type != data::DamageType::HpRecover) {
                continue;
            }
            if (skill->scope == data::SkillScope::Ally) {
                return decide(id, wounded);
            }
            if (skill->scope == data::SkillScope::AllAllies ||
                (skill->scope == data::SkillScope::User && static_cast<std::size_t>(wounded) == self)) {
                return decide(id, -1);
            }
        }
    }

    // 2) Состояния без урона: усиления — своим, ослабления — врагам (если их двое и больше).
    for (const int id : usableSkills) {
        const data::SkillDef* skill = database.skill(id);
        if (skill == nullptr || id == attack || skill->damage.type != data::DamageType::None) {
            continue;
        }
        std::vector<int> states;
        for (const data::ItemEffect& effect : skill->effects) {
            if (effect.type == data::EffectType::AddState) {
                states.push_back(effect.state);
            }
        }
        if (states.empty()) {
            continue;
        }
        const bool opponentsSide = skill->targetsOpponents();
        if (opponentsSide && enemiesAlive < 2) {
            continue;
        }
        int target = -1;
        if (skill->scope == data::SkillScope::User) {
            target = lacksStates(std::span<const BattlerView>(&me, 1), states) == 0 ? 0 : -1;
        } else {
            target = lacksStates(opponentsSide ? opponents : allies, states);
        }
        if (target < 0 || !random.chance(30)) {
            continue;
        }
        return decide(id, skill->needsTarget() ? target : -1);
    }

    // 3) Атакующий навык с ценой MP, пока MP хватает с запасом.
    if (me.maxMp > 0 && me.mp * 2 >= me.maxMp) {
        for (const int id : usableSkills) {
            const data::SkillDef* skill = database.skill(id);
            if (skill == nullptr || id == attack || skill->mpCost <= 0 || !skill->targetsOpponents() ||
                skill->damage.type != data::DamageType::HpDamage) {
                continue;
            }
            if (skill->scope == data::SkillScope::AllEnemies && enemiesAlive < 2) {
                continue;
            }
            if (!random.chance(50)) {
                continue;
            }
            return decide(id, skill->scope == data::SkillScope::Enemy ? mostWounded(opponents) : -1);
        }
    }

    // 4) Атака по слабейшему.
    const int target = mostWounded(opponents);
    return decide(target >= 0 ? attack : 0, target);
}

} // namespace rccfrg::ai
