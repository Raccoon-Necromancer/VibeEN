#include <rccfrg/gameplay/battle/battle.hpp>
#include <rccfrg/gameplay/events.hpp>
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

template <typename T> T value(data::LoadResult<T> result) {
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
    db.system = value(
        data::parseSystem(bytes(R"({ "format": "rccfrg.system", "version": 1, "party": [1, 2] })"), "system.json"));
    REQUIRE(data::validateDatabase(db).message.empty());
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
    const auto victory =
        std::find_if(all.begin(), all.end(), [](const Event& e) { return e.kind == EventKind::Victory; });
    CHECK(manager.describe(*victory) == "Победа!");
    const auto use = std::find_if(all.begin(), all.end(), [](const Event& e) { return e.kind == EventKind::Use; });
    CHECK(manager.describe(*use).find(" атакует!") != std::string::npos);
    // Две морковки (по одной с каждого слайма) — одна строка с числом.
    std::vector<const Event*> drops;
    for (const Event& event : all) {
        if (event.kind == EventKind::Drop) {
            drops.push_back(&event);
        }
    }
    REQUIRE(drops.size() == 1);
    CHECK(drops[0]->value == 2);
    CHECK(manager.describe(*drops[0]) == "Добыча: Морковка ×2");
    Event single = *drops[0];
    single.value = 1;
    CHECK(manager.describe(single) == "Добыча: Морковка");
}

TEST_CASE("Хуки плагинов в бою (M6c): начало, урон, конец с наградами и потерями") {
    // Плагин: урон врагам — вдвое меньше, конец боя запоминается.
    struct Hooks : PluginHost {
        int starts = 0;
        int damages = 0;
        std::optional<BattleEndInfo> end;
        std::optional<std::string> runCommand(const std::string&, const std::string&,
                                              const PluginCallContext&) override {
            return std::nullopt;
        }
        void runScript(const std::string&, const PluginCallContext&) override {}
        int modifyDamage(const DamageInfo& info) override {
            ++damages;
            CHECK(!info.user.name.empty());
            CHECK(info.type == "hp-damage");
            return info.target.enemy ? info.value / 2 : info.value;
        }
    } hooks;
    // Начало и конец боя — события шины (шаг M12e).
    const core::Subscription startSubscription =
        core::events().subscribe<BattleStartInfo>([&](const BattleStartInfo& info) {
            ++hooks.starts;
            CHECK(info.troopId == 2);
        });
    const core::Subscription endSubscription =
        core::events().subscribe<BattleEndInfo>([&](const BattleEndInfo& info) { hooks.end = info; });
    std::vector<EnemyKilled> kills;
    const core::Subscription killSubscription =
        core::events().subscribe<EnemyKilled>([&](const EnemyKilled& killed) { kills.push_back(killed); });
    Fixture f;
    BattleManager manager(f.state, f.db, &f.formulas, {2, true, false, 7}, {}, {}, {nullptr, &hooks});
    manager.start();
    CHECK(hooks.starts == 1);
    std::vector<Event> all;
    run(manager, [&](const BattleManager& m) { return attackFirst(m); });
    for (Event& event : manager.takeEvents()) {
        if (event.kind == EventKind::Damage && event.target->side == Side::Enemies) {
            CHECK(event.value == 35); // 70 / 2 — так решил плагин
        }
    }
    REQUIRE(manager.phase() == BattleManager::Phase::Victory);
    CHECK(hooks.damages >= 2);
    REQUIRE(hooks.end);
    CHECK(hooks.end->outcome == "win");
    CHECK(hooks.end->gold == 14);
    CHECK(hooks.end->exp == 30);
    CHECK(hooks.end->partyKnockouts == 0);
    CHECK(hooks.end->turns >= 1);
    // Каждый враг группы побеждён — по событию на каждого (шаг M12e).
    REQUIRE_FALSE(kills.empty());
    for (const EnemyKilled& killed : kills) {
        CHECK(killed.troopId == 2);
        CHECK(killed.enemyId > 0);
    }
}

