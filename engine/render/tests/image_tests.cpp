#include <rccfrg/render/renderer.hpp>

#include <doctest/doctest.h>

using rccfrg::render::decodePng;
using rccfrg::render::encodePng;
using rccfrg::render::Image;
using rccfrg::render::kMaxImageSide;

TEST_CASE("PNG: кодирование и декодирование дают те же пиксели") {
    Image image;
    image.width = 3;
    image.height = 2;
    image.pixels = {
        255, 0,  0,  255, 0, 255, 0, 255, 0,  0,  255, 255, //
        10,  20, 30, 40,  0, 0,   0, 0,   99, 98, 97,  255,
    };

    const auto png = encodePng(image);
    REQUIRE_FALSE(png.empty());

    const auto decoded = decodePng(png);
    REQUIRE(decoded.has_value());
    CHECK(decoded->width == 3);
    CHECK(decoded->height == 2);
    CHECK(decoded->pixels == image.pixels);
}

TEST_CASE("PNG: мусор не декодируется, пустое изображение не кодируется") {
    const std::uint8_t garbage[] = {1, 2, 3, 4, 5};
    CHECK_FALSE(decodePng(garbage).has_value());
    CHECK(encodePng(Image{}).empty());
}

TEST_CASE("PNG: сторона больше kMaxImageSide отклоняется по заголовку, до выделения памяти") {
    Image image;
    image.width = 1;
    image.height = 1;
    image.pixels = {1, 2, 3, 255};
    std::vector<std::uint8_t> png = encodePng(image);
    REQUIRE(png.size() > 24);
    // IHDR: ширина — байты 16…19, высота — 20…23 (big-endian). 30000×30000 — 3,6 ГБ пикселей.
    const auto put = [&](std::size_t at, std::uint32_t value) {
        for (int i = 0; i < 4; ++i) {
            png[at + static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(value >> (24 - 8 * i));
        }
    };
    put(16, 30000);
    put(20, 30000);
    CHECK_FALSE(decodePng(png).has_value());
    put(16, static_cast<std::uint32_t>(kMaxImageSide) + 1);
    put(20, 1);
    CHECK_FALSE(decodePng(png).has_value());
}
