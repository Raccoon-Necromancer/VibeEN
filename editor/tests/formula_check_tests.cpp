// Формы боя (M6a): навыки, состояния и враги правятся формами; проверка формулы урона считает как бой
// движка; шансы действий врага — как выбирает ИИ.

#include <rccfrg/editor/database_documents.hpp>
#include <rccfrg/editor/formula_check.hpp>

#include <rccfrg/gameplay/battle/battle.hpp>
#include <rccfrg/gameplay/game_data.hpp>
#include <rccfrg/gameplay/party.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <filesystem>

using namespace rccfrg;
using namespace rccfrg::editor;

namespace {

const data::Database& demoDatabase() {
    static const data::Database database = [] {
        const std::filesystem::path root = RCCFRG_DEMO_DIR;
        data::LoadResult<gameplay::GameData> game = gameplay::loadGameData((root / "game.rccfrg").string());
        REQUIRE_MESSAGE(game.ok(), game.error);
        return game.value->database;
    }();
    return database;
}

bool hasField(DbSection section, std::string_view key, DbFieldKind kind) {
    const auto fields = sectionDesc(section).fields;
    return std::any_of(fields.begin(), fields.end(), [&](const DbField& f) { return f.key == key && f.kind == kind; });
}

} // namespace

TEST_CASE("навыки, состояния, враги — формы по описаниям полей; новая запись проходит разбор") {
    for (const DbSection section : {DbSection::Skills, DbSection::States, DbSection::Enemies}) {
        const DbSectionDesc& desc = sectionDesc(section);
        CAPTURE(desc.id);
        CHECK(desc.hasForm());
        // Каждое поле формы — ключ из порядка ключей записи.
        for (const DbField& field : desc.fields) {
            CHECK(std::find(desc.keyOrder.begin(), desc.keyOrder.end(), field.key) != desc.keyOrder.end());
        }
        JsonDocument document = newSectionDocument(section);
        appendRecord(document, section, newRecord(section, 1, recordDefaults(demoDatabase(), "Новая запись")));
        const std::string error = checkSection(section, document, sectionPath(section), &demoDatabase());
        CHECK_MESSAGE(error.empty(), error);
    }
    CHECK(hasField(DbSection::Skills, "damage", DbFieldKind::Damage));
    CHECK(hasField(DbSection::Skills, "animation", DbFieldKind::SkillAnimation));
    CHECK(hasField(DbSection::States, "turns", DbFieldKind::StateTurns));
    CHECK(hasField(DbSection::States, "slip", DbFieldKind::Slip));
    CHECK(hasField(DbSection::States, "messages", DbFieldKind::Object));
    CHECK(hasField(DbSection::Enemies, "image", DbFieldKind::EnemyImage));
    CHECK(hasField(DbSection::Enemies, "params", DbFieldKind::EnemyParams));
    CHECK(hasField(DbSection::Enemies, "drops", DbFieldKind::Drops));
    CHECK(hasField(DbSection::Enemies, "actions", DbFieldKind::EnemyActions));
    // Группы и анимации — формы в M6b.
    CHECK_FALSE(sectionDesc(DbSection::Troops).hasForm());
    CHECK_FALSE(sectionDesc(DbSection::Animations).hasForm());
}

TEST_CASE("бойцы проекта: Енот на 5-м уровне — как в тестовом бою, слайм — параметры врага") {
    const data::Database& db = demoDatabase();
    const std::optional<Fighter> hero = actorFighter(db, 1, 5);
    REQUIRE(hero.has_value());
    CHECK(hero->level == 5);
    CHECK(hero->name == "str:actor.hero");
    // Параметры — те же, что у персонажа в партии (класс на 5-м уровне + снаряжение).
    gameplay::GameState state;
    gameplay::Party rules(state, db);
    REQUIRE(rules.add(1, true));
    rules.changeLevel(1, 4);
    CHECK(hero->params == rules.params(*state.actor(1)));
    CHECK(hero->hp == hero->params[0]);

    const std::optional<Fighter> slime = enemyFighter(db, 1);
    REQUIRE(slime.has_value());
    CHECK(slime->params[0] == 36);
    CHECK(slime->params[3] == 6);
    CHECK_FALSE(actorFighter(db, 999, 1).has_value());
    CHECK_FALSE(enemyFighter(db, 999).has_value());
}

