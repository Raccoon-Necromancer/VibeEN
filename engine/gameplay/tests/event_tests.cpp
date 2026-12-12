#include <rccfrg/gameplay/event_interpreter.hpp>
#include <rccfrg/gameplay/events.hpp>

#include <SDL3/SDL.h>

#include <doctest/doctest.h>

#include <algorithm>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <vector>

using namespace rccfrg;
using namespace rccfrg::gameplay;

namespace {

// Событие из JSON страниц: разбирается как часть карты версии 3.
data::MapEventDef eventFrom(std::string_view pages) {
    const std::string text = std::string(R"({ "format": "rccfrg.map", "version": 3, "id": "m", "width": 2,
        "height": 1, "tilemaps": [], "layers": [ { "name": "g", "tiles": [-1, -1] } ],
        "events": [ { "id": 7, "x": 0, "y": 0, "pages": )") +
                             std::string(pages) + " } ] }";
    const auto map = data::parseMap({reinterpret_cast<const std::uint8_t*>(text.data()), text.size()}, "test");
    REQUIRE_MESSAGE(map.ok(), map.error);
    return map.value->events.at(0);
}

struct Fixture {
    GameState state;
    MessageModel messages;
    EventInterpreter interpreter{state, messages};

    void start(const data::MapEventDef& event, int page = 0) {
        interpreter.start(event.pages.at(static_cast<std::size_t>(page)).commands, "m", event.id);
    }

    // Текст открытого сообщения; пусто — сообщения нет.
    [[nodiscard]] std::string shown() const { return messages.isOpen() ? messages.request().text : std::string(); }
};

constexpr std::string_view kGardener = R"([ { "commands": [
  { "cmd": "text", "speaker": "Огородница", "text": "Поможешь?" },
  { "cmd": "choice", "options": ["Да", "Нет"], "cancel": 1,
    "branches": [ [ { "cmd": "set-var", "id": 1, "op": "=", "value": 1 },
                    { "cmd": "if", "cond": { "variable": { "id": 2, "op": ">=", "value": 5 } },
                      "then": [ { "cmd": "text", "text": "Ты опытный!" } ],
                      "else": [ { "cmd": "text", "text": "Спасибо!" } ] } ],
                  [ { "cmd": "set-var", "id": 1, "value": 2 }, { "cmd": "text", "text": "Жаль." } ] ] },
  { "cmd": "comment", "text": "после выбора" },
  { "cmd": "set-var", "id": 3, "op": "+=", "value": 1 },
  { "cmd": "text", "text": "Пока!" } ] } ])";

} // namespace

TEST_CASE("Сообщение и выбор показываются вместе, ответ ведёт в ветвь") {
    Fixture f;
    const data::MapEventDef event = eventFrom(kGardener);
    f.start(event);
    CHECK(f.interpreter.running());
    CHECK(f.interpreter.eventId() == 7);

    f.interpreter.update();
    REQUIRE(f.messages.isOpen());
    CHECK(f.messages.request().speaker == "Огородница");
    CHECK(f.messages.request().text == "Поможешь?");
    CHECK(f.messages.request().choices == std::vector<std::string>{"Да", "Нет"});
    CHECK(f.messages.request().cancelChoice == 1);

    // Пока игрок не ответил, событие стоит.
    for (int i = 0; i < 5; ++i) {
        f.interpreter.update();
    }
    CHECK(f.messages.isOpen());
    CHECK(f.state.variable(1) == 0);

    SUBCASE("«Да»: вложенный if внутри ветви выбора") {
        f.messages.answer(0);
        f.interpreter.update();
        CHECK(f.state.variable(1) == 1);
        CHECK(f.shown() == "Спасибо!");
    }
    SUBCASE("«Да» с опытом: ветвь then") {
        f.state.setVariable(2, 7);
        f.messages.answer(0);
        f.interpreter.update();
        CHECK(f.shown() == "Ты опытный!");
    }
    SUBCASE("отмена = второй вариант") {
        f.messages.answer(1);
        f.interpreter.update();
        CHECK(f.state.variable(1) == 2);
        CHECK(f.shown() == "Жаль.");
    }

    // После ветви выполнение возвращается в основной список.
    CHECK(f.state.variable(3) == 0);
    f.messages.answer(-1);
    f.interpreter.update();
    CHECK(f.shown() == "Пока!");
    CHECK(f.state.variable(3) == 1);
    f.messages.answer(-1);
    f.interpreter.update();
    CHECK_FALSE(f.messages.isOpen());
    CHECK_FALSE(f.interpreter.running());
}

