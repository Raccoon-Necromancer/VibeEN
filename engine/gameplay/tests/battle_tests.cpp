#include <rccfrg/gameplay/battle/battle.hpp>
#include <rccfrg/gameplay/party.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <functional>
#include <map>
#include <span>
#include <string>
#include <string_view>

using namespace rccfrg;
using namespace rccfrg::gameplay;
using namespace rccfrg::gameplay::battle;

namespace {

std::span<const std::uint8_t> bytes(std::string_view text) {
    return {reinterpret_cast<const std::uint8_t*>(text.data()), text.size()};
}

template <typename T>
T value(data::LoadResult<T> result) {
    REQUIRE_MESSAGE(result.ok(), result.error);
    return std::move(*result.value);
}

// Подмена движка выражений: формулы — функции C++ по тексту. Индексы — таблица по умолчанию:
// mhp 0, mmp 1, atk 2, def 3, mat 4, mdf 5, agi 6, luk 7, hp 8, mp 9, level 10.
class FakeFormulas final : public FormulaEngine {
public:
    using Fn = std::function<double(const FormulaValues&, const FormulaValues&)>;
    std::map<std::string, Fn, std::less<>> formulas{
        {"attack", [](const FormulaValues& u, const FormulaValues& t) { return u[2] * 4 - t[3] * 2; }},
        {"heal", [](const FormulaValues& u, const FormulaValues&) { return u[4] * 2 + 20; }},
        {"fixed10", [](const FormulaValues&, const FormulaValues&) { return 10.0; }},
    };
    int evaluated = 0;

    std::string compile(const std::string& source) override {
        return formulas.contains(source) ? std::string() : "нет такой формулы";
    }
    std::optional<double> evaluate(const std::string& source, const FormulaScope& scope) override {
        ++evaluated;
        const auto it = formulas.find(source);
        if (it == formulas.end() || scope.user == nullptr || scope.target == nullptr) {
            return std::nullopt;
        }
        return it->second(*scope.user, *scope.target);
    }
};

// Енот (атака 20) и Енотёнок; слайм (HP 30, защита 5) — 70 урона за удар ±0 → один удар;
// громила (HP 999, атака 200) — партия падает. Опыт: класс — 10 до 2-го уровня.
data::Database testDatabase() {
    data::Database db;
    db.classes = value(data::parseClasses(bytes(R"({ "format": "rccfrg.classes", "version": 1, "classes": [
      { "id": 1, "name": "c", "exp": { "base": 10, "growth": 10 },
        "params": { "maxHp": { "base": 100, "growth": 10 }, "maxMp": { "base": 20, "growth": 2 },
                    "attack": { "base": 20 }, "defense": { "base": 10 }, "magicAttack": { "base": 10 },
                    "magicDefense": { "base": 5 }, "agility": { "base": 10 }, "luck": { "base": 3 } } } ] })"),
                                          "classes.json"));
    db.actors = value(data::parseActors(bytes(R"({ "format": "rccfrg.actors", "version": 1, "actors": [
      { "id": 1, "name": "Енот", "class": 1, "skills": [2, 3] },
      { "id": 2, "name": "Енотёнок", "class": 1 } ] })"),
                                        "actors.json"));
    db.items = value(data::parseItems(bytes(R"({ "format": "rccfrg.items", "version": 1, "items": [
      { "id": 1, "name": "Морковка", "effects": [ { "type": "recover-hp", "value": 40 } ] },
      { "id": 2, "name": "Колокольчик", "occasion": "menu" } ] })"),
                                      "items.json"));
    db.skills = value(data::parseSkills(bytes(R"({ "format": "rccfrg.skills", "version": 1, "skills": [
      { "id": 1, "name": "Атака", "message": "{user} атакует!", "damage": { "type": "hp-damage", "formula": "attack",
        "variance": 0 } },
      { "id": 2, "name": "Лечение", "mpCost": 8, "scope": "ally",
        "damage": { "type": "hp-recover", "formula": "heal", "variance": 0 } },
      { "id": 3, "name": "Вихрь", "mpCost": 50, "scope": "all-enemies",
        "damage": { "type": "hp-damage", "formula": "fixed10", "variance": 0 } },
      { "id": 4, "name": "Удар громилы", "damage": { "type": "hp-damage", "formula": "attack", "variance": 0 } } ] })"),
                                       "skills.json"));
    db.enemies = value(data::parseEnemies(bytes(R"({ "format": "rccfrg.enemies", "version": 1, "enemies": [
      { "id": 1, "name": "Слайм", "params": { "maxHp": 30, "maxMp": 0, "attack": 5, "defense": 5,
        "magicAttack": 1, "magicDefense": 1, "agility": 5, "luck": 1 },
        "exp": 15, "gold": 7, "drops": [ { "item": 1, "chance": 100 } ] },
      { "id": 2, "name": "Громила", "params": { "maxHp": 999, "maxMp": 0, "attack": 200, "defense": 5,
        "magicAttack": 1, "magicDefense": 1, "agility": 50, "luck": 1 },
        "actions": [ { "skill": 4 } ] },
      { "id": 3, "name": "Мешок", "params": { "maxHp": 500, "maxMp": 0, "attack": 0, "defense": 0,
        "magicAttack": 0, "magicDefense": 0, "agility": 1, "luck": 0 } } ] })"),
                                         "enemies.json"));
    db.troops = value(data::parseTroops(bytes(R"({ "format": "rccfrg.troops", "version": 1, "troops": [
      { "id": 1, "members": [ { "enemy": 1 } ] },
      { "id": 2, "members": [ { "enemy": 1 }, { "enemy": 1 } ] },
      { "id": 3, "members": [ { "enemy": 2 } ] },
      { "id": 4, "members": [ { "enemy": 3 } ] },
      { "id": 5, "members": [ { "enemy": 1 }, { "enemy": 1 }, { "enemy": 1 }, { "enemy": 1 }, { "enemy": 1 },
                              { "enemy": 1 }, { "enemy": 1 }, { "enemy": 1 } ] } ] })"),
                                       "troops.json"));
    db.system = value(data::parseSystem(bytes(R"({ "format": "rccfrg.system", "version": 1, "party": [1, 2] })"),
                                        "system.json"));
    REQUIRE(data::validateDatabase(db).empty());
    return db;
}

