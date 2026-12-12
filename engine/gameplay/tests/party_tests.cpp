#include <rccfrg/gameplay/event_interpreter.hpp>
#include <rccfrg/gameplay/formula.hpp>
#include <rccfrg/gameplay/party.hpp>

#include <doctest/doctest.h>

#include <span>
#include <string>
#include <string_view>
#include <vector>

using namespace rccfrg;
using namespace rccfrg::gameplay;

namespace {

std::span<const std::uint8_t> bytes(std::string_view text) {
    return {reinterpret_cast<const std::uint8_t*>(text.data()), text.size()};
}

template <typename T> T value(data::LoadResult<T> result) {
    REQUIRE_MESSAGE(result.ok(), result.error);
    return std::move(*result.value);
}

// Енот (класс 1, с мечом) в начальной партии, Енотёнок (класс 1, 3-й уровень, до 5-го) — нет.
data::Database testDatabase() {
    data::Database db;
    db.classes = value(data::parseClasses(bytes(R"({ "format": "rccfrg.classes", "version": 1, "classes": [
      { "id": 1, "name": "c", "exp": { "base": 10, "growth": 10 },
        "params": { "maxHp": { "base": 100, "growth": 10 }, "maxMp": { "base": 20, "growth": 2 },
                    "attack": { "base": 10, "growth": 1 }, "defense": { "base": 5 }, "magicAttack": { "base": 5 },
                    "magicDefense": { "base": 5 }, "agility": { "base": 8 }, "luck": { "base": 3 } } } ] })"),
                                          "classes.json"));
    db.actors = value(data::parseActors(bytes(R"({ "format": "rccfrg.actors", "version": 1, "actors": [
      { "id": 1, "name": "hero", "class": 1, "equipment": { "weapon": 1 } },
      { "id": 2, "name": "kit", "class": 1, "level": 3, "maxLevel": 5 } ] })"),
                                        "actors.json"));
    db.items = value(data::parseItems(bytes(R"({ "format": "rccfrg.items", "version": 1, "items": [
      { "id": 1, "name": "carrot" } ] })"),
                                      "items.json"));
    db.weapons = value(data::parseWeapons(bytes(R"({ "format": "rccfrg.weapons", "version": 1, "weapons": [
      { "id": 1, "name": "sword", "slot": "weapon", "params": { "attack": 4, "maxHp": -500 } } ] })"),
                                          "weapons.json"));
    db.system = value(data::parseSystem(bytes(R"({ "format": "rccfrg.system", "version": 1, "party": [1], "gold": 30,
      "equipSlots": [ { "id": "weapon" } ] })"),
                                        "system.json"));
    db.names.variables = {{2, "carrots"}};
    REQUIRE(data::validateDatabase(db).message.empty());
    return db;
}

} // namespace

TEST_CASE("Новая игра: начальная партия, золото, персонажи как в начале") {
    const data::Database db = testDatabase();
    GameState state;
    Party party(state, db);
    party.setupNewGame();

    CHECK(state.gold() == 30);
    CHECK(state.party() == std::vector<int>{1});
    const ActorState* hero = state.actor(1);
    REQUIRE(hero != nullptr);
    CHECK(hero->level == 1);
    CHECK(hero->exp == 0);
    CHECK(hero->equipment.at("weapon").id == 1);
    CHECK(party.param(*hero, data::Param::Attack) == 14); // 10 + меч 4
    CHECK(party.maxHp(*hero) == 1); // 100 − 500, но не меньше 1
    CHECK(hero->hp == 1);
    CHECK(hero->mp == 20);
    CHECK(state.actor(2) == nullptr);
}

TEST_CASE("Опыт двигает уровень, уровень — опыт") {
    const data::Database db = testDatabase();
    GameState state;
    Party party(state, db);
    REQUIRE(party.add(2));
    ActorState& kit = *state.actor(2);
    // Опыт до уровней: 2 — 10, 3 — 30, 4 — 60, 5 — 100.
    CHECK(kit.level == 3);
    CHECK(kit.exp == 30);
    CHECK(kit.hp == 120);
    CHECK(party.expToNext(kit) == 30);

    party.changeExp(2, 29);
    CHECK(kit.level == 3);
    party.changeExp(2, 1);
    CHECK(kit.level == 4);
    CHECK(kit.hp == 120); // уровень вырос, HP не восстанавливаются
    party.recoverAll(data::kWholeParty);
    CHECK(kit.hp == 130);

    party.changeExp(2, 1000); // выше 5-го не растёт, опыт — не больше нужного для него
    CHECK(kit.level == 5);
    CHECK(kit.exp == 100);
    CHECK(party.expToNext(kit) == 0);

    party.changeLevel(2, -3);
    CHECK(kit.level == 2);
    CHECK(kit.exp == 10);
    CHECK(kit.hp == 110); // зажаты в новый максимум
    party.changeExp(2, -50);
    CHECK(kit.level == 1);
    CHECK(kit.exp == 0);
}

TEST_CASE("Вход и выход из партии сохраняют экземпляр") {
    const data::Database db = testDatabase();
    GameState state;
    Party party(state, db);
    party.setupNewGame();
    CHECK(party.add(2));
    CHECK_FALSE(party.add(2)); // уже в партии
    CHECK_FALSE(party.add(9)); // нет в БД
    CHECK(state.party() == std::vector<int>{1, 2});

    party.changeLevel(2, 1);
    CHECK(party.remove(2));
    CHECK_FALSE(party.remove(2));
    CHECK(state.party() == std::vector<int>{1});
    REQUIRE(state.actor(2) != nullptr);
    CHECK(state.actor(2)->level == 4);

    CHECK(party.add(2));
    CHECK(state.actor(2)->level == 4); // вернулся тем же
    party.remove(2);
    CHECK(party.add(2, true));
    CHECK(state.actor(2)->level == 3); // как в начале
}

