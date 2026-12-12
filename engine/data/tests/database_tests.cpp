#include <rccfrg/data/database.hpp>
#include <rccfrg/data/reflect_json.hpp>

#include <doctest/doctest.h>

#include <span>
#include <string>
#include <string_view>
#include <vector>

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

constexpr std::string_view kWeapons = R"({ "format": "rccfrg.weapons", "version": 1, "weapons": [
  { "id": 1, "name": "str:equip.wooden_sword", "price": 40, "slot": "weapon",
    "params": { "attack": 4, "agility": -1 }, "classes": [1] } ] })";

constexpr std::string_view kArmors = R"({ "format": "rccfrg.armors", "version": 1, "armors": [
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
    auto weapons = parseWeapons(bytes(kWeapons), "weapons.json");
    auto armors = parseArmors(bytes(kArmors), "armors.json");
    auto system = parseSystem(bytes(kSystem), "system.json");
    REQUIRE_MESSAGE(classes.ok(), classes.error);
    REQUIRE_MESSAGE(actors.ok(), actors.error);
    REQUIRE_MESSAGE(items.ok(), items.error);
    REQUIRE_MESSAGE(weapons.ok(), weapons.error);
    REQUIRE_MESSAGE(armors.ok(), armors.error);
    REQUIRE_MESSAGE(system.ok(), system.error);
    db.classes = *classes.value;
    db.actors = *actors.value;
    db.items = *items.value;
    db.weapons = *weapons.value;
    db.armors = *armors.value;
    db.system = *system.value;
    return db;
}

} // namespace

TEST_CASE("Разделы базы данных разбираются") {
    const Database db = demoDatabase();
    CHECK(validateDatabase(db).message.empty());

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

    const EquipmentDef* sword = db.equipmentDef(ItemKind::Weapon, 1);
    REQUIRE(sword != nullptr);
    CHECK(sword->kind == ItemKind::Weapon);
    CHECK(db.equipmentDef(ItemKind::Armor, 1) == nullptr); // у каждого вида свои ID
    CHECK(sword->params[static_cast<std::size_t>(Param::Attack)] == 4);
    CHECK(sword->params[static_cast<std::size_t>(Param::Agility)] == -1);
    CHECK(sword->allowedFor(1));
    CHECK_FALSE(sword->allowedFor(2));
    CHECK(db.equipmentDef(ItemKind::Armor, 2)->allowedFor(7)); // без "classes" — для всех
    CHECK(db.equipmentDef(ItemKind::Armor, 2)->kind == ItemKind::Armor);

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
        const auto result = parseWeapons(bytes(R"({ "format": "rccfrg.weapons", "version": 1, "weapons": [
            { "id": 1, "name": "e", "slot": "weapon", "params": { "speed": 1 } } ] })"),
                                         "weapons.json");
        REQUIRE_FALSE(result.ok());
        CHECK(contains(result.error, "weapons[0].params.speed"));
    }
    SUBCASE("неизвестный эффект") {
        const auto result = parseItems(bytes(R"({ "format": "rccfrg.items", "version": 1, "items": [
            { "id": 1, "name": "a", "effects": [ { "type": "teleport" } ] } ] })"),
                                       "items.json");
        REQUIRE_FALSE(result.ok());
        CHECK(contains(result.error, "items[0].effects[0].type"));
    }
    SUBCASE("номер иконки — до kMaxIcon (лист 2048×2048 с клетками 8 px, план M9)") {
        const auto icon = [](int number) {
            return parseItems(bytes(R"({ "format": "rccfrg.items", "version": 1, "items": [
                { "id": 1, "name": "a", "icon": )" +
                                    std::to_string(number) + " } ] }"),
                              "items.json");
        };
        REQUIRE(icon(kMaxIcon).ok());
        CHECK(icon(kMaxIcon).value->front().icon == 65535);
        CHECK(contains(icon(kMaxIcon + 1).error, "items[0].icon"));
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
        CHECK(validateDatabase(db).message == "actors.json: поле «actors[1].class»: класса 5 нет в classes.json");
    }
    SUBCASE("в слоте экипировки — ID оружия (в файле экипировки такого нет)") {
        Database db = demoDatabase();
        db.actors[0].equipment = {{"head", 1}};
        CHECK(contains(validateDatabase(db).message,
                       "actors[0].equipment.head»: экипировки 1 нет в armors.json (слот \"head\" — для экипировки)"));
    }
    SUBCASE("оружия нет") {
        Database db = demoDatabase();
        db.actors[0].equipment = {{"weapon", 9}};
        CHECK(contains(validateDatabase(db).message, "оружия 9 нет в weapons.json"));
    }
    SUBCASE("вещь в слоте другого вида") {
        Database db = demoDatabase();
        db.weapons[0].slot = "head";
        db.actors[0].equipment.clear();
        CHECK(contains(validateDatabase(db).message,
                       "weapons.json: поле «weapons[0].slot»: слот \"head\" — для экипировки, а это оружие"));
    }
    SUBCASE("снаряжение не для класса") {
        Database db = demoDatabase();
        ClassDef other = db.classes[0];
        other.id = 2;
        db.classes.push_back(other);
        db.actors[0].classId = 2;
        CHECK(contains(validateDatabase(db).message, "снаряжение 1 не для класса 2"));
    }
    SUBCASE("слот снаряжения не объявлен") {
        Database db = demoDatabase();
        db.system.equipSlots.pop_back();
        CHECK(contains(validateDatabase(db).message, "armors.json: поле «armors[0].slot»: слота \"head\" нет"));
    }
    SUBCASE("персонажа начальной партии нет") {
        Database db = demoDatabase();
        db.system.party = {1, 4};
        CHECK(validateDatabase(db).message == "system.json: поле «party[1]»: персонажа 4 нет в actors.json");
    }
    SUBCASE("персонаж в партии дважды") {
        Database db = demoDatabase();
        db.system.party = {1, 1};
        CHECK(contains(validateDatabase(db).message, "персонаж 1 уже в партии"));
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
    "exp": 12, "gold": 8, "drops": [ { "item": 1, "chance": 50 }, { "armor": 2 } ],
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
    CHECK(validateDatabase(db).message.empty());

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
    CHECK(slime->drops[1].kind == ItemKind::Armor);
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

TEST_CASE("Камера карты в system.json (M13c)") {
    // Без "camera" — без сглаживания и мёртвой зоны: камера держит героя по центру, как до M13c.
    const auto plain = parseSystem(bytes(R"({ "format": "rccfrg.system", "version": 1 })"), "system.json");
    REQUIRE_MESSAGE(plain.ok(), plain.error);
    CHECK(plain.value->camera.smoothTime == 0);
    CHECK(plain.value->camera.deadZone == 0);

    const auto custom = parseSystem(
        bytes(R"({ "format": "rccfrg.system", "version": 1, "camera": { "smoothTime": 150, "deadZone": 24 } })"),
        "system.json");
    REQUIRE_MESSAGE(custom.ok(), custom.error);
    CHECK(custom.value->camera.smoothTime == 150);
    CHECK(custom.value->camera.deadZone == 24);

    const auto errorOf = [](std::string_view camera) {
        return parseSystem(bytes(std::string(R"({ "format": "rccfrg.system", "version": 1, "camera": )") +
                                 std::string(camera) + " }"),
                           "system.json")
            .error;
    };
    CHECK(contains(errorOf(R"({ "smoothTime": 5000 })"), "«camera.smoothTime»"));
    CHECK(contains(errorOf(R"({ "deadZone": -1 })"), "«camera.deadZone»"));
    CHECK(contains(errorOf("150"), "«camera»"));
}

TEST_CASE("Время суток в system.json (M13d)") {
    // Без "time" — сутки за 24 минуты, игра с 9:00, без переменной часа, кривая по умолчанию.
    const auto plain = parseSystem(bytes(R"({ "format": "rccfrg.system", "version": 1 })"), "system.json");
    REQUIRE_MESSAGE(plain.ok(), plain.error);
    CHECK(plain.value->time.dayLength == 24);
    CHECK(plain.value->time.startHour == 9);
    CHECK(plain.value->time.startMinute == 0);
    CHECK(plain.value->time.hourVariable == 0);
    CHECK(plain.value->time.curve.empty());

    const auto custom = parseSystem(bytes(R"({ "format": "rccfrg.system", "version": 1, "time": {
        "dayLength": 12, "startHour": 18, "startMinute": 30, "hourVariable": 9,
        "curve": [ { "hour": 12, "ambient": "#ffffff", "sunAzimuth": 180, "sunElevation": 60, "shadow": 0.4 },
                   { "hour": 0, "ambient": "#203060", "sunElevation": -20, "shadow": 0.1 } ] } })"),
                                    "system.json");
    REQUIRE_MESSAGE(custom.ok(), custom.error);
    const DayTimeDef& time = custom.value->time;
    CHECK(time.dayLength == 12);
    CHECK(time.startHour == 18);
    CHECK(time.startMinute == 30);
    CHECK(time.hourVariable == 9);
    REQUIRE(time.curve.size() == 2);
    CHECK(time.curve[1].ambient == "#203060");
    CHECK(time.curve[1].sunAzimuth == doctest::Approx(180.0)); // по умолчанию
    CHECK(time.curve[1].sunElevation == doctest::Approx(-20.0));

    const auto errorOf = [](std::string_view block) {
        return parseSystem(bytes(std::string(R"({ "format": "rccfrg.system", "version": 1, "time": )") +
                                 std::string(block) + " }"),
                           "system.json")
            .error;
    };
    CHECK(contains(errorOf(R"({ "dayLength": 0 })"), "«time.dayLength»"));
    CHECK(contains(errorOf(R"({ "startHour": 24 })"), "«time.startHour»"));
    CHECK(contains(errorOf(R"({ "curve": [ { "hour": 25 } ] })"), "«time.curve[0].hour»"));
    CHECK(contains(errorOf(R"({ "curve": [ { "ambient": "синий" } ] })"), "time.curve[0]"));
    std::string many = R"({ "curve": [ )";
    for (int i = 0; i < 9; ++i) {
        many += (i > 0 ? ", " : "") + std::string(R"({ "hour": )") + std::to_string(i) + " }";
    }
    many += " ] }";
    CHECK(contains(errorOf(many), "больше 8"));
}