struct Fixture {
    data::Database db = testDatabase();
    GameState state;
    FakeFormulas formulas;

    Fixture() { Party(state, db).setupNewGame(); }

    BattleManager make(int troop, std::uint32_t seed = 1, bool canEscape = true, bool canLose = false) {
        return BattleManager(state, db, &formulas, {troop, canEscape, canLose, seed});
    }
};

// Вести бой: бойцы партии делают choose(manager), пока бой не кончится (не больше limit шагов).
void run(BattleManager& manager, const std::function<Action(const BattleManager&)>& choose, int limit = 500) {
    for (int i = 0; i < limit && !manager.finished(); ++i) {
        if (manager.phase() == BattleManager::Phase::Input) {
            REQUIRE(manager.act(choose(manager)));
        } else {
            manager.step();
        }
    }
}

Action attackFirst(const BattleManager& manager) {
    return makeAction(ActionKind::Attack, 0, manager.targets(*manager.current(), true).front());
}

bool hasEvent(const std::vector<Event>& events, EventKind kind) {
    return std::any_of(events.begin(), events.end(), [kind](const Event& e) { return e.kind == kind; });
}

} // namespace

TEST_CASE("Очередь ходов: d20 один раз за бой, по убыванию, повторяемо с зерном") {
    Fixture f;
    BattleManager a = f.make(5, 42);
    a.start();
    const std::vector<Event> events = a.takeEvents();
    REQUIRE(events.size() >= 3);
    CHECK(events[0].kind == EventKind::Appear);
    CHECK(events[0].battlers.size() == 8);
    CHECK(events[1].kind == EventKind::Initiative);
    REQUIRE(events[1].values.size() == 10); // 2 из партии и 8 слаймов
    for (const int roll : events[1].values) {
        CHECK(roll >= 1);
        CHECK(roll <= 20);
    }
    // Очередь — все бойцы, броски не возрастают.
    const std::vector<BattlerRef>& order = a.order();
    REQUIRE(order.size() == 10);
    for (std::size_t i = 1; i < order.size(); ++i) {
        CHECK(a.battler(order[i - 1]).initiative >= a.battler(order[i]).initiative);
    }
    CHECK(events.back().kind == EventKind::Order);
    CHECK(a.battler({Side::Enemies, 0}).name == "Слайм A");
    CHECK(a.battler({Side::Enemies, 7}).name == "Слайм H");
    CHECK(f.state.battleCount() == 1);

    // То же зерно — те же броски и та же очередь.
    Fixture g;
    BattleManager b = g.make(5, 42);
    b.start();
    CHECK(b.order() == a.order());

    // Очередь держится весь бой: броски не меняются от раунда к раунду.
    const int heroRoll = a.battler({Side::Party, 0}).initiative;
    run(a, attackFirst);
    CHECK(a.battler({Side::Party, 0}).initiative == heroRoll);
    CHECK(a.round() > 1);
}

