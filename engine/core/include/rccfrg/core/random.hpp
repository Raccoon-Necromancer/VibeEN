#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace rccfrg::core {

// Состояние генератора (16 байт): его кладут в снимок сохранения и в запись ввода (M16c), чтобы игра после загрузки
// продолжала ту же последовательность.
struct RandomState {
    std::uint64_t state = 0;
    std::uint64_t increment = 1; // нечётное: номер последовательности PCG

    friend bool operator==(const RandomState&, const RandomState&) = default;
};

// Повторяемый генератор случайных чисел — PCG32 (XSH RR, M16c, решение 9 плана M16): одно и то же зерно даёт одну и
// ту же последовательность на всех платформах, состояние — 16 байт. Распределения стандартной библиотеки
// (uniform_int…) реализованы по-разному в libstdc++, libc++ и MSVC, поэтому числа здесь получаются прямо из генератора.
class Random {
public:
    explicit Random(std::uint32_t seed = 5489u) noexcept { reseed(seed); }

    // Начать последовательность зерна seed заново.
    void reseed(std::uint32_t seed) noexcept;

    // Следующие 32 бита.
    [[nodiscard]] std::uint32_t next() noexcept;
    // Целое от min до max включительно (min ≤ max), без перекоса.
    [[nodiscard]] int range(int min, int max) noexcept;
    // true с вероятностью percent из 100 (≤ 0 — никогда, ≥ 100 — всегда).
    [[nodiscard]] bool chance(int percent) noexcept;
    // Дробное от 0 (включительно) до 1 (не включая).
    [[nodiscard]] double unit() noexcept;

    [[nodiscard]] RandomState state() const noexcept { return m_state; }
    // Продолжить с состояния state (чётный increment становится нечётным: у PCG он всегда нечётный).
    void setState(RandomState state) noexcept;

private:
    RandomState m_state;
};

// Состояние текстом — 32 шестнадцатеричные цифры (state, затем increment): в JSON снимка и записи без потери битов.
[[nodiscard]] std::string formatRandomState(const RandomState& state);
// nullopt — не 32 шестнадцатеричные цифры.
[[nodiscard]] std::optional<RandomState> parseRandomState(std::string_view text) noexcept;

} // namespace rccfrg::core