TEST_CASE("Выбор без сообщения перед ним") {
    Fixture f;
    const data::MapEventDef event = eventFrom(R"([ { "commands": [
      { "cmd": "choice", "options": ["А", "Б", "В"],
        "branches": [ [], [ { "cmd": "set-switch", "id": 4 } ], [] ] } ] } ])");
    f.start(event);
    f.interpreter.update();
    REQUIRE(f.messages.isOpen());
    CHECK(f.messages.request().text.empty());
    CHECK(f.messages.request().choices.size() == 3);
    CHECK(f.messages.request().cancelChoice == -1);
    f.messages.answer(1);
    f.interpreter.update();
    CHECK(f.state.switchValue(4));
    CHECK_FALSE(f.interpreter.running());
}

TEST_CASE("wait: событие ждёт заданное число шагов") {
    Fixture f;
    const data::MapEventDef event = eventFrom(R"([ { "commands": [
      { "cmd": "set-var", "id": 1, "value": 1 }, { "cmd": "wait", "frames": 3 },
      { "cmd": "set-var", "id": 1, "value": 2 } ] } ])");
    f.start(event);
    f.interpreter.update(); // шаг 0: set-var и начало ожидания
    CHECK(f.state.variable(1) == 1);
    f.interpreter.update(); // 1
    f.interpreter.update(); // 2
    CHECK(f.state.variable(1) == 1);
    CHECK(f.interpreter.running());
    f.interpreter.update(); // 3: ожидание закончилось
    CHECK(f.state.variable(1) == 2);
    CHECK_FALSE(f.interpreter.running());
}

TEST_CASE("rumble (M16e): вибрация — событие шины, событие не ждёт") {
    Fixture f;
    std::vector<RumbleRequested> requests;
    const core::Subscription subscription =
        core::events().subscribe<RumbleRequested>([&](const RumbleRequested& r) { requests.push_back(r); });
    const data::MapEventDef event = eventFrom(R"([ { "commands": [
      { "cmd": "rumble", "power": 80, "frames": 30 }, { "cmd": "set-var", "id": 1, "value": 1 } ] } ])");
    f.start(event);
    f.interpreter.update();
    REQUIRE(requests.size() == 1);
    CHECK(requests[0].power == 80);
    CHECK(requests[0].frames == 30);
    CHECK(f.state.variable(1) == 1);
    CHECK_FALSE(f.interpreter.running());
}

TEST_CASE("Переменные: операции и переключатели") {
    Fixture f;
    const data::MapEventDef event = eventFrom(R"([ { "commands": [
      { "cmd": "set-var", "id": 5, "value": 10 }, { "cmd": "set-var", "id": 5, "op": "*=", "value": 3 },
      { "cmd": "set-var", "id": 5, "op": "-=", "value": 4 }, { "cmd": "set-var", "id": 5, "op": "%=", "value": 7 },
      { "cmd": "set-switch", "id": 2 }, { "cmd": "set-switch", "id": 2, "value": false },
      { "cmd": "set-switch", "id": 9 },
      { "cmd": "if", "cond": { "switch": 9, "variable": { "id": 5, "op": "==", "value": 5 } },
        "then": [ { "cmd": "self-switch", "id": "B" } ] } ] } ])");
    f.start(event);
    f.interpreter.update();
    CHECK(f.state.variable(5) == 5); // ((10 × 3) − 4) mod 7
    CHECK_FALSE(f.state.switchValue(2));
    CHECK(f.state.switchValue(9));
    CHECK(f.state.selfSwitch("m", 7, 'B'));
    CHECK_FALSE(f.state.selfSwitch("other", 7, 'B'));
    CHECK_FALSE(f.interpreter.running());
}

TEST_CASE("Активная страница — последняя с выполненными условиями") {
    GameState state;
    const data::MapEventDef event = eventFrom(R"([
      { "commands": [] },
      { "conditions": { "variable": { "id": 1, "op": "==", "value": 2 } } },
      { "conditions": { "variable": { "id": 1, "op": "==", "value": 1 } } },
      { "conditions": { "selfSwitch": "A", "switch": 3 } } ])");
    CHECK(activePage(event, state, "m") == 0);
    state.setVariable(1, 1);
    CHECK(activePage(event, state, "m") == 2);
    state.setVariable(1, 2);
    CHECK(activePage(event, state, "m") == 1);
    state.setSelfSwitch("m", 7, 'A', true);
    CHECK(activePage(event, state, "m") == 1); // нужен ещё переключатель 3
    state.setSwitch(3, true);
    CHECK(activePage(event, state, "m") == 3);
    CHECK(activePage(event, state, "другая") == 1); // локальный переключатель — свой у каждой карты

    const data::MapEventDef hidden = eventFrom(R"([ { "conditions": { "switch": 1 } } ])");
    CHECK(activePage(hidden, state, "m") == -1);
}

