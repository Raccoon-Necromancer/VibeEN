#include <rccfrg/data/database.hpp>

#include <doctest/doctest.h>

#include <span>
#include <string>
#include <string_view>

using namespace rccfrg::data;

namespace {

std::span<const std::uint8_t> bytes(std::string_view text) {
    return {reinterpret_cast<const std::uint8_t*>(text.data()), text.size()};
}

bool contains(const std::string& text, std::string_view part) {
    return text.find(part) != std::string::npos;
}

constexpr std::string_view kClasses = R"({ "format": "rccfrg.classes", "version": 1, "classes": [
  { "id": 1, "name": "str:class.wanderer", "exp": { "base": 30, "growth": 20 },
    "params": { "maxHp": { "base": 120, "growth": 18.5 }, "maxMp": { "base": 20, "growth": 4 },
                "attack": { "base": 12, "growth": 2 }, "defense": { "base": 10, "growth": 1.5 },
                "magicAttack": { "base": 8 }, "magicDefense": { "base": 8, "growth": 1 },
                "agility": { "base": 11, "growth": 1 }, "luck": { "base": 10 } } } ] })";

constexpr std::string_view kActors = R"({ "format": "rccfrg.actors", "version": 1, "actors": [
  { "id": 1, "name": "str:actor.hero", "class": 1, "sheet": "hero", "equipment": { "weapon": 1 } },
  { "id": 2, "name": "str:actor.kit", "class": 1, "level": 3, "maxLevel": 20 } ] })";

constexpr std::string_view kItems = R"({ "format": "rccfrg.items", "version": 1, "items": [
  { "id": 1, "name": "str:item.carrot", "description": "str:item.carrot.desc", "icon": 4, "price": 20,
    "effects": [ { "type": "recover-hp", "value": 50 }, { "type": "recover-mp", "percent": 10 } ] },
  { "id": 2, "name": "str:item.bell", "consumable": false, "occasion": "menu", "scope": "none",
    "effects": [ { "type": "common-event", "id": 2 } ] } ] })";

constexpr std::string_view kEquipment = R"({ "format": "rccfrg.equipment", "version": 1, "equipment": [
  { "id": 1, "name": "str:equip.wooden_sword", "price": 40, "slot": "weapon",
    "params": { "attack": 4, "agility": -1 }, "classes": [1] },
  { "id": 2, "name": "str:equip.cap", "slot": "head", "params": { "defense": 1 } } ] })";

constexpr std::string_view kSystem = R"({ "format": "rccfrg.system", "version": 1,
  "party": [1], "gold": 15, "currency": "str:term.currency",
  "equipSlots": [ { "id": "weapon", "name": "str:slot.weapon" }, { "id": "head", "name": "str:slot.head" } ],
  "sounds": { "buy": "assets/audio/sounds/buy.ogg" }, "icons": { "image": "assets/system/icons.png", "size": 48 } })";

Database demoDatabase() {
    Database db;
    auto classes = parseClasses(bytes(kClasses), "classes.json");
    auto actors = parseActors(bytes(kActors), "actors.json");
    auto items = parseItems(bytes(kItems), "items.json");
    auto equipment = parseEquipment(bytes(kEquipment), "equipment.json");
    auto system = parseSystem(bytes(kSystem), "system.json");
    REQUIRE_MESSAGE(classes.ok(), classes.error);
    REQUIRE_MESSAGE(actors.ok(), actors.error);
    REQUIRE_MESSAGE(items.ok(), items.error);
    REQUIRE_MESSAGE(equipment.ok(), equipment.error);
    REQUIRE_MESSAGE(system.ok(), system.error);
    db.classes = *classes.value;
    db.actors = *actors.value;
    db.items = *items.value;
    db.equipment = *equipment.value;
    db.system = *system.value;
    return db;
}

} // namespace