TEST_CASE("расчёт «Атаки» Енота по слайму совпадает с боем движка") {
    const data::Database& db = demoDatabase();
    const data::SkillDef* attack = db.skill(db.system.battle.attackSkill);
    REQUIRE(attack != nullptr);
    const Fighter hero = *actorFighter(db, 1, 5);
    const Fighter slime = *enemyFighter(db, 1);
    script::ExpressionEngine engine(formulaKeys(db));
    const DamageEstimate estimate = estimateDamage(engine, db, attack->damage, hero, slime);
    REQUIRE_MESSAGE(estimate.ok(), estimate.error.message);
    // user.atk * 4 - target.def * 2
    const double expected = hero.params[2] * 4.0 - slime.params[3] * 2.0;
    CHECK(estimate.formula == doctest::Approx(expected));
    CHECK(estimate.elementRate == doctest::Approx(1.0));
    CHECK(estimate.min < estimate.base);
    CHECK(estimate.max > estimate.base);
    CHECK(estimate.critical);
    CHECK(estimate.criticalChance == db.system.battle.criticalRate);
    CHECK(estimate.criticalMin > estimate.max);

    // Бой движка: Енот 5-го уровня бьёт слаймов — каждый удар в диапазоне (обычный или крит).
    int hits = 0;
    for (std::uint32_t seed = 1; seed <= 12; ++seed) {
        gameplay::GameState state;
        gameplay::Party rules(state, db);
        rules.setupNewGame();
        for (const int id : std::vector<int>(state.party())) {
            rules.remove(id);
        }
        REQUIRE(rules.add(1, true));
        rules.changeLevel(1, 4);
        rules.recoverAll(1);
        gameplay::battle::BattleManager battle(state, db, &engine, {1, true, true, seed});
        battle.start();
        for (int step = 0; step < 400 && !battle.finished(); ++step) {
            if (battle.phase() == gameplay::battle::BattleManager::Phase::Input) {
                const auto targets = battle.targets(*battle.current(), true);
                REQUIRE_FALSE(targets.empty());
                REQUIRE(battle.act(gameplay::battle::makeAction(gameplay::battle::ActionKind::Attack, 0, targets.front())));
            } else {
                battle.step();
            }
            for (const gameplay::battle::Event& event : battle.takeEvents()) {
                if (event.kind != gameplay::battle::EventKind::Damage || !event.subject || !event.target ||
                    event.subject->side != gameplay::battle::Side::Party) {
                    continue;
                }
                CAPTURE(event.value);
                const bool normal = event.value >= estimate.min && event.value <= estimate.max;
                const bool critical = event.value >= estimate.criticalMin && event.value <= estimate.criticalMax;
                CHECK((event.critical ? critical : normal));
                ++hits;
            }
        }
    }
    CHECK(hits > 0);
}

TEST_CASE("стихия цели: «Шипы» по жуку-вонючке — урон природой ×2") {
    const data::Database& db = demoDatabase();
    const data::SkillDef* thorns = db.skill(8);
    REQUIRE(thorns != nullptr);
    REQUIRE(thorns->damage.element == "nature");
    script::ExpressionEngine engine(formulaKeys(db));
    const DamageEstimate beetle = estimateDamage(engine, db, thorns->damage, *actorFighter(db, 2, 3), *enemyFighter(db, 3));
    REQUIRE(beetle.ok());
    CHECK(beetle.elementRate == doctest::Approx(2.0));
    CHECK(beetle.base == static_cast<int>(std::lround(beetle.formula * 2.0)));
    CHECK_FALSE(beetle.critical);
    // Лечение — без крита, разброс тот же.
    const data::SkillDef* song = db.skill(3);
    REQUIRE(song != nullptr);
    const Fighter kit = *actorFighter(db, 2, 3);
    const DamageEstimate heal = estimateDamage(engine, db, song->damage, kit, kit);
    REQUIRE(heal.ok());
    CHECK(heal.recover);
    CHECK_FALSE(heal.critical);
}

