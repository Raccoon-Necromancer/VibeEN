#include <rccfrg/render/tilemap.hpp>

#include <doctest/doctest.h>

using rccfrg::render::buildChunkQuads;
using rccfrg::render::CellRange;
using rccfrg::render::RectF;
using rccfrg::render::visibleCells;

TEST_CASE("видимые клетки — вид внутри карты") {
    // Вид 1280×720 с левым верхним углом (100, 50), клетка 48: клетки 2..28 × 1..16.
    const CellRange range = visibleCells({100.0f, 50.0f, 1280.0f, 720.0f}, 48.0f, 40, 30);
    CHECK(range.firstX == 2);
    CHECK(range.firstY == 1);
    CHECK(range.lastX == 28); // 1380 / 48 = 28,75
    CHECK(range.lastY == 16); // 770 / 48 = 16,04 — клетка 16 видна краешком
}

TEST_CASE("видимые клетки — граница вида по краю клетки не захватывает следующую") {
    const CellRange range = visibleCells({0.0f, 0.0f, 480.0f, 96.0f}, 48.0f, 40, 30);
    CHECK(range.firstX == 0);
    CHECK(range.lastX == 9);
    CHECK(range.lastY == 1);
}

TEST_CASE("видимые клетки — отсечение по краям карты") {
    // Карта меньше вида: камера в минусе, видна вся карта.
    const CellRange small = visibleCells({-200.0f, -100.0f, 1280.0f, 720.0f}, 48.0f, 10, 8);
    CHECK(small.firstX == 0);
    CHECK(small.firstY == 0);
    CHECK(small.lastX == 9);
    CHECK(small.lastY == 7);

    // Вид за правым нижним краем — ничего не видно.
    CHECK(visibleCells({5000.0f, 5000.0f, 1280.0f, 720.0f}, 48.0f, 40, 30).isEmpty());
    // Вид левее карты.
    CHECK(visibleCells({-2000.0f, 0.0f, 1280.0f, 720.0f}, 48.0f, 40, 30).isEmpty());
    // Пустая карта или нулевой вид.
    CHECK(visibleCells({0.0f, 0.0f, 1280.0f, 720.0f}, 48.0f, 0, 0).isEmpty());
    CHECK(visibleCells({0.0f, 0.0f, 0.0f, 720.0f}, 48.0f, 40, 30).isEmpty());
}

TEST_CASE("чанки как клетки размером 16 тайлов") {
    // Карта 40×30 тайлов → 3×2 чанка по 768 лп.
    const CellRange chunks = visibleCells({700.0f, 0.0f, 1280.0f, 720.0f}, 16.0f * 48.0f, 3, 2);
    CHECK(chunks.firstX == 0);
    CHECK(chunks.lastX == 2);
    CHECK(chunks.firstY == 0);
    CHECK(chunks.lastY == 0);
}

TEST_CASE("прямоугольники чанка: пустые клетки пропускаются, крайний чанк обрезан") {
    // Карта 20×18, чанк 16: чанк (1, 1) — клетки 16..19 × 16..17.
    // Тайл есть только в клетках с чётной суммой координат.
    const auto source = [](int x, int y) -> std::optional<RectF> {
        if ((x + y) % 2 != 0) {
            return std::nullopt;
        }
        return RectF{static_cast<float>(x), static_cast<float>(y), 48.0f, 48.0f};
    };
    const auto quads = buildChunkQuads(1, 1, 16, 20, 18, 48.0f, source);
    CHECK(quads.size() == 4); // 4×2 клетки, половина пустая
    REQUIRE_FALSE(quads.empty());
    CHECK(quads.front().target.x == doctest::Approx(16.0f * 48.0f));
    CHECK(quads.front().target.y == doctest::Approx(16.0f * 48.0f));
    CHECK(quads.front().target.width == doctest::Approx(48.0f));
    CHECK(quads.front().source.x == doctest::Approx(16.0f));
    CHECK(quads.back().target.x == doctest::Approx(19.0f * 48.0f));
    CHECK(quads.back().target.y == doctest::Approx(17.0f * 48.0f));

    // Полный внутренний чанк.
    const auto full = buildChunkQuads(0, 0, 16, 20, 18, 48.0f, [](int, int) { return RectF{0.0f, 0.0f, 48.0f, 48.0f}; });
    CHECK(full.size() == 256);
}