TEST_CASE("Равные броски решает «камень, ножницы, бумага»") {
    // Перебираем зёрна, пока не встретится ничья (10 бойцов на d20 — почти всегда).
    bool seenTie = false;
    for (std::uint32_t seed = 1; seed < 50 && !seenTie; ++seed) {
        Fixture f;
        BattleManager manager = f.make(5, seed);
        manager.start();
        for (const Event& event : manager.takeEvents()) {
            if (event.kind != EventKind::TieRound) {
                continue;
            }
            seenTie = true;
            REQUIRE(event.battlers.size() >= 2);
            REQUIRE(event.values.size() == event.battlers.size());
            const int roll = manager.battler(event.battlers[0]).initiative;
            for (const BattlerRef ref : event.battlers) {
                CHECK(manager.battler(ref).initiative == roll); // разыгрывают только равные
            }
            CHECK(manager.describe(event).find("Камень, ножницы, бумага") == 0);
            if (event.value == 1) {
                // Решено: показаны две разные фигуры, победитель встал раньше проигравших.
                std::vector<int> hands = event.values;
                std::sort(hands.begin(), hands.end());
                hands.erase(std::unique(hands.begin(), hands.end()), hands.end());
                CHECK(hands.size() == 2);
            }
        }
    }
    CHECK(seenTie);
}

TEST_CASE("Победа: урон по формуле, опыт каждому живому, золото, добыча, уровень") {
    Fixture f;
    BattleManager manager = f.make(2, 7);
    manager.start();
    std::vector<Event> all = manager.takeEvents();
    int damageEvents = 0;
    for (int i = 0; i < 100 && !manager.finished(); ++i) {
        if (manager.phase() == BattleManager::Phase::Input) {
            REQUIRE(manager.act(attackFirst(manager)));
        } else {
            manager.step();
        }
        for (Event& event : manager.takeEvents()) {
            if (event.kind == EventKind::Damage && event.target->side == Side::Enemies) {
                CHECK(event.value == 70); // 20 × 4 − 5 × 2 = 70 (в журнале весь урон, хоть HP у слайма 30)
                ++damageEvents;
            }
            all.push_back(std::move(event));
        }
    }
    REQUIRE(manager.phase() == BattleManager::Phase::Victory);
    CHECK(damageEvents == 2);
    CHECK(hasEvent(all, EventKind::Defeated));
    CHECK(hasEvent(all, EventKind::Victory));
    CHECK(manager.rewards().exp == 30);
    CHECK(manager.rewards().gold == 14);
    CHECK(manager.rewards().drops.size() == 2);
    CHECK(f.state.gold() == 14);
    CHECK(f.state.itemCount(data::ItemKind::Item, 1) == 2);
    // 30 опыта: 10 до 2-го, ещё 20 до 3-го → 3-й уровень у обоих живых.
    CHECK(f.state.actor(1)->level == 3);
    CHECK(f.state.actor(2)->level == 3);
    CHECK(std::count_if(all.begin(), all.end(), [](const Event& e) { return e.kind == EventKind::LevelUp; }) == 2);
    // Журнал читается.
    const auto victory = std::find_if(all.begin(), all.end(), [](const Event& e) { return e.kind == EventKind::Victory; });
    CHECK(manager.describe(*victory) == "Победа!");
    const auto use = std::find_if(all.begin(), all.end(), [](const Event& e) { return e.kind == EventKind::Use; });
    CHECK(manager.describe(*use).find(" атакует!") != std::string::npos);
}