TEST_CASE("Выбывший не получает опыта, выбывшая цель заменяется") {
    Fixture f;
    f.state.actor(2)->hp = 0; // Енотёнок без сил с начала боя
    BattleManager manager = f.make(2, 3);
    manager.start();
    // Сначала добить слайма A, потом бить его же — удар уйдёт в слайма B.
    run(manager, [](const BattleManager&) { return makeAction(ActionKind::Attack, 0, BattlerRef{Side::Enemies, 0}); });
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

TEST_CASE("Ходы состояния, наложенного до боя, бросаются в начале и не затираются (M7a)") {
    Fixture f;
    f.db.states = value(data::parseStates(bytes(R"({ "format": "rccfrg.states", "version": 1, "states": [
      { "id": 2, "name": "Яд", "slip": { "hp": -10 }, "turns": { "min": 4, "max": 6 } } ] })"),
                                          "states.json"));
    const data::StateDef* poison = f.db.state(2);
    REQUIRE(poison != nullptr);
    f.state.actor(1)->states.push_back({poison->id, 0, 0});
    BattleManager manager = f.make(1, 7);
    manager.start();
    // Боевые события группы берут состояния из GameState (syncFromState): ходы должны быть и там.
    const auto& states = f.state.actor(1)->states;
    REQUIRE(states.size() == 1);
    CHECK(states.front().turns >= poison->minTurns);
}

