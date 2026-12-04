// Раскладка и значки экранного геймпада — без окна и GPU.

#include <rccfrg/ui/virtual_gamepad.hpp>

#include <doctest/doctest.h>

#include <cmath>
#include <cstddef>

using namespace rccfrg;
using input::PadCircle;
using input::PadElement;

namespace {

// Телефон 2400×1080 при 400 dpi: 15,75 пикселя на миллиметр.
constexpr double kPpm = 400.0 / 25.4;

ui::VirtualGamepadScreen phone() {
    ui::VirtualGamepadScreen screen;
    screen.bounds = {0, 0, 2400, 1080};
    screen.pixelsPerMm = kPpm;
    screen.menuX = 100.0f;
    screen.menuY = 30.0f;
    return screen;
}

const PadCircle& at(const input::PadLayout& layout, PadElement element) {
    return layout[static_cast<std::size_t>(element)];
}

bool overlap(const PadCircle& a, const PadCircle& b) {
    return std::hypot(a.x - b.x, a.y - b.y) < a.radius + b.radius;
}

int alphaAt(const render::Image& image, int x, int y) {
    return image.pixels
        [(static_cast<std::size_t>(y) * static_cast<std::size_t>(image.width) + static_cast<std::size_t>(x)) * 4u + 3u];
}

} // namespace

TEST_CASE("Экранный геймпад: раскладка по умолчанию — миллиметры, углы экрана, без наложений") {
    const data::VirtualGamepadSettings settings;
    const input::PadLayout layout = ui::virtualGamepadLayout(phone(), settings);
    const PadCircle& dpad = at(layout, PadElement::DPad);
    CHECK(dpad.radius == doctest::Approx(10.0 * kPpm));
    CHECK(dpad.x == doctest::Approx(4.0 * kPpm + 10.0 * kPpm)); // 4 мм от левого края
    CHECK(dpad.y == doctest::Approx(1080.0 - 14.0 * kPpm)); // и от нижнего
    const PadCircle& ok = at(layout, PadElement::Ok);
    const PadCircle& cancel = at(layout, PadElement::Cancel);
    const PadCircle& dash = at(layout, PadElement::Dash);
    CHECK(ok.radius == doctest::Approx(5.0 * kPpm));
    CHECK(ok.y > cancel.y); // «действие» — нижняя
    CHECK(cancel.x > ok.x); // «отмена» — правая
    CHECK(dash.x < ok.x); // «бег» — левая
    CHECK(cancel.x + cancel.radius == doctest::Approx(2400.0 - 4.0 * kPpm));
    CHECK(ok.y + ok.radius == doctest::Approx(1080.0 - 4.0 * kPpm));
    const PadCircle& menu = at(layout, PadElement::Menu);
    CHECK(menu.x - menu.radius == doctest::Approx(100.0));
    CHECK(menu.y - menu.radius == doctest::Approx(30.0));
    for (std::size_t i = 0; i < input::kPadElementCount; ++i) {
        for (std::size_t j = i + 1; j < input::kPadElementCount; ++j) {
            CHECK_FALSE(overlap(layout[i], layout[j]));
        }
    }
}

TEST_CASE("Экранный геймпад: вырез камеры слева и справа обходится") {
    ui::VirtualGamepadScreen screen = phone();
    screen.deviceSafeArea = render::PixelRect{120, 0, 2160, 1080};
    const input::PadLayout layout = ui::virtualGamepadLayout(screen, {});
    CHECK(at(layout, PadElement::DPad).x == doctest::Approx(120.0 + 14.0 * kPpm));
    const PadCircle& cancel = at(layout, PadElement::Cancel);
    CHECK(cancel.x + cancel.radius == doctest::Approx(2280.0 - 4.0 * kPpm));
}

TEST_CASE("Экранный геймпад: размер всего геймпада, место и размер элемента из настроек") {
    data::VirtualGamepadSettings settings;
    settings.size = 1.2;
    settings.elements[static_cast<std::size_t>(PadElement::Ok)] = {0.5, 0.25, 1.5};
    settings.elements[static_cast<std::size_t>(PadElement::Dash)].scale = 0.6;
    const input::PadLayout layout = ui::virtualGamepadLayout(phone(), settings);
    CHECK(at(layout, PadElement::DPad).radius == doctest::Approx(12.0 * kPpm));
    const PadCircle& ok = at(layout, PadElement::Ok);
    CHECK(ok.x == doctest::Approx(1200.0));
    CHECK(ok.y == doctest::Approx(270.0));
    CHECK(ok.radius == doctest::Approx(5.0 * 1.2 * 1.5 * kPpm));
    const PadCircle& dash = at(layout, PadElement::Dash);
    const PadCircle place = ui::defaultPadCircle(phone(), settings, PadElement::Dash);
    CHECK(dash.x == doctest::Approx(place.x)); // на своём месте, только меньше
    CHECK(dash.radius == doctest::Approx(place.radius * 0.6));

    // Место у самого края — элемент всё равно целиком на экране.
    settings.elements[static_cast<std::size_t>(PadElement::DPad)] = {0.0, 1.0, 1.0};
    const PadCircle corner = at(ui::virtualGamepadLayout(phone(), settings), PadElement::DPad);
    CHECK(corner.x == doctest::Approx(corner.radius));
    CHECK(corner.y == doctest::Approx(1080.0 - corner.radius));
}

TEST_CASE("Экранный геймпад: непрозрачность по настройке, нажатый ярче") {
    CHECK(ui::virtualGamepadOpacity(50, false) == doctest::Approx(0.5f));
    CHECK(ui::virtualGamepadOpacity(50, true) == doctest::Approx(0.85f));
    CHECK(ui::virtualGamepadOpacity(10, true) == doctest::Approx(1.0f));
    CHECK(ui::virtualGamepadOpacity(90, false) == doctest::Approx(0.1f));
}

TEST_CASE("Экранный геймпад: значки рисует движок — круг, кольцо, стрелки") {
    constexpr int kCell = 64;
    const render::Image art = ui::makeVirtualGamepadArt(kCell);
    REQUIRE(art.width == kCell * 4);
    REQUIRE(art.height == kCell * 3);
    const auto cell = [](ui::PadArt which) {
        const int index = static_cast<int>(which);
        return std::pair{(index % 4) * kCell, (index / 4) * kCell};
    };
    const auto [discX, discY] = cell(ui::PadArt::Disc);
    CHECK(alphaAt(art, discX + kCell / 2, discY + kCell / 2) == 255); // круг залит
    CHECK(alphaAt(art, discX, discY) == 0); // угол ячейки пуст
    const auto [ringX, ringY] = cell(ui::PadArt::Ring);
    CHECK(alphaAt(art, ringX + kCell / 2, ringY + kCell / 2) == 0); // кольцо — пустое внутри
    CHECK(alphaAt(art, ringX + kCell / 2, ringY + 2) > 128);
    const auto [upX, upY] = cell(ui::PadArt::ArrowUp);
    CHECK(alphaAt(art, upX + kCell / 2, upY + kCell / 5) > 128); // стрелка вверх — у верхнего края
    CHECK(alphaAt(art, upX + kCell / 2, upY + kCell * 4 / 5) == 0);
    const auto [menuX, menuY] = cell(ui::PadArt::Menu);
    CHECK(alphaAt(art, menuX + kCell / 2, menuY + kCell / 2) > 128); // средняя черта «≡»
}
