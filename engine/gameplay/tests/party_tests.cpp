#include <rccfrg/gameplay/event_interpreter.hpp>
#include <rccfrg/gameplay/party.hpp>

#include <doctest/doctest.h>

#include <span>
#include <string>
#include <string_view>

using namespace rccfrg;
using namespace rccfrg::gameplay;

namespace {

std::span<const std::uint8_t> bytes(std::string_view text) {
    return {reinterpret_cast<const std::uint8_t*>(text.data()), text.size()};
}

template <typename T>
T value(data::LoadResult<T> result) {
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
    db.equipment = value(data::parseEquipment(bytes(R"({ "format": "rccfrg.equipment", "version": 1, "equipment": [
      { "id": 1, "name": "sword", "slot": "weapon", "params": { "attack": 4, "maxHp": -500 } } ] })"),
                                              "equipment.json"));
    db.system = value(data::parseSystem(bytes(R"({ "format": "rccfrg.system", "version": 1, "party": [1], "gold": 30,
      "equipSlots": [ { "id": "weapon" } ] })"),
                                        "system.json"));
    db.names.variables = {{2, "carrots"}};
    REQUIRE(data::validateDatabase(db).empty());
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
    CHECK(hero->equipment.at("weapon") == 1);
    CHECK(party.param(*hero, data::Param::Attack) == 14); // 10 + меч 4
    CHECK(party.maxHp(*hero) == 1);                         // 100 − 500, но не меньше 1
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
    CHECK(state.itemCount(data::ItemKind::Equipment, 1) == 0); // разные ID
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

    const std::string text = R"({ "format": "rccfrg.map", "version": 2, "id": "m", "width": 1, "height": 1,
      "tileset": "t", "layers": [ { "name": "g", "tiles": [0] } ],
      "events": [ { "id": 1, "x": 0, "y": 0, "pages": [
        { "commands": [
          { "cmd": "change-gold", "op": "-", "amount": 10 },
          { "cmd": "change-items", "item": 1, "amount": 2 },
          { "cmd": "change-items", "equipment": 1 },
          { "cmd": "change-party", "actor": 2 },
          { "cmd": "change-exp", "actor": "party", "amount": 30 },
          { "cmd": "if", "cond": { "item": { "id": 1, "count": 2 }, "gold": 20, "actor": 2 },
            "then": [ { "cmd": "set-var", "id": "carrots", "value": 1 } ] },
          { "cmd": "if", "cond": { "equipment": { "id": 1, "count": 2 } },
            "then": [ { "cmd": "set-var", "id": 3, "value": 1 } ] },
          { "cmd": "if", "cond": { "equipment": { "id": 1, "count": 2, "includeEquipped": false } },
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
    CHECK(state.itemCount(data::ItemKind::Equipment, 1) == 1);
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
    const std::string text = R"({ "format": "rccfrg.map", "version": 2, "id": "m", "width": 1, "height": 1,
      "tileset": "t", "layers": [ { "name": "g", "tiles": [0] } ],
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
