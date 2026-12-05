#include <rccfrg/core/random.hpp>

#include <doctest/doctest.h>

#include <array>

using rccfrg::core::Random;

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
    // Первое число с зерном 1 — одно и то же везде: mt19937 выдаёт 1791095845 (задано стандартом),
    // 1791095845 % 20 = 5 → грань 6.
    Random fixed(1);
    CHECK(fixed.range(1, 20) == 6);
}
