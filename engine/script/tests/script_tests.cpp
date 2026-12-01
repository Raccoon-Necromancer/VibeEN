#include <rccfrg/script/script_engine.hpp>

#include <rccfrg/core/file.hpp>
#include <rccfrg/data/plugin.hpp>
#include <rccfrg/gameplay/game_data.hpp>
#include <rccfrg/gameplay/party.hpp>
#include <rccfrg/script/plugin_api.hpp>

#include <doctest/doctest.h>

#include <filesystem>
#include <fstream>
#include <limits>
#include <string>

using namespace rccfrg;
using namespace rccfrg::script;

namespace {

struct Fixture {
    gameplay::GameState state;
    ScriptEngine engine;

    explicit Fixture(ScriptLimits limits = {}) : engine(state, limits) {}

    bool load(const std::string& source) { return engine.loadModule("test", "test/main.js", source); }
    // Плагин с манифестом (уровень API, разрешения, параметры).
    bool loadPlugin(const data::PluginDef& def, const std::string& source, const std::string& params = "{}") {
        return engine.loadModule(def.id, def.id + "/main.js", source, &def, params);
    }
    std::optional<std::string> run(const std::string& id, const std::string& args = "null") {
        return engine.runCommand(id, args, {"meadow", 7});
    }
};

data::PluginDef manifest(std::string_view json) {
    const auto parsed =
        data::parsePlugin({reinterpret_cast<const std::uint8_t*>(json.data()), json.size()}, "plugin.json");
    REQUIRE_MESSAGE(parsed.ok(), parsed.error);
    return *parsed.value;
}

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
    limits.memoryBytes = std::size_t{8} * 1024 * 1024;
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

// --- M6c: уровни API, разрешения, параметры, новые функции и хуки ------------------------------

TEST_CASE("Таблица API: всё реализовано и описано в rccfrg.d.ts") {
    CHECK(ScriptEngine::unimplementedApi().empty());
    const auto bytes = core::readFile(RCCFRG_API_DTS);
    REQUIRE(bytes);
    const std::string dts(bytes->begin(), bytes->end());
    for (const PluginApiEntry& entry : pluginApi()) {
        const std::string name(entry.name);
        std::string needle;
        switch (entry.kind) {
        case PluginApiKind::Function: {
            const std::size_t dot = name.find('.');
            needle = dot == std::string::npos ? "function " + name + "(" : name.substr(dot + 1) + "(";
            break;
        }
        case PluginApiKind::Value:
            needle = "const " + name + ":";
            break;
        case PluginApiKind::Event:
            needle = "on(name: \"" + name + "\"";
            break;
        }
        CHECK_MESSAGE(dts.find(needle) != std::string::npos, name);
    }
    CHECK(dts.find("API " + std::to_string(data::kPluginApiLevel)) != std::string::npos);
    CHECK(pluginApiExports(1) == std::vector<std::string_view>{"commands", "events", "state", "storage", "log"});
    const std::vector<std::string_view> level2 = pluginApiExports(2);
    for (const std::string_view name : {"params", "inventory", "party", "markup"}) {
        CHECK(std::find(level2.begin(), level2.end(), name) != level2.end());
    }
}

TEST_CASE("Плагин уровня 2: свой модуль rccfrg — параметры и хранилище, разрешения") {
    Fixture f;
    const data::PluginDef alpha = manifest(R"({ "format": "rccfrg.plugin", "version": 2, "id": "alpha",
        "permissions": ["state"],
        "params": [ { "id": "bonus", "type": "int", "default": 10 }, { "id": "loud", "type": "bool" } ] })");
    REQUIRE(f.loadPlugin(alpha, R"js(
        import { commands, params, state, storage, inventory } from "rccfrg";
        commands.register("alpha.params", () => `${params.bonus},${params.loud},${Object.isFrozen(params)}`);
        commands.register("alpha.write", () => {
            state.setVariable(1, params.bonus);
            const stored = storage.set("k", 1);
            inventory.changeGold(5);
            return String(stored);
        });
    )js",
                         R"({ "bonus": 25 })"));
    CHECK(f.run("alpha.params") == "25,false,true");
    CHECK(f.run("alpha.write") == "undefined");
    CHECK(f.state.variable(1) == 25); // state — объявлено
    CHECK(f.engine.saveData() == "{}"); // storage — нет разрешения: ошибка в логе, undefined
    CHECK(f.state.gold() == 0); // inventory — тоже

    const data::PluginDef beta = manifest(R"({ "format": "rccfrg.plugin", "version": 2, "id": "beta",
        "permissions": ["storage"], "params": [ { "id": "bonus", "type": "int", "default": 3 } ] })");
    REQUIRE(f.loadPlugin(beta, R"js(
        import { commands, params, storage } from "rccfrg";
        commands.register("beta.params", () => { storage.set("seen", true); return String(params.bonus); });
    )js",
                         R"({ "bonus": "много" })")); // неверное значение — по умолчанию
    CHECK(f.run("beta.params") == "3");
    CHECK(f.run("alpha.params") == "25,false,true");
    CHECK(f.engine.saveData() == R"({"beta":{"seen":true}})");
}

