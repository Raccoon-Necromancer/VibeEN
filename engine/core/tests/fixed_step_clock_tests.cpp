#include <rccfrg/core/fixed_step_clock.hpp>

#include <doctest/doctest.h>

using namespace std::chrono_literals;
using rccfrg::core::FixedStepClock;
using rccfrg::core::FixedStepConfig;

namespace {

std::chrono::nanoseconds frameAtHz(int hz) {
    return std::chrono::nanoseconds{1'000'000'000LL / hz};
}

} // namespace

TEST_CASE("при кадрах ровно по шагу выполняется ровно один шаг за кадр") {
    FixedStepClock clock;
    const auto step = clock.config().step;

    for (int frame = 0; frame < 600; ++frame) {
        const auto tick = clock.advance(step);
        REQUIRE(tick.steps == 1);
        CHECK(tick.alpha == doctest::Approx(0.0));
        CHECK_FALSE(tick.droppedTime);
    }
    CHECK(clock.totalSteps() == 600);
}

TEST_CASE("экран 144 Гц: за секунду около 60 шагов, не больше одного шага за кадр") {
    FixedStepClock clock;

    for (int frame = 0; frame < 144; ++frame) {
        const auto tick = clock.advance(frameAtHz(144));
        CHECK(tick.steps <= 1);
        CHECK(tick.alpha >= 0.0);
        CHECK(tick.alpha < 1.0);
    }
    CHECK(clock.totalSteps() >= 59);
    CHECK(clock.totalSteps() <= 60);
}

TEST_CASE("экран 30 Гц: два шага за кадр") {
    FixedStepClock clock;
    const auto tick = clock.advance(clock.config().step * 2);
    CHECK(tick.steps == 2);
    CHECK(tick.alpha == doctest::Approx(0.0));
}

TEST_CASE("дробная часть шага переходит в alpha и не теряется") {
    // Шаг 10 мс делится пополам без остатка (шаг по умолчанию 16 666 667 нс — нет).
    FixedStepClock clock{FixedStepConfig{.step = 10ms, .maxStepsPerFrame = 5, .maxFrameTime = 250ms}};

    auto tick = clock.advance(15ms);
    CHECK(tick.steps == 1);
    CHECK(tick.alpha == doctest::Approx(0.5));

    tick = clock.advance(5ms);
    CHECK(tick.steps == 1);
    CHECK(tick.alpha == doctest::Approx(0.0));
}

TEST_CASE("лаг: число шагов за кадр ограничено, лишнее время отбрасывается") {
    FixedStepClock clock{FixedStepConfig{.step = 10ms, .maxStepsPerFrame = 5, .maxFrameTime = 250ms}};

    const auto tick = clock.advance(100ms + 3ms);
    CHECK(tick.steps == 5);
    CHECK(tick.droppedTime);
    // Целые шаги отброшены, дробная часть (3 мс из 10) сохранена.
    CHECK(tick.alpha == doctest::Approx(0.3));

    // Следующий нормальный кадр снова работает как обычно.
    const auto next = clock.advance(7ms);
    CHECK(next.steps == 1);
    CHECK_FALSE(next.droppedTime);
}

TEST_CASE("очень длинный кадр (сворачивание, отладчик) обрезается") {
    FixedStepClock clock;
    const auto tick = clock.advance(10s);
    CHECK(tick.steps == clock.config().maxStepsPerFrame);
    CHECK(tick.droppedTime);
    CHECK(tick.alpha < 1.0);
}

TEST_CASE("отрицательное время считается нулём") {
    FixedStepClock clock;
    const auto tick = clock.advance(-5ms);
    CHECK(tick.steps == 0);
    CHECK(tick.alpha == doctest::Approx(0.0));
    CHECK(clock.totalSteps() == 0);
}

TEST_CASE("сброс накопленного времени") {
    FixedStepClock clock;
    const auto step = clock.config().step;

    clock.advance(step / 2);
    clock.resetAccumulator();
    const auto tick = clock.advance(step / 2);
    CHECK(tick.steps == 0);
    CHECK(tick.alpha == doctest::Approx(0.5).epsilon(1e-6));
}
