#include <rccfrg/render/camera.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>

using namespace rccfrg::render;

TEST_CASE("Камера держит цель по центру и не выходит за край мира") {
    // Мир 1920×1440, видимая область 1280×720.
    CHECK(cameraAxis(960.0f, 1280.0f, 1920.0f) == doctest::Approx(320.0f));
    CHECK(cameraAxis(100.0f, 1280.0f, 1920.0f) == doctest::Approx(0.0f)); // у левого края
    CHECK(cameraAxis(1900.0f, 1280.0f, 1920.0f) == doctest::Approx(640.0f)); // у правого края
}

TEST_CASE("Мир меньше видимой области — по центру") {
    CHECK(cameraAxis(10.0f, 720.0f, 480.0f) == doctest::Approx(-120.0f));
    CHECK(cameraAxis(10.0f, 720.0f, 720.0f) == doctest::Approx(0.0f));
}

TEST_CASE("Привязка к сетке физических пикселей") {
    CHECK(snapToPixels(10.3f, 1.0) == doctest::Approx(10.0f));
    CHECK(snapToPixels(10.3f, 1.5) == doctest::Approx(10.0f)); // 15,45 px → 15 → 10 лп
    CHECK(snapToPixels(10.4f, 1.5) == doctest::Approx(10.0f + 2.0f / 3.0f)); // 15,6 px → 16
    CHECK(snapToPixels(10.25f, 2.0) == doctest::Approx(10.5f));
    CHECK(snapToPixels(7.0f, 0.0) == doctest::Approx(7.0f));

    const Camera2D camera = followCamera(1000.3f, 600.0f, 1280.0f, 720.0f, 1920.0f, 1440.0f, 2.0);
    CHECK(camera.x == doctest::Approx(360.5f));
    CHECK(camera.y == doctest::Approx(240.0f));
}

TEST_CASE("Пружина камеры: без перелёта, доходит до цели, время 0 — сразу (M13c)") {
    float velocity = 0.0f;
    CHECK(smoothDamp(0.0f, 100.0f, velocity, 0.0f, Camera::kStep) == doctest::Approx(100.0f));
    CHECK(velocity == 0.0f);

    float value = 0.0f;
    float previous = 0.0f;
    for (int i = 0; i < 120; ++i) {
        value = smoothDamp(value, 100.0f, velocity, 0.15f, Camera::kStep);
        CHECK(value >= previous); // монотонно, без колебаний
        CHECK(value <= 100.0f); // без перелёта
        previous = value;
    }
    CHECK(value == doctest::Approx(100.0f).epsilon(0.001));
}

TEST_CASE("Камера: следование со сглаживанием и мёртвой зоной, край мира (M13c)") {
    Camera camera;
    camera.setBounds({.width = 1920.0f, .height = 1440.0f, .loopX = false, .loopY = false});
    camera.jumpTo(960.0f, 720.0f);
    CHECK(camera.settled());
    RectF view = camera.view(1.0, 1280.0f, 720.0f);
    CHECK(view.x == doctest::Approx(320.0f));
    CHECK(view.y == doctest::Approx(360.0f));
    CHECK(view.width == doctest::Approx(1280.0f));

    // Без сглаживания — точно за целью, как до M13c.
    camera.update(1008.0f, 720.0f);
    CHECK(camera.centerX() == doctest::Approx(1008.0f));
    CHECK(camera.centerX(0.5) == doctest::Approx(984.0f)); // интерполяция между шагами

    // Сглаживание: отстаёт, потом догоняет и останавливается.
    camera.setSmoothing(0.15f, 0.0f);
    camera.update(1104.0f, 720.0f);
    CHECK(camera.centerX() > 1008.0f);
    CHECK(camera.centerX() < 1104.0f);
    CHECK_FALSE(camera.settled());
    for (int i = 0; i < 120; ++i) {
        camera.update(1104.0f, 720.0f);
    }
    CHECK(camera.centerX() == doctest::Approx(1104.0f));
    camera.update(1104.0f, 720.0f);
    CHECK(camera.settled());

    // Мёртвая зона: цель ходит в ней — камера стоит; вышла — камера держит её на краю зоны.
    camera.setSmoothing(0.0f, 48.0f);
    camera.update(1140.0f, 720.0f);
    CHECK(camera.centerX() == doctest::Approx(1104.0f));
    camera.update(1200.0f, 720.0f);
    CHECK(camera.centerX() == doctest::Approx(1152.0f));

    // У края мира вид не выходит за мир.
    camera.setSmoothing(0.0f, 0.0f);
    camera.jumpTo(1900.0f, 10.0f);
    view = camera.view(1.0, 1280.0f, 720.0f);
    CHECK(view.x == doctest::Approx(640.0f));
    CHECK(view.y == doctest::Approx(0.0f));
}