TEST_CASE("Ревизия состояния меняется только при изменении значения") {
    GameState state;
    const auto start = state.revision();
    state.setSwitch(1, false);
    state.setVariable(1, 0);
    state.setSelfSwitch("m", 1, 'A', false);
    CHECK(state.revision() == start);
    state.setSwitch(1, true);
    state.setVariable(1, 5);
    state.setSelfSwitch("m", 1, 'A', true);
    CHECK(state.revision() == start + 3);
    state.setSwitch(1, true);
    CHECK(state.revision() == start + 3);
}

TEST_CASE("Модель сообщений: ответ читается один раз") {
    MessageModel model;
    CHECK_FALSE(model.isOpen());
    model.answer(0); // без запроса ответ игнорируется
    CHECK_FALSE(model.takeAnswer().has_value());
    model.open({"", "Привет", {}, -1});
    const auto serial = model.serial();
    CHECK(model.isOpen());
    CHECK_FALSE(model.takeAnswer().has_value());
    model.answer(-1);
    CHECK_FALSE(model.isOpen());
    CHECK(model.takeAnswer() == -1);
    CHECK_FALSE(model.takeAnswer().has_value());
    model.open({"", "Ещё", {}, -1});
    CHECK(model.serial() == serial + 1);
}

namespace {

// Заглушка карты: запоминает, что просили события.
struct FakeHost final : EventHost {
    std::vector<std::string> log;
    int routeSteps = 0; // сколько ещё шагов «идёт» маршрут
    std::map<int, data::CommonEventDef> common;

    void transfer(const data::TransferCommand& command) override {
        log.push_back("transfer " + command.map + " " + std::to_string(command.x) + "," + std::to_string(command.y));
    }
    bool startRoute(int target, int eventId, const data::MoveRoute& route) override {
        if (target == 99) {
            return false;
        }
        log.push_back("route " + std::to_string(target) + " from " + std::to_string(eventId) + " steps " +
                      std::to_string(route.steps.size()));
        routeSteps = 3;
        return true;
    }
    bool routeRunning(int, int) const override { return routeSteps > 0; }
    const data::CommonEventDef* commonEvent(int id) const override {
        const auto it = common.find(id);
        return it == common.end() ? nullptr : &it->second;
    }
    void playMusic(const data::PlayMusicCommand& command) override { log.push_back("music " + command.file); }
    void playSound(const data::PlaySoundCommand& command, int) override { log.push_back("sound " + command.file); }
    std::optional<std::string> pluginCommand(const data::PluginCommand& command, int eventId) override {
        log.push_back("plugin " + command.id + " " + command.argsJson + " from " + std::to_string(eventId));
        if (command.id == "say") {
            return std::string("Привет от плагина");
        }
        return std::nullopt;
    }
    void script(const data::ScriptCommand& command, int) override { log.push_back("script " + command.code); }
    // Команды звука M15a: джингл «звучит» jingleSteps шагов.
    bool audioCommand(const data::EventCommand& command) override {
        log.push_back("audio " + std::string(data::commandName(command)));
        if (std::holds_alternative<data::PlayJingleCommand>(command.body)) {
            jingleSteps = 3;
        }
        return true;
    }
    bool jinglePlaying() const override { return jingleSteps > 0; }
    int jingleSteps = 0;
};

struct HostFixture {
    GameState state;
    MessageModel messages;
    FakeHost host;
    EventInterpreter interpreter{state, messages, &host};
};

} // namespace

TEST_CASE("Цикл и break: повторяет тело, пока условие не выполнено") {
    HostFixture f;
    const data::MapEventDef event = eventFrom(R"([ { "commands": [
      { "cmd": "loop", "commands": [
          { "cmd": "set-var", "id": 1, "op": "+=", "value": 1 },
          { "cmd": "if", "cond": { "variable": { "id": 1, "op": ">=", "value": 5 } },
            "then": [ { "cmd": "break" } ] } ] },
      { "cmd": "set-var", "id": 2, "value": 1 } ] } ])");
    f.interpreter.start(event.pages[0].commands, "m", event.id);
    f.interpreter.update();
    CHECK(f.state.variable(1) == 5);
    CHECK(f.state.variable(2) == 1);
    CHECK_FALSE(f.interpreter.running());
}

