#include <rccfrg/gameplay/day_time.hpp>

#include <rccfrg/core/event_bus.hpp>
#include <rccfrg/gameplay/events.hpp>

#include <algorithm>
#include <cstdio>

namespace rccfrg::gameplay {

namespace {

// Единиц хода за шаг логики при скорости 100 %.
constexpr int kUnitsPerStep = 100;

// Часы перешли с before на after: переменная часа и события шины.
void announce(GameState& state, const data::DayTimeDef& time, const GameClock& before) {
    const GameClock& after = state.clock();
    if (after.day != before.day && state.publishesEvents()) {
        core::events().enqueue(DayChanged{after.day});
    }
    if (after.hour() != before.hour() || after.day != before.day) {
        syncHourVariable(state, time);
        if (state.publishesEvents()) {
            core::events().enqueue(HourChanged{after.hour(), after.day});
        }
    }
}

} // namespace

int clockUnitsPerMinute(const data::DayTimeDef& time) noexcept {
    return std::clamp(time.dayLength, 1, data::kMaxDayLength) * 3600 * kUnitsPerStep / data::kMinutesPerDay;
}

GameClock startClock(const data::DayTimeDef& time) noexcept {
    GameClock clock;
    clock.minute = std::clamp(time.startHour, 0, 23) * 60 + std::clamp(time.startMinute, 0, 59);
    return clock;
}

void tickClock(GameState& state, const data::DayTimeDef& time) {
    const GameClock before = state.clock();
    if (!before.running || before.speed <= 0) {
        return;
    }
    GameClock clock = before;
    const int perMinute = clockUnitsPerMinute(time);
    // Быстрые часы за шаг проходят и несколько минут.
    const long long units =
        static_cast<long long>(clock.units) + static_cast<long long>(clock.speed) * kUnitsPerStep / 100;
    const long long minutes = units / perMinute;
    clock.units = static_cast<int>(units % perMinute);
    if (minutes > 0) {
        const long long total = static_cast<long long>(clock.minute) + minutes;
        clock.day += static_cast<int>(total / data::kMinutesPerDay);
        clock.minute = static_cast<int>(total % data::kMinutesPerDay);
    }
    state.setClock(clock);
    if (minutes > 0) {
        announce(state, time, before);
    }
}

void setClockTime(GameState& state, const data::DayTimeDef& time, int hour, int minute) {
    const GameClock before = state.clock();
    GameClock clock = before;
    const int target = std::clamp(hour, 0, 23) * 60 + std::clamp(minute, 0, 59);
    if (target < clock.minute) {
        ++clock.day;
    }
    clock.minute = target;
    clock.units = 0;
    state.setClock(clock);
    announce(state, time, before);
}

void applyTimeCommand(GameState& state, const data::DayTimeDef& time, const data::TimeCommand& command) {
    GameClock clock = state.clock();
    switch (command.mode) {
    case data::TimeMode::Set:
        setClockTime(state, time, command.hour, command.minute);
        return;
    case data::TimeMode::Run:
        clock.running = true;
        break;
    case data::TimeMode::Stop:
        clock.running = false;
        break;
    case data::TimeMode::Speed:
        clock.speed = std::clamp(command.speed, 0, data::kMaxClockSpeed);
        break;
    }
    state.setClock(clock);
}

void syncHourVariable(GameState& state, const data::DayTimeDef& time) {
    if (time.hourVariable > 0 && state.variable(time.hourVariable) != state.clock().hour()) {
        state.setVariable(time.hourVariable, state.clock().hour());
    }
}

double clockHour(const GameClock& clock, const data::DayTimeDef& time) noexcept {
    const double fraction = static_cast<double>(clock.units) / static_cast<double>(clockUnitsPerMinute(time));
    return (static_cast<double>(clock.minute) + fraction) / 60.0;
}

std::string formatClock(const GameClock& clock) {
    char text[16];
    std::snprintf(text, sizeof(text), "%d:%02d", clock.hour(), clock.minute % 60);
    return text;
}

} // namespace rccfrg::gameplay