TEST_CASE("ошибка формулы — с местом; имена не из таблицы") {
    const data::Database& db = demoDatabase();
    script::ExpressionEngine engine(formulaKeys(db));
    data::SkillDamage damage;
    damage.type = data::DamageType::HpDamage;
    damage.formula = "user.atk * 4 -* target.def";
    const Fighter hero = *actorFighter(db, 1, 1);
    const DamageEstimate broken = estimateDamage(engine, db, damage, hero, hero);
    CHECK_FALSE(broken.ok());
    REQUIRE(broken.error.offset.has_value());
    CHECK(damage.formula.substr(*broken.error.offset, 1) == "*");

    CHECK(unknownFormulaNames("user.atk * 4 - target.def * 2", db.system.battle.params).empty());
    CHECK(unknownFormulaNames("user.power + target.atk + user.power // user.nope", db.system.battle.params) ==
          std::vector<std::string>{"user.power"});
    CHECK(unknownFormulaNames("Math.max(user.atk, 'target.x') + target.lck", db.system.battle.params) ==
          std::vector<std::string>{"target.lck"});
}

TEST_CASE("шансы действий вороны: вес / сумма весов доступных, условия по положению боя") {
    const data::Database& db = demoDatabase();
    const data::EnemyDef* crow = db.enemy(2);
    REQUIRE(crow != nullptr);
    REQUIRE(crow->actions.size() == 3);
    // Ход 1, HP 100 %: «Карканье» (HP ≤ 60 %) и «Оглушающий клевок» (ход 2 + 3n) недоступны.
    ActionChances chances = enemyActionChances(*crow, db, {});
    CHECK(chances.actions[0].chance == doctest::Approx(1.0));
    CHECK_FALSE(chances.actions[1].conditionMet);
    CHECK_FALSE(chances.actions[2].conditionMet);
    CHECK_FALSE(chances.fallbackAttack);
    // HP 50 %, ход 2: все три — 5, 4, 6 из 15.
    chances = enemyActionChances(*crow, db, {2, 50, 100, true});
    CHECK(chances.actions[0].chance == doctest::Approx(5.0 / 15.0));
    CHECK(chances.actions[1].chance == doctest::Approx(4.0 / 15.0));
    CHECK(chances.actions[2].chance == doctest::Approx(6.0 / 15.0));
    // Без MP «Карканье» (6 MP) недоступно.
    chances = enemyActionChances(*crow, db, {2, 50, 0, true});
    CHECK_FALSE(chances.actions[1].enoughMp);
    CHECK(chances.actions[1].chance == doctest::Approx(0.0));
    CHECK(chances.actions[0].chance == doctest::Approx(5.0 / 11.0));

    // Рабочая копия записи формы разбирается движком; условие «HP ≤ 50 %» меняет доступность.
    std::string error;
    JsonDocument record = JsonDocument::parse(R"({ "id": 2, "name": "Ворона", "params": { "maxHp": 100, "maxMp": 30,
        "attack": 1, "defense": 1, "magicAttack": 1, "magicDefense": 1, "agility": 1, "luck": 1 },
        "actions": [ { "skill": 5, "weight": 5 }, { "skill": 6, "weight": 4, "condition": { "hp": { "max": 50 } } } ] })");
    std::optional<data::EnemyDef> parsed = parseEnemyRecord(record, &db, error);
    REQUIRE_MESSAGE(parsed.has_value(), error);
    CHECK_FALSE(enemyActionChances(*parsed, db, {1, 55, 100, true}).actions[1].conditionMet);
    CHECK(enemyActionChances(*parsed, db, {1, 50, 100, true}).actions[1].chance == doctest::Approx(4.0 / 9.0));
    record["actions"][0]["weight"] = 0;
    CHECK_FALSE(parseEnemyRecord(record, &db, error).has_value());
    CHECK(error.find("weight") != std::string::npos);
}
