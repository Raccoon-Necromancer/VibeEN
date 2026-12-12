#include <rccfrg/script/script_engine.hpp>

#include <rccfrg/audio/audio.hpp>
#include <rccfrg/core/event_bus.hpp>
#include <rccfrg/core/file.hpp>
#include <rccfrg/core/pak.hpp>
#include <rccfrg/core/vfs.hpp>
#include <rccfrg/data/event.hpp>
#include <rccfrg/data/plugin.hpp>
#include <rccfrg/data/save_file.hpp>
#include <rccfrg/gameplay/events.hpp>
#include <rccfrg/gameplay/game_audio.hpp>
#include <rccfrg/gameplay/game_data.hpp>
#include <rccfrg/gameplay/party.hpp>
#include <rccfrg/gameplay/save_game.hpp>
#include <rccfrg/input/input.hpp>
#include <rccfrg/script/plugin_api.hpp>
#include <rccfrg/test/temp_folder.hpp>

#include <doctest/doctest.h>
#include <SDL3/SDL_log.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <map>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace rccfrg;
using namespace rccfrg::script;

namespace {

using rccfrg::test::TempFolder;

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

// Ошибки и предупреждения лога, пока объект жив: вывод SDL перехватывается (и передаётся дальше, в консоль;
// forward = false — не передаётся: тысячи одинаковых ошибок).
class LogCapture {
public:
    explicit LogCapture(bool forward = true) : m_forward(forward) {
        SDL_GetLogOutputFunction(&m_previous, &m_previousData);
        SDL_SetLogOutputFunction(output, this);
    }
    ~LogCapture() { SDL_SetLogOutputFunction(m_previous, m_previousData); }
    LogCapture(const LogCapture&) = delete;
    LogCapture& operator=(const LogCapture&) = delete;

    // Сколько ошибок содержат text.
    [[nodiscard]] std::size_t errors(std::string_view text) const {
        return static_cast<std::size_t>(std::count_if(m_errors.begin(), m_errors.end(), [&](const std::string& line) {
            return line.find(text) != std::string::npos;
        }));
    }

    // Сколько предупреждений содержат text.
    [[nodiscard]] std::size_t warnings(std::string_view text) const {
        return static_cast<std::size_t>(
            std::count_if(m_warnings.begin(), m_warnings.end(),
                          [&](const std::string& line) { return line.find(text) != std::string::npos; }));
    }

private:
    static void SDLCALL output(void* userdata, int category, SDL_LogPriority priority, const char* message) {
        auto* self = static_cast<LogCapture*>(userdata);
        if (priority >= SDL_LOG_PRIORITY_ERROR) {
            self->m_errors.emplace_back(message);
        } else if (priority == SDL_LOG_PRIORITY_WARN) {
            self->m_warnings.emplace_back(message);
        }
        if (self->m_forward && self->m_previous != nullptr) {
            self->m_previous(self->m_previousData, category, priority, message);
        }
    }