TEST_CASE("Кривая суток: по кругу через полночь, азимут по короткой дуге (M13d)") {
    const std::vector<DayKey> curve{
        {23.0, "#000000", 350.0, -10.0, 0.0}, {1.0, "#ff8040", 10.0, 10.0, 0.4}, {12.0, "#ffffff", 180.0, 60.0, 0.3}};
    // Полночь — посередине между 23:00 и 01:00.
    const DaySample midnight = sampleDayCurve(curve, 0.0);
    CHECK(midnight.red == doctest::Approx(0.5f));
    CHECK(midnight.green == doctest::Approx(64.0f / 255.0f));
    CHECK(midnight.sunElevation == doctest::Approx(0.0f));
    CHECK(midnight.shadow == doctest::Approx(0.2f));
    CHECK(midnight.sunAzimuth == doctest::Approx(0.0f).epsilon(1e-4)); // 350° → 10° через 0°
    // 23:30 — четверть пути; 24 — то же, что 0.
    CHECK(sampleDayCurve(curve, 23.5).red == doctest::Approx(0.25f));
    CHECK(sampleDayCurve(curve, 24.0).red == doctest::Approx(0.5f));
    // Точно в ключе — его значения; между 1:00 и 12:00 — линейно.
    CHECK(sampleDayCurve(curve, 12.0).sunElevation == doctest::Approx(60.0f));
    const DaySample morning = sampleDayCurve(curve, 6.5);
    CHECK(morning.sunElevation == doctest::Approx(35.0f));
    CHECK(morning.sunAzimuth == doctest::Approx(95.0f));
    // Один ключ — всегда он; пустая кривая — по умолчанию: ночь темнее полдня.
    const std::vector<DayKey> single{{8.0, "#808080", 90.0, 20.0, 0.5}};
    CHECK(sampleDayCurve(single, 20.0).red == doctest::Approx(128.0f / 255.0f));
    const DaySample night = sampleDayCurve({}, 2.0);
    const DaySample noon = sampleDayCurve({}, 13.0);
    CHECK(night.red + night.green + night.blue < noon.red + noon.green + noon.blue);
    CHECK(night.sunElevation < 0.0f);
    CHECK(noon.sunElevation > 30.0f);
    CHECK(defaultDayCurve().size() <= kMaxDayKeys);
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
    CHECK(contains(skillError(R"({ "id": 1, "name": "a", "damage": { "formula": "1" } })"), "«skills[0].damage.type»"));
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
        CHECK(validateDatabase(db).message ==
              "enemies.json: поле «enemies[0].actions[1].skill»: навыка 7 нет в skills.json");
    }
    SUBCASE("добычи нет") {
        Database db = battleDatabase();
        db.enemies[0].drops[0].id = 9;
        CHECK(validateDatabase(db).message ==
              "enemies.json: поле «enemies[0].drops[0].item»: предмета 9 нет в items.json");
    }
    SUBCASE("врага в группе нет") {
        Database db = battleDatabase();
        db.troops[1].members[1].enemy = 4;
        CHECK(validateDatabase(db).message ==
              "troops.json: поле «troops[1].members[1].enemy»: врага 4 нет в enemies.json");
    }
    SUBCASE("навыка персонажа нет") {
        Database db = battleDatabase();
        db.actors[0].skills = {2, 8};
        CHECK(validateDatabase(db).message == "actors.json: поле «actors[0].skills[1]»: навыка 8 нет в skills.json");
    }
    SUBCASE("навыка атаки нет") {
        Database db = battleDatabase();
        db.system.battle.attackSkill = 5;
        CHECK(contains(validateDatabase(db).message,
                       "system.json: поле «battle.attackSkill»: навыка 5 нет в skills.json"));
    }
}