TEST_CASE("Золото и инвентарь зажаты в пределы") {
    const data::Database db = testDatabase();
    GameState state;
    Party party(state, db);
    party.changeGold(-5);
    CHECK(state.gold() == 0);
    party.changeGold(data::kMaxGold);
    party.changeGold(1000);
    CHECK(state.gold() == data::kMaxGold);

    party.changeItems(data::ItemKind::Item, 1, 3);
    CHECK(state.itemCount(data::ItemKind::Item, 1) == 3);
    CHECK(state.itemCount(data::ItemKind::Weapon, 1) == 0); // разные ID
    party.changeItems(data::ItemKind::Item, 1, 500);
    CHECK(state.itemCount(data::ItemKind::Item, 1) == data::kMaxItemCount);
    party.changeItems(data::ItemKind::Item, 1, -1000);
    CHECK(state.itemCount(data::ItemKind::Item, 1) == 0);
    CHECK(state.items().empty());
}

TEST_CASE("Команды событий меняют партию, условия её проверяют") {
    const data::Database db = testDatabase();
    GameState state;
    Party(state, db).setupNewGame();
    MessageModel messages;
    EventInterpreter interpreter(state, messages, nullptr, &db);

    const std::string text = R"({ "format": "rccfrg.map", "version": 3, "id": "m", "width": 1, "height": 1,
      "tilemaps": [], "layers": [ { "name": "g", "tiles": [-1] } ],
      "events": [ { "id": 1, "x": 0, "y": 0, "pages": [
        { "commands": [
          { "cmd": "change-gold", "op": "-", "amount": 10 },
          { "cmd": "change-items", "item": 1, "amount": 2 },
          { "cmd": "change-items", "weapon": 1 },
          { "cmd": "change-party", "actor": 2 },
          { "cmd": "change-exp", "actor": "party", "amount": 30 },
          { "cmd": "if", "cond": { "item": { "id": 1, "count": 2 }, "gold": 20, "actor": 2 },
            "then": [ { "cmd": "set-var", "id": "carrots", "value": 1 } ] },
          { "cmd": "if", "cond": { "weapon": { "id": 1, "count": 2 } },
            "then": [ { "cmd": "set-var", "id": 3, "value": 1 } ] },
          { "cmd": "if", "cond": { "weapon": { "id": 1, "count": 2, "includeEquipped": false } },
            "then": [ { "cmd": "set-var", "id": 4, "value": 1 } ] },
          { "cmd": "change-party", "actor": 1, "op": "remove" },
          { "cmd": "if", "cond": { "actor": { "id": 1, "inParty": false } },
            "then": [ { "cmd": "set-var", "id": 5, "value": 1 } ] },
          { "cmd": "change-level", "actor": 2, "amount": 5 },
          { "cmd": "recover-all", "actor": 2 }
        ] },
        { "conditions": { "actor": 2, "item": 1 } } ] } ] })";
    const data::MapDef map = value(data::parseMap(bytes(text), "m.json", &db));
    const data::MapEventDef& event = map.events.at(0);

    CHECK(activePage(event, state, "m") == 0);
    interpreter.start(event.pages[0].commands, "m", 1);
    interpreter.update();
    CHECK_FALSE(interpreter.running());

    CHECK(state.gold() == 20);
    CHECK(state.itemCount(data::ItemKind::Item, 1) == 2);
    CHECK(state.itemCount(data::ItemKind::Weapon, 1) == 1);
    CHECK(state.party() == std::vector<int>{2});
    CHECK(state.variable(2) == 1); // все условия первого if выполнены
    CHECK(state.variable(3) == 1); // меч в инвентаре + меч на Еноте
    CHECK(state.variable(4) == 0); // без надетого — один
    CHECK(state.variable(5) == 1);
    CHECK(state.actor(1)->level == 3); // опыт получил, пока был в партии
    CHECK(state.actor(2)->level == 5);
    CHECK(state.actor(2)->hp == 140);
    CHECK(activePage(event, state, "m") == 1);
}

TEST_CASE("Без базы данных команды персонажей пропускаются, золото и предметы работают") {
    GameState state;
    MessageModel messages;
    EventInterpreter interpreter(state, messages);
    const std::string text = R"({ "format": "rccfrg.map", "version": 3, "id": "m", "width": 1, "height": 1,
      "tilemaps": [], "layers": [ { "name": "g", "tiles": [-1] } ],
      "events": [ { "id": 1, "x": 0, "y": 0, "pages": [ { "commands": [
          { "cmd": "change-party", "actor": 2 }, { "cmd": "change-exp", "actor": 2, "amount": 5 },
          { "cmd": "change-gold", "amount": 7 }, { "cmd": "change-items", "item": 4 } ] } ] } ] })";
    const data::MapDef map = value(data::parseMap(bytes(text), "m.json"));
    interpreter.start(map.events[0].pages[0].commands, "m", 1);
    interpreter.update();
    CHECK(state.party().empty());
    CHECK(state.gold() == 7);
    CHECK(state.itemCount(data::ItemKind::Item, 4) == 1);
}