TEST_CASE("Команды звука M15a: идут хосту, «Джингл» с «ждать конца» ждёт") {
    HostFixture f;
    const data::MapEventDef event = eventFrom(R"([ { "commands": [
      { "cmd": "play-ambience", "track": 2, "file": "a.ogg" },
      { "cmd": "play-jingle", "file": "j.ogg" },
      { "cmd": "play-jingle", "file": "j.ogg", "wait": true },
      { "cmd": "set-var", "id": 1, "value": 7 },
      { "cmd": "stop-ambience" },
      { "cmd": "fade-music" },
      { "cmd": "save-music" },
      { "cmd": "restore-music" },
      { "cmd": "stop-sounds" } ] } ])");
    f.interpreter.start(event.pages[0].commands, "m", event.id);
    f.interpreter.update();
    CHECK(f.state.variable(1) == 0); // ждёт джингл
    CHECK(f.host.log == std::vector<std::string>{"audio play-ambience", "audio play-jingle", "audio play-jingle"});
    for (int i = 0; i < 3; ++i) {
        f.interpreter.update();
        --f.host.jingleSteps;
    }
    f.interpreter.update();
    CHECK(f.state.variable(1) == 7);
    CHECK_FALSE(f.interpreter.running());
    CHECK(f.host.log.size() == 8);
    CHECK(f.host.log.back() == "audio stop-sounds");
}

TEST_CASE("Бесконечный цикл не вешает шаг") {
    HostFixture f;
    const data::MapEventDef event = eventFrom(R"([ { "commands": [
      { "cmd": "loop", "commands": [ { "cmd": "set-var", "id": 1, "op": "+=", "value": 1 } ] } ] } ])");
    f.interpreter.start(event.pages[0].commands, "m", event.id);
    f.interpreter.update();
    CHECK(f.state.variable(1) > 0);
    CHECK(f.state.variable(1) <= EventInterpreter::kMaxCommandsPerStep);
    CHECK(f.interpreter.running());
}

TEST_CASE("Маршрут с ожиданием, звук, музыка, общее событие, перенос") {
    HostFixture f;
    data::CommonEventDef common;
    common.id = 2;
    common.commands = eventFrom(R"([ { "commands": [ { "cmd": "set-switch", "id": 5 } ] } ])").pages[0].commands;
    f.host.common[2] = common;

    const data::MapEventDef event = eventFrom(R"([ { "commands": [
      { "cmd": "play-music", "file": "m.ogg" },
      { "cmd": "move-route", "target": "player", "route": [ { "move": "up" }, { "move": "up" } ] },
      { "cmd": "play-sound", "file": "s.ogg" },
      { "cmd": "move-route", "target": 99, "route": [ { "move": "up" } ] },
      { "cmd": "call-common", "id": 2 },
      { "cmd": "call-common", "id": 3 },
      { "cmd": "transfer", "map": "house", "x": 4, "y": 6 },
      { "cmd": "set-var", "id": 1, "value": 1 } ] } ])");
    f.interpreter.start(event.pages[0].commands, "m", event.id);
    f.interpreter.update();
    CHECK(f.host.log == std::vector<std::string>{"music m.ogg", "route -1 from 7 steps 2"});

    // Пока маршрут идёт, событие ждёт.
    f.interpreter.update();
    CHECK(f.host.log.size() == 2);
    f.host.routeSteps = 0;
    f.interpreter.update();
    CHECK(f.host.log ==
          std::vector<std::string>{"music m.ogg", "route -1 from 7 steps 2", "sound s.ogg", "transfer house 4,6"});
    CHECK(f.state.switchValue(5)); // общее событие выполнено
    CHECK(f.state.variable(1) == 0); // после переноса событие закончилось
    CHECK_FALSE(f.interpreter.running());
}

