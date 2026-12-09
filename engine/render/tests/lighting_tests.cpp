#include <rccfrg/render/lighting.hpp>

#include <rccfrg/test/fake_renderer.hpp>

#include <doctest/doctest.h>

#include <cmath>

using namespace rccfrg::render;
using rccfrg::test::FakeRenderer;

TEST_CASE("Солнце: тень — в сторону от солнца, длина — по высоте (M13d)") {
    // Солнце на юге (снизу экрана) — тень вверх.
    const SunShadow south = sunShadow(180.0f, 45.0f);
    CHECK(south.dirX == doctest::Approx(0.0f).epsilon(1e-5));
    CHECK(south.dirY == doctest::Approx(-1.0f));
    CHECK(south.length == doctest::Approx(1.0f)); // 1 / tg 45°
    // На востоке (справа) — тень влево.
    const SunShadow east = sunShadow(90.0f, 30.0f);
    CHECK(east.dirX == doctest::Approx(-1.0f));
    CHECK(east.dirY == doctest::Approx(0.0f).epsilon(1e-5));
    CHECK(east.length == doctest::Approx(std::sqrt(3.0f)));
    // У горизонта — не длиннее kMaxShadowLength; под горизонтом — солнца нет; в зените — тени почти нет.
    CHECK(sunShadow(270.0f, 2.0f).length == doctest::Approx(kMaxShadowLength));
    CHECK(sunShadow(270.0f, 0.0f).none());
    CHECK(sunShadow(270.0f, -10.0f).none());
    CHECK(sunShadow(0.0f, 90.0f).none());
}

TEST_CASE("Силуэт персонажа наклонён от линии ног (M13d)") {
    // Кадр 48×64 лп, ноги — на нижнем крае (y = 164); тень вверх-вправо длиной 0,5 высоты.
    SunShadow sun;
    sun.dirX = 0.6f;
    sun.dirY = -0.8f;
    sun.length = 0.5f;
    const RectF target{100.0f, 100.0f, 48.0f, 64.0f};
    const RectF uv{0.25f, 0.5f, 0.25f, 0.25f};
    const std::array<Vertex2D, 4> quad = shadowSilhouette(target, uv, 164.0f, sun, 0x80000000u);
    // Нижние вершины (ноги) на месте.
    CHECK(quad[2].x == doctest::Approx(148.0f));
    CHECK(quad[2].y == doctest::Approx(164.0f));
    CHECK(quad[3].x == doctest::Approx(100.0f));
    CHECK(quad[3].y == doctest::Approx(164.0f));
    // Верхние (высота 64) ушли на 32 лп по направлению тени.
    CHECK(quad[0].x == doctest::Approx(100.0f + 0.6f * 32.0f));
    CHECK(quad[0].y == doctest::Approx(164.0f - 0.8f * 32.0f));
    CHECK(quad[1].x == doctest::Approx(148.0f + 0.6f * 32.0f));
    // Текстура — как у кадра: голова — в дальнем конце тени.
    CHECK(quad[0].u == doctest::Approx(0.25f));
    CHECK(quad[0].v == doctest::Approx(0.5f));
    CHECK(quad[2].u == doctest::Approx(0.5f));
    CHECK(quad[2].v == doctest::Approx(0.75f));
    CHECK(quad[0].color == 0x80000000u);

    // Ноги выше нижнего края кадра: вершины ниже ног уходят в другую сторону, линия ног — на месте.
    const std::array<Vertex2D, 4> raised = shadowSilhouette(target, uv, 156.0f, sun, 0xff000000u);
    CHECK(raised[3].y == doctest::Approx(156.0f + 0.8f * 4.0f));
    CHECK(raised[3].x == doctest::Approx(100.0f - 0.6f * 4.0f));

    // Солнце сбоку (тень — вправо): по горизонтали — вся длина, по вертикали — не меньше доли высоты, назад (вверх).
    SunShadow side;
    side.dirX = 1.0f;
    side.dirY = 0.0f;
    side.length = 2.0f;
    const std::array<Vertex2D, 4> flat = shadowSilhouette(target, uv, 164.0f, side, 0xff000000u);
    CHECK(flat[0].x == doctest::Approx(100.0f + 2.0f * 64.0f));
    CHECK(flat[0].y == doctest::Approx(164.0f - kMinShadowRise * 64.0f));
    CHECK(flat[3].y == doctest::Approx(164.0f));
    // Чуть с севера (тень немного вперёд) — всё ещё назад, без скачка; прямо с севера — вперёд на всю длину.
    side.dirY = 0.05f;
    CHECK(shadowSilhouette(target, uv, 164.0f, side, 0u)[0].y < 164.0f);
    side.dirX = 0.0f;
    side.dirY = 1.0f;
    CHECK(shadowSilhouette(target, uv, 164.0f, side, 0u)[0].y == doctest::Approx(164.0f + 2.0f * 64.0f));
}