TEST_CASE("Бой с пустой партией (все убраны событием) — сразу поражение, без падения") {
    // M7a: экран боя раскладывал список навыков «текущего» бойца, а battler() бросал out_of_range.
    Fixture f;
    f.state.setParty({});
    BattleManager manager = f.make(1, 3);
    manager.start();
    CHECK(manager.skills(BattlerRef{}).empty());
    CHECK_FALSE(manager.current().has_value());
    run(manager, [](const BattleManager&) { return makeAction(ActionKind::Guard); });
    CHECK(manager.phase() == BattleManager::Phase::Defeat);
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

namespace {

// База M4b поверх тестовой: состояния, стихия «природа», навыки с эффектами, жук, «живая роса»,
// группы с боевыми событиями.
struct StatesFixture {
    data::Database db = [] {
        data::Database base = testDatabase();
        base.states = value(data::parseStates(bytes(R"({ "format": "rccfrg.states", "version": 1, "states": [
          { "id": 1, "name": "Без сил", "restriction": "cannot-act" },
          { "id": 2, "name": "Яд", "slip": { "hp": -10 }, "turns": { "min": 3 } },
          { "id": 3, "name": "Сон", "restriction": "cannot-act", "removeByDamage": 100, "turns": { "min": 5 },
            "removeAtBattleEnd": true },
          { "id": 4, "name": "Бодрость", "turns": { "min": 2 }, "removeAtBattleEnd": true,
            "traits": [ { "type": "initiative", "value": 30 } ] },
          { "id": 5, "name": "Растерянность", "restriction": "attack-ally", "turns": { "min": 1 } },
          { "id": 6, "name": "Ловкость", "traits": [ { "type": "evasion", "value": 100 } ] } ] })"),
                                              "states.json"));
        base.system.battle.knockoutState = 1;
        base.skills[0].hitType = data::HitType::Physical; // атака — физическая: есть уклонение
        base.system.elements = {{"nature", "Природа"}};
        auto skills = value(data::parseSkills(bytes(R"({ "format": "rccfrg.skills", "version": 1, "skills": [
          { "id": 5, "name": "Яд", "effects": [ { "type": "add-state", "state": 2 } ] },
          { "id": 6, "name": "Колыбельная", "scope": "all-enemies", "effects": [ { "type": "add-state", "state": 3 } ] },
          { "id": 7, "name": "Шипы", "damage": { "type": "hp-damage", "formula": "fixed10", "variance": 0, "element": "nature" } },
          { "id": 8, "name": "Бодрость", "scope": "user", "effects": [ { "type": "add-state", "state": 4 } ] },
          { "id": 9, "name": "Сила", "scope": "user", "effects": [ { "type": "buff", "param": "attack", "turns": 2 } ] } ] })"),
                                              "skills.json"));
        base.skills.insert(base.skills.end(), skills.begin(), skills.end());
        base.actors[0].skills = {5, 6, 7, 8, 9};
        auto items = value(data::parseItems(bytes(R"({ "format": "rccfrg.items", "version": 1, "items": [
          { "id": 3, "name": "Живая роса", "scope": "dead-actor",
            "effects": [ { "type": "remove-state", "state": 1 }, { "type": "recover-hp", "percent": 50 } ] } ] })"),
                                            "items.json"));
        base.items.insert(base.items.end(), items.begin(), items.end());
        auto enemies = value(data::parseEnemies(bytes(R"({ "format": "rccfrg.enemies", "version": 1, "enemies": [
          { "id": 4, "name": "Жук", "params": { "maxHp": 500, "maxMp": 0, "attack": 0, "defense": 0, "magicAttack": 0,
            "magicDefense": 0, "agility": 1, "luck": 0 }, "exp": 40,
            "traits": [ { "type": "element-rate", "element": "nature", "percent": 200 } ] },
          { "id": 5, "name": "Тень", "params": { "maxHp": 500, "maxMp": 0, "attack": 0, "defense": 0, "magicAttack": 0,
            "magicDefense": 0, "agility": 1, "luck": 0 }, "exp": 7,
            "traits": [ { "type": "evasion", "value": 100 } ] } ] })"),
                                                "enemies.json"));
        base.enemies.insert(base.enemies.end(), enemies.begin(), enemies.end());
        auto troops = value(data::parseTroops(bytes(R"({ "format": "rccfrg.troops", "version": 1, "troops": [
          { "id": 10, "members": [ { "enemy": 4 } ] },
          { "id": 11, "members": [ { "enemy": 5 } ] },
          { "id": 12, "members": [ { "enemy": 4 }, { "enemy": 5 } ], "pages": [
            { "conditions": { "turn": { "a": 0 } }, "commands": [ { "cmd": "text", "text": "Жжж!" } ] },
            { "conditions": { "enemyHp": { "enemy": 1, "max": 99 } }, "span": "moment",
              "commands": [ { "cmd": "enemy-escape", "enemy": 1 } ] } ] } ] })"),
                                              "troops.json", &base));
        base.troops.insert(base.troops.end(), troops.begin(), troops.end());
        REQUIRE(data::validateDatabase(base).message.empty());
        return base;
    }();
    GameState state;
    FakeFormulas formulas;

    StatesFixture() {
        Party(state, db).setupNewGame();
        state.actor(1)->mp = 999;
        state.actor(2)->mp = 999;
    }

    BattleManager make(int troop, std::uint32_t seed = 1) {
        return BattleManager(state, db, &formulas, {troop, true, false, seed});
    }
};

// Дойти до хода Енота (остальные бойцы партии защищаются). false — бой кончился раньше.
bool untilHero(BattleManager& manager) {
    for (int i = 0; i < 200 && !manager.finished(); ++i) {
        if (manager.eventRunning()) {
            manager.messages().answer(-1);
            manager.updateEvent();
            continue;
        }
        if (manager.phase() == BattleManager::Phase::Input) {
            if (manager.current()->index == 0) {
                return true;
            }
            REQUIRE(manager.act(makeAction(ActionKind::Guard)));
        } else {
            manager.step();
        }
    }
    return false;
}

int count(const std::vector<Event>& events, EventKind kind) {
    return static_cast<int>(
        std::count_if(events.begin(), events.end(), [kind](const Event& e) { return e.kind == kind; }));
}

} // namespace