TEST_CASE("Разделы базы данных разбираются") {
    const Database db = demoDatabase();
    CHECK(validateDatabase(db).empty());

    const ActorDef* kit = db.actor(2);
    REQUIRE(kit != nullptr);
    CHECK(kit->initialLevel == 3);
    CHECK(kit->maxLevel == 20);
    CHECK(kit->equipment.empty());
    CHECK(db.actor(1)->equipment.at("weapon") == 1);
    CHECK(db.actor(1)->maxLevel == kMaxLevel);
    CHECK(db.actor(3) == nullptr);

    const ItemDef* carrot = db.item(1);
    REQUIRE(carrot != nullptr);
    CHECK(carrot->consumable);
    CHECK(carrot->occasion == ItemOccasion::Always);
    CHECK(carrot->scope == ItemScope::Actor);
    REQUIRE(carrot->effects.size() == 2);
    CHECK(carrot->effects[0].type == EffectType::RecoverHp);
    CHECK(carrot->effects[0].value == 50);
    CHECK(carrot->effects[1].percent == 10);
    const ItemDef* bell = db.item(2);
    CHECK_FALSE(bell->consumable);
    CHECK(bell->occasion == ItemOccasion::Menu);
    CHECK(bell->scope == ItemScope::None);
    CHECK(bell->icon == -1);
    CHECK(bell->effects.at(0).commonEvent == 2);

    const EquipmentDef* sword = db.equipmentDef(1);
    CHECK(sword->params[static_cast<std::size_t>(Param::Attack)] == 4);
    CHECK(sword->params[static_cast<std::size_t>(Param::Agility)] == -1);
    CHECK(sword->allowedFor(1));
    CHECK_FALSE(sword->allowedFor(2));
    CHECK(db.equipmentDef(2)->allowedFor(7)); // без "classes" — для всех

    CHECK(db.system.party == std::vector<int>{1});
    CHECK(db.system.gold == 15);
    CHECK(db.system.currency == "str:term.currency");
    REQUIRE(db.system.equipSlots.size() == 2);
    CHECK(db.system.slot("head")->name == "str:slot.head");
    CHECK(db.system.sounds.buy == "assets/audio/sounds/buy.ogg");
    CHECK(db.system.sounds.error.empty());
    CHECK(db.system.icons.image == "assets/system/icons.png");
    CHECK(db.system.icons.size == 48);
}

TEST_CASE("Кривые параметров и опыта") {
    const Database db = demoDatabase();
    const ClassDef& wanderer = *db.classDef(1);
    CHECK(wanderer.param(Param::MaxHp, 1) == 120);
    CHECK(wanderer.param(Param::MaxHp, 2) == 139); // 138,5 округляется вверх
    CHECK(wanderer.param(Param::MaxHp, 11) == 305);
    CHECK(wanderer.param(Param::Luck, 50) == 10); // без роста
    CHECK(wanderer.param(Param::Defense, 3) == 13);

    // С 1-го на 2-й — 30, со 2-го на 3-й — 50, с 3-го на 4-й — 70.
    CHECK(wanderer.expForLevel(1) == 0);
    CHECK(wanderer.expForLevel(2) == 30);
    CHECK(wanderer.expForLevel(3) == 80);
    CHECK(wanderer.expForLevel(4) == 150);
    CHECK(wanderer.expForLevel(99) > wanderer.expForLevel(98));

    CHECK(paramKey(Param::MagicDefense) == "magicDefense");
    CHECK(paramByKey("agility") == Param::Agility);
    CHECK_FALSE(paramByKey("speed"));
}

