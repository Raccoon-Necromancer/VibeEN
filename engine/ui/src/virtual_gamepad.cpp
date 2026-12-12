#include <rccfrg/ui/virtual_gamepad.hpp>

#include <rccfrg/core/log.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <utility>

namespace rccfrg::ui {

namespace {

using input::PadCircle;
using input::PadElement;

constexpr int kArtColumns = 4;
constexpr int kArtRows = 3;
constexpr int kArtCell = 192; // пикселей на ячейку: крестовина на телефоне — около 300 пикселей

struct Bounds {
    double left = 0.0;
    double top = 0.0;
    double right = 0.0;
    double bottom = 0.0;
};

// Область для элементов: область вывода без выреза камеры слева и справа (сверху и снизу у
// альбомного телефона — зоны жестов, а не вырез: геймпад их не обходит, как и окна интерфейса).
Bounds usable(const VirtualGamepadScreen& screen) {
    const render::PixelRect& b = screen.bounds;
    Bounds result{static_cast<double>(b.x), static_cast<double>(b.y), static_cast<double>(b.x + b.width),
                  static_cast<double>(b.y + b.height)};
    if (screen.deviceSafeArea) {
        const render::PixelRect& safe = *screen.deviceSafeArea;
        result.left = std::max(result.left, static_cast<double>(safe.x));
        result.right = std::min(result.right, static_cast<double>(safe.x + safe.width));
        if (result.right <= result.left) {
            result.left = b.x;
            result.right = b.x + b.width;
        }
    }
    return result;
}

double diameterMm(PadElement element) noexcept {
    switch (element) {
    case PadElement::DPad:
        return kPadDPadMm;
    case PadElement::Menu:
        return kPadMenuMm;
    default:
        return kPadButtonMm;
    }
}

// --- значки: поля расстояний в долях ячейки (−1…1, y вниз) ---------------------------------

struct Point {
    double x = 0.0;
    double y = 0.0;
};

double segmentDistance(Point p, Point a, Point b) {
    const double abx = b.x - a.x;
    const double aby = b.y - a.y;
    const double t = std::clamp(((p.x - a.x) * abx + (p.y - a.y) * aby) / (abx * abx + aby * aby), 0.0, 1.0);
    return std::hypot(p.x - a.x - abx * t, p.y - a.y - aby * t);
}

// Ломаная толщиной width (полуширина — width / 2).
double polyline(Point p, std::initializer_list<Point> points, double width) {
    double best = 1e9;
    for (auto it = points.begin(); it != points.end() && it + 1 != points.end(); ++it) {
        best = std::min(best, segmentDistance(p, it[0], it[1]));
    }
    return best - width / 2.0;
}

double box(Point p, double halfWidth, double halfHeight, double radius) {
    const double qx = std::abs(p.x) - halfWidth + radius;
    const double qy = std::abs(p.y) - halfHeight + radius;
    return std::hypot(std::max(qx, 0.0), std::max(qy, 0.0)) + std::min(std::max(qx, qy), 0.0) - radius;
}

// Треугольник: расстояние со знаком (внутри — меньше нуля).
double triangle(Point p, Point a, Point b, Point c) {
    const auto edge = [&](Point from, Point to) {
        // Расстояние до прямой ребра со знаком: снаружи (справа по обходу) — больше нуля.
        const double ex = to.x - from.x;
        const double ey = to.y - from.y;
        return ((p.x - from.x) * ey - (p.y - from.y) * ex) / std::hypot(ex, ey);
    };
    // Обход по часовой стрелке на экране (y вниз).
    return std::max({edge(a, b), edge(b, c), edge(c, a)});
}

double artDistance(PadArt art, Point p) {
    constexpr double kStroke = 0.17;
    switch (art) {
    case PadArt::Disc:
        return std::hypot(p.x, p.y) - 0.95;
    case PadArt::Ring:
        return std::abs(std::hypot(p.x, p.y) - 0.9) - 0.05;
    case PadArt::Check:
        return polyline(p, {{-0.42, 0.02}, {-0.12, 0.32}, {0.44, -0.3}}, kStroke);
    case PadArt::Cross:
        return std::min(polyline(p, {{-0.32, -0.32}, {0.32, 0.32}}, kStroke),
                        polyline(p, {{-0.32, 0.32}, {0.32, -0.32}}, kStroke));
    case PadArt::Dash:
        return std::min(polyline(p, {{-0.44, -0.32}, {-0.12, 0.0}, {-0.44, 0.32}}, kStroke),
                        polyline(p, {{0.0, -0.32}, {0.32, 0.0}, {0.0, 0.32}}, kStroke));
    case PadArt::Menu:
        return std::min({polyline(p, {{-0.38, -0.28}, {0.38, -0.28}}, kStroke * 0.85),
                         polyline(p, {{-0.38, 0.0}, {0.38, 0.0}}, kStroke * 0.85),
                         polyline(p, {{-0.38, 0.28}, {0.38, 0.28}}, kStroke * 0.85)});
    case PadArt::Plus:
        return std::min(box(p, 0.27, 0.8, 0.1), box(p, 0.8, 0.27, 0.1));
    case PadArt::ArrowUp:
        return triangle(p, {0.0, -0.72}, {0.17, -0.46}, {-0.17, -0.46});
    case PadArt::ArrowRight:
        return triangle(p, {0.72, 0.0}, {0.46, 0.17}, {0.46, -0.17});
    case PadArt::ArrowDown:
        return triangle(p, {0.0, 0.72}, {-0.17, 0.46}, {0.17, 0.46});
    case PadArt::ArrowLeft:
        return triangle(p, {-0.72, 0.0}, {-0.46, -0.17}, {-0.46, 0.17});
    case PadArt::Count:
        break;
    }
    return 1.0;
}

render::Color mix(render::Color color, float alpha) noexcept {
    color.a *= alpha;
    return color;
}

constexpr render::Color kLight{1.0f, 1.0f, 1.0f, 1.0f};
constexpr render::Color kDark{0.06f, 0.07f, 0.1f, 1.0f};
constexpr render::Color kAccent{1.0f, 0.84f, 0.37f, 1.0f};

} // namespace

double padArtDistance(PadArt art, double x, double y) {
    return artDistance(art, {x, y});
}

input::PadCircle defaultPadCircle(const VirtualGamepadScreen& screen, const data::VirtualGamepadSettings& settings,
                                  PadElement element) {
    const Bounds area = usable(screen);
    const double unit = screen.pixelsPerMm * settings.size; // пикселей на «миллиметр» геймпада
    const double edge = kPadEdgeMm * screen.pixelsPerMm;
    const double dpad = kPadDPadMm / 2.0 * unit;
    const double button = kPadButtonMm / 2.0 * unit;
    const double spacing = kPadSpacingMm * unit;
    const double clusterX = area.right - edge - button - spacing;
    const double clusterY = area.bottom - edge - button - spacing;
    Point center;
    switch (element) {
    case PadElement::DPad:
        center = {area.left + edge + dpad, area.bottom - edge - dpad};
        break;
    case PadElement::Ok:
        center = {clusterX, clusterY + spacing};
        break;
    case PadElement::Cancel:
        center = {clusterX + spacing, clusterY};
        break;
    case PadElement::Dash:
        center = {clusterX - spacing, clusterY};
        break;
    default: {
        const double menu = kPadMenuMm / 2.0 * unit;
        center = {screen.menuX + menu, screen.menuY + menu};
        break;
    }
    }
    return {static_cast<float>(center.x), static_cast<float>(center.y),
            static_cast<float>(diameterMm(element) / 2.0 * unit)};
}

input::PadLayout virtualGamepadLayout(const VirtualGamepadScreen& screen,
                                      const data::VirtualGamepadSettings& settings) {
    input::PadLayout layout{};
    const render::PixelRect& b = screen.bounds;
    for (std::size_t i = 0; i < input::kPadElementCount; ++i) {
        const auto element = static_cast<PadElement>(i);
        PadCircle circle = defaultPadCircle(screen, settings, element);
        const data::PadPlacement& placement = settings.elements[i];
        circle.radius *= static_cast<float>(placement.scale);
        if (placement.placed()) {
            circle.x = static_cast<float>(b.x + placement.x * b.width);
            circle.y = static_cast<float>(b.y + placement.y * b.height);
        }
        // Элемент целиком на экране (окно могли повернуть или уменьшить после правки).
        const float radius =
            std::min({circle.radius, static_cast<float>(b.width) / 2.0f, static_cast<float>(b.height) / 2.0f});
        circle.x = std::clamp(circle.x, static_cast<float>(b.x) + radius, static_cast<float>(b.x + b.width) - radius);
        circle.y = std::clamp(circle.y, static_cast<float>(b.y) + radius, static_cast<float>(b.y + b.height) - radius);
        layout[i] = circle;
    }
    return layout;
}

float virtualGamepadOpacity(int transparency, bool pressed) noexcept {
    const float base = 1.0f - static_cast<float>(std::clamp(transparency, 0, 100)) / 100.0f;
    return pressed ? std::min(1.0f, base + 0.35f) : base;
}

render::Image makeVirtualGamepadArt(int cell) {
    render::Image image;
    image.width = cell * kArtColumns;
    image.height = cell * kArtRows;
    image.pixels.assign(static_cast<std::size_t>(image.width) * static_cast<std::size_t>(image.height) * 4u, 0);
    const double half = static_cast<double>(cell) / 2.0;
    for (int index = 0; index < static_cast<int>(PadArt::Count); ++index) {
        const int originX = (index % kArtColumns) * cell;
        const int originY = (index / kArtColumns) * cell;
        for (int y = 0; y < cell; ++y) {
            for (int x = 0; x < cell; ++x) {
                const Point p{(x + 0.5 - half) / half, (y + 0.5 - half) / half};
                // Сглаживание на один пиксель: расстояние в долях ячейки → в пиксели.
                const double distance = artDistance(static_cast<PadArt>(index), p) * half;
                const double alpha = std::clamp(0.5 - distance, 0.0, 1.0);
                const std::size_t offset =
                    (static_cast<std::size_t>(originY + y) * static_cast<std::size_t>(image.width) +
                     static_cast<std::size_t>(originX + x)) *
                    4u;
                image.pixels[offset] = 255;
                image.pixels[offset + 1] = 255;
                image.pixels[offset + 2] = 255;
                image.pixels[offset + 3] = static_cast<std::uint8_t>(std::lround(alpha * 255.0));
            }
        }
    }
    return image;
}

bool VirtualGamepad::ensureArt(render::Renderer& renderer) {
    if (m_art.valid()) {
        return true;
    }
    if (m_artFailed) {
        return false;
    }
    m_cell = kArtCell;
    m_art = renderer.createTexture(makeVirtualGamepadArt(m_cell), render::TextureFilter::Linear);
    if (!m_art.valid()) {
        m_artFailed = true;
        RCCFRG_LOG_WARN("ui", "Экранный геймпад: не удалось создать текстуру значков");
        return false;
    }
    return true;
}

void VirtualGamepad::drawArt(render::Renderer& renderer, PadArt art, const render::RectF& target,
                             render::Color tint) const {
    const int index = static_cast<int>(art);
    const render::RectF source{static_cast<float>((index % kArtColumns) * m_cell),
                               static_cast<float>((index / kArtColumns) * m_cell), static_cast<float>(m_cell),
                               static_cast<float>(m_cell)};
    renderer.drawSprite(m_art, source, target, tint);
}

void VirtualGamepad::drawElement(render::Renderer& renderer, PadElement element, const PadCircle& circle, float opacity,
                                 bool pressed, input::Vec2 direction, bool selected) {
    if (circle.radius <= 0.0f || !ensureArt(renderer)) {
        return;
    }
    // Круг — в пикселях окна, проход UI — от угла области вывода.
    const render::PixelRect& output = renderer.viewport().output;
    const float x = circle.x - static_cast<float>(output.x);
    const float y = circle.y - static_cast<float>(output.y);
    const render::RectF target{x - circle.radius, y - circle.radius, circle.radius * 2.0f, circle.radius * 2.0f};
    const bool lit = pressed && element != PadElement::DPad;
    drawArt(renderer, PadArt::Disc, target, lit ? mix(kAccent, opacity * 0.75f) : mix(kDark, opacity * 0.6f));
    drawArt(renderer, PadArt::Ring, target, mix(selected ? kAccent : kLight, selected ? 1.0f : opacity));
    if (selected) {
        // Выбранный в правке — второе, внешнее кольцо.
        const float grow = std::max(3.0f, circle.radius * 0.12f);
        drawArt(renderer, PadArt::Ring,
                {target.x - grow, target.y - grow, target.width + grow * 2.0f, target.height + grow * 2.0f}, kAccent);
    }
    switch (element) {
    case PadElement::DPad: {
        drawArt(renderer, PadArt::Plus, target, mix(kLight, opacity * 0.3f));
        const std::array<std::pair<PadArt, bool>, 4> arrows = {{{PadArt::ArrowUp, direction.y < 0.0f},
                                                                {PadArt::ArrowRight, direction.x > 0.0f},
                                                                {PadArt::ArrowDown, direction.y > 0.0f},
                                                                {PadArt::ArrowLeft, direction.x < 0.0f}}};
        for (const auto& [art, on] : arrows) {
            drawArt(renderer, art, target, on ? mix(kAccent, std::min(1.0f, opacity + 0.35f)) : mix(kLight, opacity));
        }
        break;
    }
    case PadElement::Ok:
        drawArt(renderer, PadArt::Check, target, mix(lit ? kDark : kLight, opacity));
        break;
    case PadElement::Cancel:
        drawArt(renderer, PadArt::Cross, target, mix(lit ? kDark : kLight, opacity));
        break;
    case PadElement::Dash:
        drawArt(renderer, PadArt::Dash, target, mix(lit ? kDark : kLight, opacity));
        break;
    default:
        drawArt(renderer, PadArt::Menu, target, mix(lit ? kDark : kLight, opacity));
        break;
    }
}

void VirtualGamepad::draw(render::Renderer& renderer, const input::Input& input, int transparency) {
    if (!input.virtualPadVisible() || input.virtualPadEditing()) {
        return;
    }
    renderer.beginUi();
    renderer.resetClip();
    const input::PadLayout& layout = input.virtualPadLayout();
    for (std::size_t i = 0; i < input::kPadElementCount; ++i) {
        const auto element = static_cast<PadElement>(i);
        const bool pressed = input.virtualPadPressed(element);
        drawElement(renderer, element, layout[i], virtualGamepadOpacity(transparency, pressed), pressed,
                    element == PadElement::DPad ? input.virtualPadDirection() : input::Vec2{});
    }
}

} // namespace rccfrg::ui