namespace {

// Для меню и магазина: Странник (класс 1) и Непоседа (класс 2); меч — только классу 1.
data::Database menuDatabase() {
    data::Database db;
    db.classes = value(data::parseClasses(bytes(R"({ "format": "rccfrg.classes", "version": 1, "classes": [
      { "id": 1, "name": "c1", "exp": { "base": 10 },
        "params": { "maxHp": { "base": 100 }, "maxMp": { "base": 20 }, "attack": { "base": 10 },
                    "defense": { "base": 5 }, "magicAttack": { "base": 5 }, "magicDefense": { "base": 5 },
                    "agility": { "base": 8 }, "luck": { "base": 3 } } },
      { "id": 2, "name": "c2", "exp": { "base": 10 },
        "params": { "maxHp": { "base": 80 }, "maxMp": { "base": 30 }, "attack": { "base": 7 },
                    "defense": { "base": 4 }, "magicAttack": { "base": 9 }, "magicDefense": { "base": 6 },
                    "agility": { "base": 12 }, "luck": { "base": 5 } } } ] })"),
                                          "classes.json"));
    db.actors = value(data::parseActors(bytes(R"({ "format": "rccfrg.actors", "version": 1, "actors": [
      { "id": 1, "name": "hero", "class": 1, "equipment": { "head": 2 } },
      { "id": 2, "name": "kit", "class": 2 } ] })"),
                                        "actors.json"));
    db.items = value(data::parseItems(bytes(R"({ "format": "rccfrg.items", "version": 1, "items": [
      { "id": 1, "name": "carrot", "price": 10, "effects": [ { "type": "recover-hp", "value": 40 } ] },
      { "id": 2, "name": "soup", "price": 31, "scope": "party",
        "effects": [ { "type": "recover-hp", "percent": 50 }, { "type": "recover-mp", "value": 5 } ] },
      { "id": 3, "name": "bell", "consumable": false, "scope": "none",
        "effects": [ { "type": "common-event", "id": 7 } ] },
      { "id": 4, "name": "bomb", "occasion": "battle", "effects": [ { "type": "recover-hp", "value": 1 } ] },
      { "id": 5, "name": "stone", "price": 0 } ] })"),
                                      "items.json"));
    db.weapons = value(data::parseWeapons(bytes(R"({ "format": "rccfrg.weapons", "version": 1, "weapons": [
      { "id": 1, "name": "sword", "price": 40, "slot": "weapon", "params": { "attack": 5 }, "classes": [1] } ] })"),
                                          "weapons.json"));
    db.armors = value(data::parseArmors(bytes(R"({ "format": "rccfrg.armors", "version": 1, "armors": [
      { "id": 2, "name": "hat", "price": 21, "slot": "head", "params": { "defense": 2, "maxHp": 20 } } ] })"),
                                        "armors.json"));
    db.system = value(data::parseSystem(bytes(R"({ "format": "rccfrg.system", "version": 1, "party": [1, 2],
      "gold": 100, "equipSlots": [ { "id": "weapon" }, { "id": "head" } ] })"),
                                        "system.json"));
    REQUIRE(data::validateDatabase(db).message.empty());
    return db;
}

} // namespace

TEST_CASE("Снаряжение: надеть, снять, проверка класса и сравнение") {
    const data::Database db = menuDatabase();
    GameState state;
    Party party(state, db);
    party.setupNewGame();
    ActorState& hero = *state.actor(1);
    REQUIRE(hero.hp == 120); // 100 + шляпа 20

    // Меча нет в инвентаре — надеть нельзя.
    CHECK_FALSE(party.equip(1, "weapon", 1));
    party.changeItems(data::ItemKind::Weapon, 1, 1);
    CHECK(party.paramsWith(hero, "weapon", 1)[static_cast<std::size_t>(data::Param::Attack)] == 15);
    CHECK(party.param(hero, data::Param::Attack) == 10); // сравнение ничего не меняет
    // Меч только классу 1: Непоседе нельзя.
    CHECK_FALSE(party.canEquip(*state.actor(2), *db.equipmentDef(data::ItemKind::Weapon, 1)));
    CHECK_FALSE(party.equip(2, "weapon", 1));
    // Не в свой слот — нельзя.
    CHECK_FALSE(party.equip(1, "head", 1));
    CHECK_FALSE(party.equip(1, "boots", 0));

    CHECK(party.equip(1, "weapon", 1));
    CHECK(hero.equipment.at("weapon").id == 1);
    CHECK(state.itemCount(data::ItemKind::Weapon, 1) == 0);
    CHECK(party.param(hero, data::Param::Attack) == 15);

    // Снять шляпу: она в инвентаре, HP зажимается в новый максимум.
    CHECK(party.equip(1, "head", 0));
    CHECK_FALSE(hero.equipment.contains("head"));
    CHECK(state.itemCount(data::ItemKind::Armor, 2) == 1);
    CHECK(hero.hp == 100);
    // Шляпа подходит всем: надеть Непоседе.
    CHECK(party.equip(2, "head", 2));
    CHECK(state.actor(2)->equipment.at("head").id == 2);
    CHECK(state.itemCount(data::ItemKind::Armor, 2) == 0);
    // Не в партии — нельзя.
    party.remove(2);
    CHECK_FALSE(party.equip(2, "head", 0));

    // В сумке уже 99 мечей: снятый меч некуда положить — раньше он пропадал (M7a), теперь снять нельзя.
    party.changeItems(data::ItemKind::Weapon, 1, data::kMaxItemCount);
    REQUIRE(state.itemCount(data::ItemKind::Weapon, 1) == data::kMaxItemCount);
    CHECK_FALSE(party.equip(1, "weapon", 0));
    CHECK(hero.equipment.at("weapon").id == 1);
    CHECK(state.itemCount(data::ItemKind::Weapon, 1) == data::kMaxItemCount);
}