TEST_CASE("Ошибки разбора называют поле") {
    SUBCASE("повтор ID") {
        const auto result = parseItems(bytes(R"({ "format": "rccfrg.items", "version": 1, "items": [
            { "id": 1, "name": "a" }, { "id": 1, "name": "b" } ] })"),
                                       "items.json");
        REQUIRE_FALSE(result.ok());
        CHECK(contains(result.error, "items.json: поле «items[1].id»: запись с ID 1 уже есть"));
    }
    SUBCASE("неполная кривая параметров") {
        const auto result = parseClasses(bytes(R"({ "format": "rccfrg.classes", "version": 1, "classes": [
            { "id": 1, "name": "c", "exp": { "base": 10 }, "params": { "maxHp": { "base": 1 } } } ] })"),
                                         "classes.json");
        REQUIRE_FALSE(result.ok());
        CHECK(contains(result.error, "classes[0].params.maxMp"));
    }
    SUBCASE("неизвестный параметр снаряжения") {
        const auto result = parseEquipment(bytes(R"({ "format": "rccfrg.equipment", "version": 1, "equipment": [
            { "id": 1, "name": "e", "slot": "weapon", "params": { "speed": 1 } } ] })"),
                                           "equipment.json");
        REQUIRE_FALSE(result.ok());
        CHECK(contains(result.error, "equipment[0].params.speed"));
    }
    SUBCASE("неизвестный эффект") {
        const auto result = parseItems(bytes(R"({ "format": "rccfrg.items", "version": 1, "items": [
            { "id": 1, "name": "a", "effects": [ { "type": "teleport" } ] } ] })"),
                                       "items.json");
        REQUIRE_FALSE(result.ok());
        CHECK(contains(result.error, "items[0].effects[0].type"));
    }
    SUBCASE("начальный уровень выше максимального") {
        const auto result = parseActors(bytes(R"({ "format": "rccfrg.actors", "version": 1, "actors": [
            { "id": 1, "name": "a", "class": 1, "level": 10, "maxLevel": 5 } ] })"),
                                        "actors.json");
        REQUIRE_FALSE(result.ok());
        CHECK(contains(result.error, "actors[0].level"));
    }
}

TEST_CASE("Проверка ссылок между разделами") {
    SUBCASE("класс персонажа") {
        Database db = demoDatabase();
        db.actors[1].classId = 5;
        CHECK(validateDatabase(db) == "actors.json: поле «actors[1].class»: класса 5 нет в classes.json");
    }
    SUBCASE("снаряжение не в своём слоте") {
        Database db = demoDatabase();
        db.actors[0].equipment = {{"head", 1}};
        CHECK(contains(validateDatabase(db), "actors[0].equipment.head»: снаряжение 1 надевается в слот \"weapon\""));
    }
    SUBCASE("снаряжения нет") {
        Database db = demoDatabase();
        db.actors[0].equipment = {{"weapon", 9}};
        CHECK(contains(validateDatabase(db), "снаряжения 9 нет в equipment.json"));
    }
    SUBCASE("снаряжение не для класса") {
        Database db = demoDatabase();
        ClassDef other = db.classes[0];
        other.id = 2;
        db.classes.push_back(other);
        db.actors[0].classId = 2;
        CHECK(contains(validateDatabase(db), "снаряжение 1 не для класса 2"));
    }
    SUBCASE("слот снаряжения не объявлен") {
        Database db = demoDatabase();
        db.system.equipSlots.pop_back();
        CHECK(contains(validateDatabase(db), "equipment.json: поле «equipment[1].slot»: слота \"head\" нет"));
    }
    SUBCASE("персонажа начальной партии нет") {
        Database db = demoDatabase();
        db.system.party = {1, 4};
        CHECK(validateDatabase(db) == "system.json: поле «party[1]»: персонажа 4 нет в actors.json");
    }
    SUBCASE("персонаж в партии дважды") {
        Database db = demoDatabase();
        db.system.party = {1, 1};
        CHECK(contains(validateDatabase(db), "персонаж 1 уже в партии"));
    }
}

TEST_CASE("Имена переменных и переключателей") {
    const auto names = parseNames(bytes(R"({ "format": "rccfrg.names", "version": 1,
        "variables": { "1": "garden_answer", "12": "gold_found" }, "switches": { "1": "clock" } })"),
                                  "names.json");
    REQUIRE_MESSAGE(names.ok(), names.error);
    CHECK(names.value->variableId("gold_found") == 12);
    CHECK(names.value->switchId("clock") == 1);
    CHECK_FALSE(names.value->variableId("clock"));
    CHECK(names.value->variables.at(1) == "garden_answer");

    const auto duplicate = parseNames(bytes(R"({ "format": "rccfrg.names", "version": 1,
        "variables": { "1": "a", "2": "a" } })"),
                                      "names.json");
    REQUIRE_FALSE(duplicate.ok());
    CHECK(contains(duplicate.error, "«variables.2»: имя \"a\" уже занято номером 1"));

    const auto badName = parseNames(bytes(R"({ "format": "rccfrg.names", "version": 1,
        "switches": { "3": "2fast" } })"),
                                    "names.json");
    REQUIRE_FALSE(badName.ok());
    CHECK(contains(badName.error, "switches.3"));

    const auto badId = parseNames(bytes(R"({ "format": "rccfrg.names", "version": 1,
        "variables": { "x": "a" } })"),
                                  "names.json");
    REQUIRE_FALSE(badId.ok());
}

