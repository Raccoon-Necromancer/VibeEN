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

TEST_CASE("PNG: сторона больше kMaxImageSide отклоняется, ровно kMaxImageSide — декодируется") {
    // Настоящие PNG, которые stb_image декодирует сам: отклонить их может только проверка стороны в
    // decodePng. Подделанный заголовок IHDR тут не годится: RGBA 30000×30000 stb отклоняет и без неё (свой
    // предел — 1 ГиБ данных), а 16385×1 с данными одного пикселя — за нехваткой пикселей.
    const auto blank = [](int width, int height) {
        Image image;
        image.width = width;
        image.height = height;
        image.pixels.assign(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4u, 255);
        std::vector<std::uint8_t> png = encodePng(image);
        REQUIRE_FALSE(png.empty());
        return png;
    };
    CHECK_FALSE(decodePng(blank(kMaxImageSide + 1, 1)).has_value());
    CHECK_FALSE(decodePng(blank(1, kMaxImageSide + 1)).has_value());

    const auto wide = decodePng(blank(kMaxImageSide, 1));
    REQUIRE(wide.has_value());
    CHECK(wide->width == kMaxImageSide);
    CHECK(wide->height == 1);
    const auto tall = decodePng(blank(1, kMaxImageSide));
    REQUIRE(tall.has_value());
    CHECK(tall->width == 1);
    CHECK(tall->height == kMaxImageSide);
}
