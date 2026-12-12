#include <rccfrg/core/file.hpp>
#include <rccfrg/render/canvas.hpp>
#include <rccfrg/render/font.hpp>

#include <doctest/doctest.h>

#include <array>
#include <cstdint>
#include <string>

using namespace rccfrg::render;

namespace {

Image blank(int width, int height) {
    Image image;
    image.width = width;
    image.height = height;
    image.pixels.assign(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4u, 0);
    return image;
}

std::array<std::uint8_t, 4> bytesAt(const Image& image, int x, int y) {
    const std::size_t i =
        (static_cast<std::size_t>(y) * static_cast<std::size_t>(image.width) + static_cast<std::size_t>(x)) * 4u;
    return {image.pixels[i], image.pixels[i + 1], image.pixels[i + 2], image.pixels[i + 3]};
}

using Bytes = std::array<std::uint8_t, 4>;

} // namespace

TEST_CASE("Canvas: заливка прямоугольника — целые края точно, дробные — частичным покрытием") {
    Image image = blank(8, 4);
    Canvas canvas(image);
    canvas.fillRect({1.0f, 1.0f, 3.0f, 2.0f}, Color::rgba8(255, 0, 0));
    CHECK(bytesAt(image, 0, 0) == Bytes{0, 0, 0, 0});
    CHECK(bytesAt(image, 1, 1) == Bytes{255, 0, 0, 255});
    CHECK(bytesAt(image, 3, 2) == Bytes{255, 0, 0, 255});
    CHECK(bytesAt(image, 4, 1) == Bytes{0, 0, 0, 0});
    // Половина пикселя (5,5 … 6) — прозрачность 128.
    canvas.fillRect({5.5f, 0.0f, 1.0f, 1.0f}, Color::rgba8(0, 0, 255));
    CHECK(bytesAt(image, 5, 0) == Bytes{0, 0, 255, 128});
    CHECK(bytesAt(image, 6, 0) == Bytes{0, 0, 255, 128});
}

TEST_CASE("Canvas: смешивание по прозрачности поверх непрозрачного") {
    Image image = blank(2, 1);
    Canvas canvas(image);
    canvas.clear(Color::rgba8(0, 0, 0));
    canvas.fillRect({0.0f, 0.0f, 2.0f, 1.0f}, {1.0f, 1.0f, 1.0f, 0.5f});
    CHECK(bytesAt(image, 0, 0) == Bytes{128, 128, 128, 255});
    // Поверх прозрачного цвет не темнеет, прозрачность — 0,5.
    Image empty = blank(1, 1);
    Canvas overEmpty(empty);
    overEmpty.fillRect({0.0f, 0.0f, 1.0f, 1.0f}, {1.0f, 1.0f, 1.0f, 0.5f});
    CHECK(bytesAt(empty, 0, 0) == Bytes{255, 255, 255, 128});
}

TEST_CASE("Canvas: рамка и круг симметричны") {
    Image image = blank(10, 10);
    Canvas canvas(image);
    canvas.stroke({0.0f, 0.0f, 10.0f, 10.0f}, 1.0f, Color::rgba8(0, 255, 0));
    CHECK(bytesAt(image, 0, 5) == Bytes{0, 255, 0, 255});
    CHECK(bytesAt(image, 9, 9) == Bytes{0, 255, 0, 255});
    CHECK(bytesAt(image, 5, 5) == Bytes{0, 0, 0, 0});

    Image circle = blank(16, 16);
    Canvas round(circle);
    round.fillCircle(8.0f, 8.0f, 6.0f, Color::rgba8(255, 255, 255), 1.0f);
    CHECK(bytesAt(circle, 8, 8) == Bytes{255, 255, 255, 255});
    CHECK(bytesAt(circle, 0, 0)[3] == 0);
    for (int y = 0; y < 16; ++y) {
        for (int x = 0; x < 16; ++x) {
            CHECK(bytesAt(circle, x, y) == bytesAt(circle, 15 - x, y));
            CHECK(bytesAt(circle, x, y) == bytesAt(circle, y, x));
        }
    }
}

TEST_CASE("Canvas: градиенты — концы равны ключам, середина между ними") {
    const std::array<GradientStop, 2> stops{{{0.0f, Color::rgba8(0, 0, 0)}, {1.0f, Color::rgba8(255, 255, 255)}}};
    CHECK(gradientAt(stops, -1.0f).r == 0.0f);
    CHECK(gradientAt(stops, 2.0f).r == 1.0f);
    CHECK(gradientAt(stops, 0.5f).g == doctest::Approx(0.5f));

    Image image = blank(256, 1);
    Canvas canvas(image);
    canvas.linearGradient({0.0f, 0.0f, 256.0f, 1.0f}, 0.0f, 0.0f, 256.0f, 0.0f, stops);
    CHECK(bytesAt(image, 0, 0) == Bytes{0, 0, 0, 255});
    CHECK(bytesAt(image, 255, 0) == Bytes{255, 255, 255, 255}); // середина пикселя: 255,5 / 256 · 255 ≈ 254,5
    for (int x = 1; x < 256; ++x) {
        CHECK(bytesAt(image, x, 0)[0] >= bytesAt(image, x - 1, 0)[0]);
    }

    Image radial = blank(9, 9);
    Canvas rad(radial);
    rad.radialGradient({0.0f, 0.0f, 9.0f, 9.0f}, 4.5f, 4.5f, 4.5f, stops);
    CHECK(bytesAt(radial, 4, 4) == Bytes{0, 0, 0, 255});
    CHECK(bytesAt(radial, 0, 4)[0] > 200);
}