TEST_CASE("Состояния в бою: яд каждый ход, сон пропускает ход и снимается уроном") {
    StatesFixture f;
    BattleManager manager = f.make(10, 4);
    manager.start();
    const BattlerRef beetle{Side::Enemies, 0};
    REQUIRE(untilHero(manager));
    (void)manager.takeEvents();
    REQUIRE(manager.act(makeAction(ActionKind::Skill, 5, beetle)));
    CHECK(manager.battler(beetle).hasState(2));
    std::vector<Event> events = manager.takeEvents();
    CHECK(count(events, EventKind::StateAdded) == 1);
    CHECK(manager.describe(events.back()) == "Жук: Яд!");

    // Ход жука: в конце — 10 % от 500.
    REQUIRE(untilHero(manager));
    events = manager.takeEvents();
    const auto slip = std::find_if(events.begin(), events.end(), [](const Event& e) {
        return e.kind == EventKind::Damage && e.target && e.target->side == Side::Enemies;
    });
    REQUIRE(slip != events.end());
    CHECK(slip->value == 50);
    CHECK(manager.battler(beetle).hp == 450);

    // Колыбельная — жук спит и пропускает ход.
    REQUIRE(manager.act(makeAction(ActionKind::Skill, 6)));
    CHECK(manager.battler(beetle).hasState(3));
    REQUIRE(untilHero(manager));
    events = manager.takeEvents();
    CHECK(count(events, EventKind::StatePersist) == 1);
    CHECK(manager.battler(beetle).hasState(3));
    // Удар будит (снятие от урона 100 %).
    REQUIRE(manager.act(makeAction(ActionKind::Attack, 0, beetle)));
    CHECK_FALSE(manager.battler(beetle).hasState(3));
    events = manager.takeEvents();
    CHECK(count(events, EventKind::StateRemoved) == 1);
}

TEST_CASE("«Без сил» в бою: выбывший не ходит, «живая роса» поднимает") {
    StatesFixture f;
    Party(f.state, f.db).changeHp(2, -1000, true);
    REQUIRE(f.state.actor(2)->hasState(1));
    f.state.setItemCount(data::ItemKind::Item, 3, 1);
    BattleManager manager = f.make(10, 2);
    manager.start();
    REQUIRE(untilHero(manager));
    const BattlerRef hero{Side::Party, 0};
    const BattlerRef kit{Side::Party, 1};
    CHECK_FALSE(manager.battler(kit).alive());
    CHECK(manager.targets(hero, false).size() == 1);
    REQUIRE(manager.targets(hero, false, true) == std::vector<BattlerRef>{kit});
    CHECK(manager.revives(f.db.item(3)->effects));
    REQUIRE(manager.act(makeAction(ActionKind::Item, 3, kit)));
    CHECK(manager.battler(kit).alive());
    CHECK_FALSE(f.state.actor(2)->hasState(1));
    CHECK(f.state.actor(2)->hp == 1 + manager.battler(kit).maxHp() / 2);
}

TEST_CASE("Поднимающий предмет на живых не действует") {
    StatesFixture f;
    Party(f.state, f.db).changeHp(1, -50, false); // Енот ранен, но жив
    const int hp = f.state.actor(1)->hp;
    f.state.setItemCount(data::ItemKind::Item, 3, 1);
    BattleManager manager = f.make(10, 2);
    manager.start();
    REQUIRE(untilHero(manager));
    const BattlerRef hero{Side::Party, 0};
    CHECK(manager.targets(hero, false, true).empty()); // выбывших нет
    (void)manager.takeEvents();
    REQUIRE(manager.act(makeAction(ActionKind::Item, 3, hero)));
    const std::vector<Event> events = manager.takeEvents();
    CHECK(hasEvent(events, EventKind::NoEffect));
    CHECK_FALSE(hasEvent(events, EventKind::Recover));
    CHECK(manager.battler(hero).hp == hp);
}

