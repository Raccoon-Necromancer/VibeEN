#include <rccfrg/core/fixed_step_clock.hpp>

#include <cassert>

namespace rccfrg::core {

FixedStepClock::FixedStepClock(FixedStepConfig config) : m_config(config) {
    assert(m_config.step.count() > 0 && "длительность шага должна быть положительной");
    assert(m_config.maxStepsPerFrame > 0 && "должен быть разрешён хотя бы один шаг за кадр");
    assert(m_config.maxFrameTime >= m_config.step && "предел кадра не может быть меньше шага");
}

FrameTick FixedStepClock::advance(std::chrono::nanoseconds realDelta) {
    FrameTick tick;

    if (realDelta.count() < 0) {
        realDelta = std::chrono::nanoseconds{0};
    }
    if (realDelta > m_config.maxFrameTime) {
        realDelta = m_config.maxFrameTime;
        tick.droppedTime = true;
    }

    m_accumulator += realDelta;

    while (m_accumulator >= m_config.step && tick.steps < m_config.maxStepsPerFrame) {
        m_accumulator -= m_config.step;
        ++tick.steps;
    }

    // Логика не успевает: отбрасываем целые шаги, сохраняя дробную часть,
    // чтобы интерполяция оставалась плавной.
    if (m_accumulator >= m_config.step) {
        m_accumulator %= m_config.step;
        tick.droppedTime = true;
    }

    tick.alpha = static_cast<double>(m_accumulator.count()) / static_cast<double>(m_config.step.count());
    m_totalSteps += static_cast<std::uint64_t>(tick.steps);
    return tick;
}

void FixedStepClock::resetAccumulator() noexcept {
    m_accumulator = std::chrono::nanoseconds{0};
}

} // namespace rccfrg::core