TEST_CASE("Порядок партии") {
    const data::Database db = menuDatabase();
    GameState state;
    Party party(state, db);
    party.setupNewGame();
    CHECK(party.swap(0, 1));
    CHECK(state.party() == std::vector<int>{2, 1});
    CHECK(party.swap(1, 1));
    CHECK_FALSE(party.swap(0, 2));
    CHECK(state.party() == std::vector<int>{2, 1});
}

TEST_CASE("Предметы в меню: эффект, расход, общее событие") {
    const data::Database db = menuDatabase();
    GameState state;
    Party party(state, db);
    party.setupNewGame();
    ActorState& hero = *state.actor(1);
    ActorState& kit = *state.actor(2);
    party.changeItems(data::ItemKind::Item, 1, 2);
    party.changeItems(data::ItemKind::Item, 2, 1);
    party.changeItems(data::ItemKind::Item, 3, 1);
    party.changeItems(data::ItemKind::Item, 4, 1);

    // Все здоровы — морковка ничего не изменит и не тратится.
    CHECK_FALSE(party.hasEffect(*db.item(1), 1));
    CHECK_FALSE(party.useItem(1, 1));
    CHECK(state.itemCount(data::ItemKind::Item, 1) == 2);

    hero.hp = 50;
    CHECK(party.hasEffect(*db.item(1), 1));
    CHECK(party.hasEffect(*db.item(1), data::kWholeParty));
    CHECK(party.useItem(1, 1));
    CHECK(hero.hp == 90);
    CHECK(state.itemCount(data::ItemKind::Item, 1) == 1);
    CHECK(party.useItem(1, 1));
    CHECK(hero.hp == 120); // не выше максимума
    CHECK(state.itemCount(data::ItemKind::Item, 1) == 0);
    CHECK_FALSE(party.useItem(1, 1)); // кончилась

    // Суп — на всю партию: HP +50 %, MP +5.
    hero.hp = 10;
    kit.mp = 0;
    CHECK(party.useItem(2, 1));
    CHECK(hero.hp == 70);
    CHECK(kit.hp == 80);
    CHECK(kit.mp == 5);
    CHECK(state.itemCount(data::ItemKind::Item, 2) == 0);

    // Колокольчик — общее событие, не тратится.
    std::vector<int> common;
    CHECK(party.useItem(3, 0, &common));
    CHECK(common == std::vector<int>{7});
    CHECK(state.itemCount(data::ItemKind::Item, 3) == 1);

    // Только в бою — в меню нельзя.
    hero.hp = 1;
    CHECK_FALSE(Party::usableInMenu(*db.item(4)));
    CHECK_FALSE(party.useItem(4, 1));
}

TEST_CASE("Магазин: цены, покупка, продажа") {
    const data::Database db = menuDatabase();
    GameState state;
    Party party(state, db);
    party.setupNewGame();
    REQUIRE(state.gold() == 100);

    CHECK(party.buyPrice({data::ItemKind::Item, 1, -1}) == 10);
    CHECK(party.buyPrice({data::ItemKind::Item, 1, 3}) == 3);
    CHECK(party.buyPrice({data::ItemKind::Weapon, 1, -1}) == 40);
    CHECK(party.buyPrice({data::ItemKind::Item, 42, -1}) == -1);
    CHECK(party.sellPrice(data::ItemKind::Item, 2) == 15); // 31 / 2 вниз
    CHECK(party.sellPrice(data::ItemKind::Armor, 2) == 10);
    CHECK(party.sellPrice(data::ItemKind::Item, 5) == 0);

    CHECK(party.maxBuy(data::ItemKind::Item, 1, 10) == 10);
    CHECK(party.maxBuy(data::ItemKind::Weapon, 1, 40) == 2);
    CHECK(party.maxBuy(data::ItemKind::Item, 5, 0) == data::kMaxItemCount);
    CHECK_FALSE(party.buy(data::ItemKind::Weapon, 1, 3, 40));
    CHECK(party.buy(data::ItemKind::Weapon, 1, 2, 40));
    CHECK(state.gold() == 20);
    CHECK(state.itemCount(data::ItemKind::Weapon, 1) == 2);

    // Место в инвентаре ограничено.
    state.setItemCount(data::ItemKind::Item, 1, data::kMaxItemCount - 1);
    CHECK(party.maxBuy(data::ItemKind::Item, 1, 1) == 1);

    CHECK(party.sell(data::ItemKind::Weapon, 1, 2));
    CHECK(state.gold() == 60);
    CHECK(state.itemCount(data::ItemKind::Weapon, 1) == 0);
    CHECK_FALSE(party.sell(data::ItemKind::Weapon, 1, 1)); // нет в инвентаре
    // Надетое не продаётся: шляпа на Еноте, в инвентаре её нет.
    CHECK_FALSE(party.sell(data::ItemKind::Armor, 2, 1));
    state.setItemCount(data::ItemKind::Item, 5, 3);
    CHECK_FALSE(party.sell(data::ItemKind::Item, 5, 1)); // цена 0
}

namespace {

struct ShopHost final : EventHost {
    int shops = 0;
    int menus = 0;
    bool open = false;
    std::size_t goods = 0;

    void transfer(const data::TransferCommand&) override {}
    bool startRoute(int, int, const data::MoveRoute&) override { return false; }
    bool routeRunning(int, int) const override { return false; }
    const data::CommonEventDef* commonEvent(int) const override { return nullptr; }
    void playMusic(const data::PlayMusicCommand&) override {}
    void playSound(const data::PlaySoundCommand&, int) override {}
    std::optional<std::string> pluginCommand(const data::PluginCommand&, int) override { return std::nullopt; }
    void script(const data::ScriptCommand&, int) override {}
    bool openShop(const data::ShopCommand& command) override {
        ++shops;
        goods = command.goods.size();
        open = true;
        return true;
    }
    bool openMenu() override {
        ++menus;
        open = true;
        return true;
    }
    bool openNameInput(const data::NameInputCommand& command) override {
        names.push_back(command.actor * 100 + command.maxLength);
        open = true;
        return true;
    }
    bool screenOpen() const override { return open; }