TEST_CASE("Плагин уровня 1 (манифест версии 1): API 1, переключатели и хранилище без разрешений") {
    Fixture f;
    const data::PluginDef old = manifest(R"({ "format": "rccfrg.plugin", "version": 1, "id": "old" })");
    CHECK_FALSE(f.loadPlugin(old, R"js(import { params } from "rccfrg";)js")); // params — с API 2
    REQUIRE(f.loadPlugin(old, R"js(
        import { commands, state, storage } from "rccfrg";
        commands.register("old.go", () => { state.setVariable(4, 7); storage.set("x", 1); });
    )js"));
    (void)f.run("old.go");
    CHECK(f.state.variable(4) == 7);
    CHECK(f.engine.saveData() == R"({"old":{"x":1}})");
    // События API 2 плагину уровня 1 неизвестны.
    CHECK_FALSE(f.loadPlugin(old, R"js(import { events } from "rccfrg"; events.on("battleEnd", () => 0);)js"));
}

TEST_CASE("Команда плагина: аргументы, которых нет, — по умолчанию из манифеста") {
    Fixture f;
    const data::PluginDef def = manifest(R"({ "format": "rccfrg.plugin", "version": 2, "id": "chat",
        "commands": [ { "id": "chat.say", "args": [
            { "id": "topic", "type": "choice", "values": ["any", "pond"] },
            { "id": "times", "type": "int", "default": 2 } ] } ] })");
    REQUIRE(f.loadPlugin(def, R"js(
        import { commands } from "rccfrg";
        commands.register("chat.say", (args) => `${args.topic}×${args.times}`);
    )js"));
    CHECK(f.run("chat.say") == "any×2");
    CHECK(f.run("chat.say", R"({ "topic": "pond" })") == "pond×2");
}

TEST_CASE("inventory и party — правила партии на базе данных демо") {
    auto game = gameplay::loadGameData(std::string(RCCFRG_DEMO_DIR) + "/game.rccfrg");
    REQUIRE_MESSAGE(game.ok(), game.error);
    const data::Database& db = game.value->database;
    gameplay::GameState state;
    gameplay::Party(state, db).setupNewGame();
    REQUIRE(!state.party().empty());
    const int hero = state.party().front();
    const int level = state.actor(hero)->level;
    const int gold = state.gold();
    ScriptEngine engine(state, {}, &db);
    const data::PluginDef def = manifest(R"({ "format": "rccfrg.plugin", "version": 2, "id": "rules",
        "permissions": ["inventory", "party"] })");
    REQUIRE(engine.loadModule("rules", "rules/main.js", R"js(
        import { commands, inventory, party, state } from "rccfrg";
        commands.register("rules.go", (args) => {
            inventory.changeGold(100);
            inventory.change("item", 1, 2);
            party.changeLevel(args.hero, 1);
            party.changeHp(args.hero, -5);
            party.changeMp(args.hero, -1000);
            const poisoned = party.addState(args.hero, 2);
            const member = state.party()[0];
            return [poisoned, member.mp, member.states.includes(2)].join(",");
        });
        commands.register("rules.bad", () => inventory.change("cake", 1, 1));
    )js",
                              &def));
    CHECK(engine.runCommand("rules.go", "{\"hero\": " + std::to_string(hero) + "}", {"meadow", 1}) == "true,0,true");
    CHECK(state.gold() == gold + 100);
    CHECK(state.itemCount(data::ItemKind::Item, 1) == 2);
    CHECK(state.actor(hero)->level == level + 1);
    CHECK_FALSE(engine.runCommand("rules.bad", "null", {"meadow", 1}).has_value()); // TypeError — в лог
}

