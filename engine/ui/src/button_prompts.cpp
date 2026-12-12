#include <rccfrg/ui/button_prompts.hpp>

#include <rccfrg/core/file.hpp>
#include <rccfrg/core/log.hpp>
#include <rccfrg/render/font.hpp>
#include <rccfrg/render/resources.hpp>
#include <rccfrg/ui/virtual_gamepad.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <initializer_list>
#include <stdexcept>
#include <utility>

namespace rccfrg::ui {

namespace {

using input::PadButton;

// --- текстура форм и знаков: поле расстояний, клетки kArtCell × kArtCell ----------------------------------------

constexpr int kArtCell = 64;
constexpr int kArtColumns = 8;
constexpr double kArtSpread = 8.0; // поле — столько пикселей клетки в обе стороны от контура (как у SDF-глифов)

enum class Art : std::uint8_t {
    Disc,
    Keycap,
    Pill,
    Dpad,
    Ring,
    LetterA,
    LetterB,
    LetterX,
    LetterY,
    PsCross,
    PsCircle,
    PsSquare,
    PsTriangle,
    DotSouth,
    DotEast,
    DotWest,
    DotNorth,
    Plus,
    Minus,
    Lines,
    View,
    Check,
    Cross,
    Dash,
    TriUp,
    TriRight,
    TriDown,
    TriLeft,
    KeyUp,
    KeyRight,
    KeyDown,
    KeyLeft,
    TouchPlus,
    Count
};

constexpr int kArtRows = (static_cast<int>(Art::Count) + kArtColumns - 1) / kArtColumns;

struct Point {
    double x = 0.0;
    double y = 0.0;
};

double segment(Point p, Point a, Point b) {
    const double abx = b.x - a.x;
    const double aby = b.y - a.y;
    const double t = std::clamp(((p.x - a.x) * abx + (p.y - a.y) * aby) / (abx * abx + aby * aby), 0.0, 1.0);
    return std::hypot(p.x - a.x - abx * t, p.y - a.y - aby * t);
}

double polyline(Point p, std::initializer_list<Point> points) {
    double best = 1e9;
    for (auto it = points.begin(); it != points.end() && it + 1 != points.end(); ++it) {
        best = std::min(best, segment(p, it[0], it[1]));
    }
    return best;
}

// Дуга окружности (центр c, радиус r) от угла from до to (радианы, y вниз: −π/2 — вверх).
double arc(Point p, Point c, double r, double from, double to) {
    const double angle = std::atan2(p.y - c.y, p.x - c.x);
    if (angle >= from && angle <= to) {
        return std::abs(std::hypot(p.x - c.x, p.y - c.y) - r);
    }
    const Point a{c.x + r * std::cos(from), c.y + r * std::sin(from)};
    const Point b{c.x + r * std::cos(to), c.y + r * std::sin(to)};
    return std::min(std::hypot(p.x - a.x, p.y - a.y), std::hypot(p.x - b.x, p.y - b.y));
}

double box(Point p, double halfWidth, double halfHeight, double radius) {
    const double qx = std::abs(p.x) - halfWidth + radius;
    const double qy = std::abs(p.y) - halfHeight + radius;
    return std::hypot(std::max(qx, 0.0), std::max(qy, 0.0)) + std::min(std::max(qx, qy), 0.0) - radius;
}

double triangle(Point p, Point a, Point b, Point c) {
    const auto edge = [&](Point from, Point to) {
        const double ex = to.x - from.x;
        const double ey = to.y - from.y;
        return ((p.x - from.x) * ey - (p.y - from.y) * ex) / std::hypot(ex, ey);
    };
    return std::max({edge(a, b), edge(b, c), edge(c, a)});
}

// Поворот точки на четверть оборота: знаки «вправо», «вниз», «влево» — из знака «вверх».
Point rotate(Point p, int quarters) {
    for (int i = 0; i < quarters; ++i) {
        p = {p.y, -p.x};
    }
    return p;
}

constexpr double kLetterStroke = 0.15;
constexpr double kSymbolStroke = 0.13;

double keyArrow(Point p) {
    return std::min(segment(p, {0.0, 0.34}, {0.0, -0.3}), polyline(p, {{-0.24, -0.06}, {0.0, -0.34}, {0.24, -0.06}})) -
           kSymbolStroke / 2.0;
}

double dots(Point p, Point selected) {
    constexpr Point kPlaces[] = {{0.0, -0.45}, {0.45, 0.0}, {0.0, 0.45}, {-0.45, 0.0}};
    double best = 1e9;
    for (const Point place : kPlaces) {
        const double d = std::hypot(p.x - place.x, p.y - place.y);
        const bool filled = place.x == selected.x && place.y == selected.y;
        best = std::min(best, filled ? d - 0.19 : std::abs(d - 0.14) - 0.045);
    }
    return best;
}

double artDistance(Art art, Point p) {
    constexpr double kPi = 3.14159265358979323846;
    switch (art) {
    case Art::Disc:
        return std::hypot(p.x, p.y) - 0.9;
    case Art::Keycap:
        return box(p, 0.92, 0.84, 0.3);
    case Art::Pill:
        return box(p, 0.94, 0.74, 0.74);
    case Art::Dpad:
        return std::min(box(p, 0.32, 0.92, 0.14), box(p, 0.92, 0.32, 0.14));
    case Art::Ring:
        return padArtDistance(PadArt::Ring, p.x, p.y);
    case Art::LetterA:
        return std::min(polyline(p, {{-0.3, 0.42}, {0.0, -0.42}, {0.3, 0.42}}),
                        segment(p, {-0.18, 0.14}, {0.18, 0.14})) -
               kLetterStroke / 2.0;
    case Art::LetterB:
        return std::min({segment(p, {-0.24, -0.42}, {-0.24, 0.42}), segment(p, {-0.24, -0.42}, {0.03, -0.42}),
                         arc(p, {0.03, -0.21}, 0.21, -kPi / 2.0, kPi / 2.0), segment(p, {0.03, 0.0}, {-0.24, 0.0}),
                         segment(p, {-0.24, 0.0}, {0.07, 0.0}), arc(p, {0.07, 0.21}, 0.21, -kPi / 2.0, kPi / 2.0),
                         segment(p, {0.07, 0.42}, {-0.24, 0.42})}) -
               kLetterStroke / 2.0;
    case Art::LetterX:
        return std::min(segment(p, {-0.28, -0.42}, {0.28, 0.42}), segment(p, {-0.28, 0.42}, {0.28, -0.42})) -
               kLetterStroke / 2.0;
    case Art::LetterY:
        return std::min(polyline(p, {{-0.29, -0.42}, {0.0, -0.02}, {0.29, -0.42}}),
                        segment(p, {0.0, -0.02}, {0.0, 0.42})) -
               kLetterStroke / 2.0;
    case Art::PsCross:
        return std::min(segment(p, {-0.3, -0.3}, {0.3, 0.3}), segment(p, {-0.3, 0.3}, {0.3, -0.3})) -
               kSymbolStroke / 2.0;
    case Art::PsCircle:
        return std::abs(std::hypot(p.x, p.y) - 0.33) - kSymbolStroke / 2.0;
    case Art::PsSquare:
        return std::abs(box(p, 0.31, 0.31, 0.03)) - kSymbolStroke / 2.0;
    case Art::PsTriangle:
        return std::abs(triangle(p, {0.0, -0.38}, {0.38, 0.28}, {-0.38, 0.28})) - kSymbolStroke / 2.0;
    case Art::DotSouth:
        return dots(p, {0.0, 0.45});
    case Art::DotEast:
        return dots(p, {0.45, 0.0});
    case Art::DotWest:
        return dots(p, {-0.45, 0.0});
    case Art::DotNorth:
        return dots(p, {0.0, -0.45});
    case Art::Plus:
        return std::min(box(p, 0.38, 0.09, 0.03), box(p, 0.09, 0.38, 0.03));
    case Art::Minus:
        return box(p, 0.38, 0.09, 0.03);
    case Art::Lines:
        return std::min({segment(p, {-0.32, -0.24}, {0.32, -0.24}), segment(p, {-0.32, 0.0}, {0.32, 0.0}),
                         segment(p, {-0.32, 0.24}, {0.32, 0.24})}) -
               kSymbolStroke / 2.0;
    case Art::View:
        return std::min(std::abs(box({p.x + 0.08, p.y + 0.08}, 0.22, 0.17, 0.05)),
                        std::abs(box({p.x - 0.08, p.y - 0.08}, 0.22, 0.17, 0.05))) -
               0.05;
    case Art::Check:
        return padArtDistance(PadArt::Check, p.x, p.y);
    case Art::Cross:
        return padArtDistance(PadArt::Cross, p.x, p.y);
    case Art::Dash:
        return padArtDistance(PadArt::Dash, p.x, p.y);
    case Art::TriUp:
        return padArtDistance(PadArt::ArrowUp, p.x, p.y);
    case Art::TriRight:
        return padArtDistance(PadArt::ArrowRight, p.x, p.y);
    case Art::TriDown:
        return padArtDistance(PadArt::ArrowDown, p.x, p.y);
    case Art::TriLeft:
        return padArtDistance(PadArt::ArrowLeft, p.x, p.y);
    case Art::KeyUp:
        return keyArrow(p);
    case Art::KeyRight:
        return keyArrow(rotate(p, 1));
    case Art::KeyDown:
        return keyArrow(rotate(p, 2));
    case Art::KeyLeft:
        return keyArrow(rotate(p, 3));
    case Art::TouchPlus:
        return padArtDistance(PadArt::Plus, p.x, p.y);
    case Art::Count:
        break;
    }
    return 1.0;
}

// Порог поля для контура, сдвинутого внутрь на inset пикселей клетки (рамка значка — цветом под ней).
float insetEdge(double inset) {
    return render::kSdfEdge + static_cast<float>(inset * 128.0 / (255.0 * kArtSpread));
}

// --- цвета ---------------------------------------------------------------------------------------------------

constexpr render::Color kPadFill{0.13f, 0.14f, 0.17f, 0.96f};
constexpr render::Color kPadRim{0.8f, 0.82f, 0.86f, 0.95f};
constexpr render::Color kPadInk{0.96f, 0.95f, 0.91f, 1.0f};
constexpr render::Color kKeyFill{0.94f, 0.92f, 0.88f, 1.0f};
constexpr render::Color kKeyBorder{0.24f, 0.26f, 0.3f, 1.0f};
constexpr render::Color kKeyInk{0.13f, 0.14f, 0.17f, 1.0f};
constexpr render::Color kTouchDark{0.06f, 0.07f, 0.1f, 0.6f};
constexpr render::Color kTouchLight{1.0f, 1.0f, 1.0f, 1.0f};
constexpr render::Color kTouchAccent{1.0f, 0.84f, 0.37f, 1.0f};

render::Color faded(render::Color color, float opacity) noexcept {
    color.a *= opacity;
    return color;
}

// --- раскладка листа -----------------------------------------------------------------------------------------

constexpr std::array<PadButton, 23> kSheetButtons = {
    SDL_GAMEPAD_BUTTON_SOUTH,
    SDL_GAMEPAD_BUTTON_EAST,
    SDL_GAMEPAD_BUTTON_WEST,
    SDL_GAMEPAD_BUTTON_NORTH,
    SDL_GAMEPAD_BUTTON_LEFT_SHOULDER,
    SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER,
    input::kLeftTrigger,
    input::kRightTrigger,
    SDL_GAMEPAD_BUTTON_LEFT_STICK,
    SDL_GAMEPAD_BUTTON_RIGHT_STICK,
    SDL_GAMEPAD_BUTTON_BACK,
    SDL_GAMEPAD_BUTTON_START,
    SDL_GAMEPAD_BUTTON_GUIDE,
    SDL_GAMEPAD_BUTTON_MISC1,
    SDL_GAMEPAD_BUTTON_RIGHT_PADDLE1,
    SDL_GAMEPAD_BUTTON_LEFT_PADDLE1,
    SDL_GAMEPAD_BUTTON_RIGHT_PADDLE2,
    SDL_GAMEPAD_BUTTON_LEFT_PADDLE2,
    SDL_GAMEPAD_BUTTON_TOUCHPAD,
    SDL_GAMEPAD_BUTTON_DPAD_UP,
    SDL_GAMEPAD_BUTTON_DPAD_RIGHT,
    SDL_GAMEPAD_BUTTON_DPAD_DOWN,
    SDL_GAMEPAD_BUTTON_DPAD_LEFT,
};

int sheetColumn(PadButton button) {
    const auto it = std::find(kSheetButtons.begin(), kSheetButtons.end(), button);
    return it != kSheetButtons.end() ? static_cast<int>(it - kSheetButtons.begin()) : -1;
}

int styleRow(PromptStyle style) noexcept {
    switch (style) {
    case PromptStyle::Xbox:
        return kPromptRowXbox;
    case PromptStyle::PlayStation:
        return kPromptRowPlayStation;
    case PromptStyle::Nintendo:
        return kPromptRowNintendo;
    case PromptStyle::Generic:
        return kPromptRowGeneric;
    case PromptStyle::Touch:
        return kPromptRowTouch;
    case PromptStyle::Keyboard:
        break;
    }
    return kPromptRowKeyboard;
}

PromptIcon disc(PromptMark mark, render::Color ink) {
    PromptIcon icon;
    icon.shape = PromptShape::Disc;
    icon.mark = mark;
    icon.fill = kPadFill;
    icon.ink = ink;
    return icon;
}

PromptIcon pill(std::string label) {
    PromptIcon icon;
    icon.shape = PromptShape::Pill;
    icon.label = std::move(label);
    icon.fill = kPadFill;
    icon.ink = kPadInk;
    return icon;
}

// Подписи кнопок «таблеток» по видам: Xbox, PlayStation, Nintendo, общий.
struct PillLabels {
    PadButton button;
    std::array<std::string_view, 4> labels;
};

constexpr PillLabels kPillLabels[] = {
    {SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, {"LB", "L1", "L", "L1"}},
    {SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, {"RB", "R1", "R", "R1"}},
    {input::kLeftTrigger, {"LT", "L2", "ZL", "L2"}},
    {input::kRightTrigger, {"RT", "R2", "ZR", "R2"}},
    {SDL_GAMEPAD_BUTTON_LEFT_STICK, {"LS", "L3", "LS", "L3"}},
    {SDL_GAMEPAD_BUTTON_RIGHT_STICK, {"RS", "R3", "RS", "R3"}},
    {SDL_GAMEPAD_BUTTON_BACK, {"View", "Create", "−", "Select"}},
    {SDL_GAMEPAD_BUTTON_START, {"Menu", "Options", "+", "Start"}},
    {SDL_GAMEPAD_BUTTON_GUIDE, {"Xbox", "PS", "Home", "Home"}},
    {SDL_GAMEPAD_BUTTON_MISC1, {"Share", "Mic", "Capture", "Misc"}},
    {SDL_GAMEPAD_BUTTON_RIGHT_PADDLE1, {"P1", "P1", "P1", "P1"}},
    {SDL_GAMEPAD_BUTTON_LEFT_PADDLE1, {"P2", "P2", "P2", "P2"}},
    {SDL_GAMEPAD_BUTTON_RIGHT_PADDLE2, {"P3", "P3", "P3", "P3"}},
    {SDL_GAMEPAD_BUTTON_LEFT_PADDLE2, {"P4", "P4", "P4", "P4"}},
    {SDL_GAMEPAD_BUTTON_TOUCHPAD, {"Pad", "Pad", "Pad", "Pad"}},
};

// Лицевая кнопка по положению: 0 — нижняя, 1 — правая, 2 — левая, 3 — верхняя.
int faceIndex(PadButton button) noexcept {
    switch (button) {
    case SDL_GAMEPAD_BUTTON_SOUTH:
        return 0;
    case SDL_GAMEPAD_BUTTON_EAST:
        return 1;
    case SDL_GAMEPAD_BUTTON_WEST:
        return 2;
    case SDL_GAMEPAD_BUTTON_NORTH:
        return 3;
    default:
        return -1;
    }
}

PromptIcon faceIcon(PromptStyle style, int face) {
    switch (style) {
    case PromptStyle::Xbox: {
        // A — зелёная, B — красная, X — синяя, Y — жёлтая.
        constexpr std::array<std::pair<PromptMark, render::Color>, 4> kXbox = {{
            {PromptMark::A, {0.45f, 0.82f, 0.32f, 1.0f}},
            {PromptMark::B, {0.95f, 0.36f, 0.33f, 1.0f}},
            {PromptMark::X, {0.36f, 0.62f, 0.98f, 1.0f}},
            {PromptMark::Y, {0.98f, 0.8f, 0.24f, 1.0f}},
        }};
        return disc(kXbox[static_cast<std::size_t>(face)].first, kXbox[static_cast<std::size_t>(face)].second);
    }
    case PromptStyle::PlayStation: {
        constexpr std::array<std::pair<PromptMark, render::Color>, 4> kPs = {{
            {PromptMark::PsCross, {0.58f, 0.7f, 1.0f, 1.0f}},
            {PromptMark::PsCircle, {0.97f, 0.45f, 0.47f, 1.0f}},
            {PromptMark::PsSquare, {0.94f, 0.58f, 0.82f, 1.0f}},
            {PromptMark::PsTriangle, {0.38f, 0.84f, 0.7f, 1.0f}},
        }};
        return disc(kPs[static_cast<std::size_t>(face)].first, kPs[static_cast<std::size_t>(face)].second);
    }
    case PromptStyle::Nintendo: {
        // По положению: нижняя — B, правая — A, левая — Y, верхняя — X.
        constexpr std::array<PromptMark, 4> kNintendo = {PromptMark::B, PromptMark::A, PromptMark::Y, PromptMark::X};
        return disc(kNintendo[static_cast<std::size_t>(face)], kPadInk);
    }
    default: {
        constexpr std::array<PromptMark, 4> kDots = {PromptMark::DotSouth, PromptMark::DotEast, PromptMark::DotWest,
                                                     PromptMark::DotNorth};
        return disc(kDots[static_cast<std::size_t>(face)], kPadInk);
    }
    }
}

std::size_t familyIndex(PromptStyle style) noexcept {
    switch (style) {
    case PromptStyle::Xbox:
        return 0;
    case PromptStyle::PlayStation:
        return 1;
    case PromptStyle::Nintendo:
        return 2;
    default:
        return 3;
    }
}

PromptIcon touchIcon(input::ActionId action) {
    PromptIcon icon;
    icon.fill = kTouchDark;
    icon.ink = kTouchLight;
    icon.shape = PromptShape::TouchDisc;
    icon.sheetRow = kPromptRowTouch;
    switch (static_cast<input::Action>(action)) {
    case input::Action::Ok:
        icon.mark = PromptMark::Check;
        icon.sheetColumn = 0;
        break;
    case input::Action::Cancel:
        icon.mark = PromptMark::Cross;
        icon.sheetColumn = 1;
        break;
    case input::Action::Dash:
        icon.mark = PromptMark::Dash;
        icon.sheetColumn = 2;
        break;
    case input::Action::Menu:
        icon.mark = PromptMark::Lines;
        icon.sheetColumn = 3;
        break;
    case input::Action::Up:
        icon.shape = PromptShape::TouchDpad;
        icon.mark = PromptMark::ArrowUp;
        icon.sheetColumn = 4;
        break;
    case input::Action::Right:
        icon.shape = PromptShape::TouchDpad;
        icon.mark = PromptMark::ArrowRight;
        icon.sheetColumn = 5;
        break;
    case input::Action::Down:
        icon.shape = PromptShape::TouchDpad;
        icon.mark = PromptMark::ArrowDown;
        icon.sheetColumn = 6;
        break;
    case input::Action::Left:
        icon.shape = PromptShape::TouchDpad;
        icon.mark = PromptMark::ArrowLeft;
        icon.sheetColumn = 7;
        break;
    default:
        return {};
    }
    return icon;
}

// Знак → клетка текстуры: стрелки на клавише и на крестовине — разные.
Art markArt(PromptMark mark, PromptShape shape) noexcept {
    const bool key = shape == PromptShape::Keycap;
    switch (mark) {
    case PromptMark::A:
        return Art::LetterA;
    case PromptMark::B:
        return Art::LetterB;
    case PromptMark::X:
        return Art::LetterX;
    case PromptMark::Y:
        return Art::LetterY;
    case PromptMark::PsCross:
        return Art::PsCross;
    case PromptMark::PsCircle:
        return Art::PsCircle;
    case PromptMark::PsSquare:
        return Art::PsSquare;
    case PromptMark::PsTriangle:
        return Art::PsTriangle;
    case PromptMark::DotSouth:
        return Art::DotSouth;
    case PromptMark::DotEast:
        return Art::DotEast;
    case PromptMark::DotWest:
        return Art::DotWest;
    case PromptMark::DotNorth:
        return Art::DotNorth;
    case PromptMark::Plus:
        return Art::Plus;
    case PromptMark::Minus:
        return Art::Minus;
    case PromptMark::Lines:
        return Art::Lines;
    case PromptMark::View:
        return Art::View;
    case PromptMark::Check:
        return Art::Check;
    case PromptMark::Cross:
        return Art::Cross;
    case PromptMark::Dash:
        return Art::Dash;
    case PromptMark::ArrowUp:
        return key ? Art::KeyUp : Art::TriUp;
    case PromptMark::ArrowRight:
        return key ? Art::KeyRight : Art::TriRight;
    case PromptMark::ArrowDown:
        return key ? Art::KeyDown : Art::TriDown;
    case PromptMark::ArrowLeft:
        return key ? Art::KeyLeft : Art::TriLeft;
    case PromptMark::None:
        break;
    }
    return Art::Count;
}

render::RectF artSource(Art art) noexcept {
    const int index = static_cast<int>(art);
    return {static_cast<float>((index % kArtColumns) * kArtCell), static_cast<float>((index / kArtColumns) * kArtCell),
            static_cast<float>(kArtCell), static_cast<float>(kArtCell)};
}

// Подпись шрифтом: размер в пикселях для значка высотой height.
int labelPixels(const PromptIcon& icon, float height) noexcept {
    const float share = icon.shape == PromptShape::Keycap ? 0.5f : 0.46f;
    return std::max(1, static_cast<int>(std::lround(height * share)));
}

} // namespace

// --- вид значков -----------------------------------------------------------------------------------------------

std::string_view promptStyleName(PromptStyle style) noexcept {
    constexpr std::array<std::string_view, 6> kNames = {"keyboard", "xbox",    "playstation",
                                                        "nintendo", "generic", "touch"};
    const auto index = static_cast<std::size_t>(style);
    return index < kNames.size() ? kNames[index] : kNames[0];
}

std::optional<PromptStyle> promptStyleFromName(std::string_view name) noexcept {
    for (int i = 0; i <= static_cast<int>(PromptStyle::Touch); ++i) {
        if (promptStyleName(static_cast<PromptStyle>(i)) == name) {
            return static_cast<PromptStyle>(i);
        }
    }
    return std::nullopt;
}

PromptStyle promptStyle(data::ButtonHints hints, input::Device device, input::GamepadFamily family) noexcept {
    switch (hints) {
    case data::ButtonHints::Keyboard:
        return PromptStyle::Keyboard;
    case data::ButtonHints::Xbox:
        return PromptStyle::Xbox;
    case data::ButtonHints::PlayStation:
        return PromptStyle::PlayStation;
    case data::ButtonHints::Nintendo:
        return PromptStyle::Nintendo;
    case data::ButtonHints::Auto:
    case data::ButtonHints::Hidden:
        break;
    }
    switch (device) {
    case input::Device::Touch:
        return PromptStyle::Touch;
    case input::Device::Gamepad:
        switch (family) {
        case input::GamepadFamily::Xbox:
            return PromptStyle::Xbox;
        case input::GamepadFamily::PlayStation:
            return PromptStyle::PlayStation;
        case input::GamepadFamily::Nintendo:
            return PromptStyle::Nintendo;
        case input::GamepadFamily::Generic:
            break;
        }
        return PromptStyle::Generic;
    case input::Device::Keyboard:
        break;
    }
    return PromptStyle::Keyboard;
}

// --- лист ------------------------------------------------------------------------------------------------------

std::span<const PadButton> promptSheetButtons() noexcept {
    return kSheetButtons;
}

int promptSheetColumns() noexcept {
    return static_cast<int>(kSheetButtons.size());
}

std::vector<std::uint8_t> promptSheetFilled(const render::Image& image, int cell) {
    const int columns = promptSheetColumns();
    std::vector<std::uint8_t> filled(static_cast<std::size_t>(columns * kPromptSheetRows), 0);
    if (cell <= 0 || image.width <= 0 || image.height <= 0 ||
        image.pixels.size() < static_cast<std::size_t>(image.width) * static_cast<std::size_t>(image.height) * 4u) {
        return filled;
    }
    for (int row = 0; row < kPromptSheetRows; ++row) {
        for (int column = 0; column < columns; ++column) {
            const int x0 = column * cell;
            const int y0 = row * cell;
            if (x0 + cell > image.width || y0 + cell > image.height) {
                continue; // клетка за краем картинки — пустая
            }
            bool any = false;
            for (int y = y0; y < y0 + cell && !any; ++y) {
                const std::size_t line = static_cast<std::size_t>(y) * static_cast<std::size_t>(image.width);
                for (int x = x0; x < x0 + cell; ++x) {
                    if (image.pixels[(line + static_cast<std::size_t>(x)) * 4u + 3u] != 0) {
                        any = true;
                        break;
                    }
                }
            }
            filled[(static_cast<std::size_t>(row) * static_cast<std::size_t>(columns)) +
                   static_cast<std::size_t>(column)] = any ? 1 : 0;
        }
    }
    return filled;
}

// --- значки ----------------------------------------------------------------------------------------------------

std::string promptKeyLabel(SDL_Scancode key) {
    std::string label = input::keyLabel(key);
    // Левый и правый Shift, Ctrl, Alt — одной подписью; длинные — короче: значок в строке не должен быть широким.
    for (const std::string_view side : {"Left ", "Right "}) {
        if (label.starts_with(side)) {
            label.erase(0, side.size());
        }
    }
    if (label == "Page Up") {
        return "PgUp";
    }
    if (label == "Page Down") {
        return "PgDn";
    }
    if (label == "Backspace") {
        return "Bksp";
    }
    return label;
}

PromptIcon keyIcon(SDL_Scancode key) {
    if (key == SDL_SCANCODE_UNKNOWN) {
        return {};
    }
    PromptIcon icon;
    icon.shape = PromptShape::Keycap;
    icon.fill = kKeyFill;
    icon.ink = kKeyInk;
    icon.sheetRow = kPromptRowKeyboard;
    icon.sheetColumn = 0;
    constexpr std::pair<SDL_Scancode, PromptMark> kArrows[] = {{SDL_SCANCODE_UP, PromptMark::ArrowUp},
                                                               {SDL_SCANCODE_RIGHT, PromptMark::ArrowRight},
                                                               {SDL_SCANCODE_DOWN, PromptMark::ArrowDown},
                                                               {SDL_SCANCODE_LEFT, PromptMark::ArrowLeft}};
    for (std::size_t i = 0; i < std::size(kArrows); ++i) {
        if (kArrows[i].first == key) {
            icon.mark = kArrows[i].second;
            icon.sheetColumn = static_cast<int>(i) + 1;
            return icon;
        }
    }
    icon.label = promptKeyLabel(key);
    if (icon.label.empty()) {
        return {};
    }
    return icon;
}

PromptIcon buttonIcon(PromptStyle style, PadButton button) {
    if (style == PromptStyle::Keyboard || style == PromptStyle::Touch || button == input::kNoButton) {
        return {};
    }
    PromptIcon icon;
    if (const int face = faceIndex(button); face >= 0) {
        icon = faceIcon(style, face);
    } else if (button == SDL_GAMEPAD_BUTTON_DPAD_UP || button == SDL_GAMEPAD_BUTTON_DPAD_RIGHT ||
               button == SDL_GAMEPAD_BUTTON_DPAD_DOWN || button == SDL_GAMEPAD_BUTTON_DPAD_LEFT) {
        icon.shape = PromptShape::Dpad;
        icon.fill = kPadFill;
        icon.ink = kPadInk;
        icon.mark = button == SDL_GAMEPAD_BUTTON_DPAD_UP      ? PromptMark::ArrowUp
                    : button == SDL_GAMEPAD_BUTTON_DPAD_RIGHT ? PromptMark::ArrowRight
                    : button == SDL_GAMEPAD_BUTTON_DPAD_DOWN  ? PromptMark::ArrowDown
                                                              : PromptMark::ArrowLeft;
    } else if (style == PromptStyle::Xbox &&
               (button == SDL_GAMEPAD_BUTTON_BACK || button == SDL_GAMEPAD_BUTTON_START)) {
        icon = disc(button == SDL_GAMEPAD_BUTTON_BACK ? PromptMark::View : PromptMark::Lines, kPadInk);
    } else if (style == PromptStyle::Nintendo &&
               (button == SDL_GAMEPAD_BUTTON_BACK || button == SDL_GAMEPAD_BUTTON_START)) {
        icon = disc(button == SDL_GAMEPAD_BUTTON_BACK ? PromptMark::Minus : PromptMark::Plus, kPadInk);
    } else {
        const auto it = std::find_if(std::begin(kPillLabels), std::end(kPillLabels),
                                     [button](const PillLabels& entry) { return entry.button == button; });
        if (it == std::end(kPillLabels)) {
            return {};
        }
        icon = pill(std::string(it->labels[familyIndex(style)]));
    }
    icon.sheetRow = styleRow(style);
    icon.sheetColumn = sheetColumn(button);
    return icon;
}

std::string promptIconText(const PromptIcon& icon) {
    if (!icon.label.empty()) {
        return icon.label;
    }
    switch (icon.mark) {
    case PromptMark::A:
        return "A";
    case PromptMark::B:
        return "B";
    case PromptMark::X:
        return "X";
    case PromptMark::Y:
        return "Y";
    case PromptMark::PsCross:
    case PromptMark::Cross:
        return "✕";
    case PromptMark::PsCircle:
        return "○";
    case PromptMark::PsSquare:
        return "□";
    case PromptMark::PsTriangle:
        return "△";
    case PromptMark::DotSouth:
        return "south";
    case PromptMark::DotEast:
        return "east";
    case PromptMark::DotWest:
        return "west";
    case PromptMark::DotNorth:
        return "north";
    case PromptMark::Plus:
        return "+";
    case PromptMark::Minus:
        return "−";
    case PromptMark::Lines:
        return "≡";
    case PromptMark::View:
        return "View";
    case PromptMark::Check:
        return "✓";
    case PromptMark::Dash:
        return "»";
    case PromptMark::ArrowUp:
        return "↑";
    case PromptMark::ArrowRight:
        return "→";
    case PromptMark::ArrowDown:
        return "↓";
    case PromptMark::ArrowLeft:
        return "←";
    case PromptMark::None:
        break;
    }
    return {};
}

PromptIcon actionIcon(PromptStyle style, input::ActionId action, const input::Bindings& bindings) {
    if (action >= bindings.actionCount()) {
        return {};
    }
    const bool builtIn = action < input::kActionCount;
    switch (style) {
    case PromptStyle::Keyboard: {
        const auto& keys = bindings.keys(action);
        SDL_Scancode key = keys[0] != SDL_SCANCODE_UNKNOWN ? keys[0] : keys[1];
        if (key == SDL_SCANCODE_UNKNOWN && builtIn) {
            const std::vector<SDL_Scancode> system = input::systemKeys(static_cast<input::Action>(action));
            key = system.empty() ? SDL_SCANCODE_UNKNOWN : system.front();
        }
        return keyIcon(key);
    }
    case PromptStyle::Touch:
        return builtIn ? touchIcon(action) : PromptIcon{};
    default: {
        PadButton button = bindings.button(action);
        if (button == input::kNoButton && builtIn) {
            const std::vector<PadButton> system = input::systemButtons(static_cast<input::Action>(action));
            button = system.empty() ? input::kNoButton : system.front();
        }
        return buttonIcon(style, button);
    }
    }
}

// --- ButtonPrompts ---------------------------------------------------------------------------------------------

ButtonPrompts::~ButtonPrompts() {
    if (m_renderer != nullptr && m_art.valid()) {
        m_renderer->destroyTexture(m_art);
    }
}

PromptStyle ButtonPrompts::style(const input::Input& input) const noexcept {
    return promptStyle(m_hints, input.lastDevice(), input.lastGamepadFamily());
}

std::optional<input::ActionId> ButtonPrompts::findAction(std::string_view name) const {
    if (const std::optional<input::Action> builtIn = input::actionFromName(name)) {
        return input::actionId(*builtIn);
    }
    return m_lookup ? m_lookup(name) : std::nullopt;
}

void ButtonPrompts::setSheet(render::Texture texture, int cell, std::vector<std::uint8_t> filled) {
    m_sheet = texture;
    m_sheetCell = cell;
    m_sheetFilled = std::move(filled);
}

std::vector<PromptIcon> promptSheetIcons(PromptStyle style) {
    std::vector<PromptIcon> icons;
    switch (style) {
    case PromptStyle::Keyboard:
        for (const SDL_Scancode key :
             {SDL_SCANCODE_SPACE, SDL_SCANCODE_UP, SDL_SCANCODE_RIGHT, SDL_SCANCODE_DOWN, SDL_SCANCODE_LEFT}) {
            icons.push_back(keyIcon(key));
        }
        break;
    case PromptStyle::Touch:
        for (const input::Action action :
             {input::Action::Ok, input::Action::Cancel, input::Action::Dash, input::Action::Menu, input::Action::Up,
              input::Action::Right, input::Action::Down, input::Action::Left}) {
            icons.push_back(touchIcon(input::actionId(action)));
        }
        break;
    default:
        for (const input::PadButton button : promptSheetButtons()) {
            icons.push_back(buttonIcon(style, button));
        }
        break;
    }
    return icons;
}

int PromptSheet::count() const noexcept {
    return static_cast<int>(std::count(filled.begin(), filled.end(), std::uint8_t{1}));
}

PromptSheet loadPromptSheet(core::Resources& resources, const data::ProjectPaths& paths, const std::string& image,
                            int cell) {
    PromptSheet sheet;
    sheet.cell = cell;
    const std::string path = paths.resolve(image);
    const std::optional<std::vector<std::uint8_t>> bytes = core::readFile(path);
    const std::optional<render::Image> pixels = bytes ? render::decodePng(*bytes) : std::nullopt;
    if (!pixels) {
        sheet.error = path + ": не PNG или не читается";
        return sheet;
    }
    if (pixels->width < cell || pixels->height < cell) {
        sheet.error = path + ": меньше одной клетки " + std::to_string(cell) + " пикселей";
        return sheet;
    }
    try {
        sheet.texture = resources.loadNow<render::Texture>(path, render::textureVariant(render::TextureFilter::Linear));
    } catch (const std::logic_error& error) { // тип «texture» не зарегистрирован — ошибка программы
        sheet.error = path + ": " + error.what();
        return sheet;
    }
    if (!sheet.texture.ready()) {
        sheet.error = sheet.texture.error();
        return sheet;
    }
    sheet.filled = promptSheetFilled(*pixels, cell);
    return sheet;
}

void setPromptSheet(ButtonPrompts& prompts, const PromptSheet& sheet) {
    if (sheet.ready()) {
        prompts.setSheet(*sheet.texture, sheet.cell, sheet.filled);
    } else {
        prompts.setSheet({}, 0, {});
    }
}

bool ButtonPrompts::sheetFilled(int row, int column) const noexcept {
    if (!m_sheet.valid() || row < 0 || column < 0 || row >= kPromptSheetRows || column >= promptSheetColumns()) {
        return false;
    }
    const std::size_t index = (static_cast<std::size_t>(row) * static_cast<std::size_t>(promptSheetColumns())) +
                              static_cast<std::size_t>(column);
    return index < m_sheetFilled.size() && m_sheetFilled[index] != 0;
}

PromptIcon ButtonPrompts::withSheet(PromptIcon icon) const {
    if (!sheetFilled(icon.sheetRow, icon.sheetColumn)) {
        icon.sheetRow = -1;
        icon.sheetColumn = -1;
    }
    return icon;
}

PromptIcon ButtonPrompts::icon(PromptStyle style, input::ActionId action, const input::Bindings& bindings) const {
    return withSheet(actionIcon(style, action, bindings));
}

float ButtonPrompts::width(const PromptIcon& icon, float height, render::TextRenderer* text) const {
    if (icon.empty()) {
        return 0.0f;
    }
    if (!icon.stretches() || icon.label.empty()) {
        return height;
    }
    const float label = text != nullptr ? text->lineWidth(icon.label, labelPixels(icon, height)) : 0.0f;
    if (icon.shape == PromptShape::Keycap) {
        return std::round(std::max(height, label + height * 0.62f));
    }
    return std::round(std::max(height * 1.3f, label + height * 0.75f));
}

bool ButtonPrompts::ensureArt(render::Renderer& renderer) {
    if (m_art.valid()) {
        return true;
    }
    if (m_artFailed) {
        return false;
    }
    const PromptArt art = makePromptArt();
    m_art = renderer.createAlphaTexture(art.width, art.height, render::TextureFilter::Linear);
    if (!m_art.valid() ||
        !renderer.writeTexture(m_art, {0, 0, art.width, art.height}, art.field, static_cast<std::size_t>(art.width))) {
        m_artFailed = true;
        RCCFRG_LOG_WARN("ui", "Подсказки кнопок: не удалось создать текстуру значков");
        return false;
    }
    m_renderer = &renderer;
    return true;
}

void ButtonPrompts::draw(render::Renderer& renderer, render::TextRenderer* text, const PromptIcon& icon,
                         const render::RectF& target, float opacity) {
    if (icon.empty() || target.width <= 0.0f || target.height <= 0.0f) {
        return;
    }
    const float h = target.height;
    // Три части растягиваемого значка: края — половины клетки (h/2 в ширину), середина — столбец посередине клетки.
    const auto threeSlice = [&](const render::RectF& source, auto&& emit) {
        if (target.width <= h + 0.5f) {
            emit(source, target);
            return;
        }
        const float half = source.width / 2.0f;
        emit(render::RectF{source.x, source.y, half, source.height}, render::RectF{target.x, target.y, h / 2.0f, h});
        emit(render::RectF{source.x + half - 0.5f, source.y, 1.0f, source.height},
             render::RectF{target.x + h / 2.0f, target.y, target.width - h, h});
        emit(render::RectF{source.x + half, source.y, half, source.height},
             render::RectF{target.x + target.width - h / 2.0f, target.y, h / 2.0f, h});
    };
    const bool fromSheet = sheetFilled(icon.sheetRow, icon.sheetColumn);
    if (fromSheet) {
        const render::RectF source{static_cast<float>(icon.sheetColumn * m_sheetCell),
                                   static_cast<float>(icon.sheetRow * m_sheetCell), static_cast<float>(m_sheetCell),
                                   static_cast<float>(m_sheetCell)};
        const render::Color tint{1.0f, 1.0f, 1.0f, opacity};
        if (icon.stretches()) {
            threeSlice(source, [&](const render::RectF& from, const render::RectF& to) {
                renderer.drawSprite(m_sheet, from, to, tint);
            });
        } else {
            renderer.drawSprite(m_sheet, source, {target.x, target.y, h, h}, tint);
        }
    }
    if (!ensureArt(renderer)) {
        return;
    }
    const auto sdf = [&](Art art, const render::RectF& rect, render::Color color, float edge) {
        if (icon.stretches() && (art == Art::Keycap || art == Art::Pill)) {
            threeSlice(artSource(art), [&](const render::RectF& from, const render::RectF& to) {
                renderer.drawSdf(m_art, from, to, faded(color, opacity), edge);
            });
        } else {
            renderer.drawSdf(m_art, artSource(art), rect, faded(color, opacity), edge);
        }
    };
    const render::RectF square{target.x + std::round((target.width - h) / 2.0f), target.y, h, h};
    const float rimEdge = render::kSdfEdge;
    const float fillEdge = insetEdge(2.5);
    if (!fromSheet) {
        switch (icon.shape) {
        case PromptShape::Disc:
            sdf(Art::Disc, square, kPadRim, rimEdge);
            sdf(Art::Disc, square, icon.fill, fillEdge);
            break;
        case PromptShape::Keycap:
            sdf(Art::Keycap, target, kKeyBorder, rimEdge);
            sdf(Art::Keycap, target, icon.fill, insetEdge(3.0));
            break;
        case PromptShape::Pill:
            sdf(Art::Pill, target, kPadRim, rimEdge);
            sdf(Art::Pill, target, icon.fill, fillEdge);
            break;
        case PromptShape::Dpad:
            sdf(Art::Dpad, square, kPadRim, rimEdge);
            sdf(Art::Dpad, square, icon.fill, fillEdge);
            break;
        case PromptShape::TouchDisc:
        case PromptShape::TouchDpad:
            sdf(Art::Disc, square, kTouchDark, rimEdge);
            sdf(Art::Ring, square, kTouchLight, rimEdge);
            if (icon.shape == PromptShape::TouchDpad) {
                sdf(Art::TouchPlus, square, faded(kTouchLight, 0.3f), rimEdge);
            }
            break;
        case PromptShape::None:
            break;
        }
        if (const Art mark = markArt(icon.mark, icon.shape); mark != Art::Count) {
            const render::Color ink = icon.shape == PromptShape::TouchDpad ? kTouchAccent : icon.ink;
            sdf(mark, square, ink, rimEdge);
        }
    }
    if (!icon.label.empty() && text != nullptr && (!fromSheet || icon.stretches())) {
        const int pixels = labelPixels(icon, h);
        const render::FontMetrics metrics = text->metrics(pixels);
        render::TextStyle style;
        style.pixelSize = pixels;
        style.color = faded(icon.ink, opacity);
        style.align = render::TextAlign::Center;
        const float lineHeight = metrics.ascender + metrics.descender;
        text->draw(icon.label, std::round(target.x + target.width / 2.0f),
                   std::round(target.y + (h - lineHeight) / 2.0f), style);
    }
}

// --- строка подсказок ------------------------------------------------------------------------------------------

std::vector<HintEntry> hintEntries(const ButtonPrompts& prompts, const input::Input& input,
                                   std::span<const HintItem> items) {
    const PromptStyle style = prompts.style(input);
    std::vector<HintEntry> entries;
    for (const HintItem& item : items) {
        HintEntry entry;
        for (const input::ActionId action : item.actions) {
            PromptIcon icon = prompts.icon(style, action, input.bindings());
            if (!icon.empty()) {
                entry.icons.push_back(std::move(icon));
            }
        }
        if (!entry.icons.empty()) {
            entry.label = item.label;
            entries.push_back(std::move(entry));
        }
    }
    return entries;
}

float drawHintBar(render::Renderer& renderer, render::TextRenderer* text, ButtonPrompts& prompts,
                  std::span<const HintEntry> entries, const render::RectF& rect, float unit, float opacity) {
    if (entries.empty() || rect.width <= 0.0f || rect.height <= 0.0f || opacity <= 0.0f) {
        return 0.0f;
    }
    const auto px = [unit](float logical) { return std::round(logical * unit); };
    const float iconHeight = std::round(rect.height * 0.68f);
    const int labelPixels = render::TextRenderer::pixelSizeFor(19.0f, unit);
    const float iconGap = px(4.0f);
    const float labelGap = px(7.0f);
    const float itemGap = px(18.0f);
    const float padX = px(12.0f);
    // Ширина пунктов.
    std::vector<float> widths;
    for (const HintEntry& entry : entries) {
        float width = 0.0f;
        for (const PromptIcon& icon : entry.icons) {
            width += prompts.width(icon, iconHeight, text) + iconGap;
        }
        width += labelGap - iconGap;
        if (text != nullptr && !entry.label.empty()) {
            width += text->lineWidth(entry.label, labelPixels);
        }
        widths.push_back(std::round(width));
    }
    // Пункты идут слева направо в порядке экрана; не помещаются — отбрасываются последние (менее важные идут дальше).
    std::size_t count = entries.size();
    const auto total = [&](std::size_t n) {
        float sum = 0.0f;
        for (std::size_t i = 0; i < n; ++i) {
            sum += widths[i] + (i > 0 ? itemGap : 0.0f);
        }
        return sum + padX * 2.0f;
    };
    while (count > 0 && total(count) > rect.width) {
        --count;
    }
    if (count == 0) {
        return 0.0f;
    }
    const float barWidth = total(count);
    const float barHeight = std::round(rect.height * 0.86f);
    const float barX = std::round(rect.x + rect.width - barWidth);
    const float barY = std::round(rect.y + (rect.height - barHeight) / 2.0f);
    renderer.drawRect({barX, barY, barWidth, barHeight}, {0.03f, 0.04f, 0.07f, 0.62f * opacity});
    float x = barX + padX;
    const float iconY = std::round(rect.y + (rect.height - iconHeight) / 2.0f);
    render::TextStyle style;
    style.pixelSize = labelPixels;
    style.color = faded({0.96f, 0.95f, 0.91f, 1.0f}, opacity);
    style.shadow = true;
    style.shadowColor = faded({0.0f, 0.0f, 0.0f, 0.6f}, opacity);
    for (std::size_t i = 0; i < count; ++i) {
        const HintEntry& entry = entries[i];
        for (std::size_t k = 0; k < entry.icons.size(); ++k) {
            const float width = prompts.width(entry.icons[k], iconHeight, text);
            prompts.draw(renderer, text, entry.icons[k], {x, iconY, width, iconHeight}, opacity);
            x += width + (k + 1 < entry.icons.size() ? iconGap : 0.0f);
        }
        x += labelGap;
        if (text != nullptr && !entry.label.empty()) {
            const render::FontMetrics metrics = text->metrics(labelPixels);
            const float lineHeight = metrics.ascender + metrics.descender;
            text->draw(entry.label, x, std::round(rect.y + (rect.height - lineHeight) / 2.0f), style);
            x += text->lineWidth(entry.label, labelPixels);
        }
        x += itemGap;
    }
    return barWidth;
}

PromptArt makePromptArt() {
    PromptArt art;
    art.cell = kArtCell;
    art.width = kArtCell * kArtColumns;
    art.height = kArtCell * kArtRows;
    art.field.assign(static_cast<std::size_t>(art.width) * static_cast<std::size_t>(art.height), 0);
    const double half = static_cast<double>(kArtCell) / 2.0;
    for (int index = 0; index < static_cast<int>(Art::Count); ++index) {
        const int originX = (index % kArtColumns) * kArtCell;
        const int originY = (index / kArtColumns) * kArtCell;
        for (int y = 0; y < kArtCell; ++y) {
            for (int x = 0; x < kArtCell; ++x) {
                const Point p{(x + 0.5 - half) / half, (y + 0.5 - half) / half};
                // Расстояние в пикселях клетки → значение поля: 128 на контуре, ±128 за kArtSpread пикселей.
                const double distance = artDistance(static_cast<Art>(index), p) * half;
                const double value = std::clamp(128.0 - distance * 128.0 / kArtSpread, 0.0, 255.0);
                art.field[static_cast<std::size_t>(originY + y) * static_cast<std::size_t>(art.width) +
                          static_cast<std::size_t>(originX + x)] = static_cast<std::uint8_t>(std::lround(value));
            }
        }
    }
    return art;
}

} // namespace rccfrg::ui