TEST_CASE("Камера на зацикленной карте: ближайшая копия цели, перенос центра и счёт переходов (M13c)") {
    Camera camera;
    camera.setBounds({.width = 960.0f, .height = 720.0f, .loopX = true, .loopY = false});
    camera.jumpTo(940.0f, 360.0f);
    // Цель перешла через правый край (x = 4): камера идёт вправо, а не через всю карту.
    camera.setSmoothing(0.1f, 0.0f);
    camera.update(4.0f, 360.0f);
    CHECK(camera.centerX(1.0) > 940.0f - 960.0f * static_cast<float>(camera.wrapsX()));
    for (int i = 0; i < 120; ++i) {
        camera.update(4.0f, 360.0f);
    }
    CHECK(camera.centerX() == doctest::Approx(4.0f));
    CHECK(camera.wrapsX() == 1);
    // Вид по зацикленной оси не прижимается к краю: левее нуля — копия карты.
    const RectF view = camera.view(1.0, 1280.0f, 720.0f);
    CHECK(view.x == doctest::Approx(4.0f - 640.0f));

    // Копии мира, которые задевает вид: −1 и 0; по незацикленной оси — только 0.
    const WorldCopies copies = worldCopies(view, 960.0f, 720.0f, true, false);
    CHECK(copies.firstX == -1);
    CHECK(copies.lastX == 0);
    CHECK(copies.firstY == 0);
    CHECK(copies.lastY == 0);
    CHECK(copies.count() == 2);
    CHECK(worldCopies({0.0f, 0.0f, 960.0f, 720.0f}, 960.0f, 720.0f, true, true).count() == 1);
    CHECK(worldCopies({-1.0f, 0.0f, 2000.0f, 720.0f}, 960.0f, 720.0f, true, true).count() == 4);

    // Переход влево.
    camera.setSmoothing(0.0f, 0.0f);
    camera.update(-10.0f, 360.0f);
    CHECK(camera.centerX() == doctest::Approx(950.0f));
    CHECK(camera.wrapsX() == 0);
    CHECK(camera.centerX(0.0) == doctest::Approx(964.0f)); // интерполяция — от перенесённого прошлого положения
}

TEST_CASE("Камера: масштаб, прокрутка и тряска (M13c)") {
    Camera camera;
    camera.setBounds({.width = 4800.0f, .height = 4800.0f, .loopX = false, .loopY = false});
    camera.jumpTo(2400.0f, 2400.0f);

    // Масштаб: плавно за 10 шагов, вид меньше; пределы 0,5…4.
    camera.zoomTo(2.0f, 10);
    CHECK(camera.zooming());
    for (int i = 0; i < 5; ++i) {
        camera.update(2400.0f, 2400.0f);
    }
    CHECK(camera.zoom() == doctest::Approx(1.5f));
    for (int i = 0; i < 5; ++i) {
        camera.update(2400.0f, 2400.0f);
    }
    CHECK_FALSE(camera.zooming());
    CHECK(camera.zoom() == doctest::Approx(2.0f));
    RectF view = camera.view(1.0, 1280.0f, 720.0f);
    CHECK(view.width == doctest::Approx(640.0f));
    CHECK(view.x == doctest::Approx(2400.0f - 320.0f));
    camera.zoomTo(10.0f, 0);
    CHECK(camera.zoom() == doctest::Approx(Camera::kMaxZoom));
    camera.zoomTo(0.1f, 0);
    CHECK(camera.zoom() == doctest::Approx(Camera::kMinZoom));
    camera.zoomTo(1.0f, 0);

    // Прокрутка: 4 лп за шаг к сдвигу (−20, 0), потом обратно.
    camera.scrollTo(-20.0f, 0.0f, 4.0f);
    camera.update(2400.0f, 2400.0f);
    CHECK(camera.scrollX() == doctest::Approx(-4.0f));
    CHECK(camera.centerX() == doctest::Approx(2396.0f));
    for (int i = 0; i < 4; ++i) {
        camera.update(2400.0f, 2400.0f);
    }
    CHECK_FALSE(camera.scrolling());
    CHECK(camera.centerX() == doctest::Approx(2380.0f));
    camera.scrollTo(0.0f, 0.0f, 0.0f);
    camera.update(2400.0f, 2400.0f);
    CHECK(camera.centerX() == doctest::Approx(2400.0f));

    // Тряска: смещение в пределах 2 × силы, после конца — ноль, положение центра не меняется.
    camera.shake(5, 5, 30);
    float maxOffset = 0.0f;
    for (int i = 0; i < 30; ++i) {
        camera.update(2400.0f, 2400.0f);
        maxOffset = std::max(maxOffset, std::abs(camera.shakeOffset()));
        CHECK(camera.centerX() == doctest::Approx(2400.0f));
    }
    CHECK(maxOffset > 0.0f);
    CHECK(maxOffset <= 10.0f + 2.5f);
    for (int i = 0; i < 60 && camera.shaking(); ++i) {
        camera.update(2400.0f, 2400.0f);
    }
    CHECK_FALSE(camera.shaking());
    CHECK(camera.shakeOffset() == 0.0f);
    camera.update(2400.0f, 2400.0f);
    CHECK(camera.settled());
}