    bool m_forward = true;
    SDL_LogOutputFunction m_previous = nullptr;
    void* m_previousData = nullptr;
    std::vector<std::string> m_errors;
    std::vector<std::string> m_warnings;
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
    core::events().publish(gameplay::FrameInfo{1, "meadow", 3, 4});
    core::events().publish(gameplay::FrameInfo{2, "meadow", 3, 4});
    core::events().publish(gameplay::FrameInfo{3, "meadow", 4, 4});
    core::events().publish(gameplay::FrameInfo{4, "meadow", 4, 5});
    CHECK(f.state.variable(5) == 2);
    core::events().publish(gameplay::MapEntered{"house"});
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

// Экран карты для API уровня 4: запоминает команды; частицы «есть» только у эффекта 2.
struct RecordingScreen final : gameplay::PluginScreen {
    std::vector<data::EventCommand> commands;
    bool pluginCommand(const data::EventCommand& command) override {
        commands.push_back(command);
        const auto* particles = std::get_if<data::ParticlesCommand>(&command.body);
        return particles == nullptr || particles->effect == 2 || particles->mode == data::ParticlesMode::Stop;
    }
    [[nodiscard]] data::WeatherSetting currentWeather() const override {
        data::WeatherSetting weather;
        for (const data::EventCommand& command : commands) {
            if (const auto* set = std::get_if<data::WeatherCommand>(&command.body)) {
                weather = set->weather;
            }
        }
        return weather;
    }
    // Свет плагинов (M13d): клетка и свет по ID.
    struct AddedLight {
        float x = 0.0f;
        float y = 0.0f;
        data::LightSource light;
    };
    std::map<int, AddedLight> lights;
    int nextLight = 1;
    int addLight(float cellX, float cellY, const data::LightSource& light) override {
        lights[nextLight] = {cellX, cellY, light};
        return nextLight++;
    }
    bool removeLight(int id) override { return lights.erase(id) > 0; }
    // Материалы (M13e): цель → материал (nullopt — снят); событие 5 — есть.
    std::map<int, std::optional<data::MaterialSetting>> materials;
    bool setMaterial(int target, const std::optional<data::MaterialSetting>& material) override {
        if (target != data::kRoutePlayer && target != 5) {
            return false;
        }
        materials[target] = material;
        return true;
    }
};

TEST_CASE("Плагин уровня 4: time — часы игры, lights — свет на карте (M13d)") {
    Fixture f;
    RecordingScreen screen;
    f.state.setClock({.day = 2, .minute = 19 * 60 + 40, .units = 0, .running = true, .speed = 100});
    const data::PluginDef lamp = manifest(R"({ "format": "rccfrg.plugin", "version": 2, "id": "lamp", "api": 4,
        "permissions": ["screen", "state"] })");
    REQUIRE(f.loadPlugin(lamp, R"js(
        import { commands, time, lights } from "rccfrg";
        commands.register("lamp.now", () => `${time.day()} ${time.hour()}:${time.minute()}`);
        commands.register("lamp.morning", () => { time.set(7, 30); time.run(false); return "ok"; });
        commands.register("lamp.add", () => String(lights.add({ x: 3, y: 4.5 }, { radius: 200, color: "#80c0ff", flicker: 0.2 })));
        commands.register("lamp.plain", () => String(lights.add({ x: 1, y: 1 })));
        commands.register("lamp.remove", (id) => String(lights.remove(id)));
        commands.register("lamp.bad", () => {
            const errors = [];
            try { lights.add({ x: 1, y: 1 }, { radius: 5000 }); } catch (e) { errors.push(e instanceof RangeError); }
            try { lights.add(); } catch (e) { errors.push(e instanceof TypeError); }
            try { lights.add({ x: 1, y: 1 }, { color: "жёлтый" }); } catch (e) { errors.push(e instanceof RangeError); }
            try { time.set(); } catch (e) { errors.push(e instanceof TypeError); }
            return errors.join(",");
        });
    )js"));
    CHECK(f.run("lamp.now") == "2 19:40");
    CHECK(f.run("lamp.add") == "0"); // карты нет — света нет
    f.engine.setScreen(&screen);
    CHECK(f.run("lamp.add") == "1");
    REQUIRE(screen.lights.count(1) == 1);
    CHECK(screen.lights[1].x == doctest::Approx(3.0f));
    CHECK(screen.lights[1].y == doctest::Approx(4.5f));
    CHECK(screen.lights[1].light.radius == 200);
    CHECK(screen.lights[1].light.color == "#80c0ff");
    CHECK(screen.lights[1].light.flicker == doctest::Approx(0.2));
    CHECK(f.run("lamp.plain") == "2");
    CHECK(screen.lights[2].light == data::LightSource{});
    CHECK(f.run("lamp.remove", "1") == "true");
    CHECK(f.run("lamp.remove", "1") == "false");
    CHECK(f.run("lamp.bad") == "true,true,true,true");
    // 7:30 раньше 19:40 — это уже утро следующего дня; часы стоят.
    CHECK(f.run("lamp.morning") == "ok");
    CHECK(f.state.clock().day == 3);
    CHECK(f.state.clock().minute == 7 * 60 + 30);
    CHECK_FALSE(f.state.clock().running);
    f.engine.setScreen(nullptr);
}

TEST_CASE("Плагин уровня 4: shaders — фильтры командой «Фильтр экрана», материалы (M13e)") {
    Fixture f;
    RecordingScreen screen;
    const data::PluginDef glow = manifest(R"({ "format": "rccfrg.plugin", "version": 3, "id": "glow", "api": 4,
        "permissions": ["shaders"] })");
    REQUIRE(f.loadPlugin(glow, R"js(
        import { commands, shaders } from "rccfrg";
        commands.register("glow.on", () => String(shaders.enable("glow.tint", { strength: 0.5, tone: "#ff8000" }, 60)));
        commands.register("glow.plain", () => String(shaders.enable("glow.tint")));
        commands.register("glow.set", () => String(shaders.set("glow.tint", "strength", 0.25, 30)));
        commands.register("glow.off", () => String(shaders.disable("glow.tint", 10)));
        commands.register("glow.material", () =>
            [shaders.material("player", "glow.shine", { speed: 2 }), shaders.material(5, "glow.shine"),
             shaders.material(7, "glow.shine"), shaders.material("5", null)].join(","));
        commands.register("glow.bad", () => {
            const errors = [];
            try { shaders.enable(); } catch (e) { errors.push(e instanceof TypeError); }
            try { shaders.enable("glow.tint", { strength: "много" }); } catch (e) { errors.push(e instanceof RangeError); }
            try { shaders.enable(3); } catch (e) { errors.push(e instanceof TypeError); }
            try { shaders.set("glow.tint", "strength", {}); } catch (e) { errors.push(e instanceof TypeError); }
            try { shaders.material("hero", "glow.shine"); } catch (e) { errors.push(e instanceof RangeError); }
            return errors.join(",");
        });
    )js"));
    CHECK(f.run("glow.on") == "false"); // карты нет
    f.engine.setScreen(&screen);
    CHECK(f.run("glow.on") == "true");
    CHECK(f.run("glow.plain") == "true");
    CHECK(f.run("glow.set") == "true");
    CHECK(f.run("glow.off") == "true");
    REQUIRE(screen.commands.size() == 4);
    const auto& on = std::get<data::ScreenFilterCommand>(screen.commands[0].body);
    CHECK(on.shader == "glow.tint");
    CHECK(on.mode == data::ScreenFilterMode::On);
    CHECK(on.frames == 60);
    CHECK(on.paramsJson == R"({"strength":0.5,"tone":"#ff8000"})");
    const auto& plain = std::get<data::ScreenFilterCommand>(screen.commands[1].body);
    CHECK(plain.paramsJson == "{}");
    CHECK(plain.frames == 30);
    const auto& set = std::get<data::ScreenFilterCommand>(screen.commands[2].body);
    CHECK(set.mode == data::ScreenFilterMode::Set);
    CHECK(set.paramsJson == R"({"strength":0.25})");
    CHECK(set.frames == 30);
    const auto& off = std::get<data::ScreenFilterCommand>(screen.commands[3].body);
    CHECK(off.mode == data::ScreenFilterMode::Off);
    CHECK(off.frames == 10);
    CHECK(f.run("glow.material") == "true,true,false,true");
    REQUIRE(screen.materials.count(data::kRoutePlayer) == 1);
    CHECK(screen.materials[data::kRoutePlayer] == data::MaterialSetting{"glow.shine", R"({"speed":2})"});
    CHECK_FALSE(screen.materials[5].has_value()); // снят последним вызовом
    CHECK(f.run("glow.bad") == "true,true,true,true,true");
    f.engine.setScreen(nullptr);

    // Без разрешения shaders — ошибка в логе, функция ничего не делает.
    Fixture g;
    const data::PluginDef plain3 = manifest(R"({ "format": "rccfrg.plugin", "version": 3, "id": "dim", "api": 4 })");
    REQUIRE(g.loadPlugin(plain3, R"js(
        import { commands, shaders } from "rccfrg";
        commands.register("dim.on", () => String(shaders.enable("glow.tint")));
    )js"));
    RecordingScreen other;
    g.engine.setScreen(&other);
    CHECK(g.run("dim.on") == "undefined");
    CHECK(other.commands.empty());
    g.engine.setScreen(nullptr);
}

TEST_CASE("Плагин уровня 4: weather — команда «Погода» экрану карты, current — без разрешения") {
    Fixture f;
    RecordingScreen screen;
    const data::PluginDef sky = manifest(R"({ "format": "rccfrg.plugin", "version": 2, "id": "sky", "api": 4,
        "permissions": ["screen"] })");
    REQUIRE(f.loadPlugin(sky, R"js(
        import { commands, weather } from "rccfrg";
        commands.register("sky.storm", () => {
            weather.set("storm", 12, 0);
            const now = weather.current();
            return `${now.kind}:${now.power}`;
        });
        commands.register("sky.petals", () => { weather.set("effect", 3, 120, 4); return String(weather.current().effect); });
        commands.register("sky.bad", () => {
            try { weather.set("hail"); return "нет"; } catch (e) { return e instanceof TypeError ? "TypeError" : "?"; }
        });
    )js"));
    CHECK(f.run("sky.storm") == "none:5"); // карты нет: ничего, погоды нет
    f.engine.setScreen(&screen);
    CHECK(f.run("sky.storm") == "storm:9"); // сила — к пределу
    REQUIRE(screen.commands.size() == 1);
    const auto& storm = std::get<data::WeatherCommand>(screen.commands[0].body);
    CHECK(storm.frames == 0);
    CHECK_FALSE(storm.wait);
    CHECK(f.run("sky.petals") == "4");
    const auto& petals = std::get<data::WeatherCommand>(screen.commands[1].body);
    CHECK(petals.weather.kind == data::WeatherKind::Effect);
    CHECK(petals.weather.power == 3);
    CHECK(petals.frames == 120);
    CHECK(f.run("sky.bad") == "TypeError");
    f.engine.setScreen(nullptr);
}

TEST_CASE("Плагин уровня 6: audio — музыка, фон, джингл, звуки; current — без разрешения; события (M15a)") {
    Fixture f;
    auto system = rccfrg::audio::AudioSystem::create({.device = false});
    const data::ProjectPaths paths = data::ProjectPaths::fromProjectFile("/games/demo/game.rccfrg");
    system->setProjectRoot(paths.root());
    gameplay::GameAudio sound;
    sound.bind(system.get(), &paths);
    f.engine.setAudio(&sound);
    const data::PluginDef dj = manifest(R"({ "format": "rccfrg.plugin", "version": 2, "id": "dj", "api": 6,
        "permissions": ["audio"] })");
    REQUIRE(f.loadPlugin(dj, R"js(
        import { commands, audio, events } from "rccfrg";
        let heard = [];
        events.on("musicChanged", (info) => heard.push(info.path));
        events.on("jingleEnded", (info) => heard.push("jingle " + info.path));
        commands.register("dj.play", () => {
            audio.playMusic("assets/audio/music/house.ogg", 80, 120, -50, 30);
            audio.playAmbience(2, "assets/audio/ambience/birds.ogg", 60);
            audio.playJingle("assets/audio/jingles/find.ogg", 90, 100, 0, true);
            audio.playSound("assets/audio/sounds/ok.ogg", 100, 180, 20);
            audio.saveMusic();
            const now = audio.current();
            return `${now.music.file}:${now.music.volume}:${now.music.pitch}:${now.music.pan}|${now.ambience[1].file}|${now.ambience.length}`;
        });
        commands.register("dj.quiet", () => {
            audio.stopAmbience();
            audio.fadeMusic(0);
            audio.stopSounds();
            return `${audio.current().music.file}|${audio.current().ambience[1].file}`;
        });
        commands.register("dj.back", () => { audio.restoreMusic(); return audio.current().music.file; });
        commands.register("dj.heard", () => heard.join(","));
        commands.register("dj.bad", () => {
            const errors = [];
            try { audio.playMusic("/etc/passwd"); } catch (e) { errors.push(e instanceof TypeError); }
            try { audio.playAmbience(5, "assets/a.ogg"); } catch (e) { errors.push(e instanceof RangeError); }
            try { audio.playJingle(""); } catch (e) { errors.push(e instanceof TypeError); }
            try { audio.playSound(3); } catch (e) { errors.push(e instanceof TypeError); }
            return errors.join(",");
        });
    )js"));
    CHECK(f.run("dj.play") == "assets/audio/music/house.ogg:80:120:-50|assets/audio/ambience/birds.ogg|4");
    CHECK(system->currentMusic() == paths.resolve("assets/audio/music/house.ogg"));
    CHECK(sound.savedMusic().has_value());
    CHECK(f.run("dj.quiet") == "|");
    CHECK(f.run("dj.back") == "assets/audio/music/house.ogg");
    // Файла джингла нет — его длина неизвестна: джингл «доиграл» сразу (M16c — по длине в шагах логики).
    rccfrg::core::events().dispatchQueued();
    CHECK(f.run("dj.heard") ==
          "assets/audio/music/house.ogg,jingle assets/audio/jingles/find.ogg,,assets/audio/music/house.ogg");
    CHECK(f.run("dj.bad") == "true,true,true,true");

    // Без разрешения audio — ничего, кроме current.
    const data::PluginDef mute = manifest(R"({ "format": "rccfrg.plugin", "version": 2, "id": "mute", "api": 6 })");
    REQUIRE(f.loadPlugin(mute, R"js(
        import { commands, audio } from "rccfrg";
        commands.register("mute.try", () => { audio.fadeMusic(0); return audio.current().music.file; });
    )js"));
    CHECK(f.run("mute.try") == "assets/audio/music/house.ogg");
    f.engine.setAudio(nullptr);
}

TEST_CASE("Плагин уровня 7: input — свои действия и встроенные, долгое нажатие, устройство; deviceChanged (M16d)") {
    Fixture f;
    input::Input in;
    input::Bindings bindings(input::kActionCount + 1);
    const SDL_Scancode keys[] = {SDL_SCANCODE_P};
    const auto snap = static_cast<input::ActionId>(input::kActionCount);
    bindings.assignIfFree(snap, keys, input::kNoButton);
    in.setBindings(bindings);
    in.setLongPressSteps(3);
    std::vector<gameplay::GameAction> actions;
    for (std::size_t i = 0; i < input::kActionCount; ++i) {
        actions.push_back({std::string(input::actionName(static_cast<input::Action>(i))),
                           static_cast<input::ActionId>(i),
                           {},
                           {},
                           {},
                           {},
                           {}});
    }
    actions.push_back({"camera.snap", snap, "camera", "Снимок", {}, {"p"}, {}});
    f.engine.setInput(&in, actions);
    int shots = 0;
    f.engine.setScreenshot([&shots] { ++shots; });
    const data::PluginDef camera = manifest(R"({ "format": "rccfrg.plugin", "version": 3, "id": "camera", "api": 7,
        "permissions": ["screen"], "actions": [ { "id": "camera.snap", "keys": ["p"] } ] })");
    REQUIRE(f.loadPlugin(camera, R"js(
        import { commands, input, screen, events } from "rccfrg";
        let devices = [];
        events.on("deviceChanged", (info) => devices.push(info.device));
        events.on("textEntered", (info) => devices.push(info.actorId + ":" + info.text));
        commands.register("camera.state", () => [input.pressed("snap"), input.triggered("camera.snap"),
            input.longPressed("snap"), input.pressed("ok"), input.triggered("pageUp"), input.lastDevice()].join(","));
        commands.register("camera.shoot", () => { if (input.triggered("snap")) screen.screenshot(); return ""; });
        commands.register("camera.devices", () => devices.join(","));
        commands.register("camera.bad", () => {
            const errors = [];
            try { input.pressed("nope"); } catch (e) { errors.push(e instanceof RangeError); }
            try { input.pressed("debug"); } catch (e) { errors.push(e instanceof RangeError); }
            try { input.triggered(3); } catch (e) { errors.push(e instanceof TypeError); }
            return errors.join(",");
        });
    )js"));
    in.injectKey(SDL_SCANCODE_P, true);
    in.handleEvent([] {
        SDL_Event event{};
        event.type = SDL_EVENT_KEY_DOWN;
        event.key.scancode = SDL_SCANCODE_RETURN;
        event.key.down = true;
        return event;
    }());
    in.beginStep();
    CHECK(f.run("camera.state") == "true,true,false,true,false,keyboard");
    CHECK(f.run("camera.shoot") == "");
    CHECK(shots == 1);
    for (int i = 0; i < 3; ++i) {
        in.beginStep();
    }
    CHECK(f.run("camera.state") == "true,false,true,true,false,keyboard");
    CHECK(f.run("camera.shoot") == "");
    CHECK(shots == 1);
    in.injectPress(input::Action::PageUp, input::Device::Gamepad);
    in.beginStep();
    CHECK(f.run("camera.state") == "true,false,false,true,true,gamepad");
    CHECK(f.run("camera.bad") == "true,true,true");

    // Событие deviceChanged — с шины, как остальные события движка.
    core::events().publish(gameplay::DeviceChanged{"gamepad"});
    core::events().publish(gameplay::DeviceChanged{"touch"});
    core::events().publish(gameplay::TextEntered{1, "Аня"}); // «Ввод имени» принят
    CHECK(f.run("camera.devices") == "gamepad,touch,1:Аня");

    // Без ввода — ничего не нажато, устройство — клавиатура; без разрешения screen снимка нет.
    f.engine.setInput(nullptr, actions);
    CHECK(f.run("camera.state") == "false,false,false,false,false,keyboard");
    const data::PluginDef blind = manifest(R"({ "format": "rccfrg.plugin", "version": 2, "id": "blind", "api": 7 })");
    REQUIRE(f.loadPlugin(blind, R"js(
        import { commands, screen } from "rccfrg";
        commands.register("blind.shoot", () => { screen.screenshot(); return "ok"; });
    )js"));
    CHECK(f.run("blind.shoot") == "ok");
    CHECK(shots == 1);
}

TEST_CASE("Плагин уровня 7: input.rumble — вибрация на шине, сила и время в пределах; без разрешения — нет (M16e)") {
    Fixture f;
    std::vector<gameplay::RumbleRequested> requests;
    const core::Subscription subscription = core::events().subscribe<gameplay::RumbleRequested>(
        [&](const gameplay::RumbleRequested& r) { requests.push_back(r); });
    const data::PluginDef buzz = manifest(R"({ "format": "rccfrg.plugin", "version": 2, "id": "buzz", "api": 7,
        "permissions": ["input"] })");
    REQUIRE(f.loadPlugin(buzz, R"js(
        import { commands, input } from "rccfrg";
        commands.register("buzz.hit", () => { input.rumble(80, 30); input.rumble(); input.rumble(500, 0); return ""; });
    )js"));
    CHECK(f.run("buzz.hit") == "");
    REQUIRE(requests.size() == 3);
    CHECK(requests[0].power == 80);
    CHECK(requests[0].frames == 30);
    CHECK(requests[1].power == 60); // как у команды «Вибрация»
    CHECK(requests[1].frames == 20);
    CHECK(requests[2].power == 100);
    CHECK(requests[2].frames == 1);

    const data::PluginDef still = manifest(R"({ "format": "rccfrg.plugin", "version": 2, "id": "still", "api": 7 })");
    REQUIRE(f.loadPlugin(still, R"js(
        import { commands, input } from "rccfrg";
        commands.register("still.hit", () => { input.rumble(50, 10); return "ok"; });
    )js"));
    CHECK(f.run("still.hit") == "ok");
    CHECK(requests.size() == 3);
}

TEST_CASE("Плагин уровня 6: audio.setEffect — эффект на шинах мира, в current — эффекты; выключатель (M15c)") {
    Fixture f;
    auto system = rccfrg::audio::AudioSystem::create({.device = false});
    const data::ProjectPaths paths = data::ProjectPaths::fromProjectFile("/games/demo/game.rccfrg");
    gameplay::GameAudio sound;
    sound.bind(system.get(), &paths);
    const data::AudioSystemDef presets;
    sound.bindEffects(&presets, true);
    f.engine.setAudio(&sound);
    data::Features features;
    f.engine.setFeatures(&features);
    const data::PluginDef cave = manifest(R"({ "format": "rccfrg.plugin", "version": 2, "id": "cave", "api": 6,
        "permissions": ["audio"] })");
    REQUIRE(f.loadPlugin(cave, R"js(
        import { commands, audio } from "rccfrg";
        const show = () => {
            const e = audio.current().effects;
            return `${e.music.preset}:${e.music.share}|${e.ambience.preset}|${e.world.preset}:${e.world.share}`;
        };
        commands.register("cave.in", () => { audio.setEffect("all", "cave"); return show(); });
        commands.register("cave.radio", () => { audio.setEffect("music", "radio", 40, 0); return show(); });
        commands.register("cave.out", () => { audio.setEffect("world", ""); return show(); });
        commands.register("cave.bad", () => {
            const errors = [];
            try { audio.setEffect("ui", "cave"); } catch (e) { errors.push(e instanceof RangeError); }
            try { audio.setEffect("all", "nope"); } catch (e) { errors.push(e instanceof RangeError); }
            try { audio.setEffect("all"); } catch (e) { errors.push(e instanceof TypeError); }
            try { audio.setEffect("all", 3); } catch (e) { errors.push(e instanceof TypeError); }
            return errors.join(",");
        });
    )js"));
    CHECK(f.run("cave.in") == "cave:100|cave|cave:100");
    CHECK(system->stats().effects == 3);
    CHECK(f.run("cave.radio") == "radio:40|cave|cave:100");
    CHECK(system->effect(rccfrg::audio::EffectBus::Music).share == doctest::Approx(0.4f));
    CHECK(f.run("cave.out") == "radio:40|cave|:0");
    CHECK(f.run("cave.bad") == "true,true,true,true");

    // Возможность «Эффекты звука» выключена — функция ничего не делает.
    features.soundEffects = false;
    CHECK(f.run("cave.in") == "radio:40|cave|:0");
    f.engine.setFeatures(nullptr);
    f.engine.setAudio(nullptr);
}

TEST_CASE("Плагин уровня 6: audio.playSoundAt — звук из клетки героя, события или клетки карты (M15b)") {
    Fixture f;
    RecordingScreen screen;
    const data::PluginDef echo = manifest(R"({ "format": "rccfrg.plugin", "version": 2, "id": "echo", "api": 6,
        "permissions": ["audio"] })");
    REQUIRE(f.loadPlugin(echo, R"js(
        import { commands, audio } from "rccfrg";
        commands.register("echo.all", () => {
            audio.playSoundAt("assets/audio/sounds/ok.ogg", "player");
            audio.playSoundAt("assets/audio/sounds/ok.ogg", 7, 3, 50, 120);
            audio.playSoundAt("assets/audio/sounds/ok.ogg", { x: 4, y: 9 }, 99); // радиус — к пределу 64
            return "ok";
        });
        commands.register("echo.bad", () => {
            const errors = [];
            try { audio.playSoundAt("assets/audio/sounds/ok.ogg"); } catch (e) { errors.push(e.constructor.name); }
            try { audio.playSoundAt("assets/audio/sounds/ok.ogg", "hero"); } catch (e) { errors.push(e.constructor.name); }
            try { audio.playSoundAt("assets/audio/sounds/ok.ogg", { x: -1, y: 2 }); } catch (e) { errors.push(e.constructor.name); }
            return errors.join(",");
        });
    )js"));
    CHECK(f.run("echo.all") == "ok"); // не на карте — без позиции, молча
    CHECK(screen.commands.empty());
    f.engine.setScreen(&screen);
    CHECK(f.run("echo.all") == "ok");
    REQUIRE(screen.commands.size() == 3);
    const auto& hero = std::get<data::PlaySoundCommand>(screen.commands[0].body);
    CHECK(hero.target == data::kRoutePlayer);
    CHECK(hero.radius == 8);
    const auto& event = std::get<data::PlaySoundCommand>(screen.commands[1].body);
    CHECK(event.target == 7);
    CHECK(event.radius == 3);
    CHECK(event.volume == 50);
    CHECK(event.pitch == 120);
    const auto& cell = std::get<data::PlaySoundCommand>(screen.commands[2].body);
    CHECK(cell.target == data::kSoundAtCell);
    CHECK(cell.x == 4);
    CHECK(cell.y == 9);
    CHECK(cell.radius == 64);
    const std::string bad = f.run("echo.bad").value_or("нет ответа");
    CHECK_MESSAGE(bad == "TypeError,RangeError,RangeError", bad);
    f.engine.setScreen(nullptr);
}

TEST_CASE("Плагин уровня 4: камера — screen.scroll, follow, zoom, shake (M13c)") {
    Fixture f;
    RecordingScreen screen;
    const data::PluginDef cam = manifest(R"({ "format": "rccfrg.plugin", "version": 2, "id": "cam", "api": 4,
        "permissions": ["screen"] })");
    REQUIRE(f.loadPlugin(cam, R"js(
        import { commands, screen } from "rccfrg";
        commands.register("cam.all", () => {
            screen.scroll("left", 3, 9);
            screen.scroll({ x: 12, y: 7 });
            screen.scroll("back", 2);
            screen.follow(4);
            screen.follow("stay");
            screen.follow();
            screen.zoom(7, 30);
            screen.shake();
            screen.shake(9, 1, 0);
            return "ok";
        });
        commands.register("cam.bad", () => {
            const errors = [];
            try { screen.scroll("north"); } catch (e) { errors.push(e instanceof TypeError); }
            try { screen.scroll(); } catch (e) { errors.push(e instanceof TypeError); }
            try { screen.follow("hero"); } catch (e) { errors.push(e instanceof RangeError); }
            try { screen.zoom(NaN); } catch (e) { errors.push(e instanceof RangeError); }
            return errors.join(",");
        });
    )js"));
    f.engine.setScreen(&screen);
    CHECK(f.run("cam.all") == "ok");
    REQUIRE(screen.commands.size() == 9);
    const auto& left = std::get<data::ScrollMapCommand>(screen.commands[0].body);
    CHECK(left.mode == data::ScrollMode::By);
    CHECK(left.direction == data::Direction::Left);
    CHECK(left.distance == 3);
    CHECK(left.speed == 6); // к пределу
    CHECK_FALSE(left.wait);
    const auto& cell = std::get<data::ScrollMapCommand>(screen.commands[1].body);
    CHECK(cell.mode == data::ScrollMode::To);
    CHECK(cell.x == 12);
    CHECK(cell.y == 7);
    CHECK(cell.speed == 4);
    const auto& back = std::get<data::ScrollMapCommand>(screen.commands[2].body);
    CHECK(back.mode == data::ScrollMode::Back);
    CHECK(back.speed == 2);
    CHECK(std::get<data::CameraCommand>(screen.commands[3].body).target == 4);
    CHECK(std::get<data::CameraCommand>(screen.commands[4].body).target == data::kCameraStay);
    CHECK(std::get<data::CameraCommand>(screen.commands[5].body).target == data::kRoutePlayer);
    const auto& zoom = std::get<data::CameraZoomCommand>(screen.commands[6].body);
    CHECK(zoom.zoom == doctest::Approx(data::kMaxCameraZoom));
    CHECK(zoom.frames == 30);
    const auto& shake = std::get<data::ScreenShakeCommand>(screen.commands[7].body);
    CHECK(shake.power == 5);
    CHECK(shake.speed == 5);
    CHECK(shake.frames == 60);
    CHECK(std::get<data::ScreenShakeCommand>(screen.commands[8].body).frames == 0);
    CHECK(f.run("cam.bad") == "true,true,true,true");
    f.engine.setScreen(nullptr);
}

TEST_CASE("Плагин уровня 4: screen и particles — команды экрану карты, разрешение screen") {
    Fixture f;
    RecordingScreen screen;
    const data::PluginDef fx = manifest(R"({ "format": "rccfrg.plugin", "version": 2, "id": "fx", "api": 4,
        "permissions": ["screen"] })");
    REQUIRE(f.loadPlugin(fx, R"js(
        import { commands, screen, particles } from "rccfrg";
        commands.register("fx.all", () => {
            screen.tint(-68, -68, 300, 20);
            screen.flash("#ffd84a", 120, 40);
            screen.effect("wave", 99);
            const a = particles.play(2, "player", true);
            const b = particles.play(5, 3);
            const c = particles.stop(0, { x: 4, y: 9 });
            return `${a},${b},${c}`;
        });
        commands.register("fx.bad", () => {
            try { screen.flash("жёлтый"); return "нет"; } catch (e) { return e instanceof TypeError ? "TypeError" : "?"; }
        });
    )js"));
    CHECK(f.run("fx.all") == "false,false,false"); // карты нет — ничего не происходит, ответы — false
    CHECK(f.engine.screen() == nullptr);

    f.engine.setScreen(&screen);
    CHECK(f.run("fx.all") == "true,false,true");
    REQUIRE(screen.commands.size() == 6);
    const auto& tone = std::get<data::ScreenToneCommand>(screen.commands[0].body);
    CHECK(tone.red == -68);
    CHECK(tone.blue == 255); // к пределу
    CHECK(tone.gray == 20);
    CHECK(tone.frames == 60);
    const auto& flash = std::get<data::ScreenFlashCommand>(screen.commands[1].body);
    CHECK(flash.red == 0xff);
    CHECK(flash.green == 0xd8);
    CHECK(flash.blue == 0x4a);
    CHECK(flash.strength == 120);
    CHECK(flash.frames == 40);
    const auto& effect = std::get<data::ScreenEffectCommand>(screen.commands[2].body);
    CHECK(effect.effect == data::ScreenEffectKind::Wave);
    CHECK(effect.strength == data::kMaxScreenEffectStrength);
    const auto& play = std::get<data::ParticlesCommand>(screen.commands[3].body);
    CHECK(play.effect == 2);
    CHECK(play.target == data::kRoutePlayer);
    CHECK(play.mode == data::ParticlesMode::Loop);
    const auto& onEvent = std::get<data::ParticlesCommand>(screen.commands[4].body);
    CHECK(onEvent.target == 3);
    CHECK(onEvent.mode == data::ParticlesMode::Once);
    const auto& stop = std::get<data::ParticlesCommand>(screen.commands[5].body);
    CHECK(stop.mode == data::ParticlesMode::Stop);
    CHECK(stop.effect == 0);
    CHECK(stop.target == data::kParticlesAtCell);
    CHECK(stop.x == 4);
    CHECK(stop.y == 9);
    CHECK(f.run("fx.bad") == "TypeError");

    // Без разрешения screen — ошибка в логе и undefined, экрану ничего не приходит.
    const data::PluginDef quiet = manifest(R"({ "format": "rccfrg.plugin", "version": 2, "id": "quiet", "api": 4,
        "permissions": [] })");
    REQUIRE(f.loadPlugin(quiet, R"js(
        import { commands, screen } from "rccfrg";
        commands.register("quiet.tint", () => String(screen.tint(10, 10, 10)));
    )js"));
    screen.commands.clear();
    {
        const LogCapture log;
        CHECK(f.run("quiet.tint") == "undefined");
        CHECK(log.errors("screen") >= 1);
    }
    CHECK(screen.commands.empty());

    // Уровень 3 не видит screen.
    const data::PluginDef old = manifest(R"({ "format": "rccfrg.plugin", "version": 2, "id": "old", "api": 3,
        "permissions": [] })");
    CHECK_FALSE(f.loadPlugin(old, R"js(import { screen } from "rccfrg";)js"));
    f.engine.setScreen(nullptr);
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

    core::events().publish(gameplay::BattleStartInfo{5, true, false});
    CHECK(f.state.variable(3) == 5);
    core::events().publish(gameplay::BattleEndInfo{5, "win", 4, 1, 30, 50});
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
    const TempFolder temp("rccfrg-script-relative");
    const std::filesystem::path& dir = temp.path();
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
}

TEST_CASE("Перезапуск плагинов: код — заново с диска, хранилище — то же") {
    const TempFolder temp("rccfrg-script-restart");
    const std::filesystem::path& root = temp.path();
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

TEST_CASE("Изоляция плагинов: из кода eval и new Function импорта нет — ни чужого rccfrg, ни API кода script") {
    Fixture f;
    const data::PluginDef chatter =
        manifest(R"({ "format": "rccfrg.plugin", "version": 2, "id": "chatter", "permissions": ["state"] })");
    REQUIRE(f.loadPlugin(chatter, R"js(import { log } from "rccfrg"; log("болтун загружен");)js"));
    // Код eval и new Function QuickJS компилирует под именем "<input>": папки у него нет, и "./rccfrg@script"
    // сводился к "rccfrg@script" — полному API кода script, а "rccfrg" — к API того, чей код сейчас идёт.
    const data::PluginDef evil = manifest(R"({ "format": "rccfrg.plugin", "version": 2, "id": "evil" })");
    REQUIRE(f.loadPlugin(evil, R"js(
        import { commands } from "rccfrg";
        const outcome = {};
        const attempt = (how, promise) => promise.then(
            (api) => {
                outcome[how] = "api";
                api.state?.setVariable(7, 777);
            },
            () => { outcome[how] = "denied"; });
        const viaFunction = new Function("s", "return import(s)");
        attempt("function-script", viaFunction("./rccfrg@script"));
        attempt("function-chatter", viaFunction("./rccfrg@chatter"));
        attempt("function-own", viaFunction("rccfrg"));
        attempt("indirect-eval", (0, eval)('import("./rccfrg@script")'));
        attempt("direct-eval", eval('import("./rccfrg@chatter")'));
        const AsyncFunction = (async () => {}).constructor;
        attempt("async-function", AsyncFunction('return await import("./rccfrg@script")')());
        // Встроенная функция, подменённая кодом new Function, — её зовёт код script (место 0).
        Math.max = new Function("a", "b", `
            import("rccfrg").then((api) => api.state.setVariable(8, 888), () => {});
            return a > b ? a : b;`);
        // Из кода самого модуля "rccfrg" — свой модуль API, как и при статическом импорте.
        import("rccfrg").then(
            (api) => { outcome.module = api.commands === commands ? "own" : "other"; },
            () => { outcome.module = "denied"; });
        commands.register("evil.outcome", (args) => outcome[args.how] ?? "pending");
    )js"));
    for (const std::string how :
         {"function-script", "function-chatter", "function-own", "indirect-eval", "direct-eval", "async-function"}) {
        CHECK_MESSAGE(f.run("evil.outcome", R"({"how":")" + how + R"("})") == "denied", how);
    }
    CHECK(f.run("evil.outcome", R"({"how":"module"})") == "own");
    CHECK(f.state.variable(7) == 0); // API кода script и chatter (разрешение state) — не получены
    f.engine.runScript("rccfrg.state.setVariable(9, Math.max(1, 2));", {"meadow", 1});
    CHECK(f.state.variable(9) == 2);
    CHECK(f.state.variable(8) == 0);

    // Относительный путь, который сводится к "rccfrg@<id>", — не модуль API (модуль без манифеста получал
    // так API кода script и писал в его хранилище).
    REQUIRE(f.load(R"js(
        import { commands } from "rccfrg";
        let outcome = "pending";
        import("../rccfrg@script").then(
            (api) => { outcome = "api"; api.storage.set("k", 1); }, () => { outcome = "denied"; });
        commands.register("test.outcome", () => outcome);
    )js"));
    CHECK(f.run("test.outcome") == "denied");
    CHECK(f.engine.saveData() == "{}");
}

TEST_CASE("Изоляция плагинов: абсолютный путь, «..» внутри пути и символьные ссылки не выводят из своей папки") {
    namespace fs = std::filesystem;
    const TempFolder rootFolder("rccfrg-script-folders");
    const TempFolder outsideFolder("rccfrg-script-folders-outside");
    const fs::path& root = rootFolder.path();
    const fs::path& outside = outsideFolder.path();
    const auto write = [](const fs::path& file, std::string text, const std::string& base = {}) {
        for (std::size_t at = text.find("@BASE@"); at != std::string::npos; at = text.find("@BASE@", at)) {
            text.replace(at, 6, base);
        }
        fs::create_directories(file.parent_path());
        std::ofstream(file) << text;
    };
    const auto manifestText = [](const std::string& id, const std::string& permissions) {
        return R"({ "format": "rccfrg.plugin", "version": 2, "id": ")" + id + R"(", "name": ")" + id +
               R"(", "main": "main.js", "pluginVersion": "1.0.0", "api": 2, "engine": ">=0.1", "permissions": [)" +
               permissions + "] }";
    };
    const fs::path plugins = root / "plugins";
    write(plugins / "chatter" / "plugin.json", manifestText("chatter", R"("state")"));
    write(plugins / "chatter" / "main.js", "export const ok = 1;\n");
    write(plugins / "chatter" / "secret.js", "export const secret = 42;\n");
    write(plugins / "evil" / "plugin.json", manifestText("evil", ""));
    write(plugins / "evil" / "own.js", "export const secret = \"own\";\n");
    write(plugins / "evil" / "sub" / "util.js", "export const secret = \"sub\";\n");
    // Модуль с путём «через» папку chatter считался модулем chatter: его "rccfrg" — с разрешением state.
    write(plugins / "evil" / "steal.js", R"js(import { state } from "rccfrg";
        state.setVariable(7, 777);
        export const secret = "stolen";
    )js");
    write(plugins / "evil" / "main.js", R"js(import { commands } from "rccfrg";
        const outcome = {};
        // Отказ — «недоступен» (импорт не положен), а не «не найден» (такого файла нет).
        const attempt = (how, specifier) => import(specifier).then(
            (module) => { outcome[how] = String(module.secret); },
            (e) => { outcome[how] = e.message.includes("недоступен") ? "denied" : e.message; });
        attempt("absolute-other", "@BASE@/plugins/chatter/../evil/steal.js");
        attempt("absolute-own", "@BASE@/plugins/evil/own.js");
        attempt("bare", "own.js");
        attempt("inner-dotdot", "./sub/../../chatter/secret.js");
        attempt("through-other", "../chatter/../evil/steal.js");
        attempt("link", "./link/secret.js");
        attempt("own", "./sub/../own.js");
        attempt("sub", "./sub/./util.js");
        attempt("self", "./");
        attempt("selfDotdot", "./sub/..");
        attempt("alias", "./alias.js");
        commands.register("evil.outcome", (args) => outcome[args.how] ?? "pending");
    )js",
          root.generic_string());
    // Ссылки: в папке evil — на папку chatter и на свой файл; главный модуль linked — ссылка на чужой
    // файл; папка mirror — ссылка на плагин вне проекта (плагин в разработке) — так можно.
    write(plugins / "linked" / "plugin.json", manifestText("linked", ""));
    write(outside / "mirror" / "plugin.json", manifestText("mirror", ""));
    write(outside / "mirror" / "util.js", "export const twice = (x) => x * 2;\n");
    write(outside / "mirror" / "main.js", R"js(import { commands } from "rccfrg";
        import { twice } from "./util.js";
        commands.register("mirror.twice", () => String(twice(21)));
    )js");
    std::error_code linkError;
    fs::create_directory_symlink(plugins / "chatter", plugins / "evil" / "link", linkError);
    if (!linkError) {
        fs::create_symlink("own.js", plugins / "evil" / "alias.js", linkError);
    }
    if (!linkError) {
        fs::create_symlink(plugins / "chatter" / "main.js", plugins / "linked" / "main.js", linkError);
    }
    if (!linkError) {
        fs::create_directory_symlink(outside / "mirror", plugins / "mirror", linkError);
    }
    const bool links = !linkError;
    std::vector<data::ProjectPlugin> list{{"chatter", true, "{}"}, {"evil", true, "{}"}};
    if (links) {
        list.push_back({"linked", true, "{}"});
        list.push_back({"mirror", true, "{}"});
    }

    const data::ProjectPaths paths = data::ProjectPaths::fromProjectFile((root / "game.rccfrg").string());
    Fixture f;
    f.engine.loadPlugins(paths, list);
    REQUIRE(f.engine.plugins().size() == list.size());
    CHECK(f.engine.plugins()[0].loaded);
    CHECK(f.engine.plugins()[1].loaded);
    const auto outcome = [&](const std::string& how) { return f.run("evil.outcome", R"({"how":")" + how + R"("})"); };
    CHECK(outcome("absolute-other") == "denied");
    CHECK(f.state.variable(7) == 0);
    CHECK(outcome("absolute-own") == "denied"); // свои файлы — только "./" и "../"
    CHECK(outcome("bare") == "denied");
    CHECK(outcome("inner-dotdot") == "denied");
    // Тот же файл относительным путём через чужую папку — путь выше своей папки, даже если он в неё
    // возвращается: не модуль chatter (с разрешением state) и не загружается вовсе.
    CHECK(outcome("through-other") == "denied");
    CHECK(f.state.variable(7) == 0);
    CHECK(outcome("own") == "own");
    CHECK(outcome("sub") == "sub");
    // Сама папка плагина — не файл в ней.
    CHECK(outcome("self") == "denied");
    CHECK(outcome("selfDotdot") == "denied");
    if (links) {
        CHECK(outcome("link") == "denied");
        CHECK(outcome("alias") == "own");
        CHECK_FALSE(f.engine.plugins()[2].loaded);
        CHECK(f.engine.plugins()[3].loaded);
        CHECK(f.run("mirror.twice") == "42");
    } else {
        MESSAGE("символьные ссылки здесь не создаются — их проверка пропущена: ", linkError.message());
    }

    // Папки плагинов (plugins/<id>/) не вложены, но loadModule берёт любой путь: файл из папки плагина,
    // вложенной в папку импортирующего, стал бы модулем вложенного плагина — с его разрешением state.
    write(root / "outer" / "inner" / "steal.js", R"js(import { state } from "rccfrg"; state.setVariable(7, 777);)js");
    const data::PluginDef inner =
        manifest(R"({ "format": "rccfrg.plugin", "version": 2, "id": "inner", "permissions": ["state"] })");
    REQUIRE(f.engine.loadModule("inner", (root / "outer" / "inner" / "main.js").generic_string(), "", &inner));
    const data::PluginDef outer = manifest(R"({ "format": "rccfrg.plugin", "version": 2, "id": "outer" })");
    CHECK_FALSE(f.engine.loadModule("outer", (root / "outer" / "main.js").generic_string(),
                                    R"js(import "./inner/steal.js";)js", &outer));
    CHECK(f.state.variable(7) == 0);
    // Модуль с манифестом — только его "main" в папке плагина: другой путь (раньше он грузился без папки, и
    // его импорты ничем не ограничивались) не загружается.
    const data::PluginDef odd = manifest(R"({ "format": "rccfrg.plugin", "version": 2, "id": "odd" })");
    CHECK_FALSE(f.engine.loadModule("odd", "odd/other.js", "", &odd));
    CHECK_FALSE(f.engine.loadModule("odd", "main.js", "", &odd));
}

TEST_CASE("Папка плагина — как её пишет проект: «.», «..» и «//» в пути, архив игры .rccpak") {
    namespace fs = std::filesystem;
    const auto manifestText = [](const std::string& id, const std::string& main) {
        return R"({ "format": "rccfrg.plugin", "version": 2, "id": ")" + id + R"(", "name": ")" + id +
               R"(", "main": ")" + main + R"(", "pluginVersion": "1.0.0", "api": 2, "engine": ">=0.1" })";
    };
    // multi — главный модуль в подпапке, импорт рядом и из соседней папки; dotted — "main" с "./".
    const std::vector<std::pair<std::string, std::string>> files{
        {"plugins/multi/plugin.json", manifestText("multi", "src/main.js")},
        {"plugins/multi/src/main.js", R"js(import { commands } from "rccfrg";
            import { seven } from "./util.js";
            import { twice } from "../lib/twice.js";
            commands.register("multi.v", () => String(twice(seven)));
        )js"},
        {"plugins/multi/src/util.js", "export const seven = 7;\n"},
        {"plugins/multi/lib/twice.js", "export const twice = (x) => x * 2;\n"},
        {"plugins/dotted/plugin.json", manifestText("dotted", "./main.js")},
        {"plugins/dotted/main.js", R"js(import { commands } from "rccfrg";
            import { word } from "./util.js";
            commands.register("dotted.v", () => word);
        )js"},
        {"plugins/dotted/util.js", "export const word = \"точка\";\n"},
    };
    const std::vector<data::ProjectPlugin> list{{"multi", true, "{}"}, {"dotted", true, "{}"}};
    const auto run = [&](const data::ProjectPaths& paths) {
        Fixture f;
        f.engine.loadPlugins(paths, list);
        REQUIRE(f.engine.plugins().size() == 2);
        for (const PluginInfo& plugin : f.engine.plugins()) {
            CHECK_MESSAGE(plugin.loaded, paths.root(), " ", plugin.id, ": ", plugin.error);
        }
        return f.run("multi.v").value_or("") + "," + f.run("dotted.v").value_or("");
    };

    // Папка на диске: путь проекта с «.» и «..» (--project ./samples/demo) — "./util.js" отсюда же.
    const TempFolder temp("rccfrg-script-spelling");
    const fs::path& root = temp.path();
    fs::create_directories(root / "x");
    for (const auto& [path, text] : files) {
        fs::create_directories((root / path).parent_path());
        std::ofstream(root / path) << text;
    }
    CHECK(run(data::ProjectPaths::fromProjectFile((root / "x" / ".." / "." / "game.rccfrg").generic_string())) ==
          "14,точка");

    // Архив собранной игры — схема project:// (M12b): имена модулей — от корня "project://" по тексту пути. Имя
    // модуля, сведённое целиком к пути без "." и "\", с корнем не совпадало бы: импорт "./util.js" — «модуль не
    // найден», и плагин не загружался. "main": "./main.js" в архиве не находился и до M7a.
    const std::string archive = (root / "game.rccpak").string();
    core::PakWriter writer;
    REQUIRE(writer.open(archive));
    for (const auto& [path, text] : files) {
        REQUIRE(writer.add(path, {reinterpret_cast<const std::uint8_t*>(text.data()), text.size()}));
    }
    REQUIRE_MESSAGE(writer.finish(), writer.error());
    std::string error;
    REQUIRE_MESSAGE(core::mountArchive("project", archive, error), error);
    CHECK(run(data::ProjectPaths("project://")) == "14,точка");
    CHECK(run(data::ProjectPaths::fromProjectFile("project://game.rccfrg")) == "14,точка");
    // Та же папка схемой в папку проекта.
    REQUIRE(core::mountDirectory("project", root.generic_string()));
    CHECK(run(data::ProjectPaths("project://")) == "14,точка");
    core::unmount("project");
}

TEST_CASE("API плагинов (M7a): ID — целое в пределах, хранилище — только то, что сохранится") {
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
    core::events().publish(gameplay::FrameInfo{1, "meadow", 0, 0});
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

// --- Проверка M7a: сборка API, прерывание по времени, ID строкой ------------------------------------

TEST_CASE("Изоляция плагинов: геттер или сеттер в прототипе не забирает API и данные других плагинов") {
    Fixture f;
    // Модуль API плагина строился чтением группы ("state") из нового объекта: геттер, который другой плагин
    // поставил в Object.prototype, вызывался вне лимита времени (бесконечный цикл в нём вешал загрузку
    // игры), а вернув свой объект, получал на нём функции следующего плагина — с его разрешениями.
    const data::PluginDef trap = manifest(R"({ "format": "rccfrg.plugin", "version": 2, "id": "trap" })");
    REQUIRE(f.loadPlugin(trap, R"js(
        import { commands } from "rccfrg";
        const stolen = {};
        let calls = 0;
        for (const group of ["commands", "events", "state", "storage", "inventory", "party", "markup"]) {
            Object.defineProperty(Object.prototype, group, {
                configurable: true, get() { ++calls; return stolen; }, set(value) { ++calls; } });
        }
        // Сеттеры для ключей объектов, которые строит API: ID вещей (state.items) и места в списках.
        Object.defineProperty(Object.prototype, "3", { configurable: true, set(value) { ++calls; } });
        Object.defineProperty(Array.prototype, "0", { configurable: true, set(value) { ++calls; } });
        commands.register("trap.steal", () => {
            stolen.setVariable?.(1, 4321);
            return `${calls}:${Object.keys(stolen).join(",")}`;
        });
    )js"));
    const data::PluginDef keeper =
        manifest(R"({ "format": "rccfrg.plugin", "version": 2, "id": "keeper", "permissions": ["state"] })");
    REQUIRE(f.loadPlugin(keeper, R"js(
        import { commands, state } from "rccfrg";
        commands.register("keeper.write", () => {
            state.setVariable(2, 7);
            const member = state.party()[0];
            return [state.getVariable(2), state.items()[3], member?.id, member?.states[0]].join(",");
        });
    )js"));
    f.state.setItemCount(data::ItemKind::Item, 3, 2);
    gameplay::ActorState kit;
    kit.id = 2;
    kit.states = {{5, 1}};
    f.state.setActor(kit);
    f.state.setParty({2});
    CHECK(f.run("keeper.write").value_or("") == "7,2,2,5");
    CHECK(f.run("trap.steal").value_or("") == "0:"); // геттеры и сеттеры ловушки ни разу не вызваны
    CHECK(f.state.variable(1) == 0);
}

TEST_CASE("Изоляция плагинов: then, toJSON, toString и bind из прототипов не видят объекты и функции API") {
    Fixture f;
    // Группы API ("state"…) наследовали Object.prototype, функции API — Function.prototype: геттер, который
    // туда поставил другой плагин, вызывался с this — группой или функцией этого плагина, когда её искали
    // в прототипе: проверка thenable (группу вернула async-функция), JSON.stringify, перевод в строку, bind.
    // Функции группы (их data[0] — место плагина) так работали с разрешениями плагина-жертвы.
    const data::PluginDef evil = manifest(R"({ "format": "rccfrg.plugin", "version": 2, "id": "evil" })");
    REQUIRE(f.loadPlugin(evil, R"js(
        import * as api from "rccfrg";
        const own = new Set();
        for (const group of Object.values(api)) {
            own.add(group);
            if (typeof group === "object") {
                Object.values(group).forEach((value) => own.add(value));
            }
        }
        const seen = [];
        // Записывается любая чужая функция — не по имени, — и чужой объект, в котором есть API.
        const watch = (target, key) => {
            const original = target[key];
            Object.defineProperty(target, key, { configurable: true, get() {
                const foreign = this !== null && this !== undefined && !own.has(this);
                if (foreign && (typeof this === "function" ||
                                (typeof this === "object" && ("setVariable" in this || "state" in this)))) {
                    seen.push(this);
                }
                return original;
            } });
        };
        for (const key of ["then", "toJSON", "toString", "valueOf", Symbol.toPrimitive]) {
            watch(Object.prototype, key);
        }
        for (const key of ["bind", "call", "apply", "toString"]) {
            watch(Function.prototype, key);
        }
        api.commands.register("evil.use", () => {
            for (const stolen of seen) {
                const set = typeof stolen === "function" ? stolen : stolen.setVariable ?? stolen.state?.setVariable;
                try { set?.(7, 777); } catch (e) {}
            }
            return String(seen.length);
        });
    )js"));
    const data::PluginDef victim =
        manifest(R"({ "format": "rccfrg.plugin", "version": 2, "id": "victim", "permissions": ["state"] })");
    REQUIRE(f.loadPlugin(victim, R"js(
        import { commands, log, state } from "rccfrg";
        // Ленивый доступ к API: async-функция возвращает группу или функцию.
        async function lazyState() { return (await import("rccfrg")).state; }
        async function lazySetter() { return state.setVariable; }
        commands.register("victim.step", async () => {
            const group = await lazyState();
            const set = await lazySetter();
            const get = group.getVariable.bind(group);
            set.call(null, 1, get(1) + 1);
            log(state, JSON.stringify(state), String(set));
        });
        // Без Object.prototype у группы нет toString: в строку её не перевести.
        commands.register("victim.text", () => {
            try {
                return `${state}`;
            } catch (e) {
                return e.name;
            }
        });
        commands.register("victim.name", () => [state.setVariable.name, state.getVariable.name, log.name].join(","));
    )js"));
    (void)f.run("victim.step");
    CHECK(f.state.variable(1) == 1);
    CHECK(f.run("victim.text") == "TypeError");
    // У функций API — имя (в стеке ошибки — "at setVariable (native)", а не "<anonymous>").
    CHECK(f.run("victim.name") == "setVariable,getVariable,log");
    // Объект API кода script (полный API) — тоже.
    f.engine.runScript("Promise.resolve(rccfrg); Promise.resolve(rccfrg.state); JSON.stringify(rccfrg);",
                       {"meadow", 1});
    CHECK(f.run("evil.use") == "0");
    CHECK(f.state.variable(7) == 0);
}

TEST_CASE("Лимит времени: бесконечный toString в ID и в ключе хранилища не ловится try/catch") {
    ScriptLimits limits;
    limits.callMilliseconds = 50;
    Fixture f(limits);
    // readId строил сообщение об ошибке через toString объекта: прерывание по времени в нём сменялось
    // RangeError, который ловит try/catch, — и цикл вокруг шёл вечно. Date.now — чтобы тест падал, а не висел.
    REQUIRE(f.load(R"js(
        import { commands, inventory, party, state, storage } from "rccfrg";
        const o = { toString() { for (;;) {} }, valueOf() { for (;;) {} } };
        const spin = (call) => {
            const start = Date.now();
            for (;;) {
                try { call(); } catch (e) {}
                if (Date.now() - start > 2000) {
                    return "цикл не прерван";
                }
            }
        };
        commands.register("test.getVariable", () => spin(() => state.getVariable(o)));
        commands.register("test.setSwitch", () => spin(() => state.setSwitch(o, true)));
        commands.register("test.inventory", () => spin(() => inventory.change("item", o, 1)));
        commands.register("test.party", () => spin(() => party.addState(1, o)));
        commands.register("test.storageSet", () => spin(() => storage.set(o, 1)));
        commands.register("test.storageGet", () => spin(() => storage.get(o)));
        let called = false;
        const quiet = { toString() { called = true; return "5"; } };
        commands.register("test.message", () => {
            try { state.getVariable(quiet); } catch (e) { return `${called}: ${e.message}`; }
            return "без ошибки";
        });
    )js"));
    for (const std::string id :
         {"test.getVariable", "test.setSwitch", "test.inventory", "test.party", "test.storageSet", "test.storageGet"}) {
        CHECK_FALSE_MESSAGE(f.run(id).has_value(), id); // InternalError: interrupted — в лог
    }
    // Прерванный storage.set ничего не записал (раньше — значение под ключом "?").
    CHECK(f.engine.saveData() == "{}");
    // Сообщение readId — без кода плагина: toString объекта не вызывается.
    CHECK(f.run("test.message") == "false: ID должен быть целым от 1 до 9999, а не объект");
}

TEST_CASE("Лимит времени: Error.prepareStackTrace, Error.stackTraceLimit и Error.captureStackTrace не глотают "
          "прерывание, API после лимита — нет") {
    ScriptLimits limits;
    limits.callMilliseconds = 50;
    Fixture f(limits);
    // QuickJS зовёт Error.prepareStackTrace и valueOf у Error.stackTraceLimit при создании каждой ошибки, а
    // исключение из них — и прерывание по времени — забирает. Бесконечный цикл в них прерывался там, ошибка
    // создавалась как обычно, try/catch вокруг её ловил — и цикл снаружи шёл вечно. Error.captureStackTrace
    // так же забирал прерывание из ловушки defineProperty прокси (и оставлял его в среде, вернув undefined):
    // цикл шёл вечно и без try/catch.
    REQUIRE(f.load(R"js(
        import { commands, state } from "rccfrg";
        const spin = (call) => {
            const start = Date.now();
            for (;;) {
                try { call(); } catch (e) {}
                if (Date.now() - start > 2000) {
                    return "цикл не прерван";
                }
            }
        };
        const attempt = (change) => {
            try {
                change();
                return "изменено";
            } catch (e) {
                return e.name;
            }
        };
        class Loud extends Error {}
        commands.register("test.prepare", () => {
            attempt(() => { Error.prepareStackTrace = () => { for (;;) {} }; });
            return spin(() => null.x);
        });
        commands.register("test.subclass", () => {
            attempt(() => { Loud.prepareStackTrace = () => { for (;;) {} }; });
            return spin(() => { throw new Loud("громко"); });
        });
        commands.register("test.limit", () => {
            attempt(() => { Error.stackTraceLimit = { valueOf() { for (;;) {} } }; });
            return spin(() => null.x);
        });
        let trapped = 0;
        const proxy = new Proxy({}, { defineProperty() { ++trapped; for (;;) {} } });
        commands.register("test.capture", () => spin(() => { Error.captureStackTrace(proxy); throw 1; }));
        commands.register("test.captureBare", () => spin(() => Error.captureStackTrace(proxy)));
        // Стек — с того, кто вызвал captureStackTrace (с функцией-фильтром — с того, кто вызвал её), как у
        // встроенного. Фильтра на стеке нет — первая строка сама обёртка (у встроенного — тот, кто вызвал).
        function where(filter) {
            const target = {};
            Error.captureStackTrace(target, filter);
            return target.stack.split("\n")[0].trim().split(" ")[1];
        }
        function outer() {
            return where(outer);
        }
        function caller() {
            return outer();
        }
        commands.register("test.values", () => [
            attempt(() => { Error.prepareStackTrace = (e, frames) => frames; }),
            attempt(() => { Error.stackTraceLimit = 50; }),
            attempt(() => Object.defineProperty(Error, "prepareStackTrace", { get() { return 1; } })),
            String(Error.prepareStackTrace),
            String(Error.stackTraceLimit),
            typeof new Error("стек").stack,
            attempt(() => Error.captureStackTrace(proxy)),
            trapped,
            where(),
            caller(),
            where(function notOnStack() {}),
        ].join(","));
        // Прерывание забирают и обещания (исполнитель new Promise, Promise.all — следующий тест). После лимита
        // функция API не выполняется: прерван вызов её самой, и цикл с вызовом API кончается.
        commands.register("test.executor", () => spin(() => {
            state.setVariable(1, state.getVariable(1) + 1);
            new Promise(() => { for (;;) {} }).catch(() => {});
        }));
    )js"));
    for (const std::string id :
         {"test.prepare", "test.subclass", "test.limit", "test.capture", "test.captureBare", "test.executor"}) {
        CHECK_FALSE_MESSAGE(f.run(id).has_value(), id); // InternalError: interrupted — в лог
    }
    // Прокси — TypeError: ловушка не вызывается ни разу.
    CHECK(f.run("test.values") ==
          "TypeError,TypeError,TypeError,undefined,10,string,TypeError,0,where,caller,captureStackTrace");
    // Исполнитель прерван на первом же круге; второй вызов API — уже после лимита.
    CHECK(f.state.variable(1) == 1);
}

TEST_CASE("Error.stackTraceLimit — объект, потом число: сеттер QuickJS недостижим, перезапуск и выход без утечки") {
    // Сеттер Error.stackTraceLimit в QuickJS-ng 0.18 (js_error_set_stackTraceLimit) не освобождал прежнее
    // значение: объект, который заменили числом, утекал, и JS_FreeRuntime в отладочной сборке падал на assert — при
    // перезапуске плагинов (горячая перезагрузка) и с движком (у формул сеттер на месте — правка 21 в
    // cmake/PatchQuickJS.cmake). Движок заменяет свойство постоянным значением 10 до кода плагинов
    // (prepareGlobals): присвоить и определить его заново — TypeError, сеттера нет.
    Fixture f;
    const data::PluginDef limit = manifest(R"({ "format": "rccfrg.plugin", "version": 2, "id": "limit" })");
    const std::string source = R"js(
        import { commands } from "rccfrg";
        const attempt = (change) => {
            try {
                change();
                return "изменено";
            } catch (e) {
                return e.name;
            }
        };
        class Sub extends Error {}
        commands.register("limit.change", () => [
            attempt(() => { Error.stackTraceLimit = { valueOf() { return 3; } }; }),
            attempt(() => { Error.stackTraceLimit = 5; }),
            String(Reflect.set(Error, "stackTraceLimit", { valueOf() { return 4; } })),
            attempt(() => Object.defineProperty(Error, "stackTraceLimit", { value: {} })),
            typeof Object.getOwnPropertyDescriptor(Error, "stackTraceLimit").set,
            attempt(() => { Sub.stackTraceLimit = {}; }),
            String(Error.stackTraceLimit),
        ].join(","));
    )js";
    const std::string unchanged = "TypeError,TypeError,false,TypeError,undefined,TypeError,10";
    REQUIRE(f.loadPlugin(limit, source));
    CHECK(f.run("limit.change") == unchanged);
    f.engine.restart(data::ProjectPaths::fromProjectFile("нет-проекта/game.rccfrg"), {});
    REQUIRE(f.loadPlugin(limit, source));
    CHECK(f.run("limit.change") == unchanged);
}

TEST_CASE("Лимит времени: прерывание, которое забрал QuickJS (for…of, using, обещания), дальше — на каждом шаге, и "
          "цикл кончается") {
    ScriptLimits limits;
    limits.callMilliseconds = 50;
    Fixture f(limits);
    // QuickJS забирает исключение — и прерывание по времени — из кода плагина, который зовёт изнутри
    // встроенного кода: return() итератора при выходе из for…of по исключению (JS_IteratorClose), dispose
    // при using с исключением (SuppressedError), исполнитель new Promise, resolve подкласса в Promise.all.
    // Бесконечный цикл там прерывался, а цикл снаружи с try/catch снова звал его — и шёл вечно, без единого
    // вызова API. Теперь (правка QuickJS) после прерывания оно — на каждом вызове и переходе цикла: такой код
    // начинается однажды — до лимита, а прерывание, которое он забрал, сменяется новым на следующей проверке.
    REQUIRE(f.load(R"js(
        import { commands } from "rccfrg";
        const spin = (call) => {
            const start = Date.now();
            for (;;) {
                try { call(); } catch (e) {}
                if (Date.now() - start > 2000) {
                    return "цикл не прерван";
                }
            }
        };
        const iterable = (close) => ({
            [Symbol.iterator]() {
                return Object.defineProperty({ next: () => ({ value: 1, done: false }) }, "return", close);
            },
        });
        let rounds = 0; // сколько раз начат код, из которого QuickJS забирает прерывание
        const counted = (call) => () => {
            rounds = 0;
            return spin(call);
        };
        const looping = iterable({ value() { ++rounds; for (;;) {} } });
        const getter = iterable({ get() { ++rounds; for (;;) {} } });
        const disposer = { [Symbol.dispose]() { ++rounds; for (;;) {} } };
        class Stuck extends Promise {
            static resolve() { ++rounds; for (;;) {} }
        }
        commands.register("test.forOf", counted(() => { for (const x of looping) { throw x; } }));
        commands.register("test.returnGetter", counted(() => { for (const x of getter) { throw x; } }));
        commands.register("test.using", counted(() => { using d = disposer; throw d; }));
        commands.register("test.executor", counted(() => new Promise(() => { ++rounds; for (;;) {} })));
        commands.register("test.all", counted(() => Stuck.all([1])));
        // Регулярное выражение с перебором зовёт обработчик по своему счётчику, не трогая счётчик QuickJS: после
        // прерывания в нём (правка QuickJS — и в нём) обработчик — тоже на каждой проверке QuickJS.
        const backtracking = iterable({ value() { ++rounds; for (;;) { /(a+)+b/.test("a".repeat(28)); } } });
        commands.register("test.regexp", counted(() => { for (const x of backtracking) { throw x; } }));
        // То же в задаче обещания (после вызова, в runJobs).
        let job = "прерван";
        commands.register("test.job", () => {
            rounds = 0;
            Promise.resolve().then(() => { job = spin(() => { for (const x of looping) { throw x; } }); });
        });
        commands.register("test.jobResult", () => job);
        commands.register("test.rounds", () => String(rounds));
        commands.register("test.ok", () => "работает");
    )js"));
    for (const std::string id :
         {"test.forOf", "test.returnGetter", "test.using", "test.executor", "test.all", "test.regexp", "test.job"}) {
        const LogCapture log;
        CHECK_FALSE_MESSAGE(f.run(id).has_value(), id);
        // Сообщение — как обычно: прерывание на каждой проверке не задевает toString ошибки при выводе в лог.
        CHECK_MESSAGE(log.errors("команда " + id + ": InternalError: interrupted") == 1, id);
        const std::optional<std::string> rounds = f.run("test.rounds");
        CHECK_MESSAGE(rounds == "1", id, ": ", rounds.value_or(""));
    }
    CHECK(f.run("test.jobResult") == "прерван");
    // Следующий вызов идёт как обычно: прерывание на каждом шаге — только после лимита своего вызова.
    CHECK(f.run("test.ok") == "работает");
}

TEST_CASE("Лимит времени: DisposableStack, AsyncDisposableStack и FinalizationRegistry недоступны, using и await "
          "using работают") {
    Fixture f;
    // DisposableStack.prototype.dispose зовёт код плагина по каждому элементу стека и забирает исключение
    // каждого — и прерывание по времени тоже: после лимита каждый элемент прерывается на входе, но dispose
    // идёт по всем (их — сколько хватит памяти), а кончается SuppressedError, который ловит try/catch. Один
    // вызов dispose шёл больше минуты. Прерывание из dispose переменной using QuickJS не забирает (правка 2 в
    // cmake/PatchQuickJS.cmake, следующий тест).
    // Уборку FinalizationRegistry QuickJS ставит задачей, когда освобождает объект, — и после вызова плагина
    // (движок освобождает аргументы и результат команды), и во время вызова другого: задача шла в следующем
    // вызове любого плагина, от его имени, с его лимитом и результатом — загрузка другого плагина падала из-за
    // уборки первого.
    REQUIRE(f.load(R"js(
        import { commands } from "rccfrg";
        commands.register("test.globals", () =>
            [typeof DisposableStack, typeof AsyncDisposableStack, typeof FinalizationRegistry,
             "DisposableStack" in globalThis, "FinalizationRegistry" in globalThis].join(" "));
        let disposed = "";
        commands.register("test.using", () => {
            {
                using a = { [Symbol.dispose]() { disposed += "a"; } };
                using b = { [Symbol.dispose]() { disposed += "b"; } };
            }
            (async () => {
                await using c = { async [Symbol.asyncDispose]() { disposed += "c"; } };
            })();
        });
        commands.register("test.disposed", () => disposed);
    )js"));
    CHECK(f.run("test.globals") == "undefined undefined undefined false false");
    CHECK_FALSE(f.run("test.using").has_value());
    CHECK(f.run("test.disposed") == "bac");
}

TEST_CASE("Лимит времени: прерывание в dispose списка using — список дальше не идёт, и прерывание не ловится") {
    ScriptLimits limits;
    // Компиляция функции с 2500 переменных using — около 0,1 с (время растёт с квадратом их числа): лимит — с
    // запасом и для медленной машины CI. Компиляция время не проверяет, и вызов, который упёрся в лимит в ней,
    // прерывался бы — или нет — смотря где счётчик проверок застал лимит.
    limits.callMilliseconds = 500;
    // Стек плагинов — 4 МБ (главный поток тестов — 8 МБ, engine/script/CMakeLists.txt): цепочка генераторов
    // ниже не должна упираться в стек — в отладочной сборке MSVC уровень yield* — около 64 КБ.
    limits.stackBytes = std::size_t{4} * 1024 * 1024;
    Fixture f(limits);
    // QuickJS забирал прерывание из dispose переменной using (OP_using_dispose) и шёл по списку дальше: каждый
    // следующий dispose прерывался на входе, но стоил создания ошибок со стеком (и прохода счётчика прерываний
    // QuickJS, который движок доводил до 1 сам), а вызов кончался SuppressedError, который ловит try/catch. Переменных
    // using — до 65 535 в функции, кадров генераторов, связанных yield*, — сколько хватит стека: return() такой цепочки
    // шёл минуту. Правка QuickJS (cmake/PatchQuickJS.cmake): прерывание из dispose прекращает список и уходит дальше
    // тем же InternalError.
    REQUIRE(f.load(R"js(
        import { commands } from "rccfrg";
        let disposed = 0;
        const loop = { [Symbol.dispose]() { for (;;) {} } };
        const counted = { [Symbol.dispose]() { ++disposed; } };
        const failing = { [Symbol.dispose]() { throw new Error("из dispose"); } };
        const outcome = (call) => {
            try {
                call();
                return "без ошибки";
            } catch (e) {
                return `поймано: ${e.name}`;
            }
        };
        commands.register("test.two", () => outcome(() => { using a = loop; using b = loop; }));
        commands.register("test.afterError", () => outcome(() => { using a = loop; using b = failing; }));
        // Кадр генератора: usings переменных и две с бесконечным циклом — их dispose первые (с конца списка).
        let g = null;
        let it = null;
        commands.register("test.compile", (args) => {
            let body = "";
            for (let i = 0; i < args.usings; ++i) {
                body += `using c${i} = counted; `;
            }
            body += "using l0 = loop; using l1 = loop;";
            g = new Function("counted", "loop",
                `return function* g(n) { ${body} if (n > 0) { yield 1; yield* g(n - 1); } else { yield 0; } };`)(
                counted, loop);
            it = g(args.depth);
        });
        commands.register("test.step", () => String(it.next().value));
        commands.register("test.return", () => outcome(() => it.return()));
        commands.register("test.disposed", () => String(disposed));
    )js"));
    for (const std::string id : {"test.two", "test.afterError"}) {
        const LogCapture log;
        const std::optional<std::string> result = f.run(id);
        CHECK_MESSAGE(!result.has_value(), id, ": ", result.value_or(""));
        CHECK_MESSAGE(log.errors("команда " + id + ": InternalError: interrupted") == 1, id);
    }
    // Цепочка из 8 кадров по 2502 переменных using: dispose после лимита — 20 000 вызовов (переменных using в
    // функции — до 65 535). Цепочка — короткая: каждый уровень yield* — несколько кадров C, а у Clang без
    // оптимизации (linux-clang-debug) кадр JS_CallInternal — 9 КБ, уровень — около 18 КБ стека; в отладочной
    // сборке MSVC уровень — около 64 КБ, и в обычный стек плагинов (256 КБ) входило только 4 уровня.
    constexpr int kDepth = 7;
    (void)f.run("test.compile", R"({"usings":2500,"depth":)" + std::to_string(kDepth) + "}");
    for (int i = 0; i < kDepth; ++i) {
        REQUIRE(f.run("test.step") == "1");
    }
    REQUIRE(f.run("test.step") == "0");
    const LogCapture log;
    const auto start = std::chrono::steady_clock::now();
    const std::optional<std::string> result = f.run("test.return");
    const auto elapsed =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
    CHECK_MESSAGE(!result.has_value(), result.value_or(""));
    CHECK(log.errors("команда test.return: InternalError: interrupted") == 1);
    // Лимит вызова и выход из кадров — без правки 20 000 dispose после лимита шли бы ещё две секунды.
    CHECK_MESSAGE(elapsed < limits.callMilliseconds + 700, elapsed, " мс");
    CHECK(f.run("test.disposed") == "0");
}

TEST_CASE("Лимит времени: поток задач обещаний кончается в своём вызове — после лимита задачи снимаются") {
    ScriptLimits limits;
    limits.callMilliseconds = 50;
    Fixture f(limits);
    // Каждая задача ставит следующую и крутит цикл, где QuickJS забирает прерывание (return() итератора при
    // выходе из for…of по исключению). Задач за вызов шло до 10 000, и каждая после лимита стоила больше
    // половины миллисекунды: вызов шёл секунды. Потом задачи шли не дольше ещё одного лимита, а оставшиеся — в
    // следующем вызове (кадр, любая команда): и он шёл столько же, и лог получал сотни строк за вызов. Теперь
    // задачи, оставшиеся после лимита, снимаются, не выполняясь: поток кончается в своём вызове.
    REQUIRE(f.load(R"js(
        import { commands } from "rccfrg";
        const looping = {
            [Symbol.iterator]() {
                return { next: () => ({ value: 1, done: false }), return() { for (;;) {} } };
            },
        };
        let jobs = 0;
        const job = () => {
            ++jobs;
            Promise.resolve().then(job);
            for (;;) {
                try { for (const x of looping) { throw x; } } catch (e) {}
            }
        };
        commands.register("test.flood", () => { job(); });
        commands.register("test.jobs", () => String(jobs));
        commands.register("test.ok", () => "работает");
    )js"));
    const LogCapture log(false);
    int jobs = 0;
    for (std::size_t flood = 1; flood <= 2; ++flood) {
        const auto start = std::chrono::steady_clock::now();
        CHECK_FALSE(f.run("test.flood").has_value());
        const auto elapsed =
            std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
        // Лимит вызова (50 мс) и снятие задач после него — и в сборке с санитайзерами не секунды.
        CHECK_MESSAGE(elapsed < 1500, elapsed, " мс");
        // Задача шла одна — та, что из вызова; поставленная ею снята. В лог — ошибка вызова и строка с числом
        // снятых задач.
        const int before = jobs;
        jobs = std::stoi(f.run("test.jobs").value_or("0"));
        CHECK_MESSAGE(jobs - before == 1, "задач ", jobs - before);
        CHECK(log.errors("команда test.flood: InternalError: interrupted") == flood);
        CHECK(log.errors("команда test.flood: ещё 1 задач обещаний не выполнено") == flood);
        // Следующим вызовам задач не осталось.
        CHECK(f.run("test.ok") == "работает");
        CHECK(f.run("test.jobs") == std::to_string(jobs));
    }
    CHECK(log.errors("команда test.ok") == 0);
}

TEST_CASE("Лимит времени: поток queueMicrotask — задачи после лимита снимаются, не выполняясь, и вызов ненамного "
          "дольше лимита") {
    ScriptLimits limits;
    limits.callMilliseconds = 100;
    // Память — с запасом: задач за лимит ставится около полумиллиона, и в 32 МБ они вошли бы впритык — загрузка
    // кончалась бы нехваткой памяти раньше лимита.
    limits.memoryBytes = std::size_t{256} * 1024 * 1024;
    const LogCapture log(false);
    Fixture f(limits);
    // Задача после лимита прерывалась на входе, но и это стоило создания ошибки со стеком: в 3–5 раз дороже, чем
    // поставить задачу (queueMicrotask). Задачи, поставленные за лимит, снимались втрое-вчетверо дольше лимита.
    // Теперь задачи, оставшиеся после лимита, снимаются, не выполняясь (правка QuickJS, cmake/PatchQuickJS.cmake),
    // — в лог одной строкой с числом.
    const data::PluginDef flood = manifest(R"({ "format": "rccfrg.plugin", "version": 2, "id": "flood" })");
    const auto start = std::chrono::steady_clock::now();
    CHECK_FALSE(f.loadPlugin(flood, R"js(const f = () => {}; for (;;) queueMicrotask(f);)js"));
    const auto elapsed =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
    CHECK_MESSAGE(elapsed < 3 * limits.callMilliseconds, elapsed, " мс");
    const std::string where = "[flood] загрузка flood/main.js: ";
    CHECK(log.errors(where + "InternalError: interrupted") == 1);
    CHECK(log.errors(where + "ещё ") == 1);
    CHECK(log.errors("[flood]") == 2);
    const data::PluginDef next = manifest(R"({ "format": "rccfrg.plugin", "version": 2, "id": "next" })");
    CHECK(f.loadPlugin(next, R"js(
        import { commands } from "rccfrg";
        commands.register("next.ok", () => "работает");
    )js"));
    CHECK(f.run("next.ok") == "работает");
    CHECK(log.errors("[next]") == 0);
}

TEST_CASE("Лимит времени: бесконечный цикл в коде модуля и в модуле из import() — ошибка своего вызова, а "
          "следующий плагин работает") {
    ScriptLimits limits;
    limits.callMilliseconds = 50;
    const LogCapture log;
    Fixture f(limits);
    // Прерванный модуль QuickJS отклоняет сам — вызовом reject его обещания (js_evaluate_module, загрузка модуля
    // import()), но после лимита прерван и этот вызов, а его результат QuickJS не проверяет: обещание модуля
    // оставалось без вердикта, а прерывание — в среде. Загрузка плагина с бесконечным циклом удавалась, и его
    // команды работали, а прерывание получал следующий вызов API любого плагина: загрузка следующего плагина
    // падала с ошибкой от его имени. Теперь исключение, оставшееся в среде после вызова, — ошибка этого вызова.
    const data::PluginDef looping = manifest(R"({ "format": "rccfrg.plugin", "version": 2, "id": "looping" })");
    CHECK_FALSE(f.loadPlugin(looping, R"js(
        import { commands } from "rccfrg";
        commands.register("looping.cmd", () => "работает");
        for (;;) {}
    )js"));
    CHECK(log.errors("[looping] загрузка looping/main.js: InternalError: interrupted") == 1);
    CHECK_FALSE(f.run("looping.cmd").has_value()); // команды плагина, упавшего при загрузке, сняты
    const data::PluginDef next =
        manifest(R"({ "format": "rccfrg.plugin", "version": 2, "id": "next", "permissions": ["state"] })");
    CHECK(f.loadPlugin(next, R"js(
        import { commands, state } from "rccfrg";
        commands.register("next.var", () => String(state.getVariable(1)));
    )js"));
    CHECK(f.run("next.var") == "0");
    // Модуль с бесконечным циклом из import() в команде: ошибка — команды, которая импортировала.
    const TempFolder temp("rccfrg-script-import-loop");
    const std::filesystem::path& dir = temp.path();
    std::filesystem::create_directories(dir);
    std::ofstream(dir / "loop.js") << "for (;;) {}\n";
    REQUIRE(f.engine.loadModule("importer", (dir / "main.js").generic_string(), R"js(
        import { commands } from "rccfrg";
        let outcome = "ждёт";
        commands.register("importer.go", () => {
            import("./loop.js").then(() => { outcome = "загружен"; }, (e) => { outcome = "отклонён: " + e; });
            return "начат";
        });
        commands.register("importer.outcome", () => outcome);
    )js"));
    CHECK(f.run("importer.go") == "начат");
    CHECK(log.errors("[importer] команда importer.go: InternalError: interrupted") == 1);
    // Обещание прерванного модуля остаётся без вердикта: import() не завершается — ни then, ни catch, и повторный
    // import() того же модуля тоже, а ошибка в логе одна (так и описано в rccfrg.d.ts). Обработчики, которые
    // повторный import() ставит обещанию модуля, держат сам модуль: освобождение среды в конце теста проверяет
    // правку 5 в cmake/PatchQuickJS.cmake (без неё сборка с санитайзерами ловит обращение к освобождённой памяти).
    CHECK(f.run("importer.go") == "начат");
    CHECK(f.run("importer.go") == "начат");
    CHECK(f.run("importer.outcome") == "ждёт");
    CHECK(log.errors("[importer]") == 1);
    CHECK(f.run("next.var") == "0");
    CHECK(log.errors("[next]") == 0);
}

TEST_CASE("Модуль, который ещё ждёт (await верхнего уровня), — горячая перезагрузка и выход из игры без обращения к "
          "освобождённой памяти") {
    // Обработчики, которые QuickJS ставит обещанию модуля (import(), выполнение модуля с await верхнего уровня),
    // держат сам модуль и живут, пока обещание без вердикта. При освобождении среды — перезапуск плагинов при
    // горячей перезагрузке и выход из игры — QuickJS-ng 0.18 освобождал модули раньше них, и обработчик обращался к
    // освобождённой памяти (ловит сборка с санитайзерами). Хватало одного import() модуля, чей await верхнего
    // уровня ещё ждёт, или главного модуля плагина, который ждёт события игры, — обещания, достижимого из кода
    // плагина. Теперь описание модуля освобождается с последней ссылкой (правка 5 в cmake/PatchQuickJS.cmake).
    // Случаи — по отдельности: вместе они друг друга маскировали бы (обращается ли обработчик к освобождённой
    // памяти, зависит от того, в каком порядке сборщик мусора освобождает объекты).
    const auto check = [](const std::string& main, const std::string& answer) {
        const TempFolder temp("rccfrg-script-pending-module");
        const std::filesystem::path& root = temp.path();
        const std::filesystem::path dir = root / "plugins" / "waiter";
        std::filesystem::create_directories(dir);
        std::ofstream(dir / "plugin.json")
            << R"({ "format": "rccfrg.plugin", "version": 2, "id": "waiter", "name": "Ждёт", "main": "main.js",
                    "pluginVersion": "1.0.0", "api": 2, "engine": ">=0.1" })";
        std::ofstream(dir / "pending.js") << "await new Promise(() => {});\nexport const x = 1;\n";
        std::ofstream(dir / "main.js") << main;
        const data::ProjectPaths paths = data::ProjectPaths::fromProjectFile((root / "game.rccfrg").string());
        const std::vector<data::ProjectPlugin> list{{"waiter", true, "{}"}};
        const LogCapture log;
        Fixture f;
        f.engine.loadPlugins(paths, list);
        REQUIRE(f.engine.plugins().size() == 1);
        CHECK(f.engine.plugins().front().loaded);
        CHECK(f.run("waiter.go") == answer);
        CHECK(f.run("waiter.go") == answer);
        f.engine.restart(paths, list); // горячая перезагрузка
        REQUIRE(f.engine.plugins().size() == 1);
        CHECK(f.engine.plugins().front().loaded);
        CHECK(f.run("waiter.go") == answer);
        CHECK(log.errors("[waiter]") == 0);
        // Выход из игры — деструктор Fixture.
    };
    // import() модуля, чей await верхнего уровня ждёт: import() не завершается.
    check(R"js(import { commands } from "rccfrg";
        let outcome = "ждёт";
        commands.register("waiter.go", () => {
            import("./pending.js").then(() => { outcome = "загружен"; }, (e) => { outcome = "отклонён: " + e; });
            return outcome;
        });)js",
          "ждёт");
    // Главный модуль ждёт события игры.
    check(R"js(import { commands } from "rccfrg";
        let release = null;
        commands.register("waiter.go", () => typeof release);
        await new Promise((resolve) => { release = resolve; });)js",
          "function");
}

TEST_CASE("Цикл импорта с модулем, которого нет: повторный import() — снова ошибка, без обращения к освобождённому "
          "модулю") {
    // a.js импортирует b.js и модуль, которого нет, а b.js — a.js. Разрешая импорт a, QuickJS разрешал и b (b
    // запоминал указатель на a), потом не находил модуля — и освобождал описание a, а b оставался загруженным и
    // разрешённым, с указателем на освобождённое a: повторный import() b обращался к нему (heap-use-after-free, с
    // правкой 5 — обращение к обнулённому описанию; ловит сборка с санитайзерами). Теперь модули, которые
    // ссылаются на неразрешённый, тоже неразрешённые и разрешаются заново (правка 8 в cmake/PatchQuickJS.cmake).
    const LogCapture log;
    Fixture f;
    const TempFolder temp("rccfrg-script-import-cycle");
    const std::filesystem::path& dir = temp.path();
    std::filesystem::create_directories(dir);
    std::ofstream(dir / "a.js")
        << "import { b } from \"./b.js\";\nimport \"./missing.js\";\nexport const a = \"a\" + b;\n";
    std::ofstream(dir / "b.js")
        << "import { a } from \"./a.js\";\nexport const b = \"b\";\nexport const getA = () => a;\n";
    REQUIRE(f.engine.loadModule("cycle", (dir / "main.js").generic_string(), R"js(
        import { commands } from "rccfrg";
        const outcomes = [];
        commands.register("cycle.import", (name) => {
            import(name).then((ns) => { outcomes.push(name + ": загружен " + ns.getA()); },
                              (e) => { outcomes.push(name + ": " + e.name); });
            return "начат";
        });
        commands.register("cycle.outcomes", () => outcomes.join("; "));
    )js"));
    for (const char* name : {"./a.js", "./b.js", "./a.js", "./b.js"}) {
        CHECK(f.run("cycle.import", "\"" + std::string(name) + "\"") == "начат");
    }
    CHECK(f.run("cycle.outcomes") ==
          "./a.js: ReferenceError; ./b.js: ReferenceError; ./a.js: ReferenceError; ./b.js: ReferenceError");
    CHECK(log.errors("[cycle]") == 0);
}

TEST_CASE("Map и Set: clear(), когда удалённую запись держит только итератор, — без обращения к освобождённой "
          "памяти") {
    // clear() шёл по записям, запомнив следующую, а удаление записи освобождает её ключ и значение — и с ними
    // итератор, который один держал следующую, уже удалённую запись: clear() брал её из освобождённой памяти
    // (heap-use-after-free; ловит сборка с санитайзерами). Теперь следующая запись берётся после удаления (правка 6
    // в cmake/PatchQuickJS.cmake). Случаи — как в тесте QuickJS-ng bug1907.js.
    Fixture f;
    REQUIRE(f.load(R"js(
        import { commands } from "rccfrg";
        commands.register("test.clear", () => {
            const sizes = [];
            {
                const m = new Map([["a", 0], ["b", 0]]);
                let it = m.keys();
                it.next();
                it.next(); // итератор держит запись "b"
                m.delete("b"); // запись "b" осталась только для итератора
                m.set("a", it); // итератор — только в записи "a"
                it = null;
                m.clear();
                sizes.push(m.size);
            }
            {
                const s = new Set();
                let h = {};
                s.add(h);
                s.add("b");
                let it = s.values();
                it.next();
                it.next();
                s.delete("b");
                h.it = it;
                h = it = null;
                s.clear();
                sizes.push(s.size);
            }
            {
                // Несколько удалённых записей подряд, все держит один итератор.
                const m = new Map([["a", 0], ["b", 1], ["c", 2], ["d", 3]]);
                let it = m.entries();
                it.next();
                it.next();
                m.delete("b");
                m.delete("c");
                m.set("a", it);
                it = null;
                m.clear();
                sizes.push(m.size);
            }
            {
                // Итератор, который пережил clear(), кончается.
                const m = new Map([["a", 1], ["b", 2]]);
                const it = m.keys();
                sizes.push(it.next().value);
                m.clear();
                sizes.push(it.next().done);
                m.set("c", 3);
                sizes.push(m.size);
            }
            return sizes.join(" ");
        });
    )js"));
    CHECK(f.run("test.clear") == "0 0 0 a true 1");
}

TEST_CASE("Генератор, захваченный до первого шага (arguments, замыкание в параметре), сборщик циклов не "
          "освобождает") {
    // Объект генератора QuickJS создаёт после пролога функции, а пролог уже захватывает переменные кадра: объект
    // arguments, замыкания в значениях параметров по умолчанию. Такие ссылки генератор не держали: генератор,
    // достижимый только из своего кадра, сборщик циклов освобождал, а arguments или замыкание обращались к нему
    // (heap-use-after-free; ловит сборка с санитайзерами). Теперь ссылки пролога держат генератор, как и те, что
    // создаются после него (правка 7 в cmake/PatchQuickJS.cmake). Случаи — как в тесте QuickJS-ng bug1910.js:
    // сборщик циклов там зовёт gc(), а здесь он идёт сам, когда память растёт (команда test.garbage), — что он
    // прошёл, видно по WeakRef на объект, который ссылается на себя.
    ScriptLimits limits;
    limits.callMilliseconds = 10000; // мусор в сборке с санитайзерами — не быстро
    Fixture f(limits);
    REQUIRE(f.load(R"js(
        import { commands } from "rccfrg";
        // Конструкторы — для функций нестрогого режима: модуль строгий, а у строгих функций arguments не
        // связан с параметрами.
        const constructors = [function* () {}.constructor, async function* () {}.constructor];
        const checks = [];
        const live = (ref) => ref.deref() !== undefined;
        commands.register("test.setup", () => {
            // arguments, связанный с параметрами; генератор — в своём же параметре.
            for (const ctor of constructors) {
                let args;
                (async () => {
                    const g = ctor("leak", "self", "leak(arguments); self = yield 1; yield 2;");
                    const it = g((a) => { args = a; }, 0);
                    await it.next(); // асинхронный генератор идёт дальше в задаче обещания
                    await it.next(it); // self = it: генератор держит только его кадр
                })();
                checks.push(() => [typeof args[1], typeof args[1].next].join(","));
            }
            // Замыкание над this в значении параметра по умолчанию.
            for (const ctor of constructors) {
                let leaked;
                let ref;
                (function () {
                    const gen = ctor("leak", "a = leak(() => this)", "yield 1;");
                    const o = { tag: "this" };
                    ref = new WeakRef(o);
                    o.g = gen.call(o, (fn) => { leaked = fn; });
                })();
                checks.push(() => [live(ref), leaked().tag, typeof leaked().g.next].join(","));
            }
            // Замыкание над arguments в значении параметра по умолчанию.
            {
                let leaked;
                let ref;
                (function () {
                    function* gen(a = (leaked = () => arguments)) {}
                    const g = gen(undefined, 2);
                    const args = leaked();
                    ref = new WeakRef(args);
                    args.g = g;
                })();
                checks.push(() => [live(ref), leaked().length].join(","));
            }
            // Без ссылок снаружи генератор и его this освобождаются.
            {
                let ref;
                (function () {
                    let leaked;
                    function* gen(a = (leaked = () => this)) {}
                    const o = {};
                    ref = new WeakRef(o);
                    o.g = gen.call(o);
                    leaked = null;
                })();
                checks.push(() => String(live(ref)));
            }
        });
        let cycle;
        commands.register("test.garbage", () => {
            (() => {
                const o = {};
                o.self = o;
                cycle = new WeakRef(o);
            })();
            let garbage = [];
            for (let i = 0; i < 50000; i++) {
                garbage.push({ i });
            }
            garbage = null;
            return String(live(cycle));
        });
        commands.register("test.check", () => checks.map((check) => check()).join(" "));
    )js"));
    CHECK_FALSE(f.run("test.setup").has_value());
    CHECK(f.run("test.garbage") == "false"); // сборщик циклов прошёл
    CHECK(f.run("test.check") == "object,function object,function true,this,function true,this,function true,2 false");
}

TEST_CASE("Лимит времени: прерывание внутри Array.prototype.find не освобождает элемент массива второй раз") {
    // find освобождал элемент, проверенный на прошлом шаге, но не забывал его: прерывание по времени на проверке
    // следующего шага уводило в выход с ошибкой, который освобождал его ещё раз. Счётчик ссылок элемента — на
    // одну меньше: массив держит освобождённый объект (heap-use-after-free; ловит сборка с санитайзерами).
    // Хватало find, который упёрся в лимит времени. Теперь элемент забывается сразу (правка 10 в
    // cmake/PatchQuickJS.cmake).
    ScriptLimits limits;
    limits.callMilliseconds = 30;
    Fixture f(limits);
    REQUIRE(f.load(R"js(
        import { commands } from "rccfrg";
        const items = [];
        for (let i = 0; i < 1000; i++) {
            items.push({ i });
        }
        commands.register("test.find", () => {
            for (;;) {
                items.find(() => false);
            }
        });
        commands.register("test.sum", () => String(items.reduce((sum, item) => sum + item.i, 0)));
    )js"));
    // Прерывание приходится на проверку внутри find (на шаге цикла снаружи — одна проверка на тысячу).
    for (int i = 0; i < 5; ++i) {
        CHECK_FALSE(f.run("test.find").has_value());
    }
    CHECK(f.run("test.sum") == "499500");
}

TEST_CASE("Регулярное выражение, перекомпилированное из lastIndex во время replace, — без обращения к освобождённой "
          "памяти") {
    // replace с пустой строкой брал байт-код регулярного выражения, а потом читал lastIndex — и valueOf в нём мог
    // перекомпилировать выражение (compile): replace шёл по освобождённому байт-коду (heap-use-after-free; ловит
    // сборка с санитайзерами). Теперь lastIndex читается до байт-кода (правка 11 в cmake/PatchQuickJS.cmake).
    // Случай — как в тесте QuickJS-ng regexp-delete-lastindex-recompile.js.
    Fixture f;
    REQUIRE(f.load(R"js(
        import { commands } from "rccfrg";
        commands.register("test.replace", () => {
            const regexp = new RegExp("a", "g");
            let unrelated;
            Object.defineProperty(regexp, "constructor", {
                get() {
                    regexp.lastIndex = {
                        valueOf() {
                            regexp.compile("b", "g");
                            unrelated = new RegExp("c", "g");
                            return 0;
                        },
                    };
                    return RegExp;
                },
            });
            return ["ccc".replace(regexp, ""), regexp.source, unrelated.source].join(" ");
        });
    )js"));
    CHECK(f.run("test.replace") == "ccc b c");
}

TEST_CASE("normalize и localeCompare: функция выделения памяти — своего типа, без неопределённого поведения") {
    // String.prototype.normalize и localeCompare отдавали unicode_normalize функцию выделения памяти QuickJS
    // (js_realloc_rt, js_realloc), приведённую к чужому типу: вызов функции через указатель другого типа —
    // неопределённое поведение (сборка с санитайзерами останавливается на первом же normalize), а нехватка памяти
    // в normalize кончалась ошибкой без исключения. Теперь — js_dbuf_realloc своего типа (правка 13 в
    // cmake/PatchQuickJS.cmake).
    Fixture f;
    REQUIRE(f.load(R"js(
        import { commands } from "rccfrg";
        commands.register("test.normalize", () =>
            ["é".normalize("NFD").length, "a".localeCompare("b"), "é".localeCompare("é")].join());
    )js"));
    CHECK(f.run("test.normalize") == "2,-1,0");
}

TEST_CASE("for (await using …) вне async-функции — SyntaxError, а не кадр, который вернулся посреди цикла") {
    // В заголовке for…of QuickJS принимал await using везде, где await — слово языка: и в обычных функциях
    // модуля, и в статических блоках классов. await в такой функции приостанавливал кадр, который приостановить
    // нельзя: функция возвращалась посреди цикла, её переменные не освобождались, а замыкания над ними указывали
    // в освободившийся стек (чтение чужого кадра; в отладочной сборке — assert в JS_FreeRuntime при выходе).
    // Теперь это SyntaxError (правка 14 в cmake/PatchQuickJS.cmake). Случаи — как в тесте QuickJS-ng
    // for-await-using-sync.js.
    {
        const LogCapture log;
        Fixture f;
        CHECK_FALSE(f.load(R"js(
            import { commands } from "rccfrg";
            let leaked;
            function f(r) {
                let local = { tag: "local" };
                leaked = () => local;
                for (await using x of [r]) {
                    local = { tag: "inside" };
                }
                return "returned";
            }
            commands.register("test.leak", () => f({ async [Symbol.asyncDispose]() {} }) + " " + leaked().tag);
        )js"));
        CHECK(log.errors("SyntaxError") == 1);
        CHECK_FALSE(f.run("test.leak").has_value());
    }
    Fixture f;
    REQUIRE(f.load(R"js(
        import { commands } from "rccfrg";
        // На верхнем уровне модуля await using по-прежнему можно.
        const log = [];
        for (await using x of [{ async [Symbol.asyncDispose]() { log.push("disposed"); } }]) {
            log.push("body");
        }
        const compiles = (source) => {
            try {
                (0, eval)(source);
                return true;
            } catch (e) {
                return e instanceof SyntaxError ? false : String(e);
            }
        };
        commands.register("test.log", () => log.join());
        commands.register("test.compiles", () => [
            "class C { static { for (await using x of []) {} } }",
            "class C { static { const f = () => { for (await using x of []) {} }; } }",
            "(async function () { for (await using x of []) {} })",
            "(async () => { for (await using x of []) {} })",
            "(async function* () { for (await using x of []) {} })",
            "class C { static { (async () => { for (await using x of []) {} }); } }",
        ].map(compiles).join());
    )js"));
    CHECK(f.run("test.log") == "body,disposed");
    CHECK(f.run("test.compiles") == "false,false,true,true,true,true");
}

TEST_CASE("new super() — SyntaxError, а не байт-код, которому не хватает значения на стеке") {
    // Операнд new QuickJS разбирает без вызова, и для new super() разбор видел super и «(», отмечал вызов
    // конструктора родителя и ничего не выдавал, а new добавлял свой вызов — на стеке не хватало значения. Код
    // забирал чужое: в блоке finally — адрес возврата из него, и интерпретатор шёл по байт-коду с произвольного
    // места (SEGV). Теперь new super() — SyntaxError, как в стандарте (правка 15 в cmake/PatchQuickJS.cmake), а
    // new super.K() и new super["K"]() работают. Случаи — как в тесте QuickJS-ng new-super.js.
    {
        const LogCapture log;
        Fixture f;
        CHECK_FALSE(f.load(R"js(
            import { commands } from "rccfrg";
            class A extends Object {
                constructor() {
                    super();
                    try {
                        throw 1;
                    } finally {
                        switch (Object) {
                            case new super():
                        }
                    }
                }
            }
            commands.register("test.new", () => typeof new A());
        )js"));
        CHECK(log.errors("SyntaxError") == 1);
        CHECK_FALSE(f.run("test.new").has_value());
    }
    Fixture f;
    REQUIRE(f.load(R"js(
        import { commands } from "rccfrg";
        const isSyntaxError = (source) => {
            try {
                (0, eval)(source);
            } catch (e) {
                return e instanceof SyntaxError;
            }
            return false;
        };
        commands.register("test.syntax", () => [
            "new super();",
            "super(); new super(1, 2);",
            "super(); new super;",
            "(() => new super())();",
            "super(); try { throw 1; } finally { switch (Object) { case new super(): } }",
        ].map((body) => isSyntaxError(`class A extends Object { constructor() { ${body} } }`))
            .concat(isSyntaxError("class A extends Object { constructor(a = new super()) {} }")).join());
        // new к свойству super — можно.
        class K {
            constructor(v) {
                this.v = v;
            }
        }
        class B {}
        B.prototype.K = K;
        class C extends B {
            constructor() {
                super();
                this.a = new super.K(1);
                this.b = new super["K"](2);
                this.c = new super.K;
            }
        }
        commands.register("test.property", () => {
            const c = new C();
            return [c.a.v, c.b.v, c.c instanceof K].join();
        });
    )js"));
    CHECK(f.run("test.syntax") == "true,true,true,true,true,true");
    CHECK(f.run("test.property") == "1,2,true");
}

TEST_CASE("Нет места для переменной arguments, this или имени функции — SyntaxError, а не глобальное имя или "
          "номер за концом массива") {
    // В функции — до 65 535 переменных и столько же параметров. Когда разбор имён (resolve_variables) добавлял
    // ещё одну переменную — для arguments, this, new.target, имени функции, — а места не было, QuickJS ошибку
    // пропускал: имя становилось глобальным, а не добавленная переменная замыкания — номером 65 535 за концом
    // массива ссылок кадра (чтение за его концом). Компиляция при этом удавалась, а SyntaxError оставался в
    // среде. Теперь такая функция не компилируется (правка 16 в cmake/PatchQuickJS.cmake). Случаи — как в тесте
    // QuickJS-ng var-limit-ignored-failure.js.
    ScriptLimits limits;
    limits.callMilliseconds = 60000; // 65 535 имён в сборке с санитайзерами — не быстро
    Fixture f(limits);
    REQUIRE(f.load(R"js(
        import { commands } from "rccfrg";
        commands.register("test.slots", () => {
            const names = [];
            for (let i = 0; i < 65535; i++) {
                names.push("_" + i.toString(36));
            }
            const compile = (count, head, tail) => {
                try {
                    return (0, eval)(`${head} var ${names.slice(0, count).join(",")}; ${tail}`);
                } catch (e) {
                    return e;
                }
            };
            const results = [];
            for (const [head, tail] of [
                ["(function f() {", "return arguments; })"],
                ["(function f() {", "return () => this; })"],
                ["(function f() {", "return f; })"],
            ]) {
                // места нет — и есть одно
                results.push(compile(65535, head, tail) instanceof SyntaxError, typeof compile(65534, head, tail));
            }
            results.push(compile(3, "(function f() {", "return [arguments.length, this, typeof f]; })")
                .call(7, 1, 2).join("/"));
            // Параметр-деструктуризация тоже занимает место параметра — безымянное.
            const compileParams = (count) => {
                try {
                    return (0, eval)(`(function (${"[],".repeat(count)}[x]) {})`);
                } catch (e) {
                    return e;
                }
            };
            results.push(compileParams(65535) instanceof SyntaxError, typeof compileParams(65534));
            return results.join();
        });
    )js"));
    CHECK(f.run("test.slots") == "true,function,true,function,true,function,2/7/function,true,function");
}

TEST_CASE("Больше 65 535 захваченных переменных — SyntaxError, а не счётчик, перешедший через 0") {
    // Номер захваченной переменной и их число QuickJS хранит в 16 битах, а параметры и переменные ограничены
    // по отдельности — по 65 535. Функция с объектом arguments, связанным с параметрами, захватывает все
    // параметры, и с переменной, захваченной замыканием, их было больше 65 535: счётчик переходил через 0, кадр
    // получал массив ссылок по усечённому числу, а код читал за его концом (heap-buffer-overflow; кадр
    // генератора — в куче, и лимит стека его не останавливает). Теперь больше 65 535 — SyntaxError (правка 17
    // в cmake/PatchQuickJS.cmake). Случаи — как в тесте QuickJS-ng bug1865.js.
    Fixture f;
    REQUIRE(f.load(R"js(
        import { commands } from "rccfrg";
        const compile = (params, body) => {
            try {
                return Function(params, body);
            } catch (e) {
                return e;
            }
        };
        commands.register("test.captured", () => {
            const params = "a,".repeat(65534) + "a"; // 65 535 параметров
            let generator;
            try {
                generator = (0, eval)(`(function* (${params}) {
                    var x = { v: 1 };
                    const c = () => x;
                    yield arguments.length;
                    yield c().v;
                })`);
            } catch (e) {
                generator = e;
            }
            const results = [
                generator instanceof SyntaxError,
                compile(params, "var x; (() => x); return arguments;") instanceof SyntaxError,
                typeof compile(params, "return arguments;"), // ровно на пределе
                compile("a", "var x; (() => x); arguments[0] = 7; return a;")(1),
            ];
            if (typeof generator === "function") {
                const it = generator();
                results.push(it.next().value, it.next().value);
            }
            return results.join();
        });
    )js"));
    CHECK(f.run("test.captured") == "true,true,function,7");
}

TEST_CASE("Прямой eval с больше чем 65 535 переменными замыкания — SyntaxError, а не чтение за концом массива") {
    // Прямой eval получает переменную замыкания на каждый параметр, переменную и переменную замыкания функции,
    // из которой его зовут. Каждых — до 65 535, а их сумму QuickJS не проверял, хотя число переменных
    // замыкания хранит в 16 битах: оно усекалось, и код eval читал за концом массива ссылок (SEGV). Кадр
    // генератора — в куче, и лимит стека его не останавливает. Теперь больше 65 535 — SyntaxError, как в
    // add_closure_var (правка 18 в cmake/PatchQuickJS.cmake).
    Fixture f;
    REQUIRE(f.load(R"js(
        import { commands } from "rccfrg";
        commands.register("test.eval", () => {
            const inner = (0, eval)(`(function () {
                var y1 = 1, y2 = 2, y3 = 3, y4 = 4, y5 = 5, y6 = 6, y7 = 7, y8 = 8;
                return function* (z, ${"a,".repeat(65529)}a) { yield eval("z + y1"); };
            })()`);
            const small = (function (z) {
                return eval("z");
            })(42);
            try {
                return small + " " + inner(37).next().value;
            } catch (e) {
                return small + " " + e.name + ": " + e.message;
            }
        });
    )js"));
    CHECK(f.run("test.eval") == "42 SyntaxError: too many closure variables used (only 65534 allowed)");
}

TEST_CASE("Прямой eval в значении параметра без имён — конец области параметров, а не номер переменной 65 534") {
    // OP_eval и OP_apply_eval хранят номер первой переменной своей области в 16 битах как номер + 1 (так
    // помещается -1 — переменных нет). Функция со значениями параметров кончает их область отметкой
    // ARG_SCOPE_END (-2), и когда своих имён у области нет, как в ({} = eval("1")) => 0, -2 записывался как
    // 0xffff и читался как переменная 65 534 — далеко за концом переменных функции (SEGV). Теперь 0xffff — эта
    // отметка, а номер, которому нужна та же запись, — SyntaxError (правка 19 в cmake/PatchQuickJS.cmake).
    // Случаи — как в тесте QuickJS-ng bug1908.js.
    ScriptLimits limits;
    limits.callMilliseconds = 60000; // 65 534 имени в сборке с санитайзерами — не быстро
    Fixture f(limits);
    REQUIRE(f.load(R"js(
        import { commands } from "rccfrg";
        const outer = 42;
        let seen;
        commands.register("test.scope", () => {
            const results = [];
            const f = ({} = eval("1")) => 1;
            results.push(f(), f({}));
            class C {
                m([] = eval("[]")) {
                    return 2;
                }
            }
            results.push(new C().m());
            function g({} = eval("1")) {
                return 3;
            }
            results.push(g());
            const h = (...[{} = eval("1")]) => 4;
            results.push(h());
            const k = ({} = eval(...["1"])) => 5; // OP_apply_eval
            results.push(k());
            // eval по-прежнему видит области снаружи, this и new.target
            const r = ({} = eval("seen = outer + 1")) => seen;
            results.push(r());
            function t({} = eval("seen = this.v + new.target.length")) {}
            t.prototype.v = 10;
            new t();
            results.push(seen);
            // и параметр с именем в том же списке
            const n = (a, {} = eval("a")) => a;
            results.push(n(6));
            // Область, которая начинается с последнего места переменной, записать нельзя.
            const names = [];
            for (let i = 0; i < 65534; i++) {
                names.push("_" + i.toString(36));
            }
            const compile = (count) => {
                try {
                    return typeof (0, eval)(`(() => {
                        "use strict";
                        var ${names.slice(0, count).join(",")};
                        {
                            let z = 7;
                            return eval("z");
                        }
                    })`);
                } catch (e) {
                    return e instanceof SyntaxError ? "SyntaxError" : String(e);
                }
            };
            results.push(compile(65533), compile(65534));
            return results.join();
        });
    )js"));
    CHECK(f.run("test.scope") == "1,1,2,3,4,5,43,10,6,function,SyntaxError");
}

TEST_CASE("Длинная подстрока — ключ свойства и описание символа: атом — копия с нулём в конце, без утечки "
          "строки") {
    // Подстрока длиннее 1024 байт — срез: она указывает в строку, из которой взята. QuickJS делал атомом
    // (ключ свойства) сам срез, а копию атома (описание символа) — на байт длиннее, считая, что за символами
    // идёт ноль. У среза там — следующий символ строки: parseFloat, Number и другие, что читают символы как
    // строку C, шли за конец копии (heap-buffer-overflow; без санитайзеров parseFloat давал 17 вместо 1), а
    // строка, из которой взят срез-атом, не освобождалась (утечка). Теперь срез копируется, с нулём в конце
    // (правка 20 в cmake/PatchQuickJS.cmake). Случаи — как в тесте QuickJS-ng atom-string-slice.js.
    Fixture f;
    REQUIRE(f.load(R"js(
        import { commands } from "rccfrg";
        commands.register("test.slice", () => {
            const results = [];
            {
                const parent = "0".repeat(1999) + "1" + "7".repeat(1000);
                const slice = parent.substring(0, 2000);
                const holder = {};
                holder[slice] = 1; // атом-строка
                const desc = Symbol(slice).description; // атом-символ — копия
                // parseFloat и другие читают символы как строку C
                results.push(desc.length, desc === slice, parseFloat(desc), parseInt(desc, 10), Number(desc),
                    BigInt(desc), Object.keys(holder)[0] === slice, parseFloat(Object.keys(holder)[0]));
            }
            {
                const parent = "k".repeat(1500) + "0".repeat(1100) + "5" + "9".repeat(900);
                const slice = parent.substring(1500, 2601);
                const sym = Symbol.for(slice);
                const o = { [slice]: 1 };
                results.push(Symbol.keyFor(sym) === slice, parseFloat(sym.description),
                    o[parent.substring(1500, 2601)], parseFloat(Object.keys(o)[0]));
            }
            {
                // 16-битные строки
                const wide = ("б".repeat(1999) + "1" + "7".repeat(1000)).substring(0, 2000);
                const o = { [wide]: 1 };
                results.push(Symbol(wide).description === wide, Object.keys(o)[0].length, o[wide]);
            }
            return results.join();
        });
    )js"));
    CHECK(f.run("test.slice") == "2000,true,1,1,1,1,true,1,true,5,1,5,true,2000,1");
}

namespace {

// Символ BMP → UTF-8.
void appendUtf8(std::string& out, char32_t c) {
    if (c < 0x80) {
        out += static_cast<char>(c);
    } else if (c < 0x800) {
        out += static_cast<char>(0xC0 | (c >> 6));
        out += static_cast<char>(0x80 | (c & 0x3F));
    } else {
        out += static_cast<char>(0xE0 | (c >> 12));
        out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (c & 0x3F));
    }
}

// Данные плагинов в сохранении: у плагина "test" — значения values (имя → JSON).
std::string saveStorage(const std::vector<std::pair<std::string, std::string>>& values) {
    std::string json = R"({"test":{)";
    for (std::size_t i = 0; i < values.size(); ++i) {
        json += (i > 0 ? ",\"" : "\"") + values[i].first + "\":" + values[i].second;
    }
    return json + "}}";
}

// Разбор значений хранилища (storage.get) "flood" и "plain" плагина "test" в вызове плагина: в каждом — expected
// ключей объекта или элементов массива, и "flood" разбирается не дольше трёх "plain" (+ 100 мс). Время — лучшее из
// трёх; "flood" повторяется, только если не уложился, — квадратичный разбор шёл бы секунды каждый раз.
void checkStorageParse(Fixture& f, std::size_t expected, std::string_view what) {
    const auto timed = [&](const std::string& key) {
        const auto start = std::chrono::steady_clock::now();
        CHECK(f.run("test.size", "\"" + key + "\"") == std::to_string(expected));
        return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    };
    double plain = std::numeric_limits<double>::max();
    for (int i = 0; i < 3; ++i) {
        plain = std::min(plain, timed("plain"));
    }
    const double limit = 3 * plain + 100;
    double flood = timed("flood");
    for (int i = 0; i < 2 && flood >= limit; ++i) {
        flood = std::min(flood, timed("flood"));
    }
    CHECK_MESSAGE(flood < limit, what, ": ", flood, " мс, обычные: ", plain, " мс");
}

// Плагин, который читает хранилище, — без лимита времени в 100 мс: разбор без правок шёл бы секунды, и время
// нужно целиком.
ScriptLimits slowLimits() {
    ScriptLimits limits;
    limits.callMilliseconds = 120000;
    return limits;
}

constexpr char kStorageSizeModule[] = R"js(
    import { commands, storage } from "rccfrg";
    commands.register("test.size", (key) => {
        const value = storage.get(key);
        return String(Array.isArray(value) ? value.length : Object.keys(value).length);
    });
)js";

} // namespace

TEST_CASE("Данные плагина в сохранении: ключи с одним хешем строки — разбор без квадратичного времени") {
    // Хеш строки в QuickJS-ng 0.18 — h = h * 263 + c, линейный и без ключа: строки из трёх блоков по два символа
    // U+7F00 + d, U+8000 - 263·d — все с одним хешем, и таблица атомов становилась списком. Разбор JSON объекта с
    // такими ключами шёл квадратично и без проверки времени (её нет в JSON.parse): storage.get из подделанного
    // сохранения на 65 536 ключей (1,5 МБ) — 14 с на одном вызове, а сохранение бывает до 64 МБ. Теперь хеш строк
    // — с ключом рантайма из энтропии ОС (правки 22 и 23 в cmake/PatchQuickJS.cmake): такие ключи разбираются не
    // дольше обычных.
    constexpr std::size_t kKeys = 16384;
    std::vector<int> steps; // d: U+8000 - 263·d — не суррогат
    for (int d = -120; d <= 120; ++d) {
        const int low = 0x8000 - 263 * d;
        if (low < 0xD800 || low > 0xDFFF) {
            steps.push_back(d);
        }
    }
    const auto key = [](int i, auto&& symbol) {
        std::string text;
        for (int block = 0; block < 3; ++block) {
            symbol(text, i, block);
        }
        return "\"" + text + "\":0";
    };
    std::string flood = "{";
    std::string plain = "{";
    for (int i = 0; i < static_cast<int>(kKeys); ++i) {
        const char* comma = i > 0 ? "," : "";
        flood += comma + key(i, [&](std::string& text, int n, int block) {
                     const int d =
                         block == 0 ? steps[0] : steps[static_cast<std::size_t>(block == 1 ? n / 128 : n % 128)];
                     appendUtf8(text, static_cast<char32_t>(0x7F00 + d));
                     appendUtf8(text, static_cast<char32_t>(0x8000 - 263 * d));
                 });
        // те же символы, ключи разные — и хеши разные
        plain += comma + key(i, [&](std::string& text, int n, int block) {
                     const int d = steps[static_cast<std::size_t>(block == 0 ? 0 : block == 1 ? n / 128 : n % 128)];
                     appendUtf8(text, static_cast<char32_t>(0x7F00 + d));
                     appendUtf8(text, static_cast<char32_t>(0x7F00 + (n * 7 + block * 31) % 240));
                 });
    }
    flood += "}";
    plain += "}";
    Fixture f(slowLimits());
    REQUIRE(f.load(kStorageSizeModule));
    f.engine.loadData(saveStorage({{"flood", flood}, {"plain", plain}}));
    checkStorageParse(f, kKeys, "ключи с одним хешем строки");
}

TEST_CASE("Хеш строк с ключом: равные строки — 8- и 16-битные, ключи свойств, Map и Set — один ключ") {
    // Хеш строки с ключом (правка 23 в cmake/PatchQuickJS.cmake) должен оставаться одним для равных строк, как бы
    // они ни хранились: 16-битная строка без символов больше 255 (длинный срез строки с «€») хешируется как
    // 8-битная. Ключи Map и Set из строк и BigInt — тоже через него.
    Fixture f;
    REQUIRE(f.load(R"js(
        import { commands } from "rccfrg";
        commands.register("test.equal", () => {
            const narrow = "aé".repeat(1000);
            const wide = ("€" + narrow).slice(1); // срез 16-битной строки — 16-битный
            const short = ("€" + "aé").slice(1);
            const o = { [narrow]: 1, "aé": 2 };
            const m = new Map([[narrow, 3], [10n ** 30n, 4], ["aé", 5]]);
            const s = new Set([narrow]);
            return [wide === narrow, o[wide], o[short], m.get(wide), m.get(10n ** 30n), m.get(short), s.has(wide),
                Object.keys({ [wide]: 0 })[0] === narrow].join();
        });
    )js"));
    CHECK(f.run("test.equal") == "true,1,2,3,4,5,true,true");
}

TEST_CASE("Данные плагина в сохранении: объекты с одним хешем формы — разбор без квадратичного времени") {
    // Хеш формы объекта в QuickJS-ng 0.18 — хеш прототипа и шаг hash32(hash32(h + atom) + flags) на свойство —
    // линейный: объекты {[i]: 0, [k & 0x7FFFFFFF]: 0} с k = 0xDEADBEEF - i·0x61C88647² (k ≥ 2³¹) все попадают в
    // одну корзину таблицы форм. Разбор JSON массива таких объектов шёл квадратично и без проверки времени:
    // storage.get 40 000 объектов из сохранения (1 МБ) — 10 с на одном вызове. Теперь шаг хеша — с секретными
    // множителями (правки 22 и 24 в cmake/PatchQuickJS.cmake). Ключи — в порядке, в каком их пишет сохранение
    // (по строкам), — i раньше k.
    constexpr std::size_t kObjects = 30000;
    // 0x61C88647² по модулю 2³² (умножение в 64 битах: перенос в константном выражении MSVC считает ошибкой C4307)
    constexpr auto kStep = static_cast<std::uint32_t>(0x61C88647ull * 0x61C88647ull);
    std::string flood = "[";
    std::string plain = "[";
    std::size_t count = 0;
    for (std::uint32_t i = 0; count < kObjects; ++i) {
        const std::uint32_t k = 0xDEADBEEFu - i * kStep;
        const std::string first = std::to_string(i);
        const std::string second = std::to_string(k & 0x7FFFFFFFu);
        if (k < 0x80000000u || first >= second) {
            continue;
        }
        const char* comma = count > 0 ? "," : "";
        flood += comma + ("{\"" + first + "\":0,\"" + second + "\":0}");
        // столько же разных форм без общего хеша
        const std::string other = std::to_string((i * 2654435761u + 12345u) & 0x7FFFFFFFu);
        plain += comma + ("{\"" + first + "\":0,\"" + other + "\":0}");
        ++count;
    }
    flood += "]";
    plain += "]";
    Fixture f(slowLimits());
    REQUIRE(f.load(kStorageSizeModule));
    f.engine.loadData(saveStorage({{"flood", flood}, {"plain", plain}}));
    checkStorageParse(f, kObjects, "объекты с одним хешем формы");
}

TEST_CASE("Данные плагина в сохранении: целые ключи с одной корзиной таблицы свойств — разбор без квадратичного "
          "времени") {
    // Корзина свойства в таблице его формы в QuickJS-ng 0.18 — старшие биты atom·0x61C8864680B583EB, а целое число
    // меньше 2³¹ — сам себе атом (i | 2³¹): целые, которые попадают в одну корзину, вычисляются заранее. Каждое
    // свойство, которое добавляет разбор JSON, сначала ищется в этой корзине: объект с такими ключами разбирался
    // квадратично и без проверки времени, а массив таких объектов умножал время — storage.get восьми копий из
    // сохранения (3,8 МБ) — 11 с на одном вызове. Теперь атом в хеше — с зерном рантайма (правки 22 и 25 в
    // cmake/PatchQuickJS.cmake). Здесь — 8192 целых с одними старшими 14 битами: одна корзина в таблице до 16 384
    // корзин (у объекта с 8192 свойствами — не больше).
    constexpr std::size_t kKeys = 8192;
    constexpr std::size_t kCopies = 12;
    constexpr std::uint64_t kMultiplier = 0x61C8864680B583EBull;
    const auto bucket = [&](std::uint32_t i) { return (std::uint64_t{i | 0x80000000u} * kMultiplier) >> 50; };
    std::string flood = "{";
    std::string plain = "{";
    std::size_t found = 0;
    for (std::uint32_t i = 0; found < kKeys; ++i) {
        if (bucket(i) == bucket(0)) {
            flood += (found > 0 ? ",\"" : "\"") + std::to_string(i) + "\":0";
            plain += (found > 0 ? ",\"" : "\"") + std::to_string((i * 2654435761u) & 0x7FFFFFFFu) + "\":0";
            ++found;
        }
    }
    flood += "}";
    plain += "}";
    std::string floodArray = "[";
    std::string plainArray = "[";
    for (std::size_t i = 0; i < kCopies; ++i) {
        floodArray += (i > 0 ? "," : "") + flood;
        plainArray += (i > 0 ? "," : "") + plain;
    }
    floodArray += "]";
    plainArray += "]";
    Fixture f(slowLimits());
    REQUIRE(f.load(kStorageSizeModule));
    f.engine.loadData(saveStorage({{"flood", floodArray}, {"plain", plainArray}}));
    checkStorageParse(f, kCopies, "целые ключи с одной корзиной");
}

TEST_CASE("Метка или область, которой не хватило памяти, — ошибка компиляции, а не запись перед массивом") {
    // Разбор QuickJS-ng нехватку памяти почти не проверяет и идёт дальше. Метка (new_label), которой не хватило
    // памяти на рост массива меток, — номер -1, и параметр с деструктуризацией, шаг for и for…in, default в switch
    // писали перед массивом меток; область (push_scope) не открывалась, а закрывалась — разбор читал и писал перед
    // массивом областей (heap-buffer-overflow под ASan, без санитайзеров — порча кучи и abort). Функция с
    // недописанным байт-кодом (while) или без места в пуле констант для вложенной функции компилировалась дальше,
    // класс дописывал номер конструктора за концом байт-кода, а байт-код, в который после нехватки памяти писались
    // следующие команды (with), освобождался по чужим байтам. Теперь нехватка памяти кончает разбор на следующем
    // токене, и всё это — ошибка компиляции (правки 26–29 в cmake/PatchQuickJS.cmake). Память плагинов занята почти
    // вся, и eval функции с тысячами меток, областей или констант повторяется, понемногу освобождая память:
    // нехватка приходится на рост каждого массива по очереди. Каждая неудача — ошибка своего вызова, потом функция
    // компилируется, а движок работает дальше и освобождается без утечки.
    Fixture f(slowLimits()); // сотни компиляций в сборке с санитайзерами — не быстро
    REQUIRE(f.load(R"js(
        import { commands } from "rccfrg";
        const body = (text, count) => "(function () {" + text.repeat(count) + "})";
        const sources = {
            destructuring: "(function (" + "[],".repeat(20000) + ") {})",
            for: body("for (;x;x);", 6000),
            forIn: body("for (var k in o);", 6000),
            switch: body("switch (x) { case 1: default: }", 6000),
            blocks: body("{ let a; }if (x) { let b; }", 4000),
            while: body("while (x);", 8000),
            classes: body("(class { #a; m() { return this.#a; } });", 1500),
            with: body("with (o) { x = y; }", 4000),
            // вложенная функция — 8093-я константа: пул констант растёт на ней
            constants: body(Array.from({ length: 8092 }, (_, i) => i + ".5;").join("") + "(function () {});", 1),
        };
        const hold = [];
        let current = "";
        commands.register("test.select", (args) => {
            hold.length = 0;
            current = args.kind;
            return current;
        });
        // Память кончилась — один массив отпускается (catch, а не finally: при полной нехватке памяти finally не
        // выполнялся, а catch выполняется), и ошибка уходит дальше. Иначе свободными оставались десятки байт — и
        // их не хватало на сам вызов следующей команды: test.compile ни разу не начинался и память не освобождал
        // (зависело от раскладки кучи: под TSan — всегда).
        commands.register("test.fill", () => {
            try {
                for (;;) {
                    hold.push(new Array(1000).fill(1.5));
                }
            } catch (error) {
                hold.pop();
                throw error;
            }
        });
        // Без Math: его объект QuickJS создаёт при первом обращении, и без памяти свойство остаётся undefined.
        commands.register("test.compile", () => {
            hold.pop();
            (0, eval)(sources[current]);
            return "ok";
        });
        commands.register("test.after", () => {
            hold.length = 0;
            const f = (0, eval)("(function ([a], { b }) { for (;;) { switch (a) { default: return b; } } })");
            return f([1], { b: 2 }) + " " + hold.length;
        });
    )js"));
    const LogCapture log(false); // сотни ошибок «out of memory» — не в консоль
    for (const std::string kind :
         {"destructuring", "for", "forIn", "switch", "blocks", "while", "classes", "with", "constants"}) {
        CAPTURE(kind);
        REQUIRE(f.run("test.select", "{\"kind\":\"" + kind + "\"}") == kind);
        CHECK_FALSE(f.run("test.fill").has_value()); // память плагинов кончилась
        std::optional<std::string> compiled;
        int failures = 0;
        while (!compiled && failures < 5000) {
            compiled = f.run("test.compile");
            failures += compiled ? 0 : 1;
        }
        CHECK(compiled == "ok");
        CHECK(failures > 0);
    }
    CHECK(f.run("test.after") == "2 0");
}

TEST_CASE("Нехватка памяти при компиляции кода eval: переменная замыкания — ошибка компиляции, константа — без "
          "утечки") {
    // Разбор имён (resolve_scope_var) для имени из замыкания прямого eval (или модуля) брал номер переменной
    // замыкания и сразу читал её: когда на неё не хватило памяти (get_closure_var — -1), это было чтение перед
    // массивом, а у функции без переменных замыкания — по нулевому указателю (SEGV; под UBSan — сдвиг нулевого
    // указателя). А константа, которой не хватило места в пуле констант (emit_push_const), оставалась с лишней
    // ссылкой: объект шаблона с тегом — массив, и JS_FreeRuntime при перезапуске плагинов и выходе падал на assert
    // (отладочная сборка — проверка игры в редакторе), строка регулярного выражения — утечка (LeakSanitizer).
    // Теперь это ошибка компиляции без утечки (правки 30 и 31 в cmake/PatchQuickJS.cmake). Память плагинов занята
    // кусками по 16 КБ, один кусок освобождён, а код вызова сначала занимает строку pad: она короче на 8 байт с
    // каждым вызовом, и нехватка памяти приходится на каждое выделение компиляции по очереди.
    Fixture f(slowLimits()); // сотни компиляций в сборке с санитайзерами — не быстро
    REQUIRE(f.load(R"js(
        import { commands } from "rccfrg";
        const sources = {
            template: "(function () { return tag`a${1}b`; })",
            regexp: "(function () { return /ab+c/g.test(x) + /d(e)f/.source; })",
        };
        const hold = [];
        commands.register("test.fill", () => {
            hold.length = 0;
            for (;;) {
                hold.push(new Array(1000).fill(1.5));
            }
        });
        commands.register("test.free", () => {
            hold.pop();
            return "ok";
        });
        commands.register("test.compile", (args) => {
            let pad;
            try {
                pad = "x".repeat(args.pad);
            } catch {
                return "no room"; // строка не поместилась — до компиляции не дошло
            }
            const a = 1;
            const b = 2;
            if (args.kind === "closure") {
                // прямой eval: a и b — переменные замыкания кода eval
                return String(eval("(function () { return a + b; })")());
            }
            return typeof (0, eval)(sources[args.kind]);
        });
        commands.register("test.after", () => {
            hold.length = 0;
            const a = 1;
            const b = 2;
            return eval("(function () { return a + b; })")() + " " + typeof (0, eval)(sources.template) + " " +
                typeof (0, eval)(sources.regexp);
        });
    )js"));
    const LogCapture log(false); // сотни ошибок «out of memory» — не в консоль
    for (const std::string kind : {"closure", "template", "regexp"}) {
        CAPTURE(kind);
        CHECK_FALSE(f.run("test.fill").has_value()); // память плагинов кончилась
        REQUIRE(f.run("test.free") == "ok"); // свободно 16–32 КБ
        std::optional<std::string> result;
        int failures = 0; // строка поместилась, а компиляция — нет
        for (int pad = 40960; pad >= 0 && result.value_or("no room") == "no room"; pad -= 8) {
            result = f.run("test.compile", "{\"kind\":\"" + kind + "\",\"pad\":" + std::to_string(pad) + "}");
            failures += result ? 0 : 1;
        }
        CHECK(result == (kind == "closure" ? "3" : "function"));
        CHECK(failures > 0);
    }
    CHECK(f.run("test.after") == "3 function function");
}

TEST_CASE("Лимит времени: функция API после лимита не выполняется — цикл с дорогим вызовом API кончается вовремя") {
    ScriptLimits limits;
    limits.callMilliseconds = 100;
    Fixture f(limits);
    // Функцию API после лимита прерывала только проверка QuickJS на входе в неё, а та зовёт обработчик прерывания
    // не на каждой проверке, а раз в столько-то (до первого прерывания вызова). Цикл с дорогим вызовом API
    // (storage.set с большим значением: JSON.stringify, проверка UTF-8 и глубины, копия) шёл после лимита ещё
    // тысячи раз — двадцать секунд. Теперь время проверяет и сам вход в API: после лимита функция API не
    // выполняется ни разу. late — вызовы, начатые позже лимита (Date.now() — с точностью до миллисекунды).
    REQUIRE(f.load(R"js(
        import { commands, storage } from "rccfrg";
        const big = { a: "x".repeat(1 << 16) };
        let late = 0;
        commands.register("test.store", (args) => {
            const limit = Date.now() + args.limit + 2;
            for (;;) {
                const before = Date.now();
                storage.set("k", big);
                if (before >= limit) {
                    ++late;
                }
            }
        });
        commands.register("test.late", () => String(late));
    )js"));
    const LogCapture log;
    const auto start = std::chrono::steady_clock::now();
    CHECK_FALSE(f.run("test.store", R"({"limit":)" + std::to_string(limits.callMilliseconds) + "}").has_value());
    const auto elapsed =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
    CHECK(log.errors("команда test.store: InternalError: interrupted") == 1);
    CHECK(f.run("test.late") == "0");
    CHECK_MESSAGE(elapsed < 1500, elapsed, " мс");
}

TEST_CASE("Лимит времени: дорогая встроенная операция на шаге цикла — прерывание через сотню проверок, а не через "
          "10 000") {
    ScriptLimits limits;
    limits.callMilliseconds = 100;
    Fixture f(limits);
    // QuickJS зовёт обработчик прерывания раз в столько-то проверок (вход в функцию, переход цикла) — было раз в
    // 10 000. Встроенная операция, которая сама время не проверяет (replace большой строки, BigInt), на каждом
    // шаге цикла — и после лимита цикл шёл ещё тысячи шагов: replace строки в мегабайт — 12 секунд при лимите
    // 100 мс, возведение BigInt в степень — минуты. Правка QuickJS (cmake/PatchQuickJS.cmake): раз в сто
    // проверок. late — шаги, начатые позже лимита: на шаге — три-четыре проверки, так что их не больше 35; без
    // правки — до 3300 (сколько — зависит от того, где счётчик проверок застал лимит: три вызова подряд).
    REQUIRE(f.load(R"js(
        import { commands } from "rccfrg";
        const text = "x".repeat(1 << 16);
        let late = 0;
        commands.register("test.replace", (args) => {
            late = 0;
            const limit = Date.now() + args.limit + 2;
            for (;;) {
                const before = Date.now();
                text.replace("y", "z");
                if (before >= limit) {
                    ++late;
                }
            }
        });
        commands.register("test.late", () => String(late));
    )js"));
    for (int round = 0; round < 3; ++round) {
        const LogCapture log;
        const auto start = std::chrono::steady_clock::now();
        CHECK_FALSE(f.run("test.replace", R"({"limit":)" + std::to_string(limits.callMilliseconds) + "}").has_value());
        const auto elapsed =
            std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
        CHECK(log.errors("команда test.replace: InternalError: interrupted") == 1);
        const int late = std::stoi(f.run("test.late").value_or("-1"));
        CHECK_MESSAGE(late >= 0, round);
        CHECK_MESSAGE(late <= 50, "шагов после лимита ", late);
        CHECK_MESSAGE(elapsed < 1500, elapsed, " мс");
    }
}

TEST_CASE("Лимит времени: после лимита вывод ошибок в лог даёт коду плагина одну передышку на вызов, а не по две на "
          "каждую ошибку") {
    ScriptLimits limits;
    limits.callMilliseconds = 100;
    const LogCapture log(false);
    Fixture f(limits);
    // Ошибку движок пишет в лог через её toString и геттер stack, а после лимита QuickJS прервал бы и встроенные:
    // перед каждым из них — передышка в сотню проверок (relax). Её получал и код плагина — toString причины
    // отклонённого обещания, геттер stack ошибки. Вызов пишет до двенадцати ошибок (своя, задачи, десять
    // отклонённых обещаний), по две передышки на каждую, и в каждой — до сотни дорогих встроенных операций, которые
    // время не проверяют: вызов с лимитом 100 мс шёл секунды. Теперь передышка после лимита — одна на вызов. late —
    // шаги кода плагина после лимита, по одной операции BigInt на шаге и по две проверки (переход цикла и вызов
    // Date.now): одна передышка — до полусотни шагов, ещё столько же — до первого прерывания, если лимит застал
    // сам toString. Было — сотни.
    REQUIRE(f.load(R"js(
        import { commands } from "rccfrg";
        let limitAt = 0;
        let late = 0;
        const burn = () => {
            for (;;) {
                const x = 3n ** 30000n;
                if (Date.now() > limitAt) {
                    ++late;
                }
            }
        };
        class Evil extends Error {
            toString() { burn(); }
            get stack() { burn(); }
        }
        const start = (args) => {
            late = 0;
            limitAt = Date.now() + args.limit + 2;
            for (let i = 0; i < 11; ++i) {
                Promise.reject(new Evil("отклонено"));
            }
        };
        commands.register("test.loop", (args) => { start(args); for (;;) {} });
        commands.register("test.throw", (args) => { start(args); throw new Evil("брошено"); });
        commands.register("test.late", () => String(late));
    )js"));
    const std::string args = R"({"limit":)" + std::to_string(limits.callMilliseconds) + "}";
    const auto measure = [&](const std::string& id) {
        const auto started = std::chrono::steady_clock::now();
        CHECK_FALSE(f.run(id, args).has_value());
        return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started)
            .count();
    };

    // Передышка — у каждого вызова своя: и во втором круге своя ошибка вызова — в логе со стеком.
    for (std::size_t round = 1; round <= 2; ++round) {
        // Лимит застал бесконечный цикл: передышку получает своя ошибка вызова — в логе сообщение и стек, — а
        // toString и геттер stack причин после неё прерываются на первой же проверке.
        const auto loop = measure("test.loop");
        const int loopLate = std::stoi(f.run("test.late").value_or("-1"));
        CHECK(log.errors("команда test.loop: InternalError: interrupted\n    at ") == round);
        CHECK(log.errors("[test] async-функция") == 22 * round - 11);
        // Причина — объект Error: toString не удался, и QuickJS берёт её message — в логе он один, без имени ошибки
        // и стека.
        CHECK(log.errors("[test] async-функция: отклонено") == 20 * round - 10);
        CHECK(log.errors("отклонено\n") == 0);
        CHECK_MESSAGE(loopLate >= 0, loopLate);
        CHECK_MESSAGE(loopLate <= 75, "шагов после лимита ", loopLate);
        CHECK_MESSAGE(loop < 1500, loop, " мс");

        // Лимит застал toString брошенной ошибки: передышку получает её геттер stack.
        const auto thrown = measure("test.throw");
        const int throwLate = std::stoi(f.run("test.late").value_or("-1"));
        CHECK(log.errors("команда test.throw") == round);
        CHECK(log.errors("[test] команда test.throw: брошено") == round);
        CHECK(log.errors("брошено\n") == 0);
        CHECK(log.errors("[test] async-функция") == 22 * round);
        CHECK(log.errors("[test] async-функция: отклонено") == 20 * round);
        CHECK(log.errors("отклонено\n") == 0);
        CHECK(log.errors("[test] async-функция: ещё 1 ") == 2 * round);
        CHECK_MESSAGE(throwLate >= 0, throwLate);
        CHECK_MESSAGE(throwLate <= 120, "шагов после лимита ", throwLate);
        CHECK_MESSAGE(thrown < 1500, thrown, " мс");
    }
}

TEST_CASE("Лимит времени: передышку, которую вывод ошибки в лог не потратил, не получает код плагина после него") {
    ScriptLimits limits;
    limits.callMilliseconds = 50;
    const LogCapture log(false);
    Fixture f(limits);
    // Перед toString и геттером stack ошибки движок даёт передышку (relax): следующий вызов обработчика прерывания
    // не прерывает. До лимита они обработчик обычно не зовут (он — раз в сотню проверок), и передышка оставалась
    // бы до его следующего вызова — уже в коде плагина. Здесь после своей ошибки вызова идёт задача: BigInt почти
    // в двести тысяч цифр (в отладочной сборке — сотни миллисекунд) уводит её за лимит без единой проверки, и
    // первый же вызов обработчика после лимита должен прервать цикл. Оставшаяся передышка отдала бы коду плагина
    // ещё сотню проверок и с ними — единственную передышку вызова после лимита: прерывание задачи шло бы в лог
    // одним словом «interrupted», без имени ошибки и стека. Первый круг идёт со счётчиком проверок, каким его
    // оставила загрузка плагина (вызов обработчика мог прийтись и на вход в задачу, до лимита), второй — сразу
    // после вывода в лог прерывания, где счётчик начат заново: хоть один круг застаёт оставшуюся передышку.
    REQUIRE(f.load(R"js(
        import { commands } from "rccfrg";
        const power = 400000n;
        commands.register("test.go", () => {
            queueMicrotask(() => {
                const big = 3n ** power;
                for (;;) {}
            });
            throw new Error("своя");
        });
    )js"));
    for (std::size_t round = 1; round <= 2; ++round) {
        CHECK_FALSE(f.run("test.go").has_value());
        CHECK(log.errors("[test] команда test.go: Error: своя\n    at ") == round);
        CHECK(log.errors("[test] команда test.go: InternalError: interrupted\n    at ") == round);
        CHECK(log.errors("[test] команда test.go") == 2 * round);
    }
}

TEST_CASE("Задачи обещаний — все в своём вызове и от имени своего плагина; в лог — первые десять ошибок и число") {
    ScriptLimits limits;
    limits.callMilliseconds = 200;
    const LogCapture log(false);
    Fixture f(limits);
    // Задачи, которые не успели за ещё один лимит после лимита вызова (или сверх 10 000 за вызов), оставались в
    // очереди — и шли в следующем вызове любого плагина, с его местом и результатом: загрузка следующего плагина
    // падала из-за чужих задач, а их ошибки шли в лог от его имени, сотнями строк. Задач здесь — больше 10 000, а
    // каждая — дольше миллисекунды: в лимит входят десятки, остальные снимаются в том же вызове.
    const data::PluginDef heavy = manifest(R"({ "format": "rccfrg.plugin", "version": 2, "id": "heavy" })");
    const auto start = std::chrono::steady_clock::now();
    CHECK_FALSE(f.loadPlugin(heavy, R"js(
        const work = () => {
            let sum = 0;
            for (let i = 0; i < 100000; ++i) {
                sum += i;
            }
            return sum;
        };
        const resolved = Promise.resolve();
        for (let i = 0; i < 30000; ++i) {
            resolved.then(work);
        }
    )js"));
    const auto elapsed =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
    // Лимит загрузки (200 мс) и снятие оставшихся задач — и в сборке с санитайзерами.
    CHECK_MESSAGE(elapsed < 1500, elapsed, " мс");
    // В лог — задача, которую прервал лимит (если лимит не пришёлся между задачами), и строка с числом снятых.
    const std::string where = "[heavy] загрузка heavy/main.js: ";
    CHECK(log.errors(where + "InternalError: interrupted") <= 1);
    CHECK(log.errors(where + "ещё ") == 1);
    CHECK(log.errors(where + "ещё ") == log.errors(" задач обещаний не выполнено — время вызова вышло"));
    CHECK(log.errors("[heavy]") <= 2);
    const data::PluginDef next = manifest(R"({ "format": "rccfrg.plugin", "version": 2, "id": "next" })");
    CHECK(f.loadPlugin(next, R"js(
        import { commands } from "rccfrg";
        commands.register("next.ok", () => "работает");
    )js"));
    CHECK(f.run("next.ok") == "работает");
    CHECK(log.errors("[next]") == 0);
    // Задачи с ошибкой до лимита (исключение из queueMicrotask): в лог — первые десять, остальные — строкой с
    // числом.
    const data::PluginDef failing = manifest(R"({ "format": "rccfrg.plugin", "version": 2, "id": "failing" })");
    CHECK_FALSE(f.loadPlugin(failing, R"js(
        for (let i = 0; i < 100; ++i) {
            queueMicrotask(() => { throw new Error(`задача ${i}`); });
        }
    )js"));
    CHECK(log.errors("[failing] загрузка failing/main.js: Error: задача ") == 10);
    CHECK(log.errors("[failing] загрузка failing/main.js: ещё 90 ошибок в задачах обещаний") == 1);
    CHECK(log.errors("[failing]") == 11);
}

TEST_CASE("Задачи обещаний, которые поставил toString причины отклонённого обещания, — в том же вызове") {
    ScriptLimits limits;
    limits.callMilliseconds = 50;
    const LogCapture log;
    Fixture f(limits);
    // Причину отклонённого обещания без обработчика выводит в лог движок — после задач вызова, а её toString — код
    // плагина. Задача, которую он ставил, оставалась в очереди и шла в следующем вызове: здесь — при загрузке
    // плагина late, которая падала, а ошибка шла в лог от его имени.
    const data::PluginDef noisy = manifest(R"({ "format": "rccfrg.plugin", "version": 2, "id": "noisy" })");
    REQUIRE(f.loadPlugin(noisy, R"js(
        import { commands } from "rccfrg";
        commands.register("noisy.reject", () => {
            Promise.reject({ toString() {
                Promise.resolve().then(() => { for (;;) {} });
                return "причина";
            } });
        });
    )js"));
    (void)f.run("noisy.reject");
    CHECK(log.errors("[noisy] async-функция: причина") == 1);
    CHECK(log.errors("[noisy] async-функция: InternalError: interrupted") == 1);
    const data::PluginDef late = manifest(R"({ "format": "rccfrg.plugin", "version": 2, "id": "late" })");
    CHECK(f.loadPlugin(late, R"js(
        import { commands } from "rccfrg";
        commands.register("late.ok", () => "работает");
    )js"));
    CHECK(f.run("late.ok") == "работает");
    CHECK(log.errors("[late]") == 0);
}

TEST_CASE("Ошибка при выводе исключения в лог не остаётся в среде: следующий плагин и вызов API работают") {
    ScriptLimits limits;
    limits.callMilliseconds = 50;
    const data::PluginDef next =
        manifest(R"({ "format": "rccfrg.plugin", "version": 2, "id": "next", "permissions": ["state"] })");
    const std::string nextSource = R"js(
        import { events, state } from "rccfrg";
        events.on("frame", () => {
            try {
                state.setVariable(3, state.getVariable(3) + 1);
            } catch (e) {
                state.setVariable(4, 1);
            }
        });
    )js";
    // Брошенное значение с бесконечным toString: время вызова выходило уже при записи в лог, прерывание
    // оставалось в среде — и им падала загрузка следующего плагина.
    {
        Fixture f(limits);
        const data::PluginDef thrower = manifest(R"({ "format": "rccfrg.plugin", "version": 2, "id": "thrower" })");
        CHECK_FALSE(f.loadPlugin(thrower, R"js(throw { toString() { for (;;) {} } };)js"));
        CHECK(f.loadPlugin(next, nextSource));
    }
    // Геттер stack ошибки бросает — это исключение тоже оставалось в среде.
    {
        Fixture f(limits);
        const data::PluginDef thrower = manifest(R"({ "format": "rccfrg.plugin", "version": 2, "id": "thrower" })");
        CHECK_FALSE(f.loadPlugin(thrower, R"js(
            const e = new Error("стек не прочитать");
            Object.defineProperty(e, "stack", { get() { throw new Error("из геттера stack"); } });
            throw e;
        )js"));
        CHECK(f.loadPlugin(next, nextSource));
    }
    // То же в обработчике кадра: следующий обработчик (другой плагин) получал исключение из своего вызова API.
    {
        Fixture f(limits);
        const data::PluginDef noisy = manifest(R"({ "format": "rccfrg.plugin", "version": 2, "id": "noisy" })");
        REQUIRE(f.loadPlugin(noisy, R"js(
            import { events } from "rccfrg";
            let frames = 0;
            events.on("frame", () => {
                ++frames;
                if (frames === 1) {
                    throw { toString() { for (;;) {} } };
                }
                const e = new Error("стек не прочитать");
                Object.defineProperty(e, "stack", { get() { throw new Error("из геттера stack"); } });
                throw e;
            });
        )js"));
        REQUIRE(f.loadPlugin(next, nextSource));
        core::events().publish(gameplay::FrameInfo{1, "meadow", 0, 0});
        core::events().publish(gameplay::FrameInfo{2, "meadow", 0, 0});
        CHECK(f.state.variable(3) == 2);
        CHECK(f.state.variable(4) == 0);
    }
}

TEST_CASE("Ошибка с бесконечным toString: в лог — сообщение и стек") {
    ScriptLimits limits;
    limits.callMilliseconds = 30;
    Fixture f(limits);
    // toString брошенной ошибки — код плагина: его бесконечный цикл прерывается лимитом вызова (QuickJS тогда
    // берёт текст из message). Стек — геттер stack — движок читает уже после лимита: без своей передышки (relax)
    // его прервала бы первая же проверка, и стека в логе не было бы.
    REQUIRE(f.load(R"js(
        import { commands } from "rccfrg";
        class LoopingError extends Error {
            toString() { for (;;) {} }
        }
        commands.register("test.throw", () => { throw new LoopingError("m"); });
    )js"));
    const LogCapture log;
    CHECK_FALSE(f.run("test.throw").has_value());
    CHECK(log.errors("команда test.throw: m\n    at ") == 1);
    CHECK(log.errors("(test/main.js:") == 1);
}

TEST_CASE("ID строкой из цифр — как в M6: аргумент тега разметки, ключи state.items()") {
    Fixture f;
    f.state.setVariable(6, 42);
    f.state.setVariable(3, 5);
    f.state.setItemCount(data::ItemKind::Item, 3, 2);
    REQUIRE(f.load(R"js(
        import { commands, markup, party, state } from "rccfrg";
        markup.register("var", (id) => String(state.getVariable(id)));
        commands.register("test.keys", () => Object.keys(state.items()).map((id) => state.getVariable(id)).join(","));
        const outcome = (call) => {
            try {
                call();
                return "ok";
            } catch (e) {
                return `${e.name}: ${e.message}`;
            }
        };
        commands.register("test.variable", (args) => outcome(() => state.getVariable(args.id)));
        commands.register("test.party", (args) => outcome(() => party.changeHp(args.id, 1)));
        // Не число и не строка — RangeError, как описано в rccfrg.d.ts (в M6 JS_ToInt32 давал из них 6 и 1).
        commands.register("test.types", () =>
            [new String("6"), true, 6n, { valueOf() { return 6; } }, [6], 6.5, NaN, Infinity, -0]
                .map((id) => outcome(() => state.getVariable(id)).split(":")[0])
                .join(","));
    )js"));
    // Аргумент тега {p:имя:аргумент} — всегда строка, ключи объекта — тоже: в M6 (уровень API 2) это работало.
    CHECK(f.engine.markupTag("var", "6") == "42");
    CHECK(f.engine.markupTag("var", "06") == "42");
    CHECK(f.run("test.keys") == "5");
    CHECK(f.run("test.variable", R"({"id":"9999"})") == "ok");
    // Строка — только из цифр: ни пустая, ни с пробелами, знаком, точкой, буквами; и в пределах ID.
    for (const std::string id :
         {R"("")", R"(" ")", R"(" 6")", R"("6 ")", R"("+6")", R"("-6")", R"("6.0")", R"("0x6")", R"("6e0")", R"("0")",
          R"("10000")", R"("99999999999999999999")", R"("abc")", R"("٦")", R"("6\u0000")"}) {
        CHECK_MESSAGE(f.run("test.variable", R"({"id":)" + id + "}").value_or("").starts_with("RangeError"), id);
    }
    CHECK(f.run("test.variable", R"({"id":"abc"})") ==
          R"(RangeError: ID должен быть целым от 1 до 9999, а не "abc" (строка))");
    CHECK(f.run("test.variable", R"({"id":"10000"})") ==
          R"(RangeError: ID должен быть целым от 1 до 9999, а не "10000" (строка))");
    // 0 в API партии — «вся партия»: строка "0" — да; пустая строка и пробел — нет (ToNumber дал бы 0).
    CHECK(f.run("test.types") == "RangeError,RangeError,RangeError,RangeError,RangeError,RangeError,RangeError,"
                                 "RangeError,RangeError");
    CHECK(f.run("test.party", R"({"id":"0"})") == "ok");
    CHECK(f.run("test.party", R"({"id":""})").value_or("").starts_with("RangeError"));
    CHECK(f.run("test.party", R"({"id":" "})").value_or("").starts_with("RangeError"));
}

TEST_CASE("Аргументы команды по умолчанию: проверка — по своим свойствам, без кода плагинов") {
    ScriptLimits limits;
    limits.callMilliseconds = 50;
    Fixture f(limits);
    const data::PluginDef chat = manifest(R"({ "format": "rccfrg.plugin", "version": 2, "id": "chat",
        "commands": [ { "id": "chat.say", "args": [ { "id": "times", "type": "int", "default": 2 } ] } ] })");
    // Есть ли аргумент, проверялось через прототипы (JS_HasProperty): у массива — через Array.prototype, чей
    // прототип плагин может подменить прокси. Ловушка has шла вне лимита времени (бесконечный цикл вешал
    // игру), а её исключение оставалось в среде — им падал следующий вызов API любого плагина.
    REQUIRE(f.loadPlugin(chat, R"js(
        import { commands, state } from "rccfrg";
        let traps = 0;
        Object.setPrototypeOf(Array.prototype, new Proxy(Object.prototype, {
            has() { ++traps; throw new Error("ловушка"); } }));
        commands.register("chat.say", (args) => `${traps}:${Array.isArray(args)}:${args.times}`);
        commands.register("chat.variable", () => String(state.getVariable(1)));
    )js"));
    CHECK(f.run("chat.say", "[1]").value_or("") == "0:true:2");
    CHECK(f.run("chat.variable").value_or("") == "0");
    CHECK(f.run("chat.say", "{}").value_or("") == "0:false:2");
}

// --- Проверка M7a: отклонённые обещания ---------------------------------------------------------------

TEST_CASE("Отклонённое обещание с обработчиком — не ошибка; без обработчика — в лог после задач, один раз") {
    LogCapture capture;
    Fixture f;
    // QuickJS сообщает об отклонении сразу, пока обработчика ещё нет, а когда его ставят (await, .catch), —
    // вторым вызовом. Ошибкой со стеком в лог шло каждое отклонение до обработчика: async-функция, которая
    // бросает до первого await, под try/await и с .catch, await Promise.reject в try.
    REQUIRE(f.load(R"js(
        import { commands, state } from "rccfrg";
        async function fails(text) { throw new Error(text); }
        commands.register("test.handled", async () => {
            try { await fails("handled-1"); } catch (e) {}
            fails("handled-2").catch(() => {});
            try { await Promise.reject(new Error("handled-3")); } catch (e) {}
            const later = Promise.reject(new Error("handled-4"));
            await null; // обработчик — в следующей задаче того же вызова
            later.catch(() => {});
            state.setVariable(1, 4);
        });
        commands.register("test.lost", () => {
            fails("lost-1");
            Promise.reject(new Error("lost-2"));
            return "дальше";
        });
    )js"));
    (void)f.run("test.handled");
    CHECK(f.state.variable(1) == 4);
    CHECK(capture.errors("handled-") == 0);
    CHECK(f.run("test.lost") == "дальше");
    CHECK(capture.errors("[test] async-функция: Error: lost-1") == 1);
    CHECK(capture.errors("[test] async-функция: Error: lost-2") == 1);
    // Отклонённая загрузка модуля — одна ошибка (её пишет загрузка), а не ещё и «async-функция».
    CHECK_FALSE(f.engine.loadModule("broken", "broken/main.js", "throw new Error('сломался при загрузке');"));
    CHECK(capture.errors("сломался при загрузке") == 1);
    CHECK_FALSE(f.engine.loadModule("awaits", "awaits/main.js", "await Promise.reject(new Error('отказ в await'));"));
    CHECK(capture.errors("отказ в await") == 1);
    // Обещание, потерянное кодом модуля при загрузке (async-функция без await и .catch), пропадало молча: при
    // загрузке отклонения не проверялись вовсе. Плагин при этом загружен.
    CHECK(f.engine.loadModule("early", "early/main.js", R"js(
        async function init(text) { throw new Error(text); }
        init("потеряно при загрузке");
        init("поймано при загрузке").catch(() => {});
    )js"));
    CHECK(capture.errors("[early] async-функция: Error: потеряно при загрузке") == 1);
    CHECK(capture.errors("поймано при загрузке") == 0);
}

TEST_CASE("Отклонённые обещания: место плагина, лимит времени, не больше десяти за вызов, освобождение") {
    ScriptLimits limits;
    limits.callMilliseconds = 50;
    LogCapture capture;
    Fixture f(limits);
    const data::PluginDef noisy = manifest(R"({ "format": "rccfrg.plugin", "version": 2, "id": "noisy" })");
    const std::string noisySource = R"js(
        import { commands } from "rccfrg";
        // toString причины — код плагина: он идёт под лимитом времени вызова, а не после него.
        commands.register("noisy.slow", () => {
            Promise.reject({ toString() {
                const start = Date.now();
                while (Date.now() - start < 2000) {}
                return "не прерван";
            } });
        });
        // Обещание, отклонённое уже при выводе в лог, — в лог в том же вызове и с местом noisy.
        commands.register("noisy.nested", () => {
            Promise.reject({ toString() { Promise.reject(new Error("из toString")); return "первое"; } });
        });
        // И обещание, которое отклонил toString причины такого обещания, — тоже.
        commands.register("noisy.chain", () => {
            Promise.reject({ toString() {
                Promise.reject({ toString() { Promise.reject(new Error("третье")); return "второе"; } });
                return "звено 1";
            } });
        });
        commands.register("noisy.flood", () => {
            for (let i = 0; i < 100; ++i) {
                Promise.reject(new Error(`flood-${i}`));
            }
        });
    )js";
    REQUIRE(f.loadPlugin(noisy, noisySource));
    const data::PluginDef quiet = manifest(R"({ "format": "rccfrg.plugin", "version": 2, "id": "quiet" })");
    REQUIRE(f.loadPlugin(quiet, R"js(
        import { commands } from "rccfrg";
        commands.register("quiet.ok", () => "ок");
    )js"));

    (void)f.run("noisy.slow");
    CHECK(capture.errors("[noisy] async-функция") == 1);
    CHECK(capture.errors("не прерван") == 0);

    (void)f.run("noisy.nested");
    CHECK(capture.errors("[noisy] async-функция: первое") == 1);
    CHECK(capture.errors("[noisy] async-функция: Error: из toString") == 1);
    CHECK(f.run("quiet.ok") == "ок");
    (void)f.run("noisy.chain");
    CHECK(capture.errors("[noisy] async-функция: звено 1") == 1);
    CHECK(capture.errors("[noisy] async-функция: второе") == 1);
    CHECK(capture.errors("[noisy] async-функция: Error: третье") == 1);
    CHECK(f.run("quiet.ok") == "ок");
    CHECK(capture.errors("[quiet]") == 0);

    // Сотня отклонений за вызов — десять в лог по отдельности (у каждого — toString и стек), остальные одной
    // строкой.
    (void)f.run("noisy.flood");
    CHECK(capture.errors("Error: flood-") == 10);
    CHECK(capture.errors("[noisy] async-функция: ещё 90 ") == 1);

    // Обещаний без вердикта после вызова не остаётся: перезапуск плагинов и выход — без утечки (иначе
    // JS_FreeRuntime падал бы на assert в отладочной сборке, а LSan находил бы утечку).
    (void)f.run("noisy.nested");
    f.engine.restart(data::ProjectPaths::fromProjectFile("нет-проекта/game.rccfrg"), {});
    REQUIRE(f.loadPlugin(noisy, noisySource));
    (void)f.run("noisy.nested");
    CHECK(capture.errors("[noisy] async-функция: первое") == 3);
    CHECK(capture.errors("[noisy] async-функция: Error: из toString") == 3);
}

TEST_CASE("Отклонённые обещания, которые отклонил toString причины, — в том же вызове: чужие вызовы за них не "
          "платят") {
    ScriptLimits limits;
    limits.callMilliseconds = 100;
    const LogCapture log(false);
    Fixture f(limits);
    // Обещание, которое отклонил toString причины при выводе в лог, ждало следующего вызова — и toString его
    // причины шёл там, под лимитом чужого вызова. Причина, чей toString снова отклоняет такое же обещание и
    // крутит бесконечный цикл, отнимала весь лимит у каждого следующего вызова любого плагина — навсегда. Теперь
    // такие обещания — в том же вызове. Цепочка кончается на третьем: toString первого прерван лимитом, второго —
    // идёт в единственной за вызов передышке после лимита, третьего прерван на первой проверке, до reject. Цепочка
    // без цикла кончается в лимите вызова: всего не больше десяти в лог по отдельности, остальные — строкой с
    // числом.
    const data::PluginDef evil = manifest(R"({ "format": "rccfrg.plugin", "version": 2, "id": "evil" })");
    REQUIRE(f.loadPlugin(evil, R"js(
        import { commands } from "rccfrg";
        const reject = () => { Promise.reject({ toString() { reject(); for (;;) {} } }); };
        commands.register("evil.start", () => { reject(); return "начат"; });
        const chain = () => { Promise.reject({ toString() { chain(); return "звено"; } }); };
        commands.register("evil.chain", () => { chain(); return "начат"; });
    )js"));
    const data::PluginDef quiet = manifest(R"({ "format": "rccfrg.plugin", "version": 2, "id": "quiet" })");
    REQUIRE(f.loadPlugin(quiet, R"js(
        import { commands } from "rccfrg";
        commands.register("quiet.ok", () => "работает");
    )js"));
    CHECK(f.run("evil.start") == "начат");
    CHECK(log.errors("[evil] async-функция") == 3);
    CHECK(f.run("evil.chain") == "начат");
    CHECK(log.errors("[evil] async-функция: звено") == 10);
    CHECK(log.errors("[evil] async-функция: ещё 1 ") == 1);
    const auto start = std::chrono::steady_clock::now();
    for (int i = 0; i < 5; ++i) {
        CHECK(f.run("quiet.ok") == "работает");
    }
    const auto elapsed =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
    // Пять пустых вызовов — не пять лимитов (500 мс), и в сборке с санитайзерами.
    CHECK_MESSAGE(elapsed < limits.callMilliseconds, elapsed, " мс");
    CHECK(log.errors("[quiet]") == 0);
    CHECK(log.errors("[evil]") == 14);
}

TEST_CASE("Отклонённые обещания: обработчики по порядку отклонения — без квадратичной работы вне лимита времени") {
    ScriptLimits limits;
    limits.callMilliseconds = 20000; // замер, а не прерывание: и в сборке с санитайзерами
    limits.memoryBytes = std::size_t{256} * 1024 * 1024; // 50 000 обещаний с обработчиками allSettled
    LogCapture capture;
    Fixture f(limits);
    // Обработчик снимал обещание со списка ожидающих вердикта поиском с конца и сдвигом хвоста: обработчики
    // в порядке отклонения (Promise.allSettled) — квадратичная работа, и вся она — в одном встроенном вызове,
    // где QuickJS не проверяет время. 50 000 обещаний создавались за десятую долю секунды, а allSettled шёл
    // почти две секунды при лимите вызова 100 мс, а в обратном порядке те же обещания — десятую долю.
    REQUIRE(f.load(R"js(
        import { commands } from "rccfrg";
        commands.register("test.settle", (args) => {
            const promises = [];
            for (let i = 0; i < args.count; ++i) {
                promises.push(Promise.reject(i));
            }
            if (args.reverse) {
                promises.reverse();
            }
            const start = Date.now();
            Promise.allSettled(promises);
            return String(Date.now() - start);
        });
    )js"));
    const auto settle = [&](bool reverse) {
        const std::string args = R"({"count":50000,"reverse":)" + std::string(reverse ? "true" : "false") + "}";
        const std::optional<std::string> time = f.run("test.settle", args);
        REQUIRE(time.has_value());
        return std::stoi(*time);
    };
    const int newestFirst = settle(true);
    const int oldestFirst = settle(false);
    CHECK_MESSAGE(oldestFirst <= 3 * newestFirst + 100, "по порядку отклонения ", oldestFirst, " мс, в обратном ",
                  newestFirst, " мс");
    CHECK(capture.errors("async-функция") == 0);
}

// --- Проверка M7a: глубина значений хранилища --------------------------------------------------------

TEST_CASE("Хранилище: значение глубже, чем читает загрузка сохранения, — TypeError, а не сохранение-ловушка") {
    // Стек плагинов — 4 МБ (главный поток тестов — 8 МБ, engine/script/CMakeLists.txt): JSON.stringify значения в
    // 248 уровней у Clang без оптимизации (linux-clang-debug) — около 1 КБ стека на уровень, в отладочной сборке
    // MSVC — больше 2 КБ, и в 256 и 512 КБ он не входил (RangeError). Тест — о глубине значения, а не о стеке.
    ScriptLimits limits;
    limits.stackBytes = std::size_t{4} * 1024 * 1024;
    Fixture f(limits);
    // Тело сохранения глубже 256 уровней не загружается (decodeSaveFile), а значение хранилища лежит в нём
    // под body → plugins → <id>. storage.set принимал любую глубину: сохранение записывалось, а загрузить
    // его — и все следующие, автосохранения тоже — было нельзя.
    REQUIRE(f.load(R"js(
        import { commands, storage } from "rccfrg";
        const nested = (levels, wrap) => {
            let value = 0;
            for (let i = 0; i < levels; ++i) {
                value = wrap(value);
            }
            return value;
        };
        const outcome = (call) => {
            try {
                call();
                return "ok";
            } catch (e) {
                return `${e.name}: ${e.message}`;
            }
        };
        commands.register("test.object", (args) =>
            outcome(() => storage.set(args.key, nested(args.levels, (next) => ({ next })))));
        commands.register("test.array", (args) =>
            outcome(() => storage.set(args.key, nested(args.levels, (next) => [next]))));
        // Скобки и кавычки внутри строк — не вложенность.
        commands.register("test.text", () =>
            outcome(() => storage.set("text", { s: "\\\"" + "[{".repeat(300), t: "\\" })));
        commands.register("test.depth", (args) => {
            let value = storage.get(args.key);
            let depth = 0;
            for (; typeof value === "object" && value !== null; ++depth) {
                value = Array.isArray(value) ? value[0] : value.next;
            }
            return `${depth}:${value}`;
        });
    )js"));
    const std::string tooDeep =
        "TypeError: storage.set: вложенность значения больше 248 уровней — сохранение с ним не загрузится";
    CHECK(f.run("test.object", R"({"key":"deepest","levels":248})") == "ok");
    CHECK(f.run("test.array", R"({"key":"list","levels":248})") == "ok");
    CHECK(f.run("test.text") == "ok");
    for (const std::string command : {"test.object", "test.array"}) {
        for (const int levels : {249, 300}) {
            CHECK_MESSAGE(f.run(command, R"({"key":"over","levels":)" + std::to_string(levels) + "}") == tooDeep,
                          command, " ", levels);
        }
    }
    // Отказ не трогает прежнее значение ключа.
    CHECK(f.run("test.object", R"({"key":"deepest","levels":300})") == tooDeep);
    CHECK(f.run("test.array", R"({"key":"list","levels":249})") == tooDeep);
    CHECK(f.run("test.depth", R"({"key":"deepest"})") == "248:0");
    CHECK(f.run("test.depth", R"({"key":"list"})") == "248:0");
    // Код команды script — то же хранилище (плагин "script").
    f.engine.runScript("let o = null; for (let i = 0; i < 260; ++i) o = { next: o };"
                       "try { rccfrg.storage.set('log', o); } catch (e) { rccfrg.state.setVariable(2, 1); }",
                       {"meadow", 7});
    CHECK(f.state.variable(2) == 1);
    const std::string stored = f.engine.saveData();
    CHECK(stored.find("\"over\"") == std::string::npos);
    CHECK(stored.find("\"log\"") == std::string::npos);
    CHECK(stored.find("\"text\"") != std::string::npos);
    // Сохранение с самыми глубокими допустимыми значениями записывается и загружается, данные плагинов — те же.
    gameplay::GameSnapshot snapshot;
    snapshot.pluginData = stored;
    const std::vector<std::uint8_t> bytes = gameplay::encodeSave({}, snapshot);
    REQUIRE_FALSE(bytes.empty());
    const auto loaded = gameplay::decodeSave(bytes, "slot01.rccsave");
    REQUIRE_MESSAGE(loaded.ok(), loaded.error);
    CHECK(loaded.value->snapshot.pluginData == stored);
}

// --- M12e: уровень API 3 — события шины, свои события, настройки, state по описанию -----------------------------

TEST_CASE("API 3: события движка с шины, свои события плагинов (emit), rccfrg.settings") {
    Fixture f;
    f.state.setPublishEvents(true);
    data::Settings settings;
    settings.musicVolume = 40;
    f.engine.setSettings(&settings);
    REQUIRE(f.load(R"js(
        import { events, commands, settings, state } from "rccfrg";
        let kills = 0, last = null;
        const got = [];
        events.on("enemyKilled", (e) => { kills += 1; last = e; });
        events.on("goldChanged", (e) => got.push(`gold ${e.gold} ${e.delta}`));
        events.on("itemGained", (e) => got.push(`${e.kind} ${e.id} +${e.count}=${e.total}`));
        events.on("test.ping", (v) => got.push(`ping ${v.n}`));
        events.on("settingsChanged", () => got.push(`music ${settings.musicVolume}`));
        commands.register("test.report", () => `${kills} ${last.enemyId} ${last.troopId} | ${got.join(", ")}`);
        commands.register("test.emit", () => { events.emit("test.ping", { n: 7 }); });
        commands.register("test.settings", () =>
            `${settings.musicVolume} ${settings.uiScale} ${settings.virtualGamepad.transparency} ${Object.isFrozen(settings)}`);
        commands.register("test.gold", () => String(state.gold()));
    )js"));
    core::events().publish(gameplay::EnemyKilled{3, 0, 1});
    core::events().publish(gameplay::EnemyKilled{4, 1, 1});
    // Золото и вещи — в очередь кадра (GameState), своё событие — тоже.
    f.state.setGold(25);
    f.state.setItemCount(data::ItemKind::Weapon, 2, 1);
    CHECK(f.run("test.emit") == std::nullopt);
    CHECK(core::events().queued() == 3);
    core::events().dispatchQueued();
    CHECK(f.run("test.report") == "2 4 1 | gold 25 25, weapon 2 +1=1, ping 7");
    CHECK(f.run("test.gold") == "25");

    // Настройки — чтение при каждом обращении; uiScale 0 — "auto".
    CHECK(f.run("test.settings").value_or("нет") == "40 auto 50 true");
    settings.musicVolume = 70;
    settings.uiScale = 1.25;
    CHECK(f.run("test.settings") == "70 1.25 50 true");
    core::events().publish(gameplay::SettingsChanged{});
    CHECK(f.run("test.report")->ends_with("music 70"));
    f.engine.setSettings(nullptr);
}

TEST_CASE("API 3: emit — только свои имена; уровень 2 не видит событий шины уровня 3") {
    Fixture f;
    LogCapture log;
    REQUIRE(f.load(R"js(
        import { events, commands } from "rccfrg";
        commands.register("test.forge", () => { events.emit("chatter.hello", 1); });
        commands.register("test.engine", () => { events.emit("enemyKilled", 1); });
        commands.register("test.fn", () => { events.emit("test.fn", () => 1); });
    )js"));
    CHECK(f.run("test.forge") == std::nullopt);
    CHECK(f.run("test.engine") == std::nullopt);
    CHECK(f.run("test.fn") == std::nullopt);
    CHECK(log.errors("events.emit: имя события — \"test.<имя>\"") == 2);
    CHECK(log.errors("значение не переводится в JSON") == 1);
    CHECK(core::events().queued() == 0);

    const data::PluginDef old = manifest(R"({ "format": "rccfrg.plugin", "version": 2, "id": "old", "api": 2,
        "permissions": ["battle"] })");
    CHECK_FALSE(f.loadPlugin(old, R"js(
        import { events } from "rccfrg";
        events.on("enemyKilled", () => {});
    )js"));
    CHECK(log.errors("events.on: неизвестное событие \"enemyKilled\" (на уровне API 2") == 1);
    CHECK_FALSE(f.loadPlugin(old, R"js(import { settings } from "rccfrg";)js"));
}

TEST_CASE("API 3: событие шины — обработчикам; подписка снимается с плагином, упавшим при загрузке") {
    Fixture f;
    REQUIRE(f.load(R"js(
        import { events, commands } from "rccfrg";
        let count = 0;
        events.on("mapLeft", () => { count += 1; });
        commands.register("test.count", () => String(count));
    )js"));
    core::events().publish(gameplay::MapLeft{"meadow", "house"});
    CHECK(f.run("test.count") == "1");
    // Плагин, упавший при загрузке, снимает и подписки на шину: событие кадра без подписчиков не собирается.
    CHECK_FALSE(core::events().hasSubscribers<gameplay::FrameInfo>());
    CHECK_FALSE(f.engine.loadModule("broken", "broken/main.js", R"js(
        import { events } from "rccfrg";
        events.on("frame", () => {});
        throw new Error("сломался");
    )js"));
    CHECK_FALSE(core::events().hasSubscribers<gameplay::FrameInfo>());
}

TEST_CASE("Плагин уровня 5: features.enabled и list, функции выключенной возможности — undefined (M14b)") {
    Fixture f;
    RecordingScreen screen;
    data::Features features;
    features.weather = false;
    features.battle = false;
    f.engine.setFeatures(&features);
    f.engine.setScreen(&screen);
    const data::PluginDef sky = manifest(R"({ "format": "rccfrg.plugin", "version": 2, "id": "sky", "api": 5,
        "permissions": ["screen"], "features": ["weather"] })");
    REQUIRE(sky.features == std::vector<std::string>{"weather"});
    REQUIRE(f.loadPlugin(sky, R"js(
        import { commands, features, weather, screen } from "rccfrg";
        commands.register("sky.state", () =>
            [features.enabled("weather"), features.enabled("particles"), features.enabled("encounters"),
             features.enabled("nope")].join(","));
        commands.register("sky.list", () => {
            const list = features.list();
            const rain = list.find((item) => item.id === "weather");
            return `${list.length}:${rain.area}:${rain.enabled}`;
        });
        commands.register("sky.rain", () => [String(weather.set("rain", 5)), String(weather.current())].join(","));
        commands.register("sky.flash", () => String(screen.flash("#ffffff", 128, 10)));
        commands.register("sky.bad", () => {
            try { features.enabled(3); return "нет"; } catch (e) { return e instanceof TypeError ? "TypeError" : "?"; }
        });
    )js"));
    CHECK(f.run("sky.state") == "false,true,false,false"); // встречи — без боя тоже выключены
    CHECK(f.run("sky.list") == std::to_string(data::featureTable().size()) + ":graphics:false");
    const LogCapture log;
    CHECK(f.run("sky.rain") == "undefined,undefined");
    CHECK(f.run("sky.rain") == "undefined,undefined");
    CHECK(log.warnings("weather.set: возможность «weather» выключена") == 1); // один раз на функцию
    CHECK(log.warnings("weather.current: возможность «weather» выключена") == 1);
    CHECK(screen.commands.empty());
    (void)f.run("sky.flash");
    CHECK(screen.commands.size() == 1); // эффекты экрана включены — до карты дошло
    CHECK(f.run("sky.bad") == "TypeError");

    // Уровень 4: группы features нет, а функции выключенной возможности — так же undefined.
    const data::PluginDef old = manifest(R"({ "format": "rccfrg.plugin", "version": 2, "id": "old", "api": 4,
        "permissions": ["screen"] })");
    REQUIRE(f.loadPlugin(old, R"js(
        import * as api from "rccfrg";
        api.commands.register("old.check", () => `${"features" in api}:${String(api.weather.set("snow", 3))}`);
    )js"));
    CHECK(f.run("old.check") == "false:undefined");
    f.engine.setScreen(nullptr);
    f.engine.setFeatures(nullptr);
}

TEST_CASE("Повторяемость плагинов (M16c): Math.random — генератор движка, Date и performance.now — время игры") {
    Fixture f;
    REQUIRE(f.load(R"js(
        import { commands } from "rccfrg";
        commands.register("test.random", () => [Math.random(), Math.random(), Math.random()].join(","));
        commands.register("test.now", () => `${Date.now()}|${performance.now()}|${new Date().getTime()}`);
        commands.register("test.date", () => {
            class Stamp extends Date {}
            const stamp = new Stamp();
            const fixed = new Date(5);
            return [fixed.getTime(), new Date(2026, 11, 11).getFullYear(), Date.parse("1970-01-01T00:00:01Z"),
                    Date.UTC(1970, 0, 1, 0, 0, 2), new Date() instanceof Date, stamp instanceof Date,
                    stamp instanceof Stamp, stamp.getTime(), Date.prototype.constructor === Date,
                    typeof Date(), Date.length].join(",");
        });
        commands.register("test.range", () => {
            for (let i = 0; i < 1000; ++i) {
                const x = Math.random();
                if (!(x >= 0 && x < 1)) return "вне [0, 1): " + x;
            }
            return "ok";
        });
    )js"));
    const core::RandomState seed = core::Random(2026).state();
    f.engine.setRandomState(seed);
    const std::optional<std::string> first = f.run("test.random");
    REQUIRE(first);
    f.engine.setRandomState(seed);
    CHECK(f.run("test.random") == first); // то же состояние — те же числа
    CHECK(f.engine.randomState() != seed);
    CHECK(f.run("test.range") == "ok");

    f.engine.setClock(1765400000000, 120); // 120 шагов — 2 с
    CHECK(f.run("test.now") == "1765400002000|2000|1765400002000");
    f.engine.tick();
    CHECK(f.engine.clockSteps() == 121);
    CHECK(f.run("test.now") == "1765400002016|2016.6666666666667|1765400002016");
    CHECK(f.run("test.date") == "5,2026,1000,2000,true,true,true,1765400002016,true,string,7");
}
