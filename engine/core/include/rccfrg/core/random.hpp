#pragma once

#include <cstdint>
#include <random>

namespace rccfrg::core {

// Повторяемый генератор случайных чисел: одно и то же зерно даёт одну и ту же
// последовательность на всех платформах. Распределения стандартной библиотеки (uniform_int…)
// реализованы по-разному в libstdc++, libc++ и MSVC, поэтому числа здесь получаются прямо из
// mt19937 (его выход задан стандартом).
class Random {
public:
    explicit Random(std::uint32_t seed = 5489u) : m_engine(seed) {}

    // Целое от min до max включительно (min ≤ max), без перекоса.
    [[nodiscard]] int range(int min, int max);
    // true с вероятностью percent из 100 (≤ 0 — никогда, ≥ 100 — всегда).
    [[nodiscard]] bool chance(int percent);
    // Дробное от 0 (включительно) до 1 (не включая).
    [[nodiscard]] double unit();

private:
    std::mt19937 m_engine;
};

} // namespace rccfrg::core
