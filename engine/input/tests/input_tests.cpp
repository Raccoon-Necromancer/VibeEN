// Тесты ввода на синтетических событиях SDL: SDL_Init не нужен.

#include <rccfrg/input/input.hpp>

#include <doctest/doctest.h>

#include <cmath>

using rccfrg::input::Action;
using rccfrg::input::Device;
using rccfrg::input::Input;

namespace {

SDL_Event key(SDL_Scancode scancode, bool down, bool repeat = false) {
    SDL_Event event{};
    event.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
    event.key.scancode = scancode;
    event.key.down = down;
    event.key.repeat = repeat;
    return event;
}

SDL_Event padButton(SDL_JoystickID pad, SDL_GamepadButton button, bool down) {
    SDL_Event event{};
    event.type = down ? SDL_EVENT_GAMEPAD_BUTTON_DOWN : SDL_EVENT_GAMEPAD_BUTTON_UP;
    event.gbutton.which = pad;
    event.gbutton.button = static_cast<Uint8>(button);
    event.gbutton.down = down;
    return event;
}

SDL_Event padAxis(SDL_JoystickID pad, SDL_GamepadAxis axis, Sint16 value) {
    SDL_Event event{};
    event.type = SDL_EVENT_GAMEPAD_AXIS_MOTION;
    event.gaxis.which = pad;
    event.gaxis.axis = static_cast<Uint8>(axis);
    event.gaxis.value = value;
    return event;
}

SDL_Event mouseButton(float x, float y, bool down, SDL_MouseID which = 1) {
    SDL_Event event{};
    event.type = down ? SDL_EVENT_MOUSE_BUTTON_DOWN : SDL_EVENT_MOUSE_BUTTON_UP;
    event.button.which = which;
    event.button.button = SDL_BUTTON_LEFT;
    event.button.down = down;
    event.button.x = x;
    event.button.y = y;
    return event;
}

SDL_Event finger(SDL_EventType type, SDL_FingerID id, float x, float y, SDL_TouchID touch = 7) {
    SDL_Event event{};
    event.type = type;
    event.tfinger.touchID = touch;
    event.tfinger.fingerID = id;
    event.tfinger.x = x;
    event.tfinger.y = y;
    return event;
}

} // namespace

TEST_CASE("клавиша: triggered в первом шаге, pressed пока удерживается, released после отпускания") {
    Input input;
    rccfrg::input::applyDefaultKeyBindings(input);

    input.handleEvent(key(SDL_SCANCODE_Z, true));
    input.beginStep();
    CHECK(input.isTriggered(Action::Ok));
    CHECK(input.isPressed(Action::Ok));
    CHECK(input.lastDevice() == Device::Keyboard);

    input.beginStep();
    CHECK_FALSE(input.isTriggered(Action::Ok));
    CHECK(input.isPressed(Action::Ok));

    input.handleEvent(key(SDL_SCANCODE_Z, false));
    input.beginStep();
    CHECK_FALSE(input.isPressed(Action::Ok));
    CHECK(input.isReleased(Action::Ok));

    input.beginStep();
    CHECK_FALSE(input.isReleased(Action::Ok));
}

TEST_CASE("короткое нажатие между шагами не теряется") {
    Input input;
    rccfrg::input::applyDefaultKeyBindings(input);

    input.handleEvent(key(SDL_SCANCODE_RETURN, true));
    input.handleEvent(key(SDL_SCANCODE_RETURN, false));
    input.beginStep();
    CHECK(input.isTriggered(Action::Ok));
    CHECK(input.isPressed(Action::Ok));

    input.beginStep();
    CHECK(input.isReleased(Action::Ok));
    CHECK_FALSE(input.isPressed(Action::Ok));
}

TEST_CASE("повторное нажатие за один шаг при удержании другой клавиши того же действия") {
    Input input;
    rccfrg::input::applyDefaultKeyBindings(input);

    input.handleEvent(key(SDL_SCANCODE_Z, true));
    input.beginStep();
    REQUIRE(input.isTriggered(Action::Ok));

    // Z держим, Enter нажали — это новое нажатие действия Ok.
    input.handleEvent(key(SDL_SCANCODE_RETURN, true));
    input.beginStep();
    CHECK(input.isTriggered(Action::Ok));
}

