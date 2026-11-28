#include <vibeen/render/renderer.hpp>

#include <doctest/doctest.h>

using vibeen::render::decodePng;
using vibeen::render::encodePng;
using vibeen::render::Image;

TEST_CASE("PNG: кодирование и декодирование дают те же пиксели") {
    Image image;
    image.width = 3;
    image.height = 2;
    image.pixels = {
        255, 0,   0,   255, 0,   255, 0,   255, 0,  0,  255, 255, //
        10,  20,  30,  40,  0,   0,   0,   0,   99, 98, 97,  255,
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