TEST_CASE("Canvas: копия с масштабом — ближайший сосед и билинейно") {
    Image source = blank(2, 1);
    Canvas paint(source);
    paint.fillRect({0.0f, 0.0f, 1.0f, 1.0f}, Color::rgba8(255, 0, 0));
    paint.fillRect({1.0f, 0.0f, 1.0f, 1.0f}, Color::rgba8(0, 0, 255));

    Image nearest = blank(4, 2);
    Canvas a(nearest);
    a.blit(source, {0.0f, 0.0f, 2.0f, 1.0f}, {0.0f, 0.0f, 4.0f, 2.0f}, 1.0f, false);
    CHECK(bytesAt(nearest, 0, 0) == Bytes{255, 0, 0, 255});
    CHECK(bytesAt(nearest, 1, 1) == Bytes{255, 0, 0, 255});
    CHECK(bytesAt(nearest, 2, 0) == Bytes{0, 0, 255, 255});

    Image smooth = blank(4, 1);
    Canvas b(smooth);
    b.blit(source, {0.0f, 0.0f, 2.0f, 1.0f}, {0.0f, 0.0f, 4.0f, 1.0f}, 1.0f, true);
    CHECK(bytesAt(smooth, 0, 0) == Bytes{255, 0, 0, 255}); // край — без соседа
    CHECK(bytesAt(smooth, 1, 0) == Bytes{191, 0, 64, 255}); // три четверти красного
    // Прозрачность копии.
    Image faded = blank(2, 1);
    Canvas c(faded);
    c.blit(source, {0.0f, 0.0f, 2.0f, 1.0f}, {0.0f, 0.0f, 2.0f, 1.0f}, 0.5f, false);
    CHECK(bytesAt(faded, 0, 0) == Bytes{255, 0, 0, 128});
}

TEST_CASE("Canvas: текст рисуется глифами шрифта, с переносом и тенью") {
    auto bytes = rccfrg::core::readFile(RCCFRG_TEST_FONT);
    REQUIRE(bytes.has_value());
    std::string error;
    auto font = Font::load(std::move(*bytes), error);
    REQUIRE(font != nullptr);

    Image image = blank(200, 80);
    Canvas canvas(image);
    TextStyle style;
    style.pixelSize = 20;
    style.color = Color::rgba8(255, 255, 255);
    const TextSize size = canvas.drawText(*font, "Луг", 10.0f, 10.0f, style);
    CHECK(size.width == doctest::Approx(font->width("Луг", 20)));
    // Пиксели есть только внутри прямоугольника текста.
    int inked = 0;
    for (int y = 0; y < image.height; ++y) {
        for (int x = 0; x < image.width; ++x) {
            if (bytesAt(image, x, y)[3] != 0) {
                ++inked;
                CHECK(x >= 9);
                CHECK(static_cast<float>(x) <= 11.0f + size.width);
                CHECK(y >= 9);
                CHECK(static_cast<float>(y) <= 11.0f + size.height);
            }
        }
    }
    CHECK(inked > 30);

    // Повтор даёт те же байты; с переносом — две строки, высота больше.
    Image again = blank(200, 80);
    Canvas second(again);
    second.drawText(*font, "Луг", 10.0f, 10.0f, style);
    CHECK(again.pixels == image.pixels);
    Image wrapped = blank(200, 80);
    Canvas third(wrapped);
    const TextSize twoLines = third.drawText(*font, "Луговая поляна", 0.0f, 0.0f, style, 90.0f);
    CHECK(twoLines.height > size.height * 1.5f);
    // Тень темнее текста и сдвинута.
    Image shadowed = blank(200, 80);
    Canvas fourth(shadowed);
    style.shadow = true;
    fourth.drawText(*font, "Луг", 10.0f, 10.0f, style);
    CHECK(shadowed.pixels != image.pixels);
}

TEST_CASE("Текстуры по умолчанию: размеры, имена и мягкий край") {
    for (int i = 0; i < kDefaultTextureCount; ++i) {
        const auto kind = static_cast<DefaultTexture>(i);
        CHECK(defaultTextureFromName(defaultTextureName(kind)) == kind);
        const Image image = makeDefaultImage(kind, 32);
        CHECK(image.height == 32);
        CHECK(image.pixels.size() == static_cast<std::size_t>(image.width) * 32u * 4u);
        if (kind != DefaultTexture::Drop) {
            CHECK(image.width == 32);
            CHECK(bytesAt(image, 16, 16)[3] > 128); // центр плотный
            CHECK(bytesAt(image, 0, 0)[3] < 16); // угол почти прозрачный
        }
    }
    CHECK_FALSE(defaultTextureFromName("нет такой").has_value());
}