namespace {

constexpr std::string_view kSkills = R"({ "format": "rccfrg.skills", "version": 1, "skills": [
  { "id": 1, "name": "str:skill.attack", "scope": "enemy", "hitType": "physical", "successRate": 95,
    "damage": { "type": "hp-damage", "formula": "user.atk * 4 - target.def * 2", "critical": true } },
  { "id": 2, "name": "str:skill.heal", "mpCost": 5, "scope": "ally", "occasion": "always",
    "damage": { "type": "hp-recover", "formula": "user.mat * 2 + 20", "variance": 0 },
    "effects": [ { "type": "recover-mp", "value": 1 } ], "message": "str:skill.heal.message" },
  { "id": 3, "name": "str:skill.howl", "scope": "none" } ] })";

constexpr std::string_view kEnemies = R"({ "format": "rccfrg.enemies", "version": 1, "enemies": [
  { "id": 1, "name": "str:enemy.slime", "image": "assets/enemies/slime.png",
    "params": { "maxHp": 40, "maxMp": 0, "attack": 12, "defense": 6, "magicAttack": 5,
                "magicDefense": 5, "agility": 8, "luck": 5 },
    "exp": 12, "gold": 8, "drops": [ { "item": 1, "chance": 50 }, { "equipment": 2 } ],
    "actions": [ { "skill": 1, "weight": 5 }, { "skill": 3, "weight": 1 } ] } ] })";

constexpr std::string_view kTroops = R"({ "format": "rccfrg.troops", "version": 1, "troops": [
  { "id": 1, "name": "str:troop.slime", "members": [ { "enemy": 1 } ] },
  { "id": 2, "members": [ { "enemy": 1 }, { "enemy": 1, "x": 0.2, "y": 0.5 } ] } ] })";

Database battleDatabase() {
    Database db = demoDatabase();
    auto skills = parseSkills(bytes(kSkills), "skills.json");
    auto enemies = parseEnemies(bytes(kEnemies), "enemies.json");
    auto troops = parseTroops(bytes(kTroops), "troops.json");
    REQUIRE_MESSAGE(skills.ok(), skills.error);
    REQUIRE_MESSAGE(enemies.ok(), enemies.error);
    REQUIRE_MESSAGE(troops.ok(), troops.error);
    db.skills = *skills.value;
    db.enemies = *enemies.value;
    db.troops = *troops.value;
    return db;
}

} // namespace

