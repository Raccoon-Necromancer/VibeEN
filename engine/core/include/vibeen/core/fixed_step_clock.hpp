#pragma once

#include <chrono>
#include <cstdint>

namespace vibeen::core {

// Настройки часов игрового цикла.
struct FixedStepConfig {
    // Длительность одного логического шага. Логика движка работает на 60 Гц.
    std::chrono::nanoseconds step{16'666'667};

    // Сколько логических шагов можно выполнить за один кадр, чтобы догнать реальное время.
    // Если логика не успевает, лишнее время отбрасывается, и игра замедляется,
    // вместо того чтобы уйти в «спираль смерти».
    int maxStepsPerFrame = 5;

    // Кадры длиннее этого значения (остановка в отладчике, сворачивание окна,
    // пауза приложения на Android) обрезаются до него.
    std::chrono::nanoseconds maxFrameTime{std::chrono::milliseconds{250}};
};

// Результат одного кадра.
struct FrameTick {
    // Сколько логических шагов выполнить в этом кадре (0..maxStepsPerFrame).
    int steps = 0;

    // Доля следующего шага, уже накопленная в этом кадре, в диапазоне [0, 1).
    // Нужна для интерполяции положения объектов между двумя последними шагами при отрисовке.
    double alpha = 0.0;

    // Часть реального времени отброшена: кадр был слишком длинным или логика не успевала.
    bool droppedTime = false;
};

// Часы с фиксированным шагом. Каждый кадр получают реальное прошедшее время и говорят,
// сколько логических шагов выполнить. Время копится в целых наносекундах, поэтому
// ошибки округления не накапливаются: при кадрах ровно по шагу выполняется ровно
// один шаг за кадр.
class FixedStepClock {
public:
    explicit FixedStepClock(FixedStepConfig config = {});

    // Учесть реальное время, прошедшее с прошлого кадра. Отрицательное время считается нулём.
    FrameTick advance(std::chrono::nanoseconds realDelta);

    // Сбросить накопленное время (например, после загрузки уровня), счётчик шагов сохраняется.
    void resetAccumulator() noexcept;

    // Сколько логических шагов выполнено с момента создания.
    [[nodiscard]] std::uint64_t totalSteps() const noexcept { return m_totalSteps; }

    [[nodiscard]] const FixedStepConfig& config() const noexcept { return m_config; }

private:
    FixedStepConfig m_config;
    std::chrono::nanoseconds m_accumulator{0};
    std::uint64_t m_totalSteps = 0;
};

} // namespace vibeen::core
