#include <rccfrg/script/script_engine.hpp>

#include <doctest/doctest.h>

#include <string>

using namespace rccfrg;
using namespace rccfrg::script;

namespace {

struct Fixture {
    gameplay::GameState state;
    ScriptEngine engine;

    explicit Fixture(ScriptLimits limits = {}) : engine(state, limits) {}

    bool load(const std::string& source) { return engine.loadModule("test", "test/main.js", source); }
    std::optional<std::string> run(const std::string& id, const std::string& args = "null") {
        return engine.runCommand(id, args, {"meadow", 7});
    }
};

} // namespace

TEST_CASE("Плагин регистрирует команду: аргументы, место вызова, строка в ответ") {
    Fixture f;
    REQUIRE(f.load(R"js(
        import { commands, log } from "rccfrg";
        commands.register("test.greet", (args, context) =>
            `${args.name}:${context.mapId}:${context.eventId}`);
        commands.register("test.quiet", () => 42);
        log("загружен");
    )js"));
    CHECK(f.run("test.greet", R"({"name":"Путница"})") == "Путница:meadow:7");
    CHECK_FALSE(f.run("test.quiet").has_value()); // не строка — сообщения нет
    CHECK_FALSE(f.run("test.missing").has_value());
    CHECK(f.engine.commandIds() == std::vector<std::string>{"test.greet", "test.quiet"});
}

TEST_CASE("Плагин читает и пишет переключатели и переменные") {
    Fixture f;
    f.state.setVariable(3, 10);
    REQUIRE(f.load(R"js(
        import { commands, state } from "rccfrg";
        commands.register("test.bump", () => {
            state.setVariable(3, state.getVariable(3) + 5.9);
            state.setSwitch(2, !state.getSwitch(2));
        });
        commands.register("test.badId", () => state.setVariable(0, 1));
    )js"));
    (void)f.run("test.bump");
    CHECK(f.state.variable(3) == 15);
    CHECK(f.state.switchValue(2));
    (void)f.run("test.bump");
    CHECK_FALSE(f.state.switchValue(2));
    CHECK_FALSE(f.run("test.badId").has_value()); // RangeError — в лог, игра идёт
}

TEST_CASE("Исключения в плагине пишутся в лог и не мешают дальше") {
    Fixture f;
    CHECK_FALSE(f.load("throw new Error('сломался при загрузке');"));
    CHECK_FALSE(f.load("это не JavaScript )("));
    CHECK_FALSE(f.load(R"js(import { nothing } from "./нет.js";)js"));
    CHECK_FALSE(f.load(R"js(import fs from "os";)js"));
    REQUIRE(f.load(R"js(
        import { commands } from "rccfrg";
        commands.register("test.fail", () => { null.x = 1; });
        commands.register("test.ok", () => "работает");
    )js"));
    CHECK_FALSE(f.run("test.fail").has_value());
    CHECK(f.run("test.ok") == "работает");
    CHECK_FALSE(f.run("test.ok", "{не json").has_value());
}

TEST_CASE("Бесконечный цикл прерывается по времени, нехватка памяти — тоже ошибка") {
    ScriptLimits limits;
    limits.callMilliseconds = 30;
    limits.memoryBytes = 8u * 1024u * 1024u;
    Fixture f(limits);
    REQUIRE(f.load(R"js(
        import { commands } from "rccfrg";
        commands.register("test.loop", () => { for (;;) {} });
        commands.register("test.hog", () => { const a = []; for (;;) a.push(new Array(10000).fill(1)); });
        commands.register("test.ok", () => "жив");
    )js"));
    CHECK_FALSE(f.run("test.loop").has_value());
    CHECK(f.run("test.ok") == "жив");
    CHECK_FALSE(f.run("test.hog").has_value());
    CHECK(f.run("test.ok") == "жив");
}

TEST_CASE("События frame и mapEnter, код команды script") {
    Fixture f;
    REQUIRE(f.load(R"js(
        import { events, state } from "rccfrg";
        let lastX = null, lastY = null;
        events.on("frame", (frame) => {
            if (lastX !== null && (frame.playerX !== lastX || frame.playerY !== lastY)) {
                state.setVariable(5, state.getVariable(5) + 1);
            }
            lastX = frame.playerX; lastY = frame.playerY;
        });
        events.on("mapEnter", (mapId) => state.setVariable(6, mapId === "house" ? 2 : 1));
    )js"));
    f.engine.onFrame({1, "meadow", 3, 4});
    f.engine.onFrame({2, "meadow", 3, 4});
    f.engine.onFrame({3, "meadow", 4, 4});
    f.engine.onFrame({4, "meadow", 4, 5});
    CHECK(f.state.variable(5) == 2);
    f.engine.onMapEnter("house");
    CHECK(f.state.variable(6) == 2);

    f.engine.runScript("rccfrg.state.setVariable(7, rccfrg.state.getVariable(5) * 10)", {"meadow", 1});
    CHECK(f.state.variable(7) == 20);
    f.engine.runScript("неизвестная_функция()", {"meadow", 1}); // ошибка — в лог
    CHECK(f.state.variable(7) == 20);
}

TEST_CASE("Неверные вызовы API — исключения JS") {
    Fixture f;
    CHECK_FALSE(f.load(R"js(import { events } from "rccfrg"; events.on("tick", () => 0);)js"));
    CHECK_FALSE(f.load(R"js(import { commands } from "rccfrg"; commands.register("x", 5);)js"));
}

TEST_CASE("Плагин читает золото, инвентарь и партию") {
    Fixture f;
    f.state.setGold(42);
    f.state.setItemCount(data::ItemKind::Item, 3, 2);
    f.state.setItemCount(data::ItemKind::Weapon, 1, 1);
    f.state.setItemCount(data::ItemKind::Accessory, 2, 3);
    gameplay::ActorState kit;
    kit.id = 2;
    kit.level = 4;
    kit.exp = 60;
    kit.hp = 130;
    kit.mp = 26;
    kit.equipment = {{"weapon", {data::ItemKind::Weapon, 1}}};
    f.state.setActor(kit);
    f.state.setParty({2});
    REQUIRE(f.load(R"js(
        import { commands, state } from "rccfrg";
        commands.register("test.summary", () => {
            const items = state.items();
            const member = state.party()[0];
            return [state.gold(), items[3], items[4] === undefined, state.weapons()[1], state.accessories()[2], state.armors()[1] === undefined,
                    state.party().length,
                    member.id, member.level, member.exp, member.hp, member.mp, member.equipment.weapon].join(",");
        });
    )js"));
    CHECK(f.run("test.summary") == "42,2,true,1,3,true,1,2,4,60,130,26,1");
}

TEST_CASE("Хранилище плагина: по объекту на плагин, попадает в сохранение") {
    Fixture f;
    REQUIRE(f.load(R"js(
        import { commands, storage } from "rccfrg";
        commands.register("test.count", () => {
            const talks = (storage.get("talks") ?? 0) + 1;
            storage.set("talks", talks);
            storage.set("last", { map: "meadow", list: [1, 2] });
            return String(talks);
        });
        commands.register("test.forget", () => storage.set("last", undefined));
    )js"));
    CHECK(f.run("test.count") == "1");
    CHECK(f.run("test.count") == "2");
    f.engine.runScript(R"js(rccfrg.storage.set("x", true))js", {"meadow", 0});
    CHECK(f.engine.saveData() == R"({"script":{"x":true},"test":{"last":{"list":[1,2],"map":"meadow"},"talks":2}})");

    (void)f.run("test.forget");
    CHECK(f.engine.saveData() == R"({"script":{"x":true},"test":{"talks":2}})");

    // Загрузка заменяет всё; новая игра — пустой объект.
    f.engine.loadData(R"({"test":{"talks":10}})");
    CHECK(f.run("test.count") == "11");
    f.engine.loadData("{}");
    CHECK(f.run("test.count") == "1");
    f.engine.loadData("не JSON");
    CHECK(f.engine.saveData() == "{}");
}