TEST_CASE("Навыки, враги и группы врагов разбираются") {
    const Database db = battleDatabase();
    CHECK(validateDatabase(db).empty());

    const SkillDef* attack = db.skill(1);
    REQUIRE(attack != nullptr);
    CHECK(attack->scope == SkillScope::Enemy);
    CHECK(attack->hitType == HitType::Physical);
    CHECK(attack->successRate == 95);
    CHECK(attack->occasion == ItemOccasion::Battle);
    CHECK(attack->damage.type == DamageType::HpDamage);
    CHECK(attack->damage.formula == "user.atk * 4 - target.def * 2");
    CHECK(attack->damage.variance == 20);
    CHECK(attack->damage.critical);
    CHECK(attack->targetsOpponents());
    CHECK(attack->needsTarget());
    const SkillDef* heal = db.skill(2);
    CHECK(heal->mpCost == 5);
    CHECK(heal->scope == SkillScope::Ally);
    CHECK_FALSE(heal->targetsOpponents());
    CHECK(heal->damage.variance == 0);
    CHECK(heal->effects.size() == 1);
    CHECK(heal->message == "str:skill.heal.message");
    CHECK(db.skill(3)->damage.type == DamageType::None);
    CHECK_FALSE(db.skill(3)->needsTarget());

    const EnemyDef* slime = db.enemy(1);
    REQUIRE(slime != nullptr);
    CHECK(slime->param(Param::MaxHp) == 40);
    CHECK(slime->param(Param::Agility) == 8);
    CHECK(slime->level == 1);
    CHECK(slime->exp == 12);
    CHECK(slime->gold == 8);
    REQUIRE(slime->drops.size() == 2);
    CHECK(slime->drops[0].chance == 50);
    CHECK(slime->drops[1].kind == ItemKind::Equipment);
    CHECK(slime->drops[1].chance == 100);
    CHECK(slime->actions.at(1).weight == 1);

    const TroopDef* pair = db.troop(2);
    REQUIRE(pair != nullptr);
    CHECK(pair->members.at(0).x == doctest::Approx(0.25));
    CHECK(pair->members.at(0).y == doctest::Approx(0.85));
    CHECK(pair->members.at(1).x == doctest::Approx(0.2));
    CHECK(pair->members.at(1).y == doctest::Approx(0.5));
    CHECK(db.troop(1)->members.at(0).x == doctest::Approx(0.5));
}

TEST_CASE("Настройки боя в system.json") {
    // Без "battle" — вид спереди, d20 и таблица имён по умолчанию.
    const auto plain = parseSystem(bytes(R"({ "format": "rccfrg.system", "version": 1 })"), "system.json");
    REQUIRE_MESSAGE(plain.ok(), plain.error);
    CHECK(plain.value->battle.view == BattleView::Front);
    CHECK(plain.value->battle.turnOrder == TurnOrder::D20);
    CHECK(plain.value->battle.attackSkill == 1);
    REQUIRE(plain.value->battle.params.size() == 11);
    CHECK(plain.value->battle.params[2].key == "atk");
    CHECK(plain.value->battle.params[2].stat == FormulaStat::Attack);
    CHECK(plain.value->battle.params.back().key == "level");

    // Свои имена в формулах — редактор переименовывает ключи и меняет привязку.
    const auto custom = parseSystem(bytes(R"({ "format": "rccfrg.system", "version": 1, "battle": {
        "view": "front", "turnOrder": "d20", "attackSkill": 3, "criticalRate": 10,
        "background": "assets/battlebacks/meadow.png",
        "params": [ { "key": "power", "stat": "attack", "name": "Сила" }, { "key": "lvl", "stat": "level" } ] } })"),
                                    "system.json");
    REQUIRE_MESSAGE(custom.ok(), custom.error);
    CHECK(custom.value->battle.attackSkill == 3);
    CHECK(custom.value->battle.criticalRate == 10);
    CHECK(custom.value->battle.background == "assets/battlebacks/meadow.png");
    REQUIRE(custom.value->battle.params.size() == 2);
    CHECK(custom.value->battle.params[0].key == "power");
    CHECK(custom.value->battle.params[0].name == "Сила");
    CHECK(custom.value->battle.params[1].stat == FormulaStat::Level);
    CHECK(formulaStatKey(FormulaStat::MagicDefense) == "magicDefense");
    CHECK(formulaStatByKey("hp") == FormulaStat::Hp);

    const auto errorOf = [](std::string_view battle) {
        return parseSystem(bytes(std::string(R"({ "format": "rccfrg.system", "version": 1, "battle": )") +
                                 std::string(battle) + " }"),
                           "system.json")
            .error;
    };
    CHECK(contains(errorOf(R"({ "view": "side" })"), "«battle.view»: ожидалось одно из: \"front\""));
    CHECK(contains(errorOf(R"({ "turnOrder": "atb" })"), "«battle.turnOrder»"));
    CHECK(contains(errorOf(R"({ "params": [ { "key": "1x", "stat": "attack" } ] })"), "«battle.params[0].key»"));
    CHECK(contains(errorOf(R"({ "params": [ { "key": "a", "stat": "attack" }, { "key": "a", "stat": "luck" } ] })"),
                   "«battle.params[1].key»: имя \"a\" уже есть"));
    CHECK(contains(errorOf(R"({ "params": [ { "key": "a", "stat": "speed" } ] })"), "«battle.params[0].stat»"));
    CHECK(contains(errorOf(R"({ "params": [ { "key": "a" } ] })"), "«battle.params[0].stat»: обязательное"));
}