TEST_CASE("Тень от точечного источника — от него к ногам, длиннее вдали (доработка M13d)") {
    // Источник левее ног на 96 лп и на высоте 48: тень вправо, длина 2.
    SunShadow shadow = lightShadow(0.0f, 100.0f, 48.0f, 96.0f, 100.0f);
    CHECK(shadow.dirX == doctest::Approx(1.0f));
    CHECK(shadow.dirY == doctest::Approx(0.0f));
    CHECK(shadow.length == doctest::Approx(2.0f));
    // Выше по экрану (к северу от ног): тень вниз; совсем рядом — не короче kMinLightShadowLength, вдали — не длиннее
    // kMaxShadowLength.
    shadow = lightShadow(50.0f, 90.0f, 48.0f, 50.0f, 100.0f);
    CHECK(shadow.dirY == doctest::Approx(1.0f));
    CHECK(shadow.length == doctest::Approx(kMinLightShadowLength));
    CHECK(lightShadow(0.0f, 0.0f, 48.0f, 1000.0f, 0.0f).length == doctest::Approx(kMaxShadowLength));
    // У самых ног — тени нет.
    CHECK(lightShadow(10.0f, 10.0f, 48.0f, 10.2f, 10.0f).none());
}

TEST_CASE("Атлас теней от источников: ячейка на источник, пятно, обрезка, на карту — сложением (доработка M13d)") {
    FakeRenderer renderer(1280, 720, true);
    REQUIRE(renderer.beginFrame({}));
    LightShadowAtlas atlas;
    CHECK_FALSE(atlas.begin(renderer, 0, 256));
    REQUIRE(atlas.begin(renderer, 6, 256));
    CHECK(atlas.target().width() == 4 * 256);
    CHECK(atlas.target().height() == 2 * 256);
    CHECK(atlas.target().format == TargetFormat::Rgba16F);
    REQUIRE(renderer.passClears.size() == 1);
    CHECK(renderer.passClears[0]->r == 0.0f);
    CHECK(renderer.passClears[0]->a == 1.0f);

    const Texture spot{77, 64, 64};
    const PointLight light{300.0f, 200.0f, 100.0f, {1.0f, 0.5f, 0.25f, 1.0f}, 1.0f};
    atlas.beginCell(renderer, 5, spot, light);
    // Ячейка 5 — второй ряд, второй столбец; вид — квадрат источника (200 лп на 256 пикселей) ложится на неё.
    REQUIRE(renderer.clips.size() == 1);
    CHECK(renderer.clips[0].x == 256);
    CHECK(renderer.clips[0].y == 256);
    CHECK(renderer.clips[0].width == 256);
    const float k = 200.0f / 256.0f;
    REQUIRE(!renderer.views.empty());
    CHECK(renderer.views.back().x == doctest::Approx(200.0f - 256.0f * k));
    CHECK(renderer.views.back().y == doctest::Approx(100.0f - 256.0f * k));
    CHECK(renderer.views.back().width == doctest::Approx(1024.0f * k));
    REQUIRE(renderer.sprites.size() == 1);
    CHECK(renderer.sprites[0].blend == BlendMode::Add);
    CHECK(renderer.sprites[0].target.x == doctest::Approx(200.0f));
    CHECK(renderer.sprites[0].tint.r == doctest::Approx(0.5f)); // половина света, как на карте освещения
    atlas.end(renderer);

    atlas.add(renderer, 5, light);
    REQUIRE(renderer.sprites.size() == 2);
    const FakeRenderer::Sprite& cell = renderer.sprites[1];
    CHECK(cell.texture == atlas.target().texture.id);
    CHECK(cell.blend == BlendMode::Add);
    CHECK(cell.source.x == doctest::Approx(256.5f));
    CHECK(cell.source.width == doctest::Approx(255.0f));
    CHECK(cell.target.x == doctest::Approx(200.0f));
    CHECK(cell.target.width == doctest::Approx(200.0f));

    // Источников меньше — цель та же (рядов не меньше нужного); ячейка другого размера — новая.
    const std::uint32_t first = atlas.target().id;
    REQUIRE(atlas.begin(renderer, 2, 256));
    atlas.end(renderer);
    CHECK(atlas.target().id == first);
    REQUIRE(atlas.begin(renderer, 2, 128));
    atlas.end(renderer);
    CHECK(atlas.target().id != first);
    CHECK(atlas.target().height() == 128);
    atlas.release(renderer);
}