namespace {

constexpr std::string_view kStates = R"({ "format": "rccfrg.states", "version": 1, "states": [
  { "id": 1, "name": "str:state.knockout", "icon": 16, "priority": 100, "restriction": "cannot-act" },
  { "id": 2, "name": "str:state.poison", "icon": 17, "priority": 60, "turns": { "min": 3, "max": 5 },
    "removeBySteps": 60, "slip": { "hp": -10 },
    "messages": { "inflicted": "str:state.poison.on", "persist": "str:state.poison.persist", "removed": "str:state.poison.off" } },
  { "id": 3, "name": "str:state.sleep", "restriction": "cannot-act", "removeAtBattleEnd": true,
    "turns": { "min": 2 }, "removeByDamage": 100,
    "traits": [ { "type": "evasion", "value": -100 }, { "type": "initiative", "value": -5 } ] } ] })";

} // namespace

TEST_CASE("Состояния, особенности, эффекты, навыки по уровням, условия врагов, события групп") {
    Database db = battleDatabase();
    db.states = [] {
        auto states = parseStates(bytes(kStates), "states.json");
        REQUIRE_MESSAGE(states.ok(), states.error);
        return *states.value;
    }();
    CHECK(validateDatabase(db).message.empty());

    const StateDef* poison = db.state(2);
    REQUIRE(poison != nullptr);
    CHECK(poison->icon == 17);
    CHECK(poison->priority == 60);
    CHECK(poison->restriction == StateRestriction::None);
    CHECK(poison->minTurns == 3);
    CHECK(poison->maxTurns == 5);
    CHECK(poison->removeBySteps == 60);
    CHECK(poison->slipHp == -10);
    CHECK(poison->messagePersist == "str:state.poison.persist");
    const StateDef* sleep = db.state(3);
    CHECK(sleep->restriction == StateRestriction::CannotAct);
    CHECK(sleep->removeAtBattleEnd);
    CHECK(sleep->minTurns == 2);
    CHECK(sleep->maxTurns == 2);
    CHECK(sleep->removeByDamage == 100);
    REQUIRE(sleep->traits.size() == 2);
    CHECK(sleep->traits[0].type == TraitType::Evasion);
    CHECK(sleep->traits[0].value == -100);
    CHECK(sleep->traits[1].type == TraitType::Initiative);

    // Особенности, эффекты и навыки по уровням в остальных разделах.
    const auto classes = parseClasses(bytes(R"({ "format": "rccfrg.classes", "version": 1, "classes": [
      { "id": 1, "name": "c", "exp": { "base": 10 }, "params": { "maxHp": { "base": 100 }, "maxMp": { "base": 10 },
        "attack": { "base": 10 }, "defense": { "base": 5 }, "magicAttack": { "base": 5 }, "magicDefense": { "base": 5 },
        "agility": { "base": 8 }, "luck": { "base": 3 } },
        "learnings": [ { "level": 3, "skill": 2 } ],
        "traits": [ { "type": "param-rate", "param": "defense", "percent": 120 },
                    { "type": "element-rate", "element": "nature", "percent": 200 },
                    { "type": "attack-element", "element": "physical" },
                    { "type": "state-rate", "state": 2, "percent": 50 }, { "type": "state-resist", "state": 3 },
                    { "type": "hit", "value": 5 }, { "type": "critical", "value": 10 },
                    { "type": "target-rate", "percent": 150 } ] } ] })"),
                                      "classes.json");
    REQUIRE_MESSAGE(classes.ok(), classes.error);
    const ClassDef& cls = classes.value->at(0);
    REQUIRE(cls.learnings.size() == 1);
    CHECK(cls.learnings[0].level == 3);
    CHECK(cls.learnings[0].skill == 2);
    REQUIRE(cls.traits.size() == 8);
    CHECK(cls.traits[0].param == Param::Defense);
    CHECK(cls.traits[0].value == 120);
    CHECK(cls.traits[1].element == "nature");
    CHECK(cls.traits[3].state == 2);
    CHECK(cls.traits[7].type == TraitType::TargetRate);

    const auto items = parseItems(bytes(R"({ "format": "rccfrg.items", "version": 1, "items": [
      { "id": 1, "name": "i", "effects": [ { "type": "remove-state", "state": 1 }, { "type": "add-state", "state": 2, "chance": 60 },
        { "type": "buff", "param": "attack", "turns": 4 }, { "type": "debuff", "param": "agility", "chance": 70 },
        { "type": "grow", "param": "maxHp", "value": 5 }, { "type": "learn-skill", "skill": 3 } ] } ] })"),
                                  "items.json");
    REQUIRE_MESSAGE(items.ok(), items.error);
    const auto& effects = items.value->at(0).effects;
    REQUIRE(effects.size() == 6);
    CHECK(effects[0].type == EffectType::RemoveState);
    CHECK(effects[0].chance == 100);
    CHECK(effects[1].chance == 60);
    CHECK(effects[2].type == EffectType::Buff);
    CHECK(effects[2].param == Param::Attack);
    CHECK(effects[2].turns == 4);
    CHECK(effects[3].type == EffectType::Debuff);
    CHECK(effects[3].turns == 3);
    CHECK(effects[4].value == 5);
    CHECK(effects[5].skill == 3);

    // Условия действий врагов и выбор цели.
    const auto enemies = parseEnemies(bytes(R"({ "format": "rccfrg.enemies", "version": 1, "enemies": [
      { "id": 1, "name": "e", "params": { "maxHp": 10, "maxMp": 0, "attack": 1, "defense": 1, "magicAttack": 1,
        "magicDefense": 1, "agility": 1, "luck": 1 },
        "traits": [ { "type": "element-rate", "element": "nature", "percent": 50 } ],
        "actions": [ { "skill": 1, "condition": { "turn": { "a": 2, "b": 3 }, "hp": { "max": 50 }, "mp": { "min": 10 },
                       "state": 2, "partyLevel": 4, "switch": 7 }, "target": "weakest" } ] } ] })"),
                                      "enemies.json");
    REQUIRE_MESSAGE(enemies.ok(), enemies.error);
    const EnemyAction& action = enemies.value->at(0).actions.at(0);
    REQUIRE(action.condition.turn.has_value());
    CHECK(action.condition.turn->matches(2));
    CHECK(action.condition.turn->matches(8));
    CHECK_FALSE(action.condition.turn->matches(3));
    CHECK(action.condition.hpMax == 50);
    CHECK(action.condition.mpMin == 10);
    CHECK(action.condition.state == 2);
    CHECK(action.condition.partyLevel == 4);
    CHECK(action.condition.switchId == 7);
    CHECK(action.targeting == EnemyTargeting::Weakest);
    CHECK(enemies.value->at(0).traits.size() == 1);
    CHECK(TurnCondition{1, 0}.matches(1));
    CHECK_FALSE(TurnCondition{1, 0}.matches(2));

    // Страницы боевых событий группы.
    const auto troops = parseTroops(bytes(R"({ "format": "rccfrg.troops", "version": 1, "troops": [
      { "id": 1, "members": [ { "enemy": 1 } ], "pages": [
        { "conditions": { "turn": { "a": 0 } }, "commands": [ { "cmd": "text", "text": "Кар!" } ] },
        { "conditions": { "enemyHp": { "enemy": 0, "max": 50 }, "actorHp": { "actor": 1, "max": 30 }, "switch": 2 },
          "span": "turn", "commands": [ { "cmd": "enemy-escape", "enemy": 0 } ] } ] } ] })"),
                                    "troops.json", &db);
    REQUIRE_MESSAGE(troops.ok(), troops.error);
    const auto& pages = troops.value->at(0).pages;
    REQUIRE(pages.size() == 2);
    CHECK(pages[0].span == TroopSpan::Battle);
    CHECK(pages[0].conditions.turn->a == 0);
    CHECK(pages[0].commands.size() == 1);
    CHECK(pages[1].span == TroopSpan::Turn);
    CHECK(pages[1].conditions.enemy == 0);
    CHECK(pages[1].conditions.enemyHpMax == 50);
    CHECK(pages[1].conditions.actor == 1);
    CHECK(pages[1].conditions.actorHpMax == 30);
    CHECK(pages[1].conditions.switchId == 2);
    CHECK(TroopPageConditions{}.empty());

    // Команда battle в боевой странице (M7a): группы врагов при загрузке читаются последними, и
    // ссылка на группу проверялась по ещё пустому списку — проект не открывался. В бою команда
    // пропускается, поэтому её группа здесь не проверяется.
    Database loading = db;
    loading.troops.clear();
    const auto withBattle = parseTroops(bytes(R"({ "format": "rccfrg.troops", "version": 1, "troops": [
      { "id": 1, "members": [ { "enemy": 1 } ],
        "pages": [ { "commands": [ { "cmd": "battle", "troop": 1 } ] } ] } ] })"),
                                        "troops.json", &loading);
    CHECK_MESSAGE(withBattle.ok(), withBattle.error);

    // Стихии и «Без сил» в system.json.
    const auto system = parseSystem(bytes(R"({ "format": "rccfrg.system", "version": 1,
        "elements": [ { "id": "physical", "name": "str:element.physical" }, { "id": "nature" } ],
        "battle": { "knockoutState": 1, "slipDeathOnMap": true } })"),
                                    "system.json");
    REQUIRE_MESSAGE(system.ok(), system.error);
    CHECK(system.value->elements.size() == 2);
    CHECK(system.value->element("nature")->name == "nature");
    CHECK(system.value->battle.knockoutState == 1);
    CHECK(system.value->battle.slipDeathOnMap);
    CHECK(system.value->battle.rumbleOnHit); // M16e: по умолчанию — с вибрацией
}