TEST_CASE("автоповтор ОС игнорируется, автоповтор движка идёт по шагам") {
    Input input;
    rccfrg::input::applyDefaultKeyBindings(input);
    input.setRepeatSettings({.firstDelaySteps = 3, .intervalSteps = 2});

    input.handleEvent(key(SDL_SCANCODE_DOWN, true));
    int repeats = 0;
    int triggers = 0;
    for (int step = 0; step < 10; ++step) {
        input.handleEvent(key(SDL_SCANCODE_DOWN, true, /*repeat=*/true));
        input.beginStep();
        triggers += input.isTriggered(Action::Down) ? 1 : 0;
        repeats += input.isRepeated(Action::Down) ? 1 : 0;
    }
    CHECK(triggers == 1);
    // Шаги 0 (нажатие), 3, 5, 7, 9.
    CHECK(repeats == 5);
}

TEST_CASE("направление с клавиатуры: 8 направлений, вектор нормирован") {
    Input input;
    rccfrg::input::applyDefaultKeyBindings(input);

    input.handleEvent(key(SDL_SCANCODE_RIGHT, true));
    input.handleEvent(key(SDL_SCANCODE_W, true));
    input.beginStep();
    const auto v = input.moveVector();
    CHECK(v.x == doctest::Approx(std::sqrt(0.5f)));
    CHECK(v.y == doctest::Approx(-std::sqrt(0.5f)));
}

TEST_CASE("геймпад: кнопки дают действия, стик — аналоговое направление с мёртвой зоной") {
    Input input;

    input.handleEvent(padButton(42, SDL_GAMEPAD_BUTTON_SOUTH, true));
    input.beginStep();
    CHECK(input.isTriggered(Action::Ok));
    CHECK(input.lastDevice() == Device::Gamepad);

    input.handleEvent(padButton(42, SDL_GAMEPAD_BUTTON_SOUTH, false));
    input.handleEvent(padAxis(42, SDL_GAMEPAD_AXIS_LEFTX, 3000)); // в мёртвой зоне
    input.beginStep();
    CHECK(input.moveVector().x == doctest::Approx(0.0f));

    input.handleEvent(padAxis(42, SDL_GAMEPAD_AXIS_LEFTX, 32767));
    input.beginStep();
    CHECK(input.moveVector().x == doctest::Approx(1.0f));
    CHECK(input.isPressed(Action::Right)); // стик нажимает направление для меню

    input.handleEvent(padAxis(42, SDL_GAMEPAD_AXIS_LEFTX, 16000));
    input.beginStep();
    CHECK(input.moveVector().x > 0.3f);
    CHECK(input.moveVector().x < 0.7f);
    CHECK_FALSE(input.isPressed(Action::Right));
}

TEST_CASE("крестовина важнее стика") {
    Input input;
    input.handleEvent(padAxis(1, SDL_GAMEPAD_AXIS_LEFTX, 32767));
    input.handleEvent(padButton(1, SDL_GAMEPAD_BUTTON_DPAD_UP, true));
    input.beginStep();
    CHECK(input.moveVector().x == doctest::Approx(0.0f));
    CHECK(input.moveVector().y == doctest::Approx(-1.0f));
}

TEST_CASE("мышь: координаты в физических пикселях с учётом плотности") {
    Input input;
    input.setWindowMetrics(2560, 1440, 2.0f);

    input.handleEvent(mouseButton(100.0f, 50.0f, true));
    input.beginStep();
    CHECK(input.pointer().triggered);
    CHECK(input.pointer().pressed);
    CHECK(input.pointer().x == doctest::Approx(200.0f));
    CHECK(input.pointer().y == doctest::Approx(100.0f));
    CHECK(input.pointer().device == Device::Mouse);

    input.handleEvent(mouseButton(100.0f, 50.0f, false));
    input.beginStep();
    CHECK(input.pointer().released);
    CHECK_FALSE(input.pointer().pressed);
}

TEST_CASE("колесо мыши: щелчки за шаг, перевёрнутое направление") {
    Input input;
    input.setWindowMetrics(1280, 720, 1.0f);
    SDL_Event event{};
    event.type = SDL_EVENT_MOUSE_WHEEL;
    event.wheel.which = 1;
    event.wheel.y = 1.0f;
    event.wheel.mouse_x = 30.0f;
    event.wheel.mouse_y = 40.0f;
    event.wheel.direction = SDL_MOUSEWHEEL_NORMAL;
    input.handleEvent(event);
    input.handleEvent(event);
    event.wheel.direction = SDL_MOUSEWHEEL_FLIPPED;
    event.wheel.y = 0.5f;
    input.handleEvent(event);
    input.beginStep();
    CHECK(input.pointer().wheel == doctest::Approx(1.5f));
    CHECK(input.pointer().x == doctest::Approx(30.0f));
    CHECK_FALSE(input.pointer().triggered);
    input.beginStep();
    CHECK(input.pointer().wheel == doctest::Approx(0.0f));

    input.injectWheel(5.0f, 6.0f, -2.0f);
    input.beginStep();
    CHECK(input.pointer().wheel == doctest::Approx(-2.0f));
    CHECK(input.pointer().y == doctest::Approx(6.0f));
}