TEST_CASE("Стихии, уклонение, усиления") {
    SUBCASE("урон по стихии ×200 %") {
        StatesFixture f;
        BattleManager manager = f.make(10, 5);
        manager.start();
        REQUIRE(untilHero(manager));
        REQUIRE(manager.act(makeAction(ActionKind::Skill, 7, BattlerRef{Side::Enemies, 0})));
        CHECK(manager.battler({Side::Enemies, 0}).hp == 500 - 20);
    }
    SUBCASE("уклонение 100 % — физический удар не проходит") {
        StatesFixture f;
        BattleManager manager = f.make(11, 5);
        manager.start();
        REQUIRE(untilHero(manager));
        (void)manager.takeEvents();
        REQUIRE(manager.act(makeAction(ActionKind::Attack, 0, BattlerRef{Side::Enemies, 0})));
        const std::vector<Event> events = manager.takeEvents();
        CHECK((count(events, EventKind::Evade) + count(events, EventKind::Miss)) == 1);
        CHECK(manager.battler({Side::Enemies, 0}).hp == 500);
    }
    SUBCASE("усиление атаки +25 % на 2 хода") {
        StatesFixture f;
        BattleManager manager = f.make(10, 6);
        manager.start();
        REQUIRE(untilHero(manager));
        const BattlerRef hero{Side::Party, 0};
        const int attack = manager.battler(hero).param(data::Param::Attack);
        REQUIRE(manager.act(makeAction(ActionKind::Skill, 9)));
        // Ход «Силы» сам считается: 2 хода — этот и следующий.
        CHECK(manager.battler(hero).param(data::Param::Attack) == attack * 5 / 4);
        REQUIRE(untilHero(manager));
        REQUIRE(manager.act(makeAction(ActionKind::Guard)));
        const std::vector<Event> events = manager.takeEvents();
        CHECK(count(events, EventKind::BuffEnded) == 1);
        CHECK(manager.battler(hero).param(data::Param::Attack) == attack);
    }
}

TEST_CASE("Инициатива: состояние меняет место со следующего раунда, снятие — не меняет") {
    // Ищем зерно, где Енот ходит не первым.
    for (std::uint32_t seed = 1; seed < 100; ++seed) {
        StatesFixture f;
        BattleManager manager = f.make(10, seed);
        manager.start();
        if (manager.order().front() == BattlerRef{Side::Party, 0}) {
            continue;
        }
        REQUIRE(untilHero(manager));
        REQUIRE(manager.act(makeAction(ActionKind::Skill, 8)));
        const BattlerRef hero{Side::Party, 0};
        CHECK(manager.battler(hero).initiativeBonus == 30);
        const int round = manager.round();
        REQUIRE(untilHero(manager));
        CHECK(manager.round() == round + 1);
        CHECK(manager.order().front() == hero);
        // «Бодрость» проходит (2 хода), а место в очереди остаётся.
        for (int i = 0; i < 4; ++i) {
            REQUIRE(manager.act(makeAction(ActionKind::Guard)));
            REQUIRE(untilHero(manager));
        }
        CHECK_FALSE(manager.battler(hero).hasState(4));
        CHECK(manager.battler(hero).initiativeBonus == 30);
        CHECK(manager.order().front() == hero);
        return;
    }
    FAIL("не нашлось зерна, где Енот ходит не первым");
}

TEST_CASE("«Атакует союзника»: растерянный бьёт своих") {
    StatesFixture f;
    REQUIRE(Party(f.state, f.db).addState(2, 5));
    BattleManager manager = f.make(10, 3);
    manager.start();
    const int heroHp = f.state.actor(1)->hp;
    for (int i = 0; i < 50 && !manager.finished(); ++i) {
        if (manager.phase() == BattleManager::Phase::Input) {
            REQUIRE(manager.current()->index == 0); // Енотёнок команд не ждёт
            REQUIRE(manager.act(makeAction(ActionKind::Guard)));
        } else {
            manager.step();
        }
        if (!f.state.actor(2)->hasState(5)) {
            break;
        }
    }
    // Растерянный Енотёнок ударил Енота (атака 20 × 4 − защита 10 × 2 = 60, Енот защищался — 30 или 60).
    const int lost = heroHp - f.state.actor(1)->hp;
    CHECK((lost == 60 || lost == 30));
}

