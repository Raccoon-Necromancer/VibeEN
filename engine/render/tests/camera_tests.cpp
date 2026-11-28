#include <rccfrg/render/camera.hpp>

#include <doctest/doctest.h>

using namespace rccfrg::render;

TEST_CASE("Камера держит цель по центру и не выходит за край мира") {
    // Мир 1920×1440, видимая область 1280×720.
    CHECK(cameraAxis(960.0f, 1280.0f, 1920.0f) == doctest::Approx(320.0f));
    CHECK(cameraAxis(100.0f, 1280.0f, 1920.0f) == doctest::Approx(0.0f));   // у левого края
    CHECK(cameraAxis(1900.0f, 1280.0f, 1920.0f) == doctest::Approx(640.0f)); // у правого края
}

TEST_CASE("Мир меньше видимой области — по центру") {
    CHECK(cameraAxis(10.0f, 720.0f, 480.0f) == doctest::Approx(-120.0f));
    CHECK(cameraAxis(10.0f, 720.0f, 720.0f) == doctest::Approx(0.0f));
}

TEST_CASE("Привязка к сетке физических пикселей") {
    CHECK(snapToPixels(10.3f, 1.0) == doctest::Approx(10.0f));
    CHECK(snapToPixels(10.3f, 1.5) == doctest::Approx(10.0f));               // 15,45 пикс. → 15 → 10 лп
    CHECK(snapToPixels(10.4f, 1.5) == doctest::Approx(10.0f + 2.0f / 3.0f)); // 15,6 пикс. → 16
    CHECK(snapToPixels(10.25f, 2.0) == doctest::Approx(10.5f));
    CHECK(snapToPixels(7.0f, 0.0) == doctest::Approx(7.0f));

    const Camera2D camera = followCamera(1000.3f, 600.0f, 1280.0f, 720.0f, 1920.0f, 1440.0f, 2.0);
    CHECK(camera.x == doctest::Approx(360.5f));
    CHECK(camera.y == doctest::Approx(240.0f));
}
