#include <rccfrg/ai/battle_ai.hpp>

#include <doctest/doctest.h>

#include <array>
#include <map>

using namespace rccfrg;

namespace {

data::Database database() {
    data::Database db;
    db.skills.resize(3);
    db.skills[0].id = 1; // атака
    db.skills[1].id = 2; // дорогой навык
    db.skills[1].mpCost = 10;
    db.skills[2].id = 3; // лечение союзника
    db.skills[2].scope = data::SkillScope::Ally;
    db.skills[2].damage.type = data::DamageType::HpRecover;
    db.system.battle.attackSkill = 1;
    return db;
}

data::EnemyAction action(int skill, int weight) {
    data::EnemyAction result;
    result.skill = skill;
    result.weight = weight;
    return result;
}

const ai::AiContext kContext{};

} // namespace

TEST_CASE("ИИ врага: навык по весам, цель — живой противник") {
    const data::Database db = database();
    data::EnemyDef enemy;
    enemy.actions = {action(1, 3), action(2, 1)};
    const std::array<ai::BattlerView, 1> allies{{{30, 30, 10, 10, true, {}, 1.0}}};
    const std::array<ai::BattlerView, 3> party{{{0, 50, 0, 0, false, {}, 1.0}, {20, 50, 0, 0, true, {}, 1.0}, {40, 50, 0, 0, true, {}, 1.0}}};
    core::Random random(7);
    std::map<int, int> skills;
    for (int i = 0; i < 400; ++i) {
        const ai::EnemyDecision decision = ai::chooseEnemyAction(enemy, db, allies, 0, party, kContext, random);
        ++skills[decision.skill];
        CHECK(decision.target != 0); // выбывший — не цель
        CHECK(decision.target >= 1);
    }
    CHECK(skills[1] > skills[2] * 2); // вес 3 против 1
    CHECK(skills[2] > 50);

    // MP не хватает — только дешёвые; ни одного — навык атаки.
    const std::array<ai::BattlerView, 1> drained{{{30, 30, 0, 10, true, {}, 1.0}}};
    enemy.actions = {action(2, 5)};
    CHECK(ai::chooseEnemyAction(enemy, db, drained, 0, party, kContext, random).skill == 1);
    enemy.actions.clear();
    CHECK(ai::chooseEnemyAction(enemy, db, drained, 0, party, kContext, random).skill == 1);
}

TEST_CASE("ИИ врага: лечение — самому раненому союзнику") {
    const data::Database db = database();
    data::EnemyDef enemy;
    enemy.actions = {action(3, 1)};
    const std::array<ai::BattlerView, 3> allies{{{30, 30, 0, 0, true, {}, 1.0}, {5, 40, 0, 0, true, {}, 1.0}, {0, 40, 0, 0, false, {}, 1.0}}};
    const std::array<ai::BattlerView, 1> party{{{10, 10, 0, 0, true, {}, 1.0}}};
    core::Random random(1);
    const ai::EnemyDecision decision = ai::chooseEnemyAction(enemy, db, allies, 0, party, kContext, random);
    CHECK(decision.skill == 3);
    CHECK(decision.target == 1);
}

TEST_CASE("ИИ врага: условия действий, слабейшая цель, вес «быть целью»") {
    data::Database db = database();
    data::EnemyDef enemy;
    data::EnemyAction late = action(2, 100);
    late.condition.turn = data::TurnCondition{2, 3}; // ходы 2, 5, 8…
    data::EnemyAction desperate = action(3, 100);
    desperate.condition.hpMax = 50;
    enemy.actions = {action(1, 1), late, desperate};
    const std::array<ai::BattlerView, 3> party{{{50, 50, 0, 0, true, {}, 1.0}, {10, 50, 0, 0, true, {}, 1.0},
                                                {40, 50, 0, 0, true, {}, 4.0}}};
    core::Random random(3);
    ai::AiContext context;
    std::map<int, int> skills;
    const std::array<ai::BattlerView, 1> healthy{{{30, 30, 20, 20, true, {}, 1.0}}};
    for (int i = 0; i < 50; ++i) {
        context.turn = 1; // ход 1: «поздний» навык и «отчаянный» недоступны
        ++skills[ai::chooseEnemyAction(enemy, db, healthy, 0, party, context, random).skill];
    }
    CHECK(skills[1] == 50);
    context.turn = 5;
    CHECK(ai::chooseEnemyAction(enemy, db, healthy, 0, party, context, random).skill == 2);
    // HP 40 % — «отчаянное» лечение доступно (вес 100 против 1).
    const std::array<ai::BattlerView, 1> hurt{{{12, 30, 20, 20, true, {}, 1.0}}};
    context.turn = 1;
    CHECK(ai::chooseEnemyAction(enemy, db, hurt, 0, party, context, random).skill == 3);

    // Слабейшая цель — с наименьшей долей HP.
    data::EnemyAction weakest = action(1, 1);
    weakest.targeting = data::EnemyTargeting::Weakest;
    enemy.actions = {weakest};
    CHECK(ai::chooseEnemyAction(enemy, db, healthy, 0, party, context, random).target == 1);

    // Вес «быть целью» ×4 у третьего — его выбирают чаще остальных.
    enemy.actions = {action(1, 1)};
    std::map<int, int> targets;
    for (int i = 0; i < 600; ++i) {
        ++targets[ai::chooseEnemyAction(enemy, db, healthy, 0, party, context, random).target];
    }
    CHECK(targets[2] > targets[0] * 2);
    CHECK(targets[2] > targets[1] * 2);

    // Условия: состояние, уровень партии, переключатель.
    data::EnemyActionCondition condition;
    condition.state = 7;
    ai::BattlerView self{30, 30, 0, 0, true, {7}, 1.0};
    CHECK(ai::conditionMet(condition, self, context));
    self.states.clear();
    CHECK_FALSE(ai::conditionMet(condition, self, context));
    condition = {};
    condition.partyLevel = 5;
    CHECK_FALSE(ai::conditionMet(condition, self, context));
    context.partyLevel = 5;
    CHECK(ai::conditionMet(condition, self, context));
    condition = {};
    condition.switchId = 4;
    CHECK_FALSE(ai::conditionMet(condition, self, context));
    context.switchOn = [](int id) { return id == 4; };
    CHECK(ai::conditionMet(condition, self, context));
}