TEST_CASE("Боевые события группы: сообщение в начале боя, побег врага по HP") {
    StatesFixture f;
    BattleManager manager = f.make(12, 7);
    manager.start();
    // Страница «ход 0»: окно сообщений, бой ждёт.
    REQUIRE(manager.eventRunning());
    REQUIRE(manager.messages().isOpen());
    CHECK(manager.messages().request().text == "Жжж!");
    manager.step();
    CHECK(manager.phase() == BattleManager::Phase::Turn);
    manager.messages().answer(-1);
    manager.updateEvent();
    CHECK_FALSE(manager.eventRunning());

    // Удар по Тени (уклоняется всегда) — не попал; «Шипы» (стихия) по ней — урон, HP ≤ 99 % → она сбегает.
    REQUIRE(untilHero(manager));
    REQUIRE(manager.act(makeAction(ActionKind::Skill, 7, BattlerRef{Side::Enemies, 1})));
    std::vector<Event> events = manager.takeEvents();
    CHECK(count(events, EventKind::EnemyEscape) == 1);
    CHECK(manager.battler({Side::Enemies, 1}).escaped);
    CHECK_FALSE(manager.battler({Side::Enemies, 1}).alive());
    // Добить жука — победа, опыт только за жука.
    run(
        manager,
        [](const BattleManager& m) { return makeAction(ActionKind::Skill, 7, m.targets(*m.current(), true).front()); },
        2000);
    REQUIRE(manager.phase() == BattleManager::Phase::Victory);
    CHECK(manager.rewards().exp == 40);
}

TEST_CASE("Состояния «до конца боя» снимаются после победы, яд остаётся") {
    StatesFixture f;
    REQUIRE(Party(f.state, f.db).addState(1, 2));
    BattleManager manager = f.make(1, 9);
    manager.start();
    REQUIRE(untilHero(manager));
    REQUIRE(manager.act(makeAction(ActionKind::Skill, 8)));
    CHECK(f.state.actor(1)->hasState(4));
    run(manager, attackFirst);
    REQUIRE(manager.phase() == BattleManager::Phase::Victory);
    CHECK_FALSE(f.state.actor(1)->hasState(4));
    CHECK(f.state.actor(1)->hasState(2));
    CHECK(f.state.actor(1)->states.front().turns == 0); // ходы бросятся в следующем бою
}

TEST_CASE("Автобой: партия побеждает сама, раненого лечат") {
    Fixture f;
    BattleManager manager = f.make(5, 9); // восемь слаймов
    manager.start();
    int actions = 0;
    bool healed = false;
    for (int i = 0; i < 2000 && !manager.finished(); ++i) {
        if (manager.phase() == BattleManager::Phase::Input) {
            const BattlerRef who = *manager.current();
            // Енотёнок тяжело ранен до первого хода (кто ходит первым — решает бросок инициативы) — Енот (у него
            // «Лечение») лечит его.
            if (actions == 0) {
                data::ChangeHpCommand wound;
                wound.target = {false, 2};
                wound.delta = 20 - manager.party()[1].hp;
                manager.eventChangeHp(wound);
                REQUIRE(manager.party()[1].hp == 20);
            }
            const Action action = manager.autoAction(who);
            CHECK(manager.canAct(action));
            if (action.kind == ActionKind::Skill && action.id == 2) {
                REQUIRE(action.target.has_value());
                CHECK(action.target->index == 1);
                healed = true;
            }
            REQUIRE(manager.act(action));
            ++actions;
        } else {
            manager.step();
        }
    }
    CHECK(manager.phase() == BattleManager::Phase::Victory);
    CHECK(healed);
    CHECK(actions > 0);
}
