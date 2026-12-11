#include <rccfrg/core/random.hpp>

#include <doctest/doctest.h>

#include <array>

using rccfrg::core::formatRandomState;
using rccfrg::core::parseRandomState;
using rccfrg::core::Random;
using rccfrg::core::RandomState;

TEST_CASE("Генератор с зерном повторяем и не выходит за границы") {
    Random a(42);
    Random b(42);
    std::array<int, 21> counts{};
    for (int i = 0; i < 2000; ++i) {
        const int value = a.range(1, 20);
        CHECK(value == b.range(1, 20));
        REQUIRE(value >= 1);
        REQUIRE(value <= 20);
        ++counts[static_cast<std::size_t>(value)];
    }
    for (int face = 1; face <= 20; ++face) {
        CHECK(counts[static_cast<std::size_t>(face)] > 50); // каждая грань выпадает
    }
    CHECK(a.range(5, 5) == 5);
    CHECK(a.range(7, 3) == 7);
    CHECK_FALSE(a.chance(0));
    CHECK(a.chance(100));
    const double unit = a.unit();
    CHECK(unit >= 0.0);
    CHECK(unit < 1.0);
}

TEST_CASE("PCG32 выдаёт числа эталонной реализации") {
    // pcg32_srandom_r(&rng, 42, 54) из pcg32-demo эталонной реализации PCG: первые шесть чисел известны.
    Random rng;
    rng.setState({0, (54u << 1u) | 1u});
    (void)rng.next();
    rng.setState({rng.state().state + 42u, rng.state().increment});
    (void)rng.next();
    constexpr std::array<std::uint32_t, 6> kExpected = {0xa15c02b7u, 0x7b47f409u, 0xba1d3330u,
                                                        0x83d2f293u, 0xbfa4784bu, 0xcbed606eu};
    for (const std::uint32_t expected : kExpected) {
        CHECK(rng.next() == expected);
    }
    // Зерно 1 — одно и то же число везде (последовательность по умолчанию).
    Random fixed(1);
    Random again(7);
    again.reseed(1);
    CHECK(fixed.next() == again.next());
}

TEST_CASE("Состояние генератора: продолжение и текст") {
    Random a(2026);
    (void)a.range(0, 100);
    const RandomState saved = a.state();
    std::array<int, 8> first{};
    for (int& value : first) {
        value = a.range(0, 1000);
    }
    Random b(1);
    b.setState(saved);
    for (const int value : first) {
        CHECK(b.range(0, 1000) == value);
    }

    const std::string text = formatRandomState(saved);
    CHECK(text.size() == 32);
    const std::optional<RandomState> parsed = parseRandomState(text);
    REQUIRE(parsed);
    CHECK(*parsed == saved);
    CHECK_FALSE(parseRandomState("12"));
    CHECK_FALSE(parseRandomState("zz000000000000000000000000000000"));
    // Чётный номер последовательности становится нечётным.
    const std::optional<RandomState> even = parseRandomState("00000000000000010000000000000002");
    REQUIRE(even);
    CHECK(even->increment == 3u);
}