TEST_CASE("Мерцание: в пределах, повторяемо, плавно (M13d)") {
    CHECK(flicker(7u, 3.5, 0.0f) == 1.0f);
    float previous = flicker(7u, 0.0, 0.4f);
    for (int i = 1; i < 600; ++i) {
        const double seconds = i / 60.0;
        const float value = flicker(7u, seconds, 0.4f);
        CHECK(value >= 0.6f - 1e-5f);
        CHECK(value <= 1.0f + 1e-5f);
        CHECK(value == flicker(7u, seconds, 0.4f));
        CHECK(std::abs(value - previous) < 0.2f); // без скачков между шагами
        previous = value;
    }
    // Разные зёрна — разные источники.
    CHECK(flicker(1u, 1.3, 0.5f) != flicker(2u, 1.3, 0.5f));
    for (int frame = 0; frame < 16; ++frame) {
        CHECK(frameFlicker(3u, frame) >= 0.85f - 1e-5f);
        CHECK(frameFlicker(3u, frame) <= 1.0f);
    }
}

TEST_CASE("Цвет вершины RGBA8 — каналы зажаты") {
    CHECK(packColor({0.0f, 0.0f, 0.0f, 1.0f}) == 0xff000000u);
    CHECK(packColor({1.0f, 0.5f, 0.0f, 0.5f}) == 0x80008000u + 0xffu);
    CHECK(packColor({2.0f, -1.0f, 0.0f, 0.0f}) == 0x000000ffu);
}

TEST_CASE("Карта освещения: заливка половиной окружения, свет сложением, на мир — умножением ×2 (M13d)") {
    FakeRenderer renderer(1280, 720, true);
    REQUIRE(renderer.beginFrame({}));
    LightMap map;
    const RectF view{10.0f, 20.0f, 1280.0f, 720.0f};
    REQUIRE(map.begin(renderer, view, {0.2f, 0.4f, 3.0f, 1.0f}, 2));
    CHECK(map.target().width() == 640);
    CHECK(map.target().height() == 360);
    CHECK(map.target().format == TargetFormat::Rgba16F);
    REQUIRE(renderer.passClears.size() == 1);
    REQUIRE(renderer.passClears[0].has_value());
    CHECK(renderer.passClears[0]->r == doctest::Approx(0.1f));
    CHECK(renderer.passClears[0]->g == doctest::Approx(0.2f));
    CHECK(renderer.passClears[0]->b == doctest::Approx(1.0f)); // окружение не ярче 2
    REQUIRE(!renderer.views.empty());
    CHECK(renderer.views.back().x == doctest::Approx(10.0f));

    const Texture spot{77, 64, 64};
    map.add(renderer, spot, {100.0f, 200.0f, 50.0f, {1.0f, 0.5f, 0.25f, 1.0f}, 1.5f});
    map.add(renderer, spot, {0.0f, 0.0f, 50.0f, {}, 0.0f}); // без яркости — не рисуется
    REQUIRE(renderer.sprites.size() == 1);
    const FakeRenderer::Sprite& light = renderer.sprites[0];
    CHECK(light.blend == BlendMode::Add);
    CHECK(light.texture == 77u);
    CHECK(light.target.x == doctest::Approx(50.0f));
    CHECK(light.target.width == doctest::Approx(100.0f));
    CHECK(light.tint.r == doctest::Approx(0.75f));
    CHECK(light.tint.g == doctest::Approx(0.375f));
    map.end(renderer);

    map.apply(renderer, view);
    REQUIRE(renderer.sprites.size() == 2);
    CHECK(renderer.sprites[1].blend == BlendMode::Light);
    CHECK(renderer.sprites[1].texture == map.target().texture.id);
    CHECK(renderer.sprites[1].target.width == doctest::Approx(1280.0f));

    // Та же область — та же цель; другой размер — новая.
    const std::uint32_t first = map.target().id;
    REQUIRE(map.begin(renderer, view, {}, 2));
    map.end(renderer);
    CHECK(map.target().id == first);
    REQUIRE(map.begin(renderer, view, {}, 1));
    map.end(renderer);
    CHECK(map.target().id != first);
    CHECK(map.target().width() == 1280);
    map.release(renderer);
    CHECK(!map.target().valid());
}

