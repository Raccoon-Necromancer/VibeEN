#include <rccfrg/scene/particles.hpp>

#include <rccfrg/core/memory.hpp>
#include <rccfrg/test/fake_renderer.hpp>

#include <doctest/doctest.h>

#include <vector>

using rccfrg::data::ParticleEmitter;
using rccfrg::data::ParticleSpace;
using rccfrg::render::BlendMode;
using rccfrg::render::Texture;
using rccfrg::scene::ParticleHandle;
using rccfrg::scene::ParticleSystem;
using rccfrg::test::FakeRenderer;

namespace {

constexpr double kStep = 1.0 / 60.0;

ParticleEmitter sparks() {
    ParticleEmitter emitter;
    emitter.rate = 30.0;
    emitter.life = {0.5, 1.0};
    emitter.shape = rccfrg::data::ParticleShape::Rect;
    emitter.width = 16.0;
    emitter.height = 4.0;
    emitter.speed = {20.0, 40.0};
    emitter.gravityY = -10.0;
    emitter.seed = 42;
    return emitter;
}

std::vector<float> positions(ParticleSystem& system, ParticleHandle handle) {
    std::vector<float> result;
    for (int i = 0; i < system.countOf(handle); ++i) {
        float x = 0.0f;
        float y = 0.0f;
        REQUIRE(system.particlePosition(handle, i, x, y));
        result.push_back(x);
        result.push_back(y);
    }
    return result;
}

} // namespace

TEST_CASE("частицы: эмиттер с зерном повторяется") {
    ParticleSystem first;
    ParticleSystem second;
    const ParticleHandle a = first.play(sparks(), 100.0f, 200.0f, {});
    const ParticleHandle b = second.play(sparks(), 100.0f, 200.0f, {});
    for (int step = 0; step < 90; ++step) {
        first.update(kStep);
        second.update(kStep);
    }
    REQUIRE(first.countOf(a) > 10);
    CHECK(positions(first, a) == positions(second, b));

    // Угол 270 — вверх: частицы выше точки рождения (с учётом высоты прямоугольника), по x — в пределах разброса.
    const std::vector<float> points = positions(first, a);
    for (std::size_t i = 0; i < points.size(); i += 2) {
        CHECK(points[i + 1] <= 202.0f);
        CHECK(points[i] > 100.0f - 40.0f);
        CHECK(points[i] < 100.0f + 40.0f);
    }

    // Другое зерно — другие частицы.
    ParticleSystem third;
    ParticleEmitter other = sparks();
    other.seed = 7;
    const ParticleHandle c = third.play(other, 100.0f, 200.0f, {});
    for (int step = 0; step < 90; ++step) {
        third.update(kStep);
    }
    CHECK(positions(third, c) != positions(first, a));
}

TEST_CASE("частицы: частота, залп, время жизни и остановка") {
    ParticleSystem system;
    ParticleEmitter emitter;
    emitter.rate = 10.0;
    emitter.burst = 5;
    emitter.life = {10.0, 10.0};
    const ParticleHandle handle = system.play(emitter, 0.0f, 0.0f, {});
    CHECK(system.countOf(handle) == 5); // залп — сразу
    for (int step = 0; step < 60; ++step) {
        system.update(kStep);
    }
    CHECK(system.countOf(handle) == 15); // 10 в секунду
    CHECK(system.emitting(handle));

    system.stop(handle);
    CHECK(system.active(handle)); // живые долетают
    CHECK_FALSE(system.emitting(handle));
    for (int step = 0; step < 60 * 11; ++step) {
        system.update(kStep);
    }
    CHECK(system.alive() == 0);
    CHECK_FALSE(system.active(handle)); // эффект освободился
    CHECK(system.effects() == 0);

    // Хэндл освобождённого эффекта не действует, даже если место занято снова.
    const ParticleHandle again = system.play(emitter, 0.0f, 0.0f, {});
    CHECK(again.index == handle.index);
    CHECK_FALSE(system.active(handle));
    system.stop(again, true);
    CHECK(system.alive() == 0);
    CHECK_FALSE(system.active(again));
}

TEST_CASE("частицы: длительность рождения") {
    ParticleSystem system;
    ParticleEmitter emitter;
    emitter.rate = 60.0;
    emitter.duration = 0.5;
    emitter.life = {0.25, 0.25};
    const ParticleHandle handle = system.play(emitter, 0.0f, 0.0f, {});
    for (int step = 0; step < 60; ++step) {
        system.update(kStep);
    }
    CHECK_FALSE(system.active(handle)); // полсекунды рождения + четверть жизни — меньше секунды
}

TEST_CASE("частицы: пределы эффекта, сцены и качества") {
    ParticleSystem system(100);
    ParticleEmitter emitter;
    emitter.burst = 80;
    emitter.maxParticles = 60;
    emitter.life = {5.0, 5.0};
    const ParticleHandle first = system.play(emitter, 0.0f, 0.0f, {});
    CHECK(system.countOf(first) == 60); // предел эффекта
    const ParticleHandle second = system.play(emitter, 0.0f, 0.0f, {});
    CHECK(system.countOf(second) == 40); // предел сцены
    CHECK(system.alive() == 100);

    system.clear();
    CHECK(system.alive() == 0);
    CHECK(system.effects() == 0);

    system.setDensity(0.3);
    CHECK(system.limit() == 30);
    const ParticleHandle low = system.play(emitter, 0.0f, 0.0f, {});
    CHECK(system.countOf(low) == 18); // залп 80 × 0,3 = 24, предел эффекта 60 × 0,3 = 18
}