    std::vector<int> names; // персонаж × 100 + предел длины
};

} // namespace

TEST_CASE("Команды shop, open-menu, menu-access: событие ждёт закрытия экрана") {
    const data::Database db = menuDatabase();
    GameState state;
    MessageModel messages;
    ShopHost host;
    EventInterpreter interpreter(state, messages, &host, &db);
    const std::string text = R"({ "format": "rccfrg.map", "version": 3, "id": "m", "width": 1, "height": 1,
      "tilemaps": [], "layers": [ { "name": "g", "tiles": [-1] } ],
      "events": [ { "id": 1, "x": 0, "y": 0, "pages": [ { "commands": [
          { "cmd": "menu-access", "enabled": false },
          { "cmd": "shop", "goods": [ { "item": 1 }, { "armor": 2 } ] },
          { "cmd": "set-var", "id": 1, "value": 1 },
          { "cmd": "open-menu" },
          { "cmd": "set-var", "id": 1, "value": 2 },
          { "cmd": "menu-access", "enabled": true } ] } ] } ] })";
    const data::MapDef map = value(data::parseMap(bytes(text), "m.json", &db));
    interpreter.start(map.events[0].pages[0].commands, "m", 1);

    interpreter.update();
    CHECK(host.shops == 1);
    CHECK(host.goods == 2);
    CHECK_FALSE(state.menuEnabled());
    CHECK(state.variable(1) == 0);
    interpreter.update(); // магазин открыт — ждём
    CHECK(state.variable(1) == 0);

    host.open = false;
    interpreter.update();
    CHECK(state.variable(1) == 1);
    CHECK(host.menus == 1);
    host.open = false;
    interpreter.update();
    CHECK(state.variable(1) == 2);
    CHECK(state.menuEnabled());
    CHECK_FALSE(interpreter.running());

    // Без экранов (хост по умолчанию) команды пропускаются.
    EventInterpreter bare(state, messages, nullptr, &db);
    bare.start(map.events[0].pages[0].commands, "m", 1);
    bare.update();
    CHECK_FALSE(bare.running());
}

namespace {

// База партии с состояниями: 1 — «Без сил», 2 — яд (−10 % каждый ход, проходит за 30 шагов),
// 3 — сон (до конца боя), 4 — «Крепость» (защита ×150 %). Навык 2 — на 3-м уровне класса.
data::Database stateDatabase() {
    data::Database db = testDatabase();
    db.states = value(data::parseStates(bytes(R"({ "format": "rccfrg.states", "version": 1, "states": [
      { "id": 1, "name": "Без сил", "restriction": "cannot-act" },
      { "id": 2, "name": "Яд", "slip": { "hp": -10 }, "removeBySteps": 30 },
      { "id": 3, "name": "Сон", "restriction": "cannot-act", "removeAtBattleEnd": true },
      { "id": 4, "name": "Крепость", "traits": [ { "type": "param-rate", "param": "defense", "percent": 150 } ] } ] })"),
                                        "states.json"));
    db.skills = value(data::parseSkills(bytes(R"({ "format": "rccfrg.skills", "version": 1, "skills": [
      { "id": 1, "name": "Атака" }, { "id": 2, "name": "Рык" }, { "id": 3, "name": "Тайна" } ] })"),
                                        "skills.json"));
    db.classes[0].learnings = {{3, 2}};
    db.actors[0].skills = {1};
    data::Trait resist;
    resist.type = data::TraitType::StateResist;
    resist.state = 3;
    db.weapons[0].traits = {resist}; // меч героя защищает от сна
    db.weapons[0].params = {}; // без «макс. HP −500» из базы партии
    db.items = value(data::parseItems(bytes(R"({ "format": "rccfrg.items", "version": 1, "items": [
      { "id": 1, "name": "carrot", "effects": [ { "type": "recover-hp", "value": 50 } ] },
      { "id": 2, "name": "dew", "scope": "dead-actor",
        "effects": [ { "type": "remove-state", "state": 1 }, { "type": "recover-hp", "percent": 50 } ] },
      { "id": 3, "name": "antidote", "effects": [ { "type": "remove-state", "state": 2 } ] },
      { "id": 4, "name": "seed", "effects": [ { "type": "grow", "param": "attack", "value": 3 }, { "type": "learn-skill", "skill": 3 } ] } ] })"),
                                      "items.json"));
    db.system.battle.knockoutState = 1;
    REQUIRE(data::validateDatabase(db).message.empty());
    return db;
}

} // namespace

