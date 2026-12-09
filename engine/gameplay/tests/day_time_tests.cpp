#include <rccfrg/gameplay/day_time.hpp>

#include <rccfrg/core/event_bus.hpp>
#include <rccfrg/gameplay/events.hpp>

#include <doctest/doctest.h>

#include <vector>

using namespace rccfrg;
using namespace rccfrg::gameplay;

namespace {

data::DayTimeDef day(int length, int variable = 0) {
    data::DayTimeDef time;
    time.dayLength = length;
    time.hourVariable = variable;
    return time;
}

} // namespace

TEST_CASE("Часы игры: игровая минута — dayLength × 250 единиц, при 24 минутах суток — секунда (M13d)") {
    CHECK(clockUnitsPerMinute(day(24)) == 6000);
    CHECK(clockUnitsPerMinute(day(1)) == 250);
    const GameClock start = startClock([] {
        data::DayTimeDef time;
        time.startHour = 18;
        time.startMinute = 30;
        return time;
    }());
    CHECK(start.day == 1);
    CHECK(start.minute == 18 * 60 + 30);
    CHECK(start.running);
    CHECK(formatClock(start) == "18:30");

    GameState state;
    const data::DayTimeDef time = day(24);
    GameClock clock;
    clock.minute = 9 * 60;
    state.setClock(clock);
    for (int i = 0; i < 59; ++i) {
        tickClock(state, time);
    }
    CHECK(state.clock().minute == 9 * 60);
    CHECK(clockHour(state.clock(), time) == doctest::Approx(9.0 + 59.0 / 60.0 / 60.0));
    tickClock(state, time);
    CHECK(state.clock().minute == 9 * 60 + 1);
    CHECK(state.clock().units == 0);
}

TEST_CASE("Часы игры: час в переменную, события шины, полночь — новый день, пауза и скорость (M13d)") {
    registerEvents();
    std::vector<HourChanged> hours;
    std::vector<int> days;
    const core::Subscription onHour =
        core::events().subscribe<HourChanged>([&](const HourChanged& event) { hours.push_back(event); });
    const core::Subscription onDay =
        core::events().subscribe<DayChanged>([&](const DayChanged& event) { days.push_back(event.day); });

    GameState state;
    state.setPublishEvents(true);
    const data::DayTimeDef time = day(1, 9); // сутки за минуту: игровая минута — 2,5 шага
    GameClock clock;
    clock.minute = 23 * 60 + 59;
    state.setClock(clock);
    syncHourVariable(state, time);
    CHECK(state.variable(9) == 23);
    tickClock(state, time);
    tickClock(state, time);
    CHECK(state.clock().minute == 23 * 60 + 59);
    tickClock(state, time); // 300 единиц ≥ 250 — минута прошла
    CHECK(state.clock().day == 2);
    CHECK(state.clock().minute == 0);
    CHECK(state.variable(9) == 0);
    core::events().dispatchQueued();
    REQUIRE(hours.size() == 1);
    CHECK(hours[0].hour == 0);
    CHECK(hours[0].day == 2);
    CHECK(days == std::vector<int>{2});

    // Остановлены — стоят; скорость 0 — тоже.
    data::TimeCommand stop;
    stop.mode = data::TimeMode::Stop;
    applyTimeCommand(state, time, stop);
    const GameClock stopped = state.clock();
    for (int i = 0; i < 100; ++i) {
        tickClock(state, time);
    }
    CHECK(state.clock() == stopped);
    data::TimeCommand run;
    run.mode = data::TimeMode::Run;
    applyTimeCommand(state, time, run);
    data::TimeCommand fast;
    fast.mode = data::TimeMode::Speed;
    fast.speed = 1000; // вдесятеро: 4 минуты за шаг
    applyTimeCommand(state, time, fast);
    tickClock(state, time);
    CHECK(state.clock().minute == 4);

    // «Поставить» раньше нынешнего — уже следующий день.
    data::TimeCommand evening;
    evening.hour = 21;
    evening.minute = 15;
    applyTimeCommand(state, time, evening);
    CHECK(state.clock().day == 2);
    CHECK(state.clock().minute == 21 * 60 + 15);
    CHECK(state.variable(9) == 21);
    data::TimeCommand morning;
    morning.hour = 7;
    applyTimeCommand(state, time, morning);
    CHECK(state.clock().day == 3);
    CHECK(state.clock().minute == 7 * 60);
    CHECK(state.variable(9) == 7);
    core::events().dispatchQueued();
    CHECK(days == std::vector<int>{2, 3});
    CHECK(hours.back().hour == 7);
}