TEST_CASE("Ошибки разбора и ссылок M4b") {
    const auto stateError = [](std::string_view state) {
        return parseStates(bytes(std::string(R"({ "format": "rccfrg.states", "version": 1, "states": [ )") +
                                 std::string(state) + " ] }"),
                           "states.json")
            .error;
    };
    CHECK(contains(stateError(R"({ "id": 1, "name": "s", "restriction": "dance" })"), "«states[0].restriction»"));
    CHECK(
        contains(stateError(R"({ "id": 1, "name": "s", "turns": { "min": 4, "max": 2 } })"), "«states[0].turns.max»"));
    CHECK(contains(stateError(R"({ "id": 1, "name": "s", "traits": [ { "type": "speed" } ] })"),
                   "«states[0].traits[0].type»: ожидалось одно из"));
    CHECK(contains(stateError(R"({ "id": 1, "name": "s", "traits": [ { "type": "param-rate", "param": "attack" } ] })"),
                   "«states[0].traits[0].percent»: обязательное"));
    CHECK(contains(parseSystem(bytes(R"({ "format": "rccfrg.system", "version": 1,
        "elements": [ { "id": "fire" }, { "id": "fire" } ] })"),
                               "system.json")
                       .error,
                   "«elements[1].id»: стихия \"fire\" уже есть"));
    CHECK(contains(parseEnemies(bytes(R"({ "format": "rccfrg.enemies", "version": 1, "enemies": [
      { "id": 1, "name": "e", "params": { "maxHp": 10, "maxMp": 0, "attack": 1, "defense": 1, "magicAttack": 1,
        "magicDefense": 1, "agility": 1, "luck": 1 }, "actions": [ { "skill": 1, "condition": { "switch": "boss" } } ] } ] })"),
                                "enemies.json")
                       .error,
                   "только с базой данных"));

    Database base = battleDatabase();
    base.states = [] {
        auto states = parseStates(bytes(kStates), "states.json");
        REQUIRE(states.ok());
        return *states.value;
    }();
    SUBCASE("особенность ссылается на неизвестную стихию") {
        Database db = base;
        Trait trait;
        trait.type = TraitType::ElementRate;
        trait.element = "ice";
        trait.value = 50;
        db.weapons[0].traits.push_back(trait);
        CHECK(contains(validateDatabase(db).message,
                       "weapons.json: поле «weapons[0].traits[0].element»: стихии \"ice\" нет"));
    }
    SUBCASE("эффект ссылается на неизвестное состояние") {
        Database db = base;
        ItemEffect effect;
        effect.type = EffectType::AddState;
        effect.state = 9;
        db.items[0].effects.push_back(effect);
        CHECK(contains(validateDatabase(db).message, "items.json: поле «items[0].effects[2].state»: состояния 9 нет"));
    }
    SUBCASE("навык класса") {
        Database db = base;
        db.classes[0].learnings.push_back({2, 99});
        CHECK(contains(validateDatabase(db).message,
                       "classes.json: поле «classes[0].learnings[0].skill»: навыка 99 нет"));
    }
    SUBCASE("стихия навыка") {
        Database db = base;
        db.skills[0].damage.element = "fire";
        CHECK(contains(validateDatabase(db).message,
                       "skills.json: поле «skills[0].damage.element»: стихии \"fire\" нет"));
        db.skills[0].damage.element = "attack";
        CHECK(validateDatabase(db).message.empty());
    }
    SUBCASE("«Без сил»") {
        Database db = base;
        db.system.battle.knockoutState = 7;
        CHECK(contains(validateDatabase(db).message, "system.json: поле «battle.knockoutState»: состояния 7 нет"));
    }
    SUBCASE("страница группы ссылается на несуществующего врага") {
        Database db = base;
        TroopPage page;
        page.conditions.enemy = 3;
        db.troops[0].pages.push_back(page);
        CHECK(
            contains(validateDatabase(db).message, "troops.json: поле «troops[0].pages[0].conditions.enemyHp.enemy»"));
    }
}