TEST_CASE("«Без сил», состояния и особенности вне боя") {
    const data::Database db = stateDatabase();
    GameState state;
    Party party(state, db);
    party.setupNewGame();
    ActorState& hero = *state.actor(1);
    const int defense = party.param(hero, data::Param::Defense);

    // Особенность состояния меняет параметр; иммунитет от снаряжения не даёт наложить сон.
    CHECK(party.addState(1, 4));
    CHECK(party.param(hero, data::Param::Defense) == (defense * 3 + 1) / 2);
    CHECK_FALSE(party.addState(1, 3));
    CHECK(party.traits(hero).resists(3));

    // «Живая роса» — только на «Без сил»: раненому живому не действует.
    state.setItemCount(data::ItemKind::Item, 2, 1);
    party.changeHp(1, -10, false);
    CHECK_FALSE(party.hasEffect(*db.item(2), 1));
    CHECK_FALSE(party.useItem(2, 1));
    CHECK(state.itemCount(data::ItemKind::Item, 2) == 1);

    // HP 0 — «Без сил», остальные состояния снимаются, лечение не действует.
    party.changeHp(1, -10000, true);
    CHECK(hero.hp == 0);
    CHECK(hero.stateIds() == std::vector<int>{1});
    state.setItemCount(data::ItemKind::Item, 1, 1);
    state.setItemCount(data::ItemKind::Item, 2, 1);
    CHECK_FALSE(party.hasEffect(*db.item(1), 1));
    CHECK_FALSE(party.useItem(1, 1));
    CHECK_FALSE(party.addState(1, 2)); // без сил — яд не накладывается
    // «Живая роса»: снимает «Без сил» (1 HP) и лечит половину.
    CHECK(party.useItem(2, 1));
    CHECK(hero.stateIds().empty());
    CHECK(hero.hp == 1 + party.maxHp(hero) / 2);

    // change-hp без canKnockOut не опускает ниже 1 HP; recover-all снимает всё.
    party.changeHp(1, -10000, false);
    CHECK(hero.hp == 1);
    CHECK(party.addState(1, 2));
    party.recoverAll(1);
    CHECK(hero.states.empty());
    CHECK(hero.hp == party.maxHp(hero));
    // Состояние «Без сил» командой: HP 0.
    CHECK(party.addState(1, 1));
    CHECK(hero.hp == 0);
    CHECK(party.removeState(1, 1));
    CHECK(hero.hp == 1);
}

TEST_CASE("Яд на карте: раз в 20 шагов, не ниже 1 HP; снятие по шагам; конец боя") {
    data::Database db = stateDatabase();
    GameState state;
    Party party(state, db);
    party.setupNewGame();
    ActorState& hero = *state.actor(1);
    const int max = party.maxHp(hero);
    REQUIRE(party.addState(1, 2));
    int flashes = 0;
    for (int step = 1; step <= 29; ++step) {
        state.addStep();
        const Party::MapStep result = party.onMapStep();
        flashes += result.slip ? 1 : 0;
        CHECK(result.removed.empty());
    }
    CHECK(flashes == 1); // на 20-м шаге
    CHECK(hero.hp == max - max / 10);
    state.addStep();
    const Party::MapStep last = party.onMapStep();
    REQUIRE(last.removed.size() == 1);
    CHECK(last.removed[0] == std::pair<int, int>{1, 2});
    CHECK_FALSE(hero.hasState(2));

    // Без slipDeathOnMap — не ниже 1 HP.
    hero.hp = 3;
    REQUIRE(party.addState(1, 2));
    hero.states.back().steps = -1000; // долго не пройдёт
    for (int step = 0; step < 200; ++step) {
        state.addStep();
        (void)party.onMapStep();
    }
    CHECK(hero.hp == 1);
    // С slipDeathOnMap — до «Без сил».
    db.system.battle.slipDeathOnMap = true;
    for (int step = 0; step < 40; ++step) {
        state.addStep();
        (void)party.onMapStep();
    }
    CHECK(hero.hp == 0);
    CHECK(hero.hasState(1));

    // Конец боя снимает «до конца боя».
    party.recoverAll(1);
    state.actor(1)->equipment.clear(); // без меча — сон накладывается
    REQUIRE(party.addState(1, 3));
    party.onBattleEnd();
    CHECK_FALSE(hero.hasState(3));
}

TEST_CASE("Навыки: свои, класса по уровням, эффекты; восстановление после загрузки") {
    const data::Database db = stateDatabase();
    GameState state;
    Party party(state, db);
    party.setupNewGame();
    ActorState& hero = *state.actor(1);
    CHECK(hero.skills == std::vector<int>{1});
    party.changeLevel(1, 2); // 3-й уровень — «Рык»
    CHECK(hero.skills == std::vector<int>{1, 2});
    party.changeLevel(1, -1);
    CHECK(hero.skills == std::vector<int>{1, 2}); // не забывается

    // Семечко: рост атаки и новый навык.
    state.setItemCount(data::ItemKind::Item, 4, 1);
    const int attack = party.param(hero, data::Param::Attack);
    CHECK(party.useItem(4, 1));
    CHECK(party.param(hero, data::Param::Attack) == attack + 3);
    CHECK(hero.skills == std::vector<int>{1, 2, 3});

    // Старое сохранение без навыков: восстанавливаются свои и класса до текущего (2-го) уровня.
    hero.skills.clear();
    party.restoreSkills();
    CHECK(hero.skills == std::vector<int>{1});
}

namespace {

// Формула лечения — фиксированное число (движок выражений — в модуле script).
class FixedFormulas final : public FormulaEngine {
public:
    double result = 30.0;
    std::string compile(const std::string&) override { return {}; }
    std::optional<double> evaluate(const std::string&, const FormulaScope& scope) override {
        CHECK(scope.user != nullptr);
        CHECK(scope.target != nullptr);
        return result;
    }
};

} // namespace