TEST_CASE("Ошибки разбора и ссылок у навыков, врагов и групп") {
    const auto skillError = [](std::string_view skill) {
        return parseSkills(bytes(std::string(R"({ "format": "rccfrg.skills", "version": 1, "skills": [ )") +
                                 std::string(skill) + " ] }"),
                           "skills.json")
            .error;
    };
    CHECK(contains(skillError(R"({ "id": 1, "name": "a", "scope": "everyone" })"), "«skills[0].scope»"));
    CHECK(contains(skillError(R"({ "id": 1, "name": "a", "damage": { "type": "hp-damage" } })"),
                   "«skills[0].damage.formula»: обязательное"));
    CHECK(contains(skillError(R"({ "id": 1, "name": "a", "damage": { "formula": "1" } })"),
                   "«skills[0].damage.type»"));
    CHECK(contains(skillError(R"({ "id": 1, "name": "a", "successRate": 120 })"), "«skills[0].successRate»"));

    const auto enemyError = [](std::string_view enemy) {
        return parseEnemies(bytes(std::string(R"({ "format": "rccfrg.enemies", "version": 1, "enemies": [ )") +
                                  std::string(enemy) + " ] }"),
                            "enemies.json")
            .error;
    };
    CHECK(contains(enemyError(R"({ "id": 1, "name": "a", "params": { "maxHp": 5 } })"),
                   "«enemies[0].params.maxMp»: обязательное"));
    CHECK(contains(enemyError(R"({ "id": 1, "name": "a", "params": { "speed": 5 } })"), "«enemies[0].params.speed»"));
    CHECK(contains(enemyError(R"({ "id": 1, "name": "a", "params": { "maxHp": 0, "maxMp": 0, "attack": 0,
        "defense": 0, "magicAttack": 0, "magicDefense": 0, "agility": 0, "luck": 0 } })"),
                   "«enemies[0].params.maxHp»"));

    const auto troopError = [](std::string_view troop) {
        return parseTroops(bytes(std::string(R"({ "format": "rccfrg.troops", "version": 1, "troops": [ )") +
                                 std::string(troop) + " ] }"),
                           "troops.json")
            .error;
    };
    CHECK(contains(troopError(R"({ "id": 1, "members": [] })"), "«troops[0].members»: в группе от 1 до 8"));
    CHECK(contains(troopError(R"({ "id": 1, "members": [ { "enemy": 1, "x": 1.5 } ] })"),
                   "«troops[0].members[0].x»: ожидалась доля"));

    SUBCASE("навыка врага нет") {
        Database db = battleDatabase();
        db.enemies[0].actions[1].skill = 7;
        CHECK(validateDatabase(db) == "enemies.json: поле «enemies[0].actions[1].skill»: навыка 7 нет в skills.json");
    }
    SUBCASE("добычи нет") {
        Database db = battleDatabase();
        db.enemies[0].drops[0].id = 9;
        CHECK(validateDatabase(db) == "enemies.json: поле «enemies[0].drops[0].item»: предмета 9 нет в items.json");
    }
    SUBCASE("врага в группе нет") {
        Database db = battleDatabase();
        db.troops[1].members[1].enemy = 4;
        CHECK(validateDatabase(db) == "troops.json: поле «troops[1].members[1].enemy»: врага 4 нет в enemies.json");
    }
    SUBCASE("навыка персонажа нет") {
        Database db = battleDatabase();
        db.actors[0].skills = {2, 8};
        CHECK(validateDatabase(db) == "actors.json: поле «actors[0].skills[1]»: навыка 8 нет в skills.json");
    }
    SUBCASE("навыка атаки нет") {
        Database db = battleDatabase();
        db.system.battle.attackSkill = 5;
        CHECK(contains(validateDatabase(db), "system.json: поле «battle.attackSkill»: навыка 5 нет в skills.json"));
    }
}