TEST_CASE("Анимации эффектов и подача боя (M4c)") {
    const auto animations = parseAnimations(bytes(R"({ "format": "rccfrg.animations", "version": 1, "animations": [
      { "id": 1, "name": "Удар", "image": "assets/animations/slash.png", "cellWidth": 192, "frameSteps": 3,
        "frames": [ 0, 1, [ { "cell": 2, "x": 4, "y": -10, "scale": 120, "opacity": 200 }, 3 ], -1 ],
        "events": [ { "frame": 0, "type": "sound", "file": "assets/audio/sounds/slash.ogg", "volume": 80, "pitch": 120 },
                    { "frame": 2, "type": "flash-target", "color": "#ff000080", "steps": 10 },
                    { "frame": 3, "type": "shake", "power": 6, "steps": 20 } ] },
      { "id": 2, "position": "screen", "hit": 0, "frames": [ 5 ] } ] })"),
                                            "animations.json");
    REQUIRE_MESSAGE(animations.ok(), animations.error);
    REQUIRE(animations.value->size() == 2);
    const AnimationDef& slash = (*animations.value)[0];
    CHECK(slash.cellWidth == 192);
    CHECK(slash.cellHeight == 192);
    REQUIRE(slash.frames.size() == 4);
    CHECK(slash.frames[0].size() == 1);
    CHECK(slash.frames[3].empty());
    REQUIRE(slash.frames[2].size() == 2);
    CHECK(slash.frames[2][0].opacity == 200);
    CHECK(slash.frames[2][0].scale == 120);
    CHECK(slash.frames[2][1].cell == 3);
    CHECK(slash.hitFrame() == 1); // середина: (4 − 1) / 2
    REQUIRE(slash.events.size() == 3);
    CHECK(slash.events[0].type == AnimationEventType::Sound);
    CHECK(slash.events[0].pitch == 120);
    CHECK(slash.events[1].color == Rgba8{255, 0, 0, 128});
    // Кадры 4 × 3 шага, но тряска с кадра 3 (шаг 9) длится 20 шагов.
    CHECK(slash.durationSteps() == 29);
    CHECK((*animations.value)[1].position == AnimationPosition::Screen);
    CHECK((*animations.value)[1].hitFrame() == 0);

    const auto animationError = [](std::string_view animation) {
        return parseAnimations(bytes(std::string(R"({ "format": "rccfrg.animations", "version": 1, "animations": [ )") +
                                     std::string(animation) + " ] }"),
                               "animations.json")
            .error;
    };
    CHECK(contains(animationError(R"({ "id": 1, "frames": [] })"), "«animations[0].frames»: нужен хотя бы один кадр"));
    CHECK(contains(animationError(R"({ "id": 1, "frames": [ "a" ] })"), "«animations[0].frames[0]»"));
    CHECK(contains(animationError(R"({ "id": 1, "frames": [ 0 ], "hit": 3 })"), "«animations[0].hit»"));
    CHECK(contains(animationError(R"({ "id": 1, "frames": [ 0 ], "events": [ { "type": "boom" } ] })"),
                   "«animations[0].events[0].type»"));
    CHECK(contains(animationError(R"({ "id": 1, "frames": [ 0 ], "events": [ { "frame": 2, "type": "shake" } ] })"),
                   "«animations[0].events[0].frame»"));
    CHECK(contains(
        animationError(R"({ "id": 1, "frames": [ 0 ], "events": [ { "type": "flash-screen", "color": "red" } ] })"),
        "«animations[0].events[0].color»"));
    CHECK(contains(animationError(R"({ "id": 1, "frames": [ [ { "x": 4 } ] ] })"),
                   "«animations[0].frames[0][0].cell»: обязательное"));
    // Номер клетки — до kMaxAnimationCell: лист 2048×2048 с клетками 8 px (план M9).
    CHECK(animationError(R"({ "id": 1, "frames": [ 65535, [ { "cell": 16383 } ] ] })").empty());
    CHECK(contains(animationError(R"({ "id": 1, "frames": [ 65536 ] })"), "«animations[0].frames[0]»"));

    // Музыка, фанфары и звуки боя.
    const auto system = parseSystem(bytes(R"({ "format": "rccfrg.system", "version": 1, "battle": {
        "attackAnimation": 1, "music": "assets/audio/music/battle.ogg", "victoryMusic": "assets/audio/music/victory.ogg",
        "defeatMusic": "assets/audio/music/defeat.ogg",
        "sounds": { "enemyDamage": "hit.ogg", "miss": "miss.ogg" } } })"),
                                    "system.json");
    REQUIRE_MESSAGE(system.ok(), system.error);
    CHECK(system.value->battle.attackAnimation == 1);
    CHECK(system.value->battle.music == "assets/audio/music/battle.ogg");
    // Прежнее "battle.victoryMusic" — джингл победы (M15a).
    CHECK(system.value->audio.jingles.victory == "assets/audio/music/victory.ogg");
    CHECK(system.value->battle.defeatMusic == "assets/audio/music/defeat.ogg");
    CHECK(system.value->battle.sounds.enemyDamage == "hit.ogg");
    CHECK(system.value->audio.volumes.music == 100);

    // Блок "audio" (M15a): джинглы и громкости по умолчанию; "jingles.victory" важнее прежнего "victoryMusic".
    const auto audio = parseSystem(bytes(R"({ "format": "rccfrg.system", "version": 1,
        "battle": { "victoryMusic": "assets/audio/music/victory.ogg" },
        "audio": { "jingles": { "victory": "assets/audio/jingles/victory.ogg", "levelUp": "assets/audio/jingles/up.ogg" },
                   "volumes": { "music": 80, "ambience": 60, "jingle": 90 } } })"),
                                   "system.json");
    REQUIRE_MESSAGE(audio.ok(), audio.error);
    CHECK(audio.value->audio.jingles.victory == "assets/audio/jingles/victory.ogg");
    CHECK(audio.value->audio.jingles.levelUp == "assets/audio/jingles/up.ogg");
    CHECK(audio.value->audio.volumes.master == 100);
    CHECK(audio.value->audio.volumes.music == 80);
    CHECK(audio.value->audio.volumes.ambience == 60);
    CHECK(audio.value->audio.volumes.jingle == 90);
    CHECK(audio.value->audio.volumes.sound == 100);
    CHECK(contains(parseSystem(bytes(R"({ "format": "rccfrg.system", "version": 1,
        "audio": { "volumes": { "sound": 120 } } })"),
                               "system.json")
                       .error,
                   "«audio.volumes.sound»"));
    // Качество Ogg при переводе звука в редакторе (M15e): по умолчанию 5, 0–10.
    CHECK(audio.value->audio.oggQuality == 5);
    const auto quality = parseSystem(bytes(R"({ "format": "rccfrg.system", "version": 1,
        "audio": { "oggQuality": 8 } })"),
                                     "system.json");
    REQUIRE_MESSAGE(quality.ok(), quality.error);
    CHECK(quality.value->audio.oggQuality == 8);
    CHECK(contains(parseSystem(bytes(R"({ "format": "rccfrg.system", "version": 1,
        "audio": { "oggQuality": 11 } })"),
                               "system.json")
                       .error,
                   "«audio.oggQuality»"));
    CHECK(system.value->battle.sounds.miss == "miss.ogg");
    CHECK(system.value->battle.sounds.start.empty());
    CHECK(contains(parseSystem(bytes(R"({ "format": "rccfrg.system", "version": 1, "battle": {
        "sounds": { "boom": "a.ogg" } } })"),
                               "system.json")
                       .error,
                   "«battle.sounds.boom»: неизвестный звук боя"));

    Database db = battleDatabase();
    db.animations = *animations.value;
    SUBCASE("ссылки на анимации") {
        db.skills[0].animation = -1; // анимация атаки бойца
        db.skills[1].animation = 2;
        db.items[0].animation = 1;
        db.weapons[0].animation = 1;
        db.enemies[0].attackAnimation = 2;
        db.system.battle.attackAnimation = 1;
        CHECK(validateDatabase(db).message.empty());
        CHECK(db.animation(2) != nullptr);
        CHECK(db.animation(3) == nullptr);
    }
    SUBCASE("анимации нет") {
        db.skills[1].animation = 7;
        CHECK(validateDatabase(db).message ==
              "skills.json: поле «skills[1].animation»: анимации 7 нет в animations.json");
    }
    SUBCASE("анимации атаки врага нет") {
        db.enemies[0].attackAnimation = 5;
        CHECK(contains(validateDatabase(db).message, "«enemies[0].attackAnimation»: анимации 5 нет"));
    }
    SUBCASE("анимации атаки в системе нет") {
        db.system.battle.attackAnimation = 9;
        CHECK(contains(validateDatabase(db).message, "system.json: поле «battle.attackAnimation»"));
    }
}