TEST_CASE("Сообщение ждёт, пока окно занято другим событием") {
    HostFixture f;
    f.messages.open({"", "чужое", {}, -1});
    const data::MapEventDef event = eventFrom(R"([ { "commands": [
      { "cmd": "set-var", "id": 1, "value": 1 }, { "cmd": "text", "text": "моё" } ] } ])");
    f.interpreter.start(event.pages[0].commands, "m", event.id);
    f.interpreter.update();
    CHECK(f.state.variable(1) == 1);
    CHECK(f.messages.request().text == "чужое");
    f.messages.answer(-1);
    (void)f.messages.takeAnswer(); // ответ забрал владелец чужого сообщения
    f.interpreter.update();
    CHECK(f.messages.request().text == "моё");
}

TEST_CASE("Команды плагина и script идут через хост, строка плагина — сообщение") {
    HostFixture f;
    const data::MapEventDef event = eventFrom(R"json([ { "commands": [
      { "cmd": "plugin", "id": "quiet", "args": { "n": 3 } },
      { "cmd": "script", "code": "1 + 1" },
      { "cmd": "plugin", "id": "say", "speaker": "Путница" },
      { "cmd": "set-var", "id": 1, "value": 1 } ] } ])json");
    f.interpreter.start(event.pages[0].commands, "m", event.id);
    f.interpreter.update();
    CHECK(f.host.log ==
          std::vector<std::string>{"plugin quiet {\"n\":3} from 7", "script 1 + 1", "plugin say null from 7"});
    REQUIRE(f.messages.isOpen());
    CHECK(f.messages.request().text == "Привет от плагина");
    CHECK(f.messages.request().speaker == "Путница");
    CHECK(f.state.variable(1) == 0); // ждёт, пока сообщение прочитают
    f.messages.answer(-1);
    f.interpreter.update();
    CHECK(f.state.variable(1) == 1);
}

TEST_CASE("Номера сообщений не повторяются между моделями (карта, бой, новая карта)") {
    // Окно сообщений одно на всю игру и узнаёт новое сообщение по номеру: у модели новой карты
    // первый номер не должен совпасть с последним номером модели боя.
    MessageModel battle;
    battle.open({"Ворона", "Кар!", {}, -1});
    const std::uint64_t battleSerial = battle.serial();
    MessageModel freshMap;
    freshMap.open({"Путница", "Привет", {}, -1});
    CHECK(freshMap.serial() != battleSerial);
    battle.open({"Ворона", "Ещё кар!", {}, -1});
    CHECK(battle.serial() != freshMap.serial());
    CHECK(battle.serial() > battleSerial);
}

TEST_CASE("Профайлер: время события — в таблице медленного с картой, ID и страницей") {
    core::Profiler& profiler = core::profiler();
    profiler.setEnabled(true);
    const auto origin = core::Profiler::Clock::now();
    profiler.frameBoundary(origin);
    Fixture f;
    const data::MapEventDef event = eventFrom(R"([ { "commands": [
      { "cmd": "loop", "commands": [ { "cmd": "set-var", "id": 1, "op": "+=", "value": 1 },
        { "cmd": "if", "cond": { "variable": { "id": 1, "op": ">=", "value": 500 } }, "then": [ { "cmd": "break" } ] } ] }
    ] } ])");
    f.start(event);
    f.interpreter.setProfileSource({core::ProfileSource::Kind::MapEvent, "m", 7, 0, {}, {}});
    f.interpreter.update();
    CHECK(f.state.variable(1) == 500);
    profiler.frameBoundary(origin + std::chrono::seconds(2));
    const auto summary = profiler.takeSummary();
    profiler.setEnabled(false);
    REQUIRE(summary.has_value());
    REQUIRE(summary->slow.size() == 1);
    const core::ProfileSlow& slow = summary->slow.front();
    CHECK(slow.source.map == "m");
    CHECK(slow.source.id == 7);
    CHECK(slow.source.page == 0);
    CHECK(slow.calls == 1);
    CHECK(slow.totalMs > 0.0);
    CHECK(summary->phaseMs[static_cast<std::size_t>(core::ProfilePhase::Events)] > 0.0);
}

namespace {

// Заглушка карты для выключенных возможностей (M14b): считает, что дошло до карты.
struct FeatureHost final : EventHost {
    int screenCommands = 0;
    int battles = 0;
    int plugins = 0;