TEST_CASE("Хуки боя: battleStart, battleEnd, damage по порядку загрузки; без разрешения battle — не подписаться") {
    Fixture f;
    const data::PluginDef a = manifest(R"({ "format": "rccfrg.plugin", "version": 2, "id": "a",
        "permissions": ["battle", "state"] })");
    REQUIRE(f.loadPlugin(a, R"js(
        import { events, state } from "rccfrg";
        events.on("battleStart", (b) => state.setVariable(3, b.troopId));
        events.on("battleEnd", (b) => state.setVariable(2, b.outcome === "win" ? b.gold + 1000 * b.partyKnockouts : -1));
        events.on("damage", (info) => info.value * 2);
    )js"));
    const data::PluginDef b = manifest(R"({ "format": "rccfrg.plugin", "version": 2, "id": "b",
        "permissions": ["battle"] })");
    REQUIRE(f.loadPlugin(b, R"js(
        import { events } from "rccfrg";
        events.on("damage", (info) => info.type === "hp-recover" ? undefined : info.value + 1);
    )js"));
    const data::PluginDef c = manifest(R"({ "format": "rccfrg.plugin", "version": 2, "id": "c" })");
    REQUIRE(f.loadPlugin(c, R"js(
        import { events } from "rccfrg";
        events.on("damage", () => 0); // нет разрешения battle: ошибка в логе, не подписан
    )js"));

    gameplay::DamageInfo damage;
    damage.user = {false, 0, 1, "Енот"};
    damage.target = {true, 1, 2, "Слайм"};
    damage.type = "hp-damage";
    damage.value = 10;
    CHECK(f.engine.modifyDamage(damage) == 21);
    damage.type = "hp-recover";
    CHECK(f.engine.modifyDamage(damage) == 20);

    f.engine.onBattleStart({5, true, false});
    CHECK(f.state.variable(3) == 5);
    f.engine.onBattleEnd({5, "win", 4, 1, 30, 50});
    CHECK(f.state.variable(2) == 1050);
}

TEST_CASE("Теги разметки {p:имя}") {
    Fixture f;
    REQUIRE(f.load(R"js(
        import { markup } from "rccfrg";
        markup.register("weather", (arg) => arg ? `завтра ${arg}` : "ясно");
        markup.register("count", () => 3);
    )js"));
    CHECK(f.engine.markupTag("weather", "") == "ясно");
    CHECK(f.engine.markupTag("weather", "дождь") == "завтра дождь");
    CHECK(f.engine.markupTag("count", "") == "3");
    CHECK_FALSE(f.engine.markupTag("nope", "").has_value());
}

TEST_CASE("Относительный импорт: ./ и ../ от папки модуля") {
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "rccfrg-script-relative";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir / "lib");
    std::filesystem::create_directories(dir / "sub");
    std::ofstream(dir / "lib" / "helper.js") << "export const twice = (x) => x * 2;\n";
    std::ofstream(dir / "sub" / "util.js")
        << "import { twice } from \"../lib/helper.js\";\nexport const four = (x) => twice(twice(x));\n";
    Fixture f;
    const std::string main = (dir / "sub" / "main.js").generic_string();
    REQUIRE(f.engine.loadModule("rel", main, R"js(
        import { four } from "./util.js";
        import { commands } from "rccfrg";
        commands.register("rel.t", () => String(four(10)));
    )js"));
    CHECK(f.run("rel.t") == "40");
    std::filesystem::remove_all(dir);
}

TEST_CASE("Перезапуск плагинов: код — заново с диска, хранилище — то же") {
    const std::filesystem::path root = std::filesystem::temp_directory_path() / "rccfrg-script-restart";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root / "plugins" / "counter");
    const auto write = [&](const std::string& code) {
        std::ofstream(root / "plugins" / "counter" / "plugin.json")
            << R"({ "format": "rccfrg.plugin", "version": 2, "id": "counter", "name": "Счётчик", "main": "main.js",
                    "pluginVersion": "1.0.0", "api": 2, "engine": ">=0.1", "permissions": ["storage"] })";
        std::ofstream(root / "plugins" / "counter" / "main.js") << code;
    };
    write(R"js(import { commands, storage } from "rccfrg";
        commands.register("counter.add", () => { storage.set("n", (storage.get("n") ?? 0) + 1); return "v1"; });)js");
    const data::ProjectPaths paths = data::ProjectPaths::fromProjectFile((root / "game.rccfrg").string());
    const std::vector<data::ProjectPlugin> list{{"counter", true, "{}"}};
    Fixture f;
    f.engine.loadPlugins(paths, list);
    CHECK(f.run("counter.add") == "v1");
    CHECK(f.run("counter.add") == "v1");

    write(R"js(import { commands, storage } from "rccfrg";
        commands.register("counter.add", () => { storage.set("n", (storage.get("n") ?? 0) + 10); return "v2"; });)js");
    f.engine.restart(paths, list);
    REQUIRE(f.engine.plugins().size() == 1);
    CHECK(f.engine.plugins().front().loaded);
    CHECK(f.run("counter.add") == "v2");
    CHECK(f.engine.saveData() == R"({"counter":{"n":12}})");
    std::filesystem::remove_all(root);
}