TEST_CASE("Охват «выбывший союзник» у навыков и предметов") {
    const auto skills = parseSkills(bytes(R"({ "format": "rccfrg.skills", "version": 1, "skills": [
      { "id": 1, "name": "Растормошить", "scope": "dead-ally" } ] })"),
                                    "skills.json");
    REQUIRE_MESSAGE(skills.ok(), skills.error);
    CHECK((*skills.value)[0].scope == SkillScope::DeadAlly);
    CHECK((*skills.value)[0].needsTarget());
    CHECK_FALSE((*skills.value)[0].targetsOpponents());
    const auto items = parseItems(bytes(R"({ "format": "rccfrg.items", "version": 1, "items": [
      { "id": 1, "name": "Роса", "scope": "dead-actor" } ] })"),
                                  "items.json");
    REQUIRE_MESSAGE(items.ok(), items.error);
    CHECK((*items.value)[0].scope == ItemScope::DeadActor);
    CHECK(contains(parseItems(bytes(R"({ "format": "rccfrg.items", "version": 1, "items": [
      { "id": 1, "name": "Роса", "scope": "dead" } ] })"),
                              "items.json")
                       .error,
                   "\"dead-actor\""));
}

TEST_CASE("Виды слотов и наборы снаряжения (M5d)") {
    SUBCASE("вид слота: по полю \"kind\" или по ID") {
        const auto system = parseSystem(bytes(R"({ "format": "rccfrg.system", "version": 1, "equipSlots": [
            { "id": "weapon" }, { "id": "ring", "kind": "accessory" }, { "id": "feet" }, { "id": "accessory" },
            { "id": "offhand", "kind": "weapon" } ] })"),
                                        "system.json");
        REQUIRE_MESSAGE(system.ok(), system.error);
        CHECK(system.value->slotKind("weapon") == ItemKind::Weapon);
        CHECK(system.value->slotKind("ring") == ItemKind::Accessory);
        CHECK(system.value->slotKind("feet") == ItemKind::Armor);
        CHECK(system.value->slotKind("accessory") == ItemKind::Accessory);
        CHECK(system.value->slotKind("offhand") == ItemKind::Weapon);
        const auto bad = parseSystem(bytes(R"({ "format": "rccfrg.system", "version": 1, "equipSlots": [
            { "id": "x", "kind": "item" } ] })"),
                                     "system.json");
        REQUIRE_FALSE(bad.ok());
        CHECK(contains(bad.error, "equipSlots[0].kind"));
    }
    SUBCASE("старый ключ \"equipment\" в добыче — ошибка с подсказкой") {
        const auto result = parseEnemies(bytes(R"({ "format": "rccfrg.enemies", "version": 1, "enemies": [
            { "id": 1, "name": "e", "params": { "maxHp": 1, "maxMp": 0, "attack": 1, "defense": 1, "magicAttack": 1,
              "magicDefense": 1, "agility": 1, "luck": 1 }, "drops": [ { "equipment": 2 } ] } ] })"),
                                         "enemies.json");
        REQUIRE_FALSE(result.ok());
        CHECK(contains(result.error, "enemies[0].drops[0].equipment»: снаряжение разделено"));
    }

    Database db = demoDatabase();
    db.system.equipSlots.push_back({"body", "Тело", ItemKind::Armor});
    db.system.equipSlots.push_back({"ring", "Кольцо", ItemKind::Accessory});
    EquipmentDef vest;
    vest.kind = ItemKind::Armor;
    vest.id = 3;
    vest.name = "vest";
    vest.slot = "body";
    db.armors.push_back(vest);
    EquipmentDef ring;
    ring.kind = ItemKind::Accessory;
    ring.id = 1;
    ring.name = "ring";
    ring.slot = "ring";
    db.accessories.push_back(ring);

    const auto sets = parseSets(bytes(R"({ "format": "rccfrg.sets", "version": 1, "sets": [
        { "id": 1, "name": "Набор кожаной брони", "items": [ { "armor": 2 }, { "armor": 3 }, { "accessory": 1 } ],
          "params": { "defense": 4 }, "traits": [ { "type": "param-rate", "param": "maxHp", "percent": 110 } ] } ] })"),
                                "sets.json");
    REQUIRE_MESSAGE(sets.ok(), sets.error);
    db.sets = *sets.value;
    REQUIRE(db.sets.size() == 1);
    CHECK(db.sets[0].items.size() == 3);
    CHECK(db.sets[0].items[2] == ItemRef{ItemKind::Accessory, 1});
    CHECK(db.sets[0].params[static_cast<std::size_t>(Param::Defense)] == 4);
    CHECK(db.setOf({ItemKind::Armor, 3}) == &db.sets[0]);
    CHECK(db.setOf({ItemKind::Weapon, 1}) == nullptr);
    CHECK(validateDatabase(db).message.empty());

    SUBCASE("оружие в наборе") {
        db.sets[0].items[0] = {ItemKind::Weapon, 1};
        CHECK(contains(validateDatabase(db).message,
                       "sets.json: поле «sets[0].items[0].weapon»: оружие в набор не входит"));
    }
    SUBCASE("вещи нет") {
        db.sets[0].items[1] = {ItemKind::Armor, 9};
        CHECK(contains(validateDatabase(db).message, "sets[0].items[1].armor»: экипировки 9 нет в armors.json"));
    }
    SUBCASE("пустой набор — заготовка, проверку проходит") {
        db.sets[0].items.clear();
        CHECK(validateDatabase(db).message.empty());
    }
    SUBCASE("одна вещь") {
        db.sets[0].items.resize(1);
        CHECK(contains(validateDatabase(db).message, "sets[0].items»: в наборе нужно хотя бы две вещи"));
    }
    SUBCASE("повтор и вещь в двух наборах") {
        db.sets[0].items[1] = {ItemKind::Armor, 2};
        CHECK(contains(validateDatabase(db).message, "sets[0].items[1].armor»: вещь уже есть в этом наборе"));
        db.sets[0].items[1] = {ItemKind::Armor, 3};
        SetDef other = db.sets[0];
        other.id = 2;
        other.items = {{ItemKind::Armor, 3}, {ItemKind::Armor, 2}};
        db.sets.push_back(other);
        CHECK(contains(validateDatabase(db).message, "sets[1].items[0].armor»: вещь уже входит в набор 1"));
    }
}

