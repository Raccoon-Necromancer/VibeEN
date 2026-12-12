#include <rccfrg/render/filters.hpp>

#include <doctest/doctest.h>

using namespace rccfrg::render;

namespace {

void requireColor(Color actual, Color expected) {
    CHECK(actual.r == doctest::Approx(expected.r).epsilon(1e-4));
    CHECK(actual.g == doctest::Approx(expected.g).epsilon(1e-4));
    CHECK(actual.b == doctest::Approx(expected.b).epsilon(1e-4));
    CHECK(actual.a == doctest::Approx(expected.a).epsilon(1e-4));
}

} // namespace

TEST_CASE("Матрица тона: сдвиг каналов и серость") {
    CHECK(toneMatrix({}).isIdentity());
    const Color color{0.5f, 0.25f, 1.0f, 0.8f};
    // Сдвиг на 51 из 255 = 0,2; прозрачность не меняется, результат зажат в [0, 1].
    requireColor(toneMatrix({51.0f, -51.0f, 51.0f, 0.0f}).apply(color), {0.7f, 0.05f, 1.0f, 0.8f});
    // Полная серость — яркость Rec. 601 во всех каналах.
    const float luma = 0.299f * 0.5f + 0.587f * 0.25f + 0.114f * 1.0f;
    requireColor(toneMatrix({0.0f, 0.0f, 0.0f, 255.0f}).apply(color), {luma, luma, luma, 0.8f});
    // Сначала серость, затем сдвиг.
    requireColor(toneMatrix({-25.5f, 0.0f, 0.0f, 255.0f}).apply(color), {luma - 0.1f, luma, luma, 0.8f});
}

TEST_CASE("Матрица цвета: композиция then и переход тона") {
    const ColorMatrix gray = grayscaleMatrix(1.0f);
    const ColorMatrix bright = brightnessMatrix(0.5f);
    const Color color{0.2f, 0.6f, 0.4f, 1.0f};
    requireColor(gray.then(bright).apply(color), bright.apply(gray.apply(color)));
    requireColor(ColorMatrix::identity().then(sepiaMatrix(0.0f)).apply(color), color);

    const Tone from{0.0f, 0.0f, 0.0f, 0.0f};
    const Tone to{-68.0f, -68.0f, 0.0f, 68.0f};
    CHECK(Tone::lerp(from, to, 0.0f) == from);
    CHECK(Tone::lerp(from, to, 1.0f) == to);
    CHECK(Tone::lerp(from, to, 0.5f).red == doctest::Approx(-34.0f));
}