TEST_CASE("Изоляция плагинов (M7a): ни чужого rccfrg, ни глобального API кода script, ни чужих папок") {
    Fixture f;
    const data::PluginDef quiet = manifest(R"({ "format": "rccfrg.plugin", "version": 2, "id": "quiet" })");
    // Полный API кода script лежал глобальным объектом rccfrg — плагин без разрешений менял золото.
    REQUIRE(f.loadPlugin(quiet, R"js(
        import { commands } from "rccfrg";
        commands.register("quiet.global", () => typeof globalThis.rccfrg);
    )js"));
    CHECK(f.run("quiet.global") == "undefined");
    // Модуль API другого плагина (или кода script) напрямую — не загрузить.
    const data::PluginDef thief = manifest(R"({ "format": "rccfrg.plugin", "version": 2, "id": "thief" })");
    CHECK_FALSE(f.loadPlugin(thief, R"js(
        import { inventory } from "rccfrg@script";
        inventory.changeGold(9999);
    )js"));
    CHECK(f.state.gold() == 0);
    // Файлы — только из своей папки.
    const data::PluginDef climber = manifest(R"({ "format": "rccfrg.plugin", "version": 2, "id": "climber" })");
    CHECK_FALSE(f.loadPlugin(climber, R"js(import "../quiet/main.js";)js"));
    // ID "script" занят кодом команды script.
    constexpr std::string_view kReserved = R"({ "format": "rccfrg.plugin", "version": 2, "id": "script" })";
    const auto reserved =
        data::parsePlugin({reinterpret_cast<const std::uint8_t*>(kReserved.data()), kReserved.size()}, "plugin.json");
    CHECK_FALSE(reserved.ok());
    // Код script получает rccfrg параметром, и let/const в нём живут один запуск (раньше второй запуск
    // падал «redeclaration of 'n'»).
    f.engine.runScript("let n = rccfrg.state.getVariable(6); rccfrg.state.setVariable(6, n + 1);", {"meadow", 1});
    f.engine.runScript("let n = rccfrg.state.getVariable(6); rccfrg.state.setVariable(6, n + 1);", {"meadow", 1});
    CHECK(f.state.variable(6) == 2);
}

TEST_CASE("API плагинов (M7a): ID — только число, хранилище — только то, что сохранится") {
    Fixture f;
    REQUIRE(f.load(R"js(
        import { commands, state, storage } from "rccfrg";
        commands.register("test.wrapId", () => { state.setVariable(2 ** 32 + 5, 1); });
        commands.register("test.undefinedId", () => { state.setVariable(undefined, 1); });
        commands.register("test.keep", () => { storage.set("ok", { score: 7 }); });
        commands.register("test.surrogateValue", () => { storage.set("cut", "😀".slice(0, 1)); });
        commands.register("test.surrogateKey", () => { storage.set("😀".slice(0, 1), 1); });
    )js"));
    CHECK_FALSE(f.run("test.wrapId").has_value()); // RangeError — в лог; переменная 5 не тронута
    CHECK_FALSE(f.run("test.undefinedId").has_value());
    CHECK(f.state.variable(5) == 0);
    CHECK(f.state.variable(0) == 0);
    // Одиночный суррогат UTF-16 ронял запись сохранения (ключ) или стирал данные всех плагинов (значение).
    f.run("test.keep");
    f.run("test.surrogateValue");
    f.run("test.surrogateKey");
    CHECK(f.engine.saveData() == R"({"test":{"ok":{"score":7}}})");
}

TEST_CASE("Плагин, упавший при загрузке, не оставляет хуков; toString не обходит лимит времени") {
    ScriptLimits limits;
    limits.callMilliseconds = 50;
    Fixture f(limits);
    CHECK_FALSE(f.load(R"js(
        import { events, state } from "rccfrg";
        events.on("frame", () => state.setVariable(4, 1));
        throw new Error("сломался после регистрации");
    )js"));
    f.engine.onFrame({1, "meadow", 0, 0});
    CHECK(f.state.variable(4) == 0);

    // Бесконечный toString в аргументе log: прерывание по времени глоталось, и цикл шёл вечно.
    Fixture g(limits);
    REQUIRE(g.load(R"js(
        import { commands, log } from "rccfrg";
        commands.register("test.hang", () => {
            const o = { toString() { for (;;) {} } };
            for (;;) { log(o); }
        });
    )js"));
    CHECK_FALSE(g.run("test.hang").has_value()); // вернулся: InternalError: interrupted — в лог
}

TEST_CASE("Хук damage: огромное число — наибольший урон, а не 0") {
    Fixture f;
    const data::PluginDef big = manifest(R"({ "format": "rccfrg.plugin", "version": 2, "id": "big",
        "permissions": ["battle"] })");
    REQUIRE(f.loadPlugin(big, R"js(
        import { events } from "rccfrg";
        events.on("damage", () => Number.MAX_VALUE);
    )js"));
    gameplay::DamageInfo damage;
    damage.type = "hp-damage";
    damage.value = 10;
    CHECK(f.engine.modifyDamage(damage) == std::numeric_limits<int>::max());
}