TEST_CASE("Звуки шагов в system.json (M15b): по тегу местности, тег — один раз") {
    const auto plain = parseSystem(bytes(R"({ "format": "rccfrg.system", "version": 1 })"), "system.json");
    REQUIRE_MESSAGE(plain.ok(), plain.error);
    CHECK(plain.value->footsteps.empty());
    CHECK(plain.value->footstep(0) == nullptr);

    const auto custom = parseSystem(bytes(R"({ "format": "rccfrg.system", "version": 1, "footsteps": [
        { "tag": 1, "file": "assets/audio/sounds/step-grass.ogg", "volume": 50 },
        { "file": "assets/audio/sounds/step-dirt.ogg" },
        { "tag": 2, "file": "assets/audio/sounds/step-wood.ogg", "pitch": 90 } ] })"),
                                    "system.json");
    REQUIRE_MESSAGE(custom.ok(), custom.error);
    REQUIRE(custom.value->footsteps.size() == 3);
    REQUIRE(custom.value->footstep(1) != nullptr);
    CHECK(custom.value->footstep(1)->file == "assets/audio/sounds/step-grass.ogg");
    CHECK(custom.value->footstep(1)->volume == 50);
    CHECK(custom.value->footstep(0)->file == "assets/audio/sounds/step-dirt.ogg"); // без "tag" — клетки без тега
    CHECK(custom.value->footstep(2)->pitch == 90);
    CHECK(custom.value->footstep(3) == nullptr);

    const auto errorOf = [](std::string_view footsteps) {
        return parseSystem(bytes(std::string(R"({ "format": "rccfrg.system", "version": 1, "footsteps": )") +
                                 std::string(footsteps) + " }"),
                           "system.json")
            .error;
    };
    CHECK(contains(errorOf(R"({ "tag": 1 })"), "«footsteps»"));
    CHECK(contains(errorOf(R"([ { "tag": 1 } ])"), "«footsteps[0]»: у звука шага нет файла"));
    CHECK(contains(errorOf(R"([ { "tag": 1, "file": "a.ogg" }, { "tag": 1, "file": "b.ogg" } ])"),
                   "«footsteps[1].tag»: тег 1 уже есть"));
    CHECK(contains(errorOf(R"([ { "file": "a.ogg", "volume": 120 } ])"), "«footsteps[0].volume»"));
}