TEST_CASE("Навыки в меню: лечение по формуле, подъём «Без сил», MP, охват") {
    data::Database db = stateDatabase();
    db.skills = value(data::parseSkills(bytes(R"({ "format": "rccfrg.skills", "version": 1, "skills": [
      { "id": 1, "name": "Атака" },
      { "id": 2, "name": "Песенка", "mpCost": 5, "scope": "ally", "occasion": "always",
        "damage": { "type": "hp-recover", "formula": "heal", "variance": 0 } },
      { "id": 3, "name": "Растормошить", "mpCost": 8, "scope": "dead-ally", "occasion": "menu",
        "effects": [ { "type": "remove-state", "state": 1 }, { "type": "recover-hp", "percent": 25 } ] },
      { "id": 4, "name": "Хор", "mpCost": 3, "scope": "all-allies", "occasion": "always",
        "damage": { "type": "hp-recover", "formula": "heal", "variance": 0 } },
      { "id": 5, "name": "Боевая", "mpCost": 1, "scope": "ally",
        "damage": { "type": "hp-recover", "formula": "heal", "variance": 0 } } ] })"),
                                        "skills.json"));
    db.classes[0].learnings.clear();
    db.actors[0].skills = {1, 2, 3, 4, 5};
    REQUIRE(data::validateDatabase(db).message.empty());
    GameState state;
    Party party(state, db);
    party.setupNewGame();
    REQUIRE(party.add(2, true));
    ActorState& hero = *state.actor(1);
    ActorState& kit = *state.actor(2);
    FixedFormulas formulas;
    core::Random random(5);

    CHECK_FALSE(Party::usableInMenu(*db.skill(1))); // только в бою, на врага
    CHECK(Party::usableInMenu(*db.skill(2)));
    CHECK_FALSE(Party::usableInMenu(*db.skill(5))); // "occasion": "battle"
    CHECK_FALSE(party.canUseSkill(2, 2)); // Енотёнок навыка не знает

    // Все здоровы — лечить некого, MP не тратятся.
    const int mp = hero.mp;
    CHECK_FALSE(party.skillHasEffect(1, *db.skill(2), 2));
    CHECK_FALSE(party.useSkill(1, 2, 2, &formulas, random));
    CHECK(hero.mp == mp);

    // Раненому — +30 HP по формуле, у героя −5 MP.
    kit.hp = 10;
    CHECK(party.useSkill(1, 2, 2, &formulas, random));
    CHECK(kit.hp == 40);
    CHECK(hero.mp == mp - 5);

    // «Растормошить» — только на «Без сил»: раненого живого не лечит, MP не тратятся.
    const int before = hero.mp;
    CHECK_FALSE(party.skillHasEffect(1, *db.skill(3), 2));
    CHECK_FALSE(party.useSkill(1, 3, 2, &formulas, random));
    CHECK(kit.hp == 40);
    CHECK(hero.mp == before);

    // «Без сил»: лечение не поднимает, «Растормошить» — снимает и даёт 25 % HP.
    party.changeHp(2, -10000, true);
    REQUIRE(kit.hp == 0);
    CHECK_FALSE(party.useSkill(1, 2, 2, &formulas, random));
    CHECK(party.useSkill(1, 3, 2, &formulas, random));
    CHECK_FALSE(kit.hasState(1));
    CHECK(kit.hp == 1 + party.maxHp(kit) / 4);
    CHECK(hero.mp == mp - 13);

    // На всех: лечит каждого раненого.
    hero.hp = 1;
    kit.hp = 1;
    CHECK(party.useSkill(1, 4, data::kWholeParty, &formulas, random));
    CHECK(hero.hp == 31);
    CHECK(kit.hp == 31);

    // MP не хватает — нельзя.
    hero.mp = 2;
    CHECK_FALSE(party.canUseSkill(1, 2));
    CHECK_FALSE(party.useSkill(1, 2, 2, &formulas, random));
    // Без сил сам — нельзя.
    hero.mp = 50;
    party.changeHp(1, -10000, true);
    CHECK_FALSE(party.canUseSkill(1, 2));
}

TEST_CASE("Наборы: бонус только за все надетые вещи (M5d)") {
    data::Database db = menuDatabase();
    // Ещё два слота: тело (экипировка) и кольцо (аксессуар); набор «шляпа + жилет + кольцо».
    db.system.equipSlots.push_back({"body", "", data::ItemKind::Armor});
    db.system.equipSlots.push_back({"ring", "", data::ItemKind::Accessory});
    data::EquipmentDef vest;
    vest.kind = data::ItemKind::Armor;
    vest.id = 3;
    vest.name = "vest";
    vest.slot = "body";
    db.armors.push_back(vest);
    data::EquipmentDef ring;
    ring.kind = data::ItemKind::Accessory;
    ring.id = 1; // свои ID у аксессуаров: 1, как у меча
    ring.name = "ring";
    ring.slot = "ring";
    db.accessories.push_back(ring);
    data::SetDef set;
    set.id = 1;
    set.name = "set";
    set.items = {{data::ItemKind::Armor, 2}, {data::ItemKind::Armor, 3}, {data::ItemKind::Accessory, 1}};
    set.params[static_cast<std::size_t>(data::Param::Defense)] = 4;
    data::Trait strong;
    strong.type = data::TraitType::ParamRate;
    strong.param = data::Param::Attack;
    strong.value = 200;
    set.traits = {strong};
    db.sets = {set};
    INFO(data::validateDatabase(db).message);
    REQUIRE(data::validateDatabase(db).message.empty());

    GameState state;
    Party party(state, db);
    party.setupNewGame(); // шляпа на Еноте
    ActorState& hero = *state.actor(1);
    const int baseDefense = party.param(hero, data::Param::Defense);
    const int baseAttack = party.param(hero, data::Param::Attack);
    party.changeItems(data::ItemKind::Armor, 3, 1);
    party.changeItems(data::ItemKind::Accessory, 1, 1);
    party.changeItems(data::ItemKind::Weapon, 1, 1);
    CHECK(state.itemCount(data::ItemKind::Weapon, 1) == 1);
    CHECK(state.itemCount(data::ItemKind::Accessory, 1) == 1); // одинаковые ID разных видов — разные вещи

    REQUIRE(party.equip(1, "body", 3));
    CHECK(party.sets(hero).size() == 1);
    CHECK(party.sets(hero)[0].worn == 2);
    CHECK_FALSE(party.sets(hero)[0].complete());
    CHECK(party.param(hero, data::Param::Defense) == baseDefense); // жилет без прибавок, набор не полный
    // Сравнение на экране снаряжения учитывает бонус набора.
    CHECK(party.paramsWith(hero, "ring", 1)[static_cast<std::size_t>(data::Param::Defense)] == baseDefense + 4);
    // Кольцо — только в слот аксессуара; ID 1 в слоте оружия — это меч.
    CHECK_FALSE(party.equip(1, "weapon", 2));
    REQUIRE(party.equip(1, "ring", 1));
    CHECK(party.setProgress(hero, {data::ItemKind::Accessory, 1}).complete());
    CHECK(party.param(hero, data::Param::Defense) == baseDefense + 4);
    CHECK(party.param(hero, data::Param::Attack) == baseAttack * 2); // особенность набора
    CHECK(state.itemCount(data::ItemKind::Weapon, 1) == 1); // меч не тронут

    // Снять вещь — бонус пропадает.
    REQUIRE(party.equip(1, "head", 0));
    CHECK(party.param(hero, data::Param::Defense) == baseDefense - 2); // и шляпы (+2) нет
    CHECK(party.param(hero, data::Param::Attack) == baseAttack);
    CHECK(party.setProgress(hero, {data::ItemKind::Armor, 2}).worn == 2);
    CHECK(party.setProgress(hero, {data::ItemKind::Weapon, 1}).set == nullptr);
}