TEST_CASE("частицы: эффектов не больше kMaxEffects") {
    ParticleSystem system;
    ParticleEmitter emitter;
    for (int i = 0; i < ParticleSystem::kMaxEffects; ++i) {
        CHECK(system.play(emitter, 0.0f, 0.0f, {}).valid());
    }
    CHECK_FALSE(system.play(emitter, 0.0f, 0.0f, {}).valid());
}

TEST_CASE("частицы: рисование пакетами по эффектам") {
    FakeRenderer renderer(1280, 720, true);
    ParticleSystem system;
    ParticleEmitter emitter;
    emitter.burst = 3;
    emitter.rate = 0.0;
    emitter.life = {5.0, 5.0};
    emitter.start = {10.0, "#ff000080"};
    emitter.end = {10.0, "#ff000080"};
    const Texture dot{7, 32, 32};
    const Texture spark{8, 32, 32};
    system.play(emitter, 50.0f, 60.0f, dot);
    system.play(emitter, 0.0f, 0.0f, dot); // тот же вид — тот же вызов
    emitter.blend = rccfrg::data::ParticleBlend::Normal;
    system.play(emitter, 0.0f, 0.0f, spark);
    emitter.space = ParticleSpace::Screen;
    system.play(emitter, 0.0f, 0.0f, spark);

    system.draw(renderer, ParticleSpace::World, 1.0f, 2.0f);
    REQUIRE(renderer.geometryDraws.size() == 2);
    CHECK(renderer.geometryDraws[0].texture == 7);
    CHECK(renderer.geometryDraws[0].indexCount == 36);
    CHECK(renderer.geometryDraws[0].blend == BlendMode::Add);
    CHECK(renderer.geometryDraws[1].texture == 8);
    CHECK(renderer.geometryDraws[1].firstIndex == 36);
    CHECK(renderer.geometryDraws[1].indexCount == 18);
    CHECK(renderer.geometryDraws[1].blend == BlendMode::Normal);
    REQUIRE(renderer.geometry.size() == 9 * 4);
    // Первая частица: квадрат 10 × 10 вокруг (50 + 1, 60 + 2), цвет — красный с половинной прозрачностью.
    const rccfrg::render::Vertex2D& corner = renderer.geometry[0];
    CHECK(corner.x == doctest::Approx(46.0));
    CHECK(corner.y == doctest::Approx(57.0));
    CHECK(corner.color == 0x800000ffu);

    renderer.geometryDraws.clear();
    system.draw(renderer, ParticleSpace::Screen);
    REQUIRE(renderer.geometryDraws.size() == 1);
    CHECK(renderer.geometryDraws[0].indexCount == 18);
}

TEST_CASE("частицы: ключи вида по жизни") {
    FakeRenderer renderer(1280, 720, true);
    ParticleSystem system;
    ParticleEmitter emitter;
    emitter.burst = 1;
    emitter.rate = 0.0;
    emitter.life = {1.0, 1.0};
    emitter.speed = {0.0, 0.0};
    emitter.start = {0.0, "#000000ff"};
    emitter.key1 = {true, 0.5, 20.0, "#ffffffff"};
    emitter.end = {0.0, "#00000000"};
    system.play(emitter, 0.0f, 0.0f, {});
    for (int step = 0; step < 30; ++step) {
        system.update(kStep);
    }
    system.draw(renderer, ParticleSpace::World);
    REQUIRE(renderer.geometry.size() == 4);
    // Половина жизни — ключ 1: размер 20, белый.
    CHECK(renderer.geometry[2].x - renderer.geometry[0].x == doctest::Approx(20.0).epsilon(0.01));
    CHECK(renderer.geometry[0].color == 0xffffffffu);
}

TEST_CASE("частицы: шаг и рисование не выделяют память") {
    FakeRenderer renderer;
    ParticleSystem system;
    ParticleEmitter emitter = sparks();
    emitter.rate = 600.0;
    emitter.maxParticles = 2000;
    system.play(emitter, 0.0f, 0.0f, {});
    system.play(emitter, 300.0f, 0.0f, {});
    // В тестах сцены operator new заменён (rccfrg_core_alloc_counter); под санитайзерами замены нет.
    const std::uint64_t before = rccfrg::core::threadAllocations();
    for (int step = 0; step < 120; ++step) {
        system.update(kStep);
        system.draw(renderer, ParticleSpace::World);
    }
    const std::uint64_t after = rccfrg::core::threadAllocations(); // до CHECK: проверки doctest выделяют память
    CHECK(system.alive() > 500);
    CHECK(system.alive() < ParticleSystem::kParallelThreshold); // без рабочих потоков: parallelFor выделяет память
    if (rccfrg::core::allocationCounting()) {
        CHECK(after == before);
    }
}

TEST_CASE("частицы: много частиц — шаг на рабочих потоках, итог тот же") {
    ParticleEmitter emitter = sparks();
    emitter.burst = 3000;
    emitter.rate = 0.0;
    emitter.maxParticles = 4096;
    emitter.life = {2.0, 3.0};
    ParticleSystem parallel;
    const ParticleHandle handle = parallel.play(emitter, 0.0f, 0.0f, {});
    REQUIRE(parallel.alive() >= ParticleSystem::kParallelThreshold);
    for (int step = 0; step < 30; ++step) {
        parallel.update(kStep);
    }
    // Тот же эффект малыми частями (без рабочих потоков) — те же позиции.
    ParticleSystem serial;
    emitter.burst = 1000;
    const ParticleHandle small = serial.play(emitter, 0.0f, 0.0f, {});
    for (int step = 0; step < 30; ++step) {
        serial.update(kStep);
    }
    const std::vector<float> all = positions(parallel, handle);
    const std::vector<float> part = positions(serial, small);
    REQUIRE(part.size() == 2000);
    for (std::size_t i = 0; i < part.size(); ++i) {
        CHECK(all[i] == part[i]);
    }
}