TEST_CASE("Выбывший не получает опыта, выбывшая цель заменяется") {
    Fixture f;
    f.state.actor(2)->hp = 0; // Енотёнок без сил с начала боя
    BattleManager manager = f.make(2, 3);
    manager.start();
    // Сначала добить слайма A, потом бить его же — удар уйдёт в слайма B.
    run(manager, [](const BattleManager&) {
        return makeAction(ActionKind::Attack, 0, BattlerRef{Side::Enemies, 0});
    });
    REQUIRE(manager.phase() == BattleManager::Phase::Victory);
    CHECK(f.state.actor(1)->level == 3);
    CHECK(f.state.actor(2)->level == 1);
    CHECK(f.state.actor(2)->hp == 0);
}

TEST_CASE("Поражение: без canLose партия без сил, с canLose — 1 HP") {
    SUBCASE("без canLose") {
        Fixture f;
        BattleManager manager = f.make(3, 5);
        manager.start();
        run(manager, [](const BattleManager&) { return makeAction(ActionKind::Guard); });
        REQUIRE(manager.phase() == BattleManager::Phase::Defeat);
        CHECK(f.state.actor(1)->hp == 0);
        CHECK(f.state.actor(2)->hp == 0);
        CHECK(manager.rewards().exp == 0);
    }
    SUBCASE("с canLose") {
        Fixture f;
        BattleManager manager = f.make(3, 5, true, true);
        manager.start();
        run(manager, [](const BattleManager&) { return makeAction(ActionKind::Guard); });
        REQUIRE(manager.phase() == BattleManager::Phase::Defeat);
        CHECK(f.state.actor(1)->hp == 1);
        CHECK(f.state.actor(2)->hp == 1);
    }
}

TEST_CASE("Защита вдвое уменьшает урон до своего следующего хода") {
    Fixture f;
    f.db.classes[0].params[static_cast<std::size_t>(data::Param::MaxHp)].base = 2000;
    Party(f.state, f.db).recoverAll(data::kWholeParty);
    // Громила: 200 × 4 − 10 × 2 = 780 урона, под защитой — 390.
    BattleManager manager = f.make(3, 11);
    manager.start();
    std::vector<int> damage;
    for (int i = 0; i < 40 && !manager.finished() && damage.size() < 4; ++i) {
        if (manager.phase() == BattleManager::Phase::Input) {
            REQUIRE(manager.act(makeAction(ActionKind::Guard)));
        } else {
            manager.step();
        }
        for (const Event& event : manager.takeEvents()) {
            if (event.kind == EventKind::Damage) {
                damage.push_back(event.value);
            }
        }
    }
    REQUIRE_FALSE(damage.empty());
    for (const int value : damage) {
        // Первый удар может прийти до того, как цель успела защититься.
        CHECK((value == 390 || value == 780));
    }
    CHECK(std::count(damage.begin(), damage.end(), 390) >= 1);
}