TEST_CASE("касание: нормированные координаты переводятся в пиксели, второй палец не мешает") {
    Input input;
    input.setWindowMetrics(2400, 1080, 1.0f);

    input.handleEvent(finger(SDL_EVENT_FINGER_DOWN, 5, 0.5f, 0.25f));
    input.handleEvent(finger(SDL_EVENT_FINGER_DOWN, 6, 0.9f, 0.9f)); // второй палец
    input.beginStep();
    CHECK(input.pointer().triggered);
    CHECK(input.pointer().device == Device::Touch);
    CHECK(input.pointer().x == doctest::Approx(1200.0f));
    CHECK(input.pointer().y == doctest::Approx(270.0f));
    CHECK(input.lastDevice() == Device::Touch);

    input.handleEvent(finger(SDL_EVENT_FINGER_UP, 5, 0.5f, 0.25f));
    input.beginStep();
    CHECK(input.pointer().released);
}

TEST_CASE("синтетические события (мышь из касания и наоборот) игнорируются") {
    Input input;
    input.handleEvent(mouseButton(10.0f, 10.0f, true, SDL_TOUCH_MOUSEID));
    input.handleEvent(finger(SDL_EVENT_FINGER_DOWN, 1, 0.1f, 0.1f, SDL_MOUSE_TOUCHID));
    input.beginStep();
    CHECK_FALSE(input.pointer().triggered);
    CHECK_FALSE(input.pointer().pressed);
}

TEST_CASE("потеря фокуса отпускает клавиши") {
    Input input;
    rccfrg::input::applyDefaultKeyBindings(input);
    input.handleEvent(key(SDL_SCANCODE_LEFT, true));
    input.beginStep();
    REQUIRE(input.isPressed(Action::Left));

    SDL_Event focusLost{};
    focusLost.type = SDL_EVENT_WINDOW_FOCUS_LOST;
    input.handleEvent(focusLost);
    input.beginStep();
    CHECK_FALSE(input.isPressed(Action::Left));
    CHECK(input.isReleased(Action::Left));
}

TEST_CASE("кнопка «Назад» на Android — это отмена") {
    Input input;
    rccfrg::input::applyDefaultKeyBindings(input);
    input.handleEvent(key(SDL_SCANCODE_AC_BACK, true));
    input.beginStep();
    CHECK(input.isTriggered(Action::Cancel));
}

TEST_CASE("короткое нажатие стрелки между шагами даёт направление на один шаг") {
    Input input;
    rccfrg::input::applyDefaultKeyBindings(input);
    input.handleEvent(key(SDL_SCANCODE_RIGHT, true));
    input.handleEvent(key(SDL_SCANCODE_RIGHT, false));
    input.beginStep();
    CHECK(input.moveVector().x == doctest::Approx(1.0f));
    input.beginStep();
    CHECK(input.moveVector().x == doctest::Approx(0.0f));
}

TEST_CASE("автоматический ввод: нажатие действия и касание на один шаг") {
    Input input;
    input.injectPress(Action::Ok);
    input.injectPress(Action::Down);
    input.injectTap(100.0f, 200.0f);
    input.beginStep();
    CHECK(input.isTriggered(Action::Ok));
    CHECK(input.isPressed(Action::Ok));
    CHECK(input.moveVector().y == doctest::Approx(1.0f));
    CHECK(input.pointer().triggered);
    CHECK(input.pointer().released);
    CHECK(input.pointer().x == doctest::Approx(100.0f));
    CHECK(input.pointer().device == Device::Touch);

    input.beginStep();
    CHECK_FALSE(input.isPressed(Action::Ok));
    CHECK(input.isReleased(Action::Ok));
    CHECK_FALSE(input.pointer().pressed);
    CHECK(input.moveVector().y == doctest::Approx(0.0f));
}