TEST_CASE("Сохранение до M5d: вид снаряжения — по слоту и по ID в базе данных") {
    const data::Database db = menuDatabase();
    GameState state;
    ActorState hero;
    hero.id = 1;
    hero.level = 1;
    // Так загружается версия 1: вид — по ID слота по умолчанию (здесь он совпадает), ID — как были.
    hero.equipment = {{"head", {data::ItemKind::Armor, 2}}};
    state.setActor(hero);
    state.setParty({1});
    Party party(state, db);
    party.restoreEquipmentKinds({{1, 2}, {2, 1}, {7, 5}}); // меч ×2, шляпа ×1, неизвестная вещь — пропадает
    CHECK(state.itemCount(data::ItemKind::Weapon, 1) == 2);
    CHECK(state.itemCount(data::ItemKind::Armor, 2) == 1);
    CHECK(state.items(data::ItemKind::Accessory).empty());
    CHECK(state.actor(1)->equipment.at("head") == data::ItemRef{data::ItemKind::Armor, 2});
}

TEST_CASE("Горячая перезагрузка: партия сверяется с новой базой данных") {
    data::Database db = testDatabase();
    GameState state;
    Party(state, db).setupNewGame();
    REQUIRE(Party(state, db).add(2, true));
    state.setItemCount(data::ItemKind::Item, 1, 3);
    state.setItemCount(data::ItemKind::Weapon, 1, 2);
    state.actor(1)->skills = {7};
    state.actor(1)->states.push_back({9, 0, 0});
    state.actor(1)->hp = 1;

    // В новой базе нет Енотёнка, меча, навыка 7 и состояния 9.
    data::Database fresh = db;
    fresh.actors.erase(fresh.actors.begin() + 1);
    fresh.weapons.clear();
    const int removed = Party(state, fresh).reconcile();
    CHECK(removed == 5); // персонаж, меч в инвентаре, надетый меч, навык, состояние
    CHECK(state.party() == std::vector<int>{1});
    CHECK(state.itemCount(data::ItemKind::Item, 1) == 3);
    CHECK(state.itemCount(data::ItemKind::Weapon, 1) == 0);
    const ActorState* hero = state.actor(1);
    REQUIRE(hero != nullptr);
    CHECK(hero->equipment.empty());
    CHECK(hero->skills.empty());
    CHECK(hero->states.empty());
    CHECK(hero->hp == 1); // без меча наибольшее HP выросло, текущее не меняется
    CHECK(Party(state, fresh).reconcile() == 0);
}

TEST_CASE("Команда name-input (M16a): экран «Ввод имени», событие ждёт его закрытия; без экранов — пропускается") {
    const data::Database db = menuDatabase();
    GameState state;
    MessageModel messages;
    ShopHost host;
    EventInterpreter interpreter(state, messages, &host, &db);
    const std::string text = R"({ "format": "rccfrg.map", "version": 3, "id": "m", "width": 1, "height": 1,
      "tilemaps": [], "layers": [ { "name": "g", "tiles": [-1] } ],
      "events": [ { "id": 1, "x": 0, "y": 0, "pages": [ { "commands": [
          { "cmd": "name-input", "actor": 1, "maxLength": 6 },
          { "cmd": "set-var", "id": 1, "value": 1 } ] } ] } ] })";
    const data::MapDef map = value(data::parseMap(bytes(text), "m.json", &db));
    interpreter.start(map.events[0].pages[0].commands, "m", 1);
    interpreter.update();
    CHECK(host.names == std::vector<int>{106});
    interpreter.update(); // экран открыт — ждём
    CHECK(state.variable(1) == 0);
    host.open = false;
    interpreter.update();
    CHECK(state.variable(1) == 1);

    // Без экранов (проверки без окна, бой) команда пропускается.
    GameState other;
    EventInterpreter bare(other, messages, nullptr, &db);
    bare.start(map.events[0].pages[0].commands, "m", 1);
    bare.update();
    CHECK(other.variable(1) == 1);
}