TEST_CASE("Маска теней: силуэты — «максимумом» по текстурам, на мир — чёрным с силой теней (M13d)") {
    FakeRenderer renderer(1280, 720, true);
    REQUIRE(renderer.beginFrame({}));
    ShadowMask mask;
    const RectF view{0.0f, 0.0f, 1280.0f, 720.0f};
    REQUIRE(mask.begin(renderer, view, 1));
    REQUIRE(renderer.passClears.size() == 1);
    CHECK(renderer.passClears[0]->a == 0.0f);
    CHECK(mask.target().format == TargetFormat::Rgba8);

    SilhouetteBatch batch;
    const SunShadow sun = sunShadow(150.0f, 40.0f);
    const Texture a{5, 96, 128};
    const Texture b{6, 96, 128};
    batch.add(a, shadowSilhouette({0.0f, 0.0f, 48.0f, 64.0f}, {0.0f, 0.0f, 0.5f, 0.5f}, 64.0f, sun, 0xff000000u));
    batch.add(b, shadowSilhouette({60.0f, 0.0f, 48.0f, 64.0f}, {0.0f, 0.0f, 0.5f, 0.5f}, 64.0f, sun, 0xff000000u));
    batch.add(a, shadowSilhouette({120.0f, 0.0f, 48.0f, 64.0f}, {0.0f, 0.0f, 0.5f, 0.5f}, 64.0f, sun, 0xff000000u));
    batch.add({}, shadowSilhouette({0.0f, 0.0f, 1.0f, 1.0f}, {}, 1.0f, sun, 0u)); // без текстуры — пропуск
    CHECK(batch.size() == 3);
    batch.flush(renderer);
    CHECK(batch.size() == 0);
    // Две текстуры — два вызова, оба «максимумом»; силуэты одной текстуры — вместе.
    REQUIRE(renderer.geometryDraws.size() == 2);
    CHECK(renderer.geometryDraws[0].texture == 5u);
    CHECK(renderer.geometryDraws[0].indexCount == 12u);
    CHECK(renderer.geometryDraws[0].blend == BlendMode::Max);
    CHECK(renderer.geometryDraws[1].texture == 6u);
    CHECK(renderer.geometryDraws[1].firstIndex == 12u);
    CHECK(renderer.geometryDraws[1].blend == BlendMode::Max);
    CHECK(renderer.geometry.size() == 12);
    mask.end(renderer);

    mask.apply(renderer, view, 0.4f);
    REQUIRE(renderer.sprites.size() == 1);
    CHECK(renderer.sprites[0].blend == BlendMode::Normal);
    CHECK(renderer.sprites[0].texture == mask.target().texture.id);
    CHECK(renderer.sprites[0].tint.r == 0.0f);
    CHECK(renderer.sprites[0].tint.a == doctest::Approx(0.4f));
    mask.apply(renderer, view, 0.0f); // без силы — ничего
    CHECK(renderer.sprites.size() == 1);

    // Мягкие тени: размытие во вторую цель вдвое меньшего размера, на мир — она, на тот же прямоугольник.
    mask.soften(renderer, 3.0f);
    CHECK(renderer.filterDraws == 1);
    mask.apply(renderer, view, 1.0f);
    REQUIRE(renderer.sprites.size() == 2);
    CHECK(renderer.sprites[1].texture != mask.target().texture.id);
    CHECK(renderer.sprites[1].source.width == doctest::Approx((mask.target().width() + 1) / 2));
    CHECK(renderer.sprites[1].target.width == doctest::Approx(renderer.sprites[0].target.width));
    mask.release(renderer);
}
