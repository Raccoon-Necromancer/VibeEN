#include <rccfrg/gameplay/weather.hpp>

#include <rccfrg/test/fake_renderer.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <vector>

using namespace rccfrg;
using namespace rccfrg::gameplay;

namespace {

data::WeatherSetting rain(int power) {
    return {data::WeatherKind::Rain, power, 0};
}

void steps(Weather& weather, int count) {
    for (int i = 0; i < count; ++i) {
        weather.update();
    }
}

} // namespace

TEST_CASE("Погода: смена плавная — частиц прибавляется постепенно, сила 9 гуще силы 2") {
    Weather weather;
    CHECK(weather.current().none());
    CHECK(weather.particleCount() == 0);

    weather.set(rain(9), 120);
    CHECK(weather.changing());
    CHECK(weather.intensity() == doctest::Approx(0.0f));
    steps(weather, 30);
    CHECK(weather.intensity() == doctest::Approx(0.25f));
    const int quarter = weather.particleCount();
    steps(weather, 90);
    CHECK_FALSE(weather.changing());
    CHECK(weather.intensity() == doctest::Approx(1.0f));
    steps(weather, 60);
    const int full = weather.particleCount();
    CHECK(quarter > 0);
    CHECK(full > quarter * 2);

    // Слабее — капель меньше; сразу (0 шагов), прежние долетают.
    weather.set(rain(2), 0);
    CHECK(weather.current().power == 2);
    steps(weather, 120);
    CHECK(weather.particleCount() < full / 2);

    // Без погоды частицы гаснут.
    weather.set({}, 60);
    steps(weather, 120);
    CHECK(weather.particleCount() == 0);
    CHECK(weather.current().none());
}

TEST_CASE("Погода: та же погода не перезапускается, сила зажимается в 1–9") {
    Weather weather;
    weather.set({data::WeatherKind::Snow, 42, 0}, 0);
    CHECK(weather.current().power == data::kMaxWeatherPower);
    weather.set({data::WeatherKind::Snow, 9, 0}, 200);
    CHECK_FALSE(weather.changing());
    // Нет погоды — сила не важна.
    CHECK(data::WeatherSetting{data::WeatherKind::None, 3, 0} == data::WeatherSetting{});
}

TEST_CASE("Погода: вход на карту — частицы уже идут, без перехода") {
    Weather weather;
    weather.reset({data::WeatherKind::Snow, 5, 0});
    CHECK_FALSE(weather.changing());
    CHECK(weather.intensity() == doctest::Approx(1.0f));
    CHECK(weather.particleCount() > 100);
    weather.reset();
    CHECK(weather.particleCount() == 0);
}

TEST_CASE("Погода: гроза темнит мир, молнии и гром — по зерну, одинаково при повторе") {
    const auto record = [](std::uint64_t seed) {
        Weather weather;
        weather.setSeed(seed);
        weather.set({data::WeatherKind::Storm, 6, 0}, 60);
        std::vector<int> events; // шаг молнии — положительный, грома — отрицательный
        bool lit = false;
        for (int step = 1; step <= 60 * 30; ++step) {
            weather.update();
            const bool flash = weather.lightning() > 0.0f;
            if (flash && !lit) {
                events.push_back(step);
            }
            lit = flash;
            if (weather.takeThunder()) {
                events.push_back(-step);
            }
        }
        CHECK(weather.darkness() > 0.3f);
        const render::ColorMatrix matrix = weather.colorMatrix();
        CHECK_FALSE(matrix.isIdentity());
        return events;
    };
    const std::vector<int> first = record(7);
    CHECK(first.size() >= 6); // за 30 с — несколько молний, у каждой гром
    CHECK(first == record(7));
    CHECK(first != record(8));
    // Гром — после своей молнии.
    CHECK(first.front() > 0);
}

TEST_CASE("Погода: частицы сдвигаются против движения камеры и не уходят с экрана") {
    test::FakeRenderer renderer(1280, 720, /*recordSprites=*/true);
    Weather weather;
    weather.reset(rain(5));
    const float width = 640.0f;
    const float height = 360.0f;
    weather.draw(renderer, {0.0f, 0.0f, width, height});
    CHECK_FALSE(renderer.geometry.empty());
    // Камера уехала далеко вправо: частиц столько же, все в пределах экрана с запасом.
    const int before = weather.particleCount();
    weather.draw(renderer, {5000.0f, -3000.0f, width, height});
    CHECK(weather.particleCount() == before);
    const auto& vertices = renderer.geometry;
    REQUIRE_FALSE(vertices.empty());
    for (const render::Vertex2D& vertex : vertices) {
        CHECK(vertex.x >= 5000.0f - Weather::kMargin - 64.0f);
        CHECK(vertex.x <= 5000.0f + width + Weather::kMargin + 64.0f);
    }
}

TEST_CASE("Погода: эффект «на весь экран» из базы данных, без флажка — не идёт") {
    data::ParticleEmitter petals;
    petals.rate = 50.0;
    petals.maxParticles = 200;
    petals.life = {2.0, 2.0};
    petals.fullScreen = true;
    data::ParticleEmitter sparks = petals;
    sparks.fullScreen = false;
    Weather weather;
    weather.bind(
        {[&](int id) -> const data::ParticleEmitter* { return id == 1   ? &petals
                                                              : id == 2 ? &sparks
                                                                        : nullptr; }, {}});
    weather.set({data::WeatherKind::Effect, 5, 1}, 0);
    steps(weather, 60);
    const int normal = weather.particleCount();
    CHECK(normal > 30);
    weather.reset({data::WeatherKind::Effect, 9, 2});
    steps(weather, 60);
    CHECK(weather.particleCount() == 0);
    weather.reset({data::WeatherKind::Effect, 9, 3}); // эффекта нет
    steps(weather, 60);
    CHECK(weather.particleCount() == 0);
}

TEST_CASE("Погода: частиц — по площади вида, после входа на карту они сразу на весь широкий экран") {
    test::FakeRenderer renderer(1280, 720, /*recordSprites=*/true);
    const auto steady = [](float width, float height) {
        Weather weather;
        weather.setViewSize(width, height);
        weather.reset(rain(5));
        steps(weather, 120);
        return weather.particleCount();
    };
    const int screen = steady(1280.0f, 720.0f);
    const int wide = steady(1728.0f, 720.0f); // телефон 2,4 : 1
    const int small = steady(640.0f, 360.0f);
    CHECK(wide > screen * 5 / 4);
    CHECK(small < screen / 2);
    CHECK(steady(6000.0f, 4000.0f) <= screen * 3); // предел — 2,5 раза

    // Частицы набраны на 1280 × 720 (размер ещё не известен), первый кадр — на 1728 × 720: набраны заново.
    Weather weather;
    weather.reset(rain(5));
    weather.draw(renderer, {0.0f, 0.0f, 1728.0f, 720.0f});
    float right = 0.0f;
    for (const render::Vertex2D& vertex : renderer.geometry) {
        right = std::max(right, vertex.x);
    }
    CHECK(right > 1500.0f);
}
