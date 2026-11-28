#include <rccfrg/gameplay/event_interpreter.hpp>

#include <doctest/doctest.h>

#include <span>
#include <string>
#include <string_view>

using namespace rccfrg;
using namespace rccfrg::gameplay;

namespace {

// Событие из JSON страниц: разбирается как часть карты версии 2.
data::MapEventDef eventFrom(std::string_view pages) {
    const std::string text = std::string(R"({ "format": "rccfrg.map", "version": 2, "id": "m", "width": 2,
        "height": 1, "tileset": "t", "layers": [ { "name": "g", "tiles": [0, 0] } ],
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