TEST_CASE("Пресеты эффектов и акустика проекта в system.json (M15c)") {
    const auto plain = parseSystem(bytes(R"({ "format": "rccfrg.system", "version": 1 })"), "system.json");
    REQUIRE_MESSAGE(plain.ok(), plain.error);
    const AudioSystemDef& standard = plain.value->audio;
    CHECK(standard.effects.empty());
    CHECK(standard.effectPresets().size() == 6);
    REQUIRE(standard.effectPreset("cave") != nullptr);
    CHECK(*standard.effectPreset("cave") == *defaultEffectPreset("cave"));
    CHECK(standard.effectPreset("cave")->echoDelay > 0);
    CHECK(standard.effectPreset("cellar") == nullptr);
    CHECK_FALSE(standard.acoustics.active()); // акустики по умолчанию нет

    const auto custom = parseSystem(bytes(R"({ "format": "rccfrg.system", "version": 1, "audio": {
        "effects": [ { "id": "cave", "reverb": { "level": 20 } },
                     { "id": "cellar", "name": "Погреб", "echo": { "delay": 200, "level": 30 }, "eq": { "gain": -3.5 } } ],
        "acoustics": { "preset": "cellar", "share": 40 } } })"),
                                    "system.json");
    REQUIRE_MESSAGE(custom.ok(), custom.error);
    const AudioSystemDef& audio = custom.value->audio;
    REQUIRE(audio.effectPreset("cave") != nullptr);
    CHECK(audio.effectPreset("cave")->reverbLevel == 20); // правка стандартного
    CHECK(audio.effectPreset("cave")->echoDelay == 0); // поля, которых нет, — по умолчанию, а не стандартного
    const std::vector<EffectPresetDef> all = audio.effectPresets();
    REQUIRE(all.size() == 7);
    CHECK(all[2].id == "cave");
    CHECK(all[2].reverbLevel == 20);
    CHECK(all[6].id == "cellar");
    CHECK(all[6].name == "Погреб");
    CHECK(all[6].echoDelay == 200);
    CHECK(all[6].eqGain == doctest::Approx(-3.5));
    CHECK(audio.acoustics == AcousticsDef{"cellar", 40});
    // Запись описанием — без значений по умолчанию, во вложенных объектах.
    CHECK(toJson(all[6]).dump() ==
          R"({"echo":{"delay":200,"level":30},"eq":{"gain":-3.5},"id":"cellar","name":"Погреб"})");

    const auto errorOf = [](std::string_view audioBlock) {
        return parseSystem(bytes(std::string(R"({ "format": "rccfrg.system", "version": 1, "audio": )") +
                                 std::string(audioBlock) + " }"),
                           "system.json")
            .error;
    };
    CHECK(contains(errorOf(R"({ "effects": [ { "id": "a" }, { "id": "a" } ] })"),
                   "«audio.effects[1].id»: пресет эффектов \"a\" уже есть"));
    CHECK(contains(errorOf(R"({ "effects": [ { "id": "пещера" } ] })"), "«audio.effects[0]»: ID пресета эффектов"));
    CHECK(contains(errorOf(R"({ "effects": [ { "name": "Без ID" } ] })"), "«audio.effects[0]»"));
    CHECK(contains(errorOf(R"({ "effects": [ { "id": "a", "echo": { "delay": 2000 } } ] })"),
                   "«audio.effects[0].echo.delay»"));
    CHECK(contains(errorOf(R"({ "acoustics": { "preset": "nope" } })"),
                   "«audio.acoustics.preset»: пресета эффектов \"nope\" нет"));
    CHECK(contains(errorOf(R"({ "acoustics": { "preset": "room", "share": 150 } })"), "«audio.acoustics.share»"));
    std::string many = R"({ "effects": [ )";
    for (int i = 0; i <= kMaxEffectPresets; ++i) {
        many += (i > 0 ? ", " : "") + std::string(R"({ "id": "p)") + std::to_string(i) + R"(" })";
    }
    CHECK(contains(errorOf(many + " ] }"), "пресетов эффектов больше 32"));
}
