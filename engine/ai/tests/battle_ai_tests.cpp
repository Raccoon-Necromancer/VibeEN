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

} // namespace

TEST_CASE("ИИ врага: навык по весам, цель — живой противник") {
    const data::Database db = database();
    data::EnemyDef enemy;
    enemy.actions = {{1, 3}, {2, 1}};
    const std::array<ai::BattlerView, 1> allies{{{30, 30, 10, 10, true}}};
    const std::array<ai::BattlerView, 3> party{{{0, 50, 0, 0, false}, {20, 50, 0, 0, true}, {40, 50, 0, 0, true}}};
    core::Random random(7);
    std::map<int, int> skills;
    for (int i = 0; i < 400; ++i) {
        const ai::EnemyDecision decision = ai::chooseEnemyAction(enemy, db, allies, 0, party, random);
        ++skills[decision.skill];
        CHECK(decision.target != 0); // выбывший — не цель
        CHECK(decision.target >= 1);
    }
    CHECK(skills[1] > skills[2] * 2); // вес 3 против 1
    CHECK(skills[2] > 50);

    // MP не хватает — только дешёвые; ни одного — навык атаки.
    const std::array<ai::BattlerView, 1> drained{{{30, 30, 0, 10, true}}};
    enemy.actions = {{2, 5}};
    CHECK(ai::chooseEnemyAction(enemy, db, drained, 0, party, random).skill == 1);
    enemy.actions.clear();
    CHECK(ai::chooseEnemyAction(enemy, db, drained, 0, party, random).skill == 1);
}

TEST_CASE("ИИ врага: лечение — самому раненому союзнику") {
    const data::Database db = database();
    data::EnemyDef enemy;
    enemy.actions = {{3, 1}};
    const std::array<ai::BattlerView, 3> allies{{{30, 30, 0, 0, true}, {5, 40, 0, 0, true}, {0, 40, 0, 0, false}}};
    const std::array<ai::BattlerView, 1> party{{{10, 10, 0, 0, true}}};
    core::Random random(1);
    const ai::EnemyDecision decision = ai::chooseEnemyAction(enemy, db, allies, 0, party, random);
    CHECK(decision.skill == 3);
    CHECK(decision.target == 1);
}