TEST_CASE("Навыки и предметы: MP, цели, расход предмета") {
    Fixture f;
    f.state.setItemCount(data::ItemKind::Item, 1, 2);
    f.state.setItemCount(data::ItemKind::Item, 2, 1);
    f.state.actor(2)->hp = 50;
    BattleManager manager = f.make(4, 9); // мешок с 500 HP и атакой 0
    manager.start();
    // Ждём ход Енота.
    for (int i = 0; i < 20; ++i) {
        if (manager.phase() == BattleManager::Phase::Input && manager.current()->index == 0) {
            break;
        }
        if (manager.phase() == BattleManager::Phase::Input) {
            REQUIRE(manager.act(makeAction(ActionKind::Guard)));
        } else {
            manager.step();
        }
    }
    REQUIRE(manager.phase() == BattleManager::Phase::Input);
    const BattlerRef hero{Side::Party, 0};
    CHECK(manager.skills(hero) == std::vector<int>{2, 3});
    CHECK(manager.canUseSkill(hero, 2));
    CHECK_FALSE(manager.canUseSkill(hero, 3)); // 50 MP нет
    CHECK_FALSE(manager.act(makeAction(ActionKind::Skill, 3)));
    CHECK(manager.battleItems() == std::vector<int>{1}); // колокольчик — только в меню
    CHECK_FALSE(manager.act(makeAction(ActionKind::Item, 2, BattlerRef{Side::Party, 1})));
    CHECK(manager.targets(hero, false).size() == 2);
    CHECK(manager.targets(hero, true).size() == 1);

    (void)manager.takeEvents();
    // Лечение Енотёнка: 10 × 2 + 20 = 40 HP, −8 MP.
    REQUIRE(manager.act(makeAction(ActionKind::Skill, 2, BattlerRef{Side::Party, 1})));
    CHECK(f.state.actor(2)->hp == 90);
    CHECK(f.state.actor(1)->mp == 12);
    const std::vector<Event> events = manager.takeEvents();
    REQUIRE(events.size() == 2);
    CHECK(manager.describe(events[0]) == "Енот: Лечение!");
    CHECK(manager.describe(events[1]) == "Енотёнок восстанавливает 40 HP.");

    // Следующий ход партии — морковка.
    for (int i = 0; i < 20 && manager.phase() != BattleManager::Phase::Input; ++i) {
        manager.step();
    }
    REQUIRE(manager.phase() == BattleManager::Phase::Input);
    REQUIRE(manager.act(makeAction(ActionKind::Item, 1, BattlerRef{Side::Party, 1})));
    CHECK(f.state.itemCount(data::ItemKind::Item, 1) == 1);
    CHECK(f.state.actor(2)->hp == 100); // 90 + 40, но не больше макс. HP
}

TEST_CASE("Побег: нельзя без canEscape, удаётся со временем") {
    SUBCASE("без canEscape") {
        Fixture f;
        BattleManager manager = f.make(4, 2, false);
        manager.start();
        while (manager.phase() != BattleManager::Phase::Input) {
            manager.step();
        }
        CHECK_FALSE(manager.canAct(makeAction(ActionKind::Escape)));
        CHECK_FALSE(manager.act(makeAction(ActionKind::Escape)));
    }
    SUBCASE("с canEscape") {
        Fixture f;
        BattleManager manager = f.make(4, 2);
        manager.start();
        run(manager, [](const BattleManager&) { return makeAction(ActionKind::Escape); });
        CHECK(manager.phase() == BattleManager::Phase::Escaped);
        CHECK(manager.rewards().exp == 0);
    }
}

TEST_CASE("Целые бои повторяемы с зерном") {
    const auto play = [](std::uint32_t seed) {
        Fixture f;
        BattleManager manager = f.make(5, seed);
        manager.start();
        std::string log;
        for (int i = 0; i < 500 && !manager.finished(); ++i) {
            if (manager.phase() == BattleManager::Phase::Input) {
                REQUIRE(manager.act(attackFirst(manager)));
            } else {
                manager.step();
            }
            for (const Event& event : manager.takeEvents()) {
                log += manager.describe(event) + "\n";
            }
        }
        return log;
    };
    const std::string first = play(123);
    CHECK(first == play(123));
    CHECK(first != play(124));
    CHECK(first.find("Победа!") != std::string::npos);
}

TEST_CASE("Группы нет — бой сразу кончается") {
    Fixture f;
    BattleManager manager = f.make(77);
    manager.start();
    CHECK(manager.phase() == BattleManager::Phase::Victory);
    CHECK(manager.rewards().exp == 0);
}