    void transfer(const data::TransferCommand&) override {}
    bool startRoute(int, int, const data::MoveRoute&) override { return false; }
    bool routeRunning(int, int) const override { return false; }
    const data::CommonEventDef* commonEvent(int) const override { return nullptr; }
    void playMusic(const data::PlayMusicCommand&) override {}
    void playSound(const data::PlaySoundCommand&, int) override {}
    std::optional<std::string> pluginCommand(const data::PluginCommand&, int) override {
        ++plugins;
        return std::nullopt;
    }
    void script(const data::ScriptCommand&, int) override {}
    bool screenCommand(const data::EventCommand&) override {
        ++screenCommands;
        return true;
    }
    bool openBattle(const data::BattleCommand&) override {
        ++battles;
        return false;
    }
};

// Предупреждения лога, пока объект жив (вывод SDL перехватывается и передаётся дальше).
class WarningCapture {
public:
    WarningCapture() {
        SDL_GetLogOutputFunction(&m_previous, &m_previousData);
        SDL_SetLogOutputFunction(output, this);
    }
    ~WarningCapture() { SDL_SetLogOutputFunction(m_previous, m_previousData); }
    WarningCapture(const WarningCapture&) = delete;
    WarningCapture& operator=(const WarningCapture&) = delete;

    [[nodiscard]] std::size_t count(std::string_view text) const {
        return static_cast<std::size_t>(std::count_if(m_lines.begin(), m_lines.end(), [&](const std::string& line) {
            return line.find(text) != std::string::npos;
        }));
    }

private:
    static void SDLCALL output(void* userdata, int category, SDL_LogPriority priority, const char* message) {
        auto* self = static_cast<WarningCapture*>(userdata);
        if (priority == SDL_LOG_PRIORITY_WARN) {
            self->m_lines.emplace_back(message);
        }
        if (self->m_previous != nullptr) {
            self->m_previous(self->m_previousData, category, priority, message);
        }
    }

    SDL_LogOutputFunction m_previous = nullptr;
    void* m_previousData = nullptr;
    std::vector<std::string> m_lines;
};

} // namespace

TEST_CASE("Выключенные возможности: команды пропускаются с одним предупреждением, бой — по ветви «Победа»") {
    data::Features features;
    features.screenEffects = false;
    features.battle = false;
    features.dayTime = false;
    features.plugins = false;
    GameState state;
    MessageModel messages;
    FeatureHost host;
    const data::MapEventDef event = eventFrom(R"([ { "commands": [
      { "cmd": "screen-effect", "effect": "blur", "strength": 4, "frames": 60, "wait": true },
      { "cmd": "time", "mode": "set", "hour": 7, "minute": 30 },
      { "cmd": "plugin", "id": "chatter.phrase" },
      { "cmd": "battle", "troop": 1, "canLose": true,
        "win": [ { "cmd": "set-var", "id": 1, "value": 1 } ], "lose": [ { "cmd": "set-var", "id": 1, "value": 2 } ] },
      { "cmd": "weather", "kind": "rain", "power": 5 },
      { "cmd": "set-var", "id": 2, "value": 1 } ] } ])");
    const WarningCapture log;
    const int hour = state.clock().hour();
    for (int run = 0; run < 2; ++run) {
        EventInterpreter interpreter{state, messages, &host, nullptr, &features};
        interpreter.start(event.pages[0].commands, "m", event.id);
        interpreter.update(); // пропущенный эффект экрана не ждёт: всё — за один шаг
        CHECK_FALSE(interpreter.running());
    }
    CHECK(state.variable(1) == 1); // ветвь «Победа»
    CHECK(state.variable(2) == 1);
    CHECK(state.clock().hour() == hour); // часы не тронуты
    CHECK(host.battles == 0);
    CHECK(host.plugins == 0);
    CHECK(host.screenCommands == 2); // погода включена — дошла до карты
    // Одно предупреждение на команду за запуск игры, хотя событие шло дважды.
    CHECK(log.count("«screen-effect» пропущена") == 1);
    CHECK(log.count("«battle» пропущена") == 1);
    CHECK(log.count("«time» пропущена") == 1);
    CHECK(log.count("«plugin» пропущена") == 1);
    CHECK(log.count("«weather» пропущена") == 0);

    // Всё включено — бой идёт к карте (здесь экранов нет: пропущен без ветвей).
    EventInterpreter all{state, messages, &host, nullptr, nullptr};
    state.setVariable(1, 0);
    all.start(event.pages[0].commands, "m", event.id);
    for (int step = 0; step < 100 && all.running(); ++step) {
        all.update(); // эффект экрана с ожиданием — 60 шагов
    }
    CHECK(host.battles == 1);
    CHECK(state.variable(1) == 0);
}
