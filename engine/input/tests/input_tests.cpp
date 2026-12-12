// Тесты ввода на синтетических событиях SDL: SDL_Init не нужен.

#include <rccfrg/input/input.hpp>

#include <doctest/doctest.h>

#include <cmath>
#include <vector>

using rccfrg::input::Action;
using rccfrg::input::actionId;
using rccfrg::input::Device;
using rccfrg::input::Input;
using rccfrg::input::PadElement;
using rccfrg::input::PadLayout;
using rccfrg::input::StepInput;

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

// Окно телефона 2400×1080: палец — в пикселях окна (событие несёт доли окна).
constexpr float kWidth = 2400.0f;
constexpr float kHeight = 1080.0f;

SDL_Event finger(SDL_EventType type, SDL_FingerID id, float x, float y, SDL_TouchID touch = 7) {
    SDL_Event event{};
    event.type = type;
    event.tfinger.touchID = touch;
    event.tfinger.fingerID = id;
    event.tfinger.x = x / kWidth;
    event.tfinger.y = y / kHeight;
    return event;
}

// Крестовина слева внизу, три кнопки справа внизу, «≡» слева вверху.
PadLayout padLayout() {
    PadLayout layout{};
    layout[static_cast<std::size_t>(PadElement::DPad)] = {300.0f, 800.0f, 150.0f};
    layout[static_cast<std::size_t>(PadElement::Ok)] = {2100.0f, 900.0f, 70.0f};
    layout[static_cast<std::size_t>(PadElement::Cancel)] = {2250.0f, 750.0f, 70.0f};
    layout[static_cast<std::size_t>(PadElement::Dash)] = {1950.0f, 750.0f, 70.0f};
    layout[static_cast<std::size_t>(PadElement::Menu)] = {100.0f, 100.0f, 50.0f};
    return layout;
}

// Ввод с экранным геймпадом, как на телефоне.
void enablePad(Input& input) {
    rccfrg::input::applyDefaultKeyBindings(input);
    input.setWindowMetrics(static_cast<int>(kWidth), static_cast<int>(kHeight), 1.0f);
    input.setVirtualPadEnabled(true);
    input.setVirtualPadLayout(padLayout());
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
    CHECK(v.x == doctest::Approx(std::sqrt(0.5f)).epsilon(0.01));
    CHECK(v.y == doctest::Approx(-std::sqrt(0.5f)).epsilon(0.01));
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

TEST_CASE("экранный геймпад выключен: касания и мышь ничего не делают") {
    Input input;
    rccfrg::input::applyDefaultKeyBindings(input);
    input.setWindowMetrics(static_cast<int>(kWidth), static_cast<int>(kHeight), 1.0f);
    input.setVirtualPadLayout(padLayout());
    input.handleEvent(finger(SDL_EVENT_FINGER_DOWN, 1, 2100.0f, 900.0f));
    input.handleEvent(mouseButton(2100.0f, 900.0f, true));
    input.beginStep();
    CHECK_FALSE(input.isPressed(Action::Ok));
    CHECK(input.lastDevice() == Device::Keyboard);
    CHECK_FALSE(input.virtualPadVisible());
}

TEST_CASE("экранный геймпад: несколько пальцев сразу — бег держат, «действие» нажимают") {
    Input input;
    enablePad(input);
    REQUIRE(input.virtualPadVisible());
    input.handleEvent(finger(SDL_EVENT_FINGER_DOWN, 1, 1960.0f, 740.0f)); // «бег»
    input.beginStep();
    CHECK(input.isPressed(Action::Dash));
    CHECK(input.lastDevice() == Device::Touch);
    CHECK(input.virtualPadPressed(PadElement::Dash));

    input.handleEvent(finger(SDL_EVENT_FINGER_DOWN, 2, 2100.0f, 900.0f)); // «действие»
    input.beginStep();
    CHECK(input.isTriggered(Action::Ok));
    CHECK(input.isPressed(Action::Dash));

    input.handleEvent(finger(SDL_EVENT_FINGER_UP, 2, 2100.0f, 900.0f));
    input.beginStep();
    CHECK(input.isReleased(Action::Ok));
    CHECK(input.isPressed(Action::Dash));
    CHECK_FALSE(input.virtualPadPressed(PadElement::Ok));

    input.handleEvent(finger(SDL_EVENT_FINGER_UP, 1, 1960.0f, 740.0f));
    input.beginStep();
    CHECK(input.isReleased(Action::Dash));
}

TEST_CASE("экранный геймпад: палец ведут по крестовине — восемь направлений, середина — ничего") {
    Input input;
    enablePad(input);
    input.handleEvent(finger(SDL_EVENT_FINGER_DOWN, 1, 400.0f, 800.0f)); // вправо
    input.beginStep();
    CHECK(input.isTriggered(Action::Right));
    CHECK(input.moveVector().x == doctest::Approx(1.0f));
    CHECK(input.virtualPadDirection().x == doctest::Approx(1.0f));

    input.handleEvent(finger(SDL_EVENT_FINGER_MOTION, 1, 230.0f, 730.0f)); // влево-вверх
    input.beginStep();
    CHECK(input.isTriggered(Action::Up));
    CHECK(input.isTriggered(Action::Left));
    CHECK(input.isReleased(Action::Right));
    CHECK(input.moveVector().x == doctest::Approx(-std::sqrt(0.5f)).epsilon(0.01));
    CHECK(input.moveVector().y == doctest::Approx(-std::sqrt(0.5f)).epsilon(0.01));

    input.handleEvent(finger(SDL_EVENT_FINGER_MOTION, 1, 310.0f, 790.0f)); // у середины
    input.beginStep();
    CHECK(input.moveVector().x == doctest::Approx(0.0f));
    CHECK(input.moveVector().y == doctest::Approx(0.0f));
    CHECK(input.virtualPadPressed(PadElement::DPad) == false);

    input.handleEvent(finger(SDL_EVENT_FINGER_MOTION, 1, 20.0f, 810.0f)); // далеко за левым краем
    input.beginStep();
    CHECK(input.isPressed(Action::Left));
    CHECK_FALSE(input.isPressed(Action::Up));
    CHECK_FALSE(input.isPressed(Action::Down));

    // Короткий тап по стрелке между шагами — направление на шаг.
    input.handleEvent(finger(SDL_EVENT_FINGER_UP, 1, 20.0f, 810.0f));
    input.handleEvent(finger(SDL_EVENT_FINGER_DOWN, 2, 300.0f, 900.0f));
    input.handleEvent(finger(SDL_EVENT_FINGER_UP, 2, 300.0f, 900.0f));
    input.beginStep();
    CHECK(input.isTriggered(Action::Down));
    CHECK(input.moveVector().y == doctest::Approx(1.0f));
}

TEST_CASE("экранный геймпад: палец ушёл с кнопки — отпустил, вернулся — нажал снова") {
    Input input;
    enablePad(input);
    input.handleEvent(finger(SDL_EVENT_FINGER_DOWN, 1, 2100.0f, 900.0f));
    input.beginStep();
    REQUIRE(input.isPressed(Action::Ok));
    input.handleEvent(finger(SDL_EVENT_FINGER_MOTION, 1, 2150.0f, 900.0f)); // чуть съехал — держит
    input.beginStep();
    CHECK(input.isPressed(Action::Ok));
    input.handleEvent(finger(SDL_EVENT_FINGER_MOTION, 1, 1800.0f, 500.0f));
    input.beginStep();
    CHECK(input.isReleased(Action::Ok));
    input.handleEvent(finger(SDL_EVENT_FINGER_MOTION, 1, 1955.0f, 750.0f)); // на «бег» — его не нажимает
    input.beginStep();
    CHECK_FALSE(input.isPressed(Action::Dash));
    input.handleEvent(finger(SDL_EVENT_FINGER_MOTION, 1, 2090.0f, 910.0f));
    input.beginStep();
    CHECK(input.isTriggered(Action::Ok));
}

TEST_CASE("экранный геймпад: мимо кнопок и «≡», которой нет, — ничего") {
    Input input;
    enablePad(input);
    input.handleEvent(finger(SDL_EVENT_FINGER_DOWN, 1, 1200.0f, 500.0f));
    input.beginStep();
    for (std::size_t i = 0; i < rccfrg::input::kActionCount; ++i) {
        CHECK_FALSE(input.isPressed(static_cast<Action>(i)));
    }
    input.handleEvent(finger(SDL_EVENT_FINGER_UP, 1, 1200.0f, 500.0f));

    input.handleEvent(finger(SDL_EVENT_FINGER_DOWN, 2, 100.0f, 100.0f));
    input.beginStep();
    CHECK(input.isTriggered(Action::Menu));
    // «≡» пропала с экрана (событие началось): палец на её месте её больше не держит.
    PadLayout layout = padLayout();
    layout[static_cast<std::size_t>(PadElement::Menu)].radius = 0.0f;
    input.setVirtualPadLayout(layout);
    input.beginStep();
    CHECK_FALSE(input.isPressed(Action::Menu));
    input.handleEvent(finger(SDL_EVENT_FINGER_UP, 2, 100.0f, 100.0f));
    input.handleEvent(finger(SDL_EVENT_FINGER_DOWN, 3, 100.0f, 100.0f));
    input.beginStep();
    CHECK_FALSE(input.isPressed(Action::Menu));
}

TEST_CASE("экранный геймпад прячется от клавиши и геймпада, появляется от касания, которое ничего не нажимает") {
    Input input;
    enablePad(input);
    input.handleEvent(finger(SDL_EVENT_FINGER_DOWN, 1, 1960.0f, 740.0f)); // держим «бег»
    input.beginStep();
    REQUIRE(input.isPressed(Action::Dash));
    input.handleEvent(key(SDL_SCANCODE_RIGHT, true));
    input.beginStep();
    CHECK_FALSE(input.virtualPadVisible());
    CHECK_FALSE(input.isPressed(Action::Dash)); // спрятанный геймпад ничего не держит
    CHECK(input.isPressed(Action::Right));
    input.handleEvent(key(SDL_SCANCODE_RIGHT, false));
    input.handleEvent(finger(SDL_EVENT_FINGER_UP, 1, 1960.0f, 740.0f));

    input.handleEvent(finger(SDL_EVENT_FINGER_DOWN, 2, 2100.0f, 900.0f)); // по месту «действия»
    input.beginStep();
    CHECK(input.virtualPadVisible());
    CHECK_FALSE(input.isPressed(Action::Ok));
    input.handleEvent(finger(SDL_EVENT_FINGER_UP, 2, 2100.0f, 900.0f));
    input.handleEvent(finger(SDL_EVENT_FINGER_DOWN, 3, 2100.0f, 900.0f));
    input.beginStep();
    CHECK(input.isTriggered(Action::Ok)); // следующее — уже нажимает
    input.handleEvent(finger(SDL_EVENT_FINGER_UP, 3, 2100.0f, 900.0f));

    // «Назад» на Android — жест телефона: геймпад остаётся.
    input.handleEvent(key(SDL_SCANCODE_AC_BACK, true));
    input.beginStep();
    CHECK(input.isTriggered(Action::Cancel));
    CHECK(input.virtualPadVisible());
    // Кнопка геймпада и подключение геймпада прячут.
    input.handleEvent(padButton(4, SDL_GAMEPAD_BUTTON_EAST, true));
    input.beginStep();
    CHECK_FALSE(input.virtualPadVisible());
    input.injectTouch(1200.0f, 500.0f);
    input.beginStep();
    REQUIRE(input.virtualPadVisible());
    SDL_Event added{};
    added.type = SDL_EVENT_GAMEPAD_ADDED;
    added.gdevice.which = 5;
    input.handleEvent(added);
    CHECK_FALSE(input.virtualPadVisible());
}

TEST_CASE("экранный геймпад: правка расположения — касание первого пальца, кнопки не нажимаются") {
    Input input;
    enablePad(input);
    input.handleEvent(finger(SDL_EVENT_FINGER_DOWN, 1, 2100.0f, 900.0f)); // «действие» открыло правку
    input.beginStep();
    REQUIRE(input.isTriggered(Action::Ok));
    input.setVirtualPadEditing(true);
    input.beginStep();
    CHECK_FALSE(input.isPressed(Action::Ok));
    input.handleEvent(finger(SDL_EVENT_FINGER_UP, 1, 2100.0f, 900.0f)); // этот палец правку не трогает
    input.beginStep();
    CHECK_FALSE(input.editTouch().released);

    input.handleEvent(finger(SDL_EVENT_FINGER_DOWN, 2, 300.0f, 800.0f));
    input.handleEvent(finger(SDL_EVENT_FINGER_DOWN, 3, 2100.0f, 900.0f)); // второй палец не считается
    input.beginStep();
    CHECK(input.editTouch().triggered);
    CHECK(input.editTouch().pressed);
    CHECK(input.editTouch().x == doctest::Approx(300.0f));
    CHECK_FALSE(input.isPressed(Action::Ok));
    CHECK_FALSE(input.isPressed(Action::Right));
    input.handleEvent(finger(SDL_EVENT_FINGER_MOTION, 2, 500.0f, 700.0f));
    input.beginStep();
    CHECK_FALSE(input.editTouch().triggered);
    CHECK(input.editTouch().x == doctest::Approx(500.0f));
    CHECK(input.editTouch().y == doctest::Approx(700.0f));
    input.handleEvent(finger(SDL_EVENT_FINGER_UP, 2, 500.0f, 700.0f));
    input.beginStep();
    CHECK(input.editTouch().released);
    CHECK_FALSE(input.editTouch().pressed);

    // Короткое касание между шагами не теряется.
    input.injectTouch(40.0f, 50.0f);
    input.beginStep();
    CHECK(input.editTouch().triggered);
    CHECK(input.editTouch().released);
    CHECK(input.editTouch().x == doctest::Approx(40.0f));

    input.setVirtualPadEditing(false);
    input.handleEvent(finger(SDL_EVENT_FINGER_UP, 3, 2100.0f, 900.0f));
    input.handleEvent(finger(SDL_EVENT_FINGER_DOWN, 4, 2100.0f, 900.0f));
    input.beginStep();
    CHECK(input.isTriggered(Action::Ok));
}

TEST_CASE("экранный геймпад: мышь — палец (с учётом плотности), синтетические события игнорируются") {
    Input input;
    enablePad(input);
    input.setWindowMetrics(static_cast<int>(kWidth), static_cast<int>(kHeight), 2.0f);
    input.handleEvent(mouseButton(1050.0f, 450.0f, true)); // 2100×900 в пикселях
    input.beginStep();
    CHECK(input.isTriggered(Action::Ok));
    input.handleEvent(mouseButton(1050.0f, 450.0f, false));
    input.beginStep();
    CHECK(input.isReleased(Action::Ok));

    input.handleEvent(mouseButton(1050.0f, 450.0f, true, SDL_TOUCH_MOUSEID));
    input.handleEvent(finger(SDL_EVENT_FINGER_DOWN, 1, 2100.0f, 900.0f, SDL_MOUSE_TOUCHID));
    input.beginStep();
    CHECK_FALSE(input.isPressed(Action::Ok));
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

TEST_CASE("клавиши Android: «Назад» — отмена, Menu — меню, центр крестовины пульта (Enter) — действие") {
    Input input;
    rccfrg::input::applyDefaultKeyBindings(input);
    input.handleEvent(key(SDL_SCANCODE_AC_BACK, true));
    input.beginStep();
    CHECK(input.isTriggered(Action::Cancel));
    input.handleEvent(key(SDL_SCANCODE_MENU, true));
    input.beginStep();
    CHECK(input.isTriggered(Action::Menu));
    input.handleEvent(key(SDL_SCANCODE_RETURN, true));
    input.beginStep();
    CHECK(input.isTriggered(Action::Ok));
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

TEST_CASE("автоматический ввод: нажатие действия и касание экранного геймпада на один шаг") {
    Input input;
    enablePad(input);
    input.injectPress(Action::Down);
    input.injectTouch(1950.0f, 750.0f); // «бег»
    input.beginStep();
    CHECK(input.isTriggered(Action::Dash));
    CHECK(input.isPressed(Action::Dash));
    CHECK(input.moveVector().y == doctest::Approx(1.0f));
    CHECK(input.lastDevice() == Device::Touch);

    input.beginStep();
    CHECK_FALSE(input.isPressed(Action::Dash));
    CHECK(input.isReleased(Action::Dash));
    CHECK(input.moveVector().y == doctest::Approx(0.0f));
}

// --- контексты ввода и ввод текста (M16a) ---

namespace {

using rccfrg::input::Context;
using rccfrg::input::ContextScope;
using rccfrg::input::TextComposition;
using rccfrg::input::TextEdit;
using rccfrg::input::TextEditKind;

SDL_Event textInput(const char* text) {
    SDL_Event event{};
    event.type = SDL_EVENT_TEXT_INPUT;
    event.text.text = text;
    return event;
}

SDL_Event textEditing(const char* text, Sint32 start) {
    SDL_Event event{};
    event.type = SDL_EVENT_TEXT_EDITING;
    event.edit.text = text;
    event.edit.start = start;
    event.edit.length = -1;
    return event;
}

// Нажать и отпустить клавишу между шагами.
void tap(Input& input, SDL_Scancode scancode) {
    input.handleEvent(key(scancode, true));
    input.handleEvent(key(scancode, false));
}

} // namespace

TEST_CASE("контексты ввода: стек, верхний — текущий, снимаются в любом порядке") {
    Input input;
    CHECK(input.context() == Context::Map);
    {
        ContextScope map(input, Context::Map);
        ContextScope menu(input, Context::Menu);
        CHECK(input.context() == Context::Menu);
        CHECK(input.contextDepth() == 2);
        ContextScope text(input, Context::Text);
        CHECK(input.context() == Context::Text);
        CHECK(input.text().active());
        menu.leave(); // снят из середины стека: сверху по-прежнему «текст»
        CHECK(input.context() == Context::Text);
        text.leave();
        CHECK(input.context() == Context::Map);
        CHECK_FALSE(input.text().active());
    }
    CHECK(input.contextDepth() == 0);
}

TEST_CASE("контекст «текст»: буквы не нажимают действий, а набираются") {
    Input input;
    rccfrg::input::applyDefaultKeyBindings(input);
    ContextScope map(input, Context::Map);
    ContextScope text(input, Context::Text);
    // W, A, S, D, Z, X, пробел, Q, E, M, Tab, Shift — набор, а не направления, Ok, отмена, листание, меню и бег.
    for (const SDL_Scancode scancode :
         {SDL_SCANCODE_W, SDL_SCANCODE_A, SDL_SCANCODE_S, SDL_SCANCODE_D, SDL_SCANCODE_Z, SDL_SCANCODE_X,
          SDL_SCANCODE_SPACE, SDL_SCANCODE_Q, SDL_SCANCODE_E, SDL_SCANCODE_M, SDL_SCANCODE_TAB, SDL_SCANCODE_LSHIFT}) {
        input.handleEvent(key(scancode, true));
    }
    input.handleEvent(textInput("wasd"));
    input.beginStep();
    for (std::size_t i = 0; i < rccfrg::input::kActionCount; ++i) {
        CHECK_FALSE(input.isPressed(static_cast<Action>(i)));
    }
    CHECK(input.moveVector().x == doctest::Approx(0.0f));
    REQUIRE(input.text().edits().size() == 1);
    CHECK(input.text().edits()[0] == TextEdit{TextEditKind::Insert, "wasd"});
    input.beginStep();
    CHECK(input.text().edits().empty()); // правки — только в своём шаге
}

TEST_CASE("контекст «текст»: Backspace стирает, а не отменяет; Enter, Esc, ↑/↓ и F3 — действия") {
    Input input;
    rccfrg::input::applyDefaultKeyBindings(input);
    ContextScope text(input, Context::Text);
    tap(input, SDL_SCANCODE_BACKSPACE);
    tap(input, SDL_SCANCODE_LEFT);
    tap(input, SDL_SCANCODE_RIGHT);
    tap(input, SDL_SCANCODE_HOME);
    tap(input, SDL_SCANCODE_END);
    tap(input, SDL_SCANCODE_DELETE);
    input.beginStep();
    CHECK_FALSE(input.isPressed(Action::Cancel));
    CHECK_FALSE(input.isPressed(Action::Left));
    CHECK_FALSE(input.isPressed(Action::Right));
    std::vector<TextEditKind> kinds;
    for (const TextEdit& edit : input.text().edits()) {
        kinds.push_back(edit.kind);
    }
    CHECK(kinds == std::vector<TextEditKind>{TextEditKind::Backspace, TextEditKind::Left, TextEditKind::Right,
                                             TextEditKind::Home, TextEditKind::End, TextEditKind::Delete});

    // Автоповтор системы у клавиш правки стирает дальше.
    input.handleEvent(key(SDL_SCANCODE_BACKSPACE, true));
    input.handleEvent(key(SDL_SCANCODE_BACKSPACE, true, true));
    input.handleEvent(key(SDL_SCANCODE_BACKSPACE, true, true));
    input.handleEvent(key(SDL_SCANCODE_BACKSPACE, false));
    input.beginStep();
    CHECK(input.text().edits().size() == 3);

    tap(input, SDL_SCANCODE_RETURN);
    input.beginStep();
    CHECK(input.isTriggered(Action::Ok));
    tap(input, SDL_SCANCODE_ESCAPE);
    input.beginStep();
    CHECK(input.isTriggered(Action::Cancel));
    CHECK_FALSE(input.isTriggered(Action::Menu)); // Esc в поле — только отмена
    tap(input, SDL_SCANCODE_DOWN);
    input.beginStep();
    CHECK(input.isTriggered(Action::Down));
    tap(input, SDL_SCANCODE_F3);
    input.beginStep();
    CHECK(input.isTriggered(Action::Debug));
}

TEST_CASE("контекст «текст»: геймпад нажимает действия как прежде") {
    Input input;
    ContextScope text(input, Context::Text);
    input.handleEvent(padButton(1, SDL_GAMEPAD_BUTTON_SOUTH, true));
    input.handleEvent(padButton(1, SDL_GAMEPAD_BUTTON_DPAD_LEFT, true));
    input.beginStep();
    CHECK(input.isTriggered(Action::Ok));
    CHECK(input.isPressed(Action::Left));
    CHECK(input.text().edits().empty());
}

TEST_CASE("смена «текста» на стеке: удержанные клавиши не нажимают действий, пока их не отпустят") {
    Input input;
    rccfrg::input::applyDefaultKeyBindings(input);
    ContextScope map(input, Context::Map);
    ContextScope text(input, Context::Text);
    // Enter принимает имя: поле закрывается, Enter ещё держат — на карте он не нажимает Ok.
    input.handleEvent(key(SDL_SCANCODE_RETURN, true));
    input.beginStep();
    CHECK(input.isTriggered(Action::Ok));
    text.leave();
    input.beginStep();
    CHECK_FALSE(input.isPressed(Action::Ok));
    input.handleEvent(key(SDL_SCANCODE_RETURN, false));
    input.beginStep();
    tap(input, SDL_SCANCODE_RETURN);
    input.beginStep();
    CHECK(input.isTriggered(Action::Ok)); // отпустили и нажали снова — действие

    // Z держали до поля: в поле она не Ok, после поля — тоже, пока её не отпустят.
    input.handleEvent(key(SDL_SCANCODE_Z, true));
    input.beginStep();
    CHECK(input.isPressed(Action::Ok));
    text.enter(input, Context::Text);
    input.beginStep();
    CHECK_FALSE(input.isPressed(Action::Ok));
    text.leave();
    input.beginStep();
    CHECK_FALSE(input.isPressed(Action::Ok));
}

TEST_CASE("строка составления IME: на начало шага; клавиши во время составления — у IME") {
    Input input;
    rccfrg::input::applyDefaultKeyBindings(input);
    ContextScope text(input, Context::Text);
    input.handleEvent(textEditing("にほ", 1)); // каретка SDL — в символах
    input.beginStep();
    CHECK(input.text().composition() == TextComposition{"にほ", 3});
    // Enter и Backspace во время составления — у IME: не действие и не правка поля.
    tap(input, SDL_SCANCODE_BACKSPACE);
    tap(input, SDL_SCANCODE_RETURN);
    input.handleEvent(textEditing("に", -1));
    input.beginStep();
    CHECK_FALSE(input.isPressed(Action::Ok));
    CHECK(input.text().edits().empty());
    CHECK(input.text().composition() == TextComposition{"に", 3});
    // Принятый текст заканчивает составление.
    input.handleEvent(textInput("日本"));
    input.beginStep();
    CHECK(input.text().composition().empty());
    REQUIRE(input.text().edits().size() == 1);
    CHECK(input.text().edits()[0].text == "日本");
}

TEST_CASE("ввод текста выключен вне «текста»: события набора не берутся, выход из поля забывает правки") {
    Input input;
    input.handleEvent(textInput("a"));
    input.beginStep();
    CHECK(input.text().edits().empty());
    {
        ContextScope text(input, Context::Text);
        input.handleEvent(textInput("b"));
        input.injectComposition({"か", 3});
    }
    input.beginStep();
    CHECK(input.text().edits().empty());
    CHECK(input.text().composition().empty());
}

TEST_CASE("автоматический ввод текста: правки и составление видны в следующем шаге") {
    Input input;
    ContextScope text(input, Context::Text);
    input.injectComposition({"かな", 6});
    input.beginStep();
    CHECK(input.text().composition().text == "かな");
    input.injectText({TextEditKind::Backspace, {}});
    input.injectText({TextEditKind::Insert, "Аня"});
    input.beginStep();
    CHECK(input.text().composition().empty()); // набранный текст заканчивает составление
    REQUIRE(input.text().edits().size() == 2);
    CHECK(input.text().edits()[1].text == "Аня");
}

TEST_CASE("место поля для окна кандидатов: в пикселях окна, плотность — от окна") {
    Input input;
    input.setWindowMetrics(2560, 1440, 2.0f);
    input.setTextArea({100.0f, 200.0f, 600.0f, 60.0f, 42.0f});
    CHECK(input.text().area() == rccfrg::input::TextArea{100.0f, 200.0f, 600.0f, 60.0f, 42.0f});
    CHECK(rccfrg::input::utf8Advance("aйb", 2) == 3);
    CHECK(rccfrg::input::utf8Advance("aйb", 10) == 4);
}

TEST_CASE("свойства набора: поле задаёт их, выход из поля возвращает обычные; правки шага остаются") {
    Input input;
    CHECK(input.text().options() == rccfrg::input::TextInputOptions{});
    {
        ContextScope text(input, Context::Text);
        input.setTextOptions({rccfrg::input::TextKind::Name, true});
        input.handleEvent(textInput("А"));
        // Сетка букв прячет экранную клавиатуру: набор при этом не выключается и набранное не теряется.
        input.setTextOptions({rccfrg::input::TextKind::Name, false});
        CHECK(input.text().active());
        CHECK_FALSE(input.text().options().screenKeyboard);
        input.handleEvent(textInput("н"));
        input.beginStep();
        REQUIRE(input.text().edits().size() == 2);
        CHECK(input.text().edits()[1].text == "н");
    }
    CHECK_FALSE(input.text().active());
    CHECK(input.text().options() == rccfrg::input::TextInputOptions{});
}

TEST_CASE("экранная клавиатура: видна по событиям SDL, и вне поля ввода") {
    Input input;
    CHECK_FALSE(input.text().screenKeyboardShown());
    SDL_Event shown{};
    shown.type = SDL_EVENT_SCREEN_KEYBOARD_SHOWN;
    input.handleEvent(shown);
    CHECK(input.text().screenKeyboardShown());
    SDL_Event hidden{};
    hidden.type = SDL_EVENT_SCREEN_KEYBOARD_HIDDEN;
    input.handleEvent(hidden);
    CHECK_FALSE(input.text().screenKeyboardShown());
    CHECK(input.lastDevice() == Device::Keyboard); // показ клавиатуры — не нажатие
}

TEST_CASE("автоматический ввод с устройством (--device): последнее устройство, геймпад прячет экранный") {
    Input input;
    input.setVirtualPadEnabled(true);
    input.injectPress(Action::Ok);
    CHECK(input.lastDevice() == Device::Keyboard); // без устройства — не меняется
    input.injectPress(Action::Ok, Device::Touch);
    CHECK(input.lastDevice() == Device::Touch);
    CHECK(input.virtualPadVisible());
    input.injectPress(Action::Down, Device::Gamepad);
    input.beginStep();
    CHECK(input.lastDevice() == Device::Gamepad);
    CHECK_FALSE(input.virtualPadVisible());
    CHECK(input.isTriggered(Action::Down));
    input.setLastDevice(Device::Keyboard);
    CHECK(input.lastDevice() == Device::Keyboard);
}

TEST_CASE("ввод шага (M16c): что видит логика — записывается и кладётся обратно в другом вводе") {
    Input recorded;
    applyDefaultKeyBindings(recorded);
    ContextScope map(recorded, Context::Map);
    recorded.handleEvent(key(SDL_SCANCODE_RIGHT, true));
    recorded.handleEvent(key(SDL_SCANCODE_UP, true));
    recorded.handleEvent(key(SDL_SCANCODE_RETURN, true));
    recorded.beginStep();
    const StepInput step = recorded.stepInput();
    CHECK(step.pressed == ((1u << static_cast<unsigned>(Action::Up)) | (1u << static_cast<unsigned>(Action::Right)) |
                           (1u << static_cast<unsigned>(Action::Ok))));
    CHECK(step.triggered == step.pressed);
    CHECK(step.moveX == 90); // диагональ: √½ × 127 — по байту на ось
    CHECK(step.moveY == -90);
    CHECK(recorded.moveVector().x == doctest::Approx(90.0f / 127.0f));

    // Воспроизведение: устройства другого ввода ни при чём — логика видит записанное.
    Input replay;
    replay.handleEvent(key(SDL_SCANCODE_LEFT, true));
    replay.beginStep();
    replay.applyStep(step);
    CHECK(replay.isPressed(Action::Right));
    CHECK(replay.isTriggered(Action::Ok));
    CHECK_FALSE(replay.isPressed(Action::Left));
    CHECK(replay.moveVector().x == recorded.moveVector().x);
    CHECK(replay.moveVector().y == recorded.moveVector().y);
    CHECK(replay.stepInput() == step);

    // Правки поля, строка составления и устройство — тоже.
    StepInput typed;
    typed.lastDevice = Device::Touch;
    typed.screenKeyboardShown = true;
    typed.edits = {{TextEditKind::Insert, "Аня"}};
    typed.composition = {"かな", 3};
    typed.editTouch = {true, false, false, 10.0f, 20.0f};
    replay.applyStep(typed);
    CHECK(replay.lastDevice() == Device::Touch);
    REQUIRE(replay.text().edits().size() == 1);
    CHECK(replay.text().edits()[0].text == "Аня");
    CHECK(replay.text().composition().text == "かな");
    CHECK(replay.text().screenKeyboardShown());
    CHECK(replay.editTouch().x == 10.0f);
    CHECK(replay.stepInput() == typed);
}

// --- раскладки, долгое нажатие и захват (M16d) ---

using rccfrg::input::Bindings;
using rccfrg::input::CaptureEvent;
using rccfrg::input::PadButton;

TEST_CASE("раскладка (M16d): встроенная — две клавиши и кнопка, системные клавиши, имена") {
    const Bindings bindings;
    CHECK(bindings.actionCount() == rccfrg::input::kActionCount);
    CHECK(bindings.keys(actionId(Action::Ok))[0] == SDL_SCANCODE_SPACE);
    CHECK(bindings.keys(actionId(Action::Ok))[1] == SDL_SCANCODE_Z);
    CHECK(bindings.keys(actionId(Action::Up))[0] == SDL_SCANCODE_W);
    CHECK(bindings.keys(actionId(Action::Up))[1] == SDL_SCANCODE_UNKNOWN);
    CHECK(bindings.button(actionId(Action::Ok)) == SDL_GAMEPAD_BUTTON_SOUTH);
    CHECK(bindings.button(actionId(Action::Cancel)) == SDL_GAMEPAD_BUTTON_EAST);
    CHECK(bindings.button(actionId(Action::Up)) == rccfrg::input::kNoButton); // крестовина — системная
    CHECK(bindings.buttonActions(SDL_GAMEPAD_BUTTON_BACK) == 0); // Back свободна (с M16d)
    CHECK(bindings.keyActions(SDL_SCANCODE_ESCAPE) == 0); // Esc — системная, не в раскладке

    CHECK(rccfrg::input::systemKey(SDL_SCANCODE_UP));
    CHECK(rccfrg::input::systemKey(SDL_SCANCODE_RETURN));
    CHECK(rccfrg::input::systemKey(SDL_SCANCODE_F3));
    CHECK_FALSE(rccfrg::input::systemKey(SDL_SCANCODE_SPACE));
    CHECK(rccfrg::input::systemButton(SDL_GAMEPAD_BUTTON_START));
    CHECK(rccfrg::input::systemButton(SDL_GAMEPAD_BUTTON_DPAD_LEFT));
    CHECK_FALSE(rccfrg::input::systemButton(SDL_GAMEPAD_BUTTON_BACK));

    // Имена — свои и постоянные: каждая назначаемая клавиша и кнопка читается обратно.
    for (const SDL_Scancode key : rccfrg::input::bindableKeys()) {
        CHECK(rccfrg::input::keyFromName(rccfrg::input::keyName(key)) == key);
        CHECK_FALSE(rccfrg::input::keyLabel(key).empty());
    }
    for (const PadButton button : rccfrg::input::bindableButtons()) {
        CHECK(rccfrg::input::buttonFromName(rccfrg::input::buttonName(button)) == button);
    }
    CHECK(rccfrg::input::keyFromName("LShift") == SDL_SCANCODE_LSHIFT);
    CHECK(rccfrg::input::keyFromName("escape") == SDL_SCANCODE_ESCAPE);
    CHECK(rccfrg::input::keyFromName("нет") == SDL_SCANCODE_UNKNOWN);
    CHECK(rccfrg::input::buttonFromName("lefttrigger") == rccfrg::input::kLeftTrigger);
    CHECK(rccfrg::input::actionFromName("pageup") == Action::PageUp);
    CHECK(rccfrg::input::actionName(Action::PageDown) == "pageDown");
    CHECK(rccfrg::input::keyLabel(SDL_SCANCODE_SPACE) == "Space");
}

TEST_CASE("раскладка (M16d): обмен при конфликте, системные не переназначаются, кнопку не снять") {
    Bindings bindings;
    const auto ok = actionId(Action::Ok);
    const auto cancel = actionId(Action::Cancel);
    const auto menu = actionId(Action::Menu);
    // X — у отмены: ставим её «действию» — обмен, у отмены встаёт прежняя клавиша ячейки (пробел).
    CHECK(bindings.setKey(ok, 0, SDL_SCANCODE_X));
    CHECK(bindings.keys(ok)[0] == SDL_SCANCODE_X);
    CHECK(bindings.keys(cancel)[0] == SDL_SCANCODE_SPACE);
    // Клавиша из другой ячейки того же действия — ячейки меняются местами.
    CHECK(bindings.setKey(ok, 0, SDL_SCANCODE_Z));
    CHECK(bindings.keys(ok)[0] == SDL_SCANCODE_Z);
    CHECK(bindings.keys(ok)[1] == SDL_SCANCODE_X);
    // Свободная клавиша просто встаёт.
    CHECK(bindings.setKey(ok, 1, SDL_SCANCODE_F));
    CHECK(bindings.keyActions(SDL_SCANCODE_F) == (std::uint64_t{1} << ok));
    CHECK(bindings.keyActions(SDL_SCANCODE_X) == 0);
    // Системные клавиши и Debug — нельзя.
    CHECK_FALSE(bindings.setKey(ok, 0, SDL_SCANCODE_RETURN));
    CHECK_FALSE(bindings.setKey(ok, 0, SDL_SCANCODE_UP));
    CHECK_FALSE(bindings.setKey(actionId(Action::Debug), 0, SDL_SCANCODE_G));

    // Кнопка: обмен с действием, у которого она была.
    CHECK(bindings.setButton(ok, SDL_GAMEPAD_BUTTON_EAST));
    CHECK(bindings.button(ok) == SDL_GAMEPAD_BUTTON_EAST);
    CHECK(bindings.button(cancel) == SDL_GAMEPAD_BUTTON_SOUTH);
    // Свободная кнопка: у действия меняется, прежняя освобождается.
    CHECK(bindings.setButton(menu, SDL_GAMEPAD_BUTTON_BACK));
    CHECK(bindings.buttonActions(SDL_GAMEPAD_BUTTON_NORTH) == 0);
    // Системные кнопки и кнопка направлению — нельзя.
    CHECK_FALSE(bindings.setButton(ok, SDL_GAMEPAD_BUTTON_START));
    CHECK_FALSE(bindings.setButton(actionId(Action::Up), SDL_GAMEPAD_BUTTON_NORTH));

    // Действие плагина без кнопки: занятую кнопку взять нельзя — обмен оставил бы то действие без кнопки.
    Bindings withPlugin(rccfrg::input::kActionCount + 1);
    const auto snap = static_cast<rccfrg::input::ActionId>(rccfrg::input::kActionCount);
    rccfrg::input::ActionId taken = 0;
    CHECK_FALSE(withPlugin.setButton(snap, SDL_GAMEPAD_BUTTON_SOUTH, &taken));
    CHECK(taken == ok);
    CHECK(withPlugin.setButton(snap, SDL_GAMEPAD_BUTTON_BACK));
    CHECK(withPlugin.setButton(snap, SDL_GAMEPAD_BUTTON_SOUTH)); // теперь есть что отдать — обмен
    CHECK(withPlugin.button(ok) == SDL_GAMEPAD_BUTTON_BACK);
}

TEST_CASE("раскладка (M16d): слой снимает свои клавиши с других действий, свободное — только если свободно") {
    Bindings bindings(rccfrg::input::kActionCount + 2);
    const auto ok = actionId(Action::Ok);
    const auto cancel = actionId(Action::Cancel);
    const SDL_Scancode keys[] = {SDL_SCANCODE_X, SDL_SCANCODE_F};
    CHECK(bindings.assignKeys(ok, keys));
    CHECK(bindings.keys(ok)[0] == SDL_SCANCODE_X);
    CHECK(bindings.keys(ok)[1] == SDL_SCANCODE_F);
    CHECK(bindings.keys(cancel)[0] == SDL_SCANCODE_UNKNOWN); // X снята с отмены
    CHECK(bindings.keys(cancel)[1] == SDL_SCANCODE_BACKSPACE);
    const SDL_Scancode system[] = {SDL_SCANCODE_ESCAPE};
    CHECK_FALSE(bindings.assignKeys(cancel, system)); // системная пропущена
    CHECK(bindings.keys(cancel)[0] == SDL_SCANCODE_UNKNOWN);

    // Значения по умолчанию действия плагина: P свободна — встаёт, E занята листанием — нет; Back свободна.
    const auto first = static_cast<rccfrg::input::ActionId>(rccfrg::input::kActionCount);
    const SDL_Scancode pluginKeys[] = {SDL_SCANCODE_P, SDL_SCANCODE_E};
    bindings.assignIfFree(first, pluginKeys, SDL_GAMEPAD_BUTTON_BACK);
    CHECK(bindings.keys(first)[0] == SDL_SCANCODE_P);
    CHECK(bindings.keys(first)[1] == SDL_SCANCODE_UNKNOWN);
    CHECK(bindings.button(first) == SDL_GAMEPAD_BUTTON_BACK);
    // Второе действие хочет то же — всё занято.
    bindings.assignIfFree(first + 1, pluginKeys, SDL_GAMEPAD_BUTTON_BACK);
    CHECK(bindings.keys(first + 1)[0] == SDL_SCANCODE_UNKNOWN);
    CHECK(bindings.button(first + 1) == rccfrg::input::kNoButton);
    // Кнопка слоя у действия без кнопки — общая.
    CHECK(bindings.assignButton(first + 1, SDL_GAMEPAD_BUTTON_BACK));
    CHECK(bindings.buttonActions(SDL_GAMEPAD_BUTTON_BACK) ==
          ((std::uint64_t{1} << first) | (std::uint64_t{1} << (first + 1))));
}

TEST_CASE("раскладка в вводе (M16d): переназначенная клавиша, системные клавиши, курок, действия плагинов") {
    Input input;
    Bindings bindings(rccfrg::input::kActionCount + 1);
    const auto snap = static_cast<rccfrg::input::ActionId>(rccfrg::input::kActionCount);
    REQUIRE(bindings.setKey(actionId(Action::Ok), 0, SDL_SCANCODE_F));
    const SDL_Scancode keys[] = {SDL_SCANCODE_P};
    bindings.assignIfFree(snap, keys, rccfrg::input::kRightTrigger);
    input.setBindings(bindings);
    CHECK(input.actionCount() == rccfrg::input::kActionCount + 1);

    input.handleEvent(key(SDL_SCANCODE_F, true));
    input.beginStep();
    CHECK(input.isTriggered(Action::Ok));
    input.handleEvent(key(SDL_SCANCODE_F, false));
    input.handleEvent(key(SDL_SCANCODE_SPACE, true)); // пробел больше не «действие»
    input.beginStep();
    CHECK_FALSE(input.isPressed(Action::Ok));
    input.handleEvent(key(SDL_SCANCODE_SPACE, false));
    input.handleEvent(key(SDL_SCANCODE_RETURN, true)); // Enter — системная, всегда «действие»
    input.beginStep();
    CHECK(input.isTriggered(Action::Ok));
    input.handleEvent(key(SDL_SCANCODE_RETURN, false));
    input.handleEvent(key(SDL_SCANCODE_P, true)); // действие плагина
    input.beginStep();
    CHECK(input.isTriggered(snap));
    CHECK(input.stepInput().triggered == (std::uint64_t{1} << snap));
    input.handleEvent(key(SDL_SCANCODE_P, false));
    input.beginStep();
    CHECK(input.isReleased(snap));

    // Курок дальше половины хода — кнопка раскладки; Back геймпада больше не отмена.
    input.handleEvent(padAxis(3, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, 30000));
    input.handleEvent(padButton(3, SDL_GAMEPAD_BUTTON_BACK, true));
    input.beginStep();
    CHECK(input.isTriggered(snap));
    CHECK_FALSE(input.isPressed(Action::Cancel));
    CHECK(input.lastDevice() == Device::Gamepad);
    input.handleEvent(padAxis(3, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, 1000));
    input.beginStep();
    CHECK_FALSE(input.isPressed(snap));
    // Start — системная кнопка меню.
    input.handleEvent(padButton(3, SDL_GAMEPAD_BUTTON_START, true));
    input.beginStep();
    CHECK(input.isTriggered(Action::Menu));
    // Номер действия вне раскладки — не нажат.
    CHECK_FALSE(input.isPressed(static_cast<rccfrg::input::ActionId>(snap + 1)));

    // Автоматический ввод клавиши и кнопки — через ту же раскладку.
    input.injectKey(SDL_SCANCODE_F, true);
    input.injectKey(SDL_SCANCODE_F, false);
    input.beginStep();
    CHECK(input.isTriggered(Action::Ok));
    input.injectButton(rccfrg::input::kRightTrigger, true);
    input.beginStep();
    CHECK(input.isTriggered(snap));
    input.injectButton(rccfrg::input::kRightTrigger, false);
    input.beginStep();
    CHECK_FALSE(input.isPressed(snap));
}

TEST_CASE("долгое нажатие (M16d): один шаг — когда удержание дошло до порога") {
    Input input;
    input.setLongPressSteps(5);
    input.handleEvent(key(SDL_SCANCODE_X, true));
    int longSteps = 0;
    int at = -1;
    for (int step = 0; step < 20; ++step) {
        input.beginStep();
        if (input.isLongPressed(Action::Cancel)) {
            ++longSteps;
            at = step;
        }
    }
    CHECK(longSteps == 1);
    CHECK(at == 5); // нажато на шаге 0, порог — 5 шагов удержания
    // Короткое нажатие — не долгое.
    input.handleEvent(key(SDL_SCANCODE_X, false));
    input.beginStep();
    input.handleEvent(key(SDL_SCANCODE_X, true));
    input.beginStep();
    input.handleEvent(key(SDL_SCANCODE_X, false));
    for (int step = 0; step < 10; ++step) {
        input.beginStep();
        CHECK_FALSE(input.isLongPressed(Action::Cancel));
    }
    // В записи — своим битом, и воспроизведение его кладёт.
    input.handleEvent(key(SDL_SCANCODE_X, true));
    StepInput longStep;
    for (int step = 0; step <= 5; ++step) {
        input.beginStep();
        longStep = input.stepInput();
    }
    CHECK(longStep.longPressed == (std::uint64_t{1} << actionId(Action::Cancel)));
    Input replay;
    replay.applyStep(longStep);
    CHECK(replay.isLongPressed(Action::Cancel));
}

TEST_CASE("захват клавиши (M16d): сырые нажатия по порядку, только пока он включён") {
    Input input;
    input.handleEvent(key(SDL_SCANCODE_G, true));
    input.beginStep();
    CHECK(input.captured().empty());
    input.setCapturing(true);
    input.handleEvent(key(SDL_SCANCODE_G, false));
    input.handleEvent(key(SDL_SCANCODE_H, true));
    input.handleEvent(key(SDL_SCANCODE_H, true, true)); // автоповтор системы — не нажатие
    input.handleEvent(padButton(2, SDL_GAMEPAD_BUTTON_BACK, true));
    input.handleEvent(padAxis(2, SDL_GAMEPAD_AXIS_LEFT_TRIGGER, 32000));
    input.beginStep();
    const std::vector<CaptureEvent> expected = {
        {false, SDL_SCANCODE_G, false},
        {false, SDL_SCANCODE_H, true},
        {true, SDL_GAMEPAD_BUTTON_BACK, true},
        {true, rccfrg::input::kLeftTrigger, true},
    };
    CHECK(input.captured() == expected);
    CHECK(input.stepInput().captured == expected);
    input.beginStep();
    CHECK(input.captured().empty());
    // Воспроизведение кладёт нажатия захвата шага.
    Input replay;
    StepInput step;
    step.captured = expected;
    replay.applyStep(step);
    CHECK(replay.captured() == expected);
    input.setCapturing(false);
    input.handleEvent(key(SDL_SCANCODE_J, true));
    input.beginStep();
    CHECK(input.captured().empty());
}

TEST_CASE("семейство геймпада (M16e): по типу SDL, в том числе Joy-Con и Switch 2") {
    using rccfrg::input::GamepadFamily;
    using rccfrg::input::gamepadFamily;
    CHECK(gamepadFamily(SDL_GAMEPAD_TYPE_XBOX360) == GamepadFamily::Xbox);
    CHECK(gamepadFamily(SDL_GAMEPAD_TYPE_XBOXONE) == GamepadFamily::Xbox);
    CHECK(gamepadFamily(SDL_GAMEPAD_TYPE_STEAM) == GamepadFamily::Xbox);
    CHECK(gamepadFamily(SDL_GAMEPAD_TYPE_PS3) == GamepadFamily::PlayStation);
    CHECK(gamepadFamily(SDL_GAMEPAD_TYPE_PS4) == GamepadFamily::PlayStation);
    CHECK(gamepadFamily(SDL_GAMEPAD_TYPE_PS5) == GamepadFamily::PlayStation);
    // Switch Pro и Switch 2 Pro SDL отдаёт одним типом, Joy-Con и Joy-Con 2 парой — тоже.
    CHECK(gamepadFamily(SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO) == GamepadFamily::Nintendo);
    CHECK(gamepadFamily(SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_PAIR) == GamepadFamily::Nintendo);
    // Одиночный Joy-Con боком: буквы повёрнуты, у левого — стрелки; значки — по положению.
    CHECK(gamepadFamily(SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_LEFT) == GamepadFamily::Generic);
    CHECK(gamepadFamily(SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT) == GamepadFamily::Generic);
    CHECK(gamepadFamily(SDL_GAMEPAD_TYPE_GAMECUBE) == GamepadFamily::Generic);
    CHECK(gamepadFamily(SDL_GAMEPAD_TYPE_STANDARD) == GamepadFamily::Generic);
    CHECK(gamepadFamily(SDL_GAMEPAD_TYPE_UNKNOWN) == GamepadFamily::Generic);

    // Имена (флаг --device gamepad:ps) и представитель семейства.
    for (const GamepadFamily family :
         {GamepadFamily::Generic, GamepadFamily::Xbox, GamepadFamily::PlayStation, GamepadFamily::Nintendo}) {
        CHECK(rccfrg::input::gamepadFamilyFromName(rccfrg::input::gamepadFamilyName(family)) == family);
        CHECK(gamepadFamily(rccfrg::input::gamepadTypeFor(family)) == family);
    }
    CHECK(rccfrg::input::gamepadFamilyFromName("PS") == GamepadFamily::PlayStation);
    CHECK(rccfrg::input::gamepadFamilyFromName("Xbox") == GamepadFamily::Xbox);
    CHECK_FALSE(rccfrg::input::gamepadFamilyFromName("sega").has_value());
}

TEST_CASE("последний геймпад (M16e): тип — от геймпада, которым играли; автоматический ввод его не меняет") {
    Input input;
    CHECK(input.lastGamepadType() == SDL_GAMEPAD_TYPE_UNKNOWN);
    input.setLastGamepadType(SDL_GAMEPAD_TYPE_PS5);
    CHECK(input.lastGamepadFamily() == rccfrg::input::GamepadFamily::PlayStation);

    // Кнопка автоматического ввода (--press button:…) — устройство «геймпад», а семейство то же (--device gamepad:ps).
    input.injectButton(SDL_GAMEPAD_BUTTON_SOUTH, true);
    input.beginStep();
    CHECK(input.lastDevice() == Device::Gamepad);
    CHECK(input.lastGamepadFamily() == rccfrg::input::GamepadFamily::PlayStation);
    input.injectButton(SDL_GAMEPAD_BUTTON_SOUTH, false);

    // Кнопка геймпада, тип которого SDL не сообщил (синтетическое событие), — общий геймпад.
    input.handleEvent(padButton(7, SDL_GAMEPAD_BUTTON_EAST, true));
    input.beginStep();
    CHECK(input.lastGamepadType() == SDL_GAMEPAD_TYPE_UNKNOWN);
    CHECK(input.lastGamepadFamily() == rccfrg::input::GamepadFamily::Generic);

    // Клавиатура меняет устройство, но не тип геймпада: значки геймпада вернутся те же.
    input.setLastGamepadType(SDL_GAMEPAD_TYPE_XBOXONE);
    input.handleEvent(key(SDL_SCANCODE_SPACE, true));
    input.beginStep();
    CHECK(input.lastDevice() == Device::Keyboard);
    CHECK(input.lastGamepadFamily() == rccfrg::input::GamepadFamily::Xbox);
}

TEST_CASE("вибрация (M16e): геймпад, телефон или ничего — по последнему устройству") {
    using rccfrg::input::RumbleTarget;
    using rccfrg::input::rumbleTarget;
    CHECK(rumbleTarget(Device::Gamepad, true, true) == RumbleTarget::Gamepad);
    CHECK(rumbleTarget(Device::Gamepad, false, true) == RumbleTarget::None); // геймпад отключили
    CHECK(rumbleTarget(Device::Touch, true, true) == RumbleTarget::Phone); // экранным геймпадом — телефон
    CHECK(rumbleTarget(Device::Touch, false, true) == RumbleTarget::Phone);
    CHECK(rumbleTarget(Device::Touch, true, false) == RumbleTarget::None); // без вибромотора
    CHECK(rumbleTarget(Device::Keyboard, true, true) == RumbleTarget::None);

    CHECK(rccfrg::input::rumbleMotor(0.0f) == 0);
    CHECK(rccfrg::input::rumbleMotor(-1.0f) == 0);
    CHECK(rccfrg::input::rumbleMotor(1.0f) == 65535);
    CHECK(rccfrg::input::rumbleMotor(2.0f) == 65535);
    CHECK(rccfrg::input::rumbleMotor(0.5f) == 32768);

    // Без настоящего геймпада и вибромотора ничего не трясётся (и не падает).
    Input input;
    input.injectPress(Action::Ok, Device::Gamepad);
    input.beginStep();
    CHECK(input.rumble(0.8f, 200) == RumbleTarget::None);
    CHECK_FALSE(input.phoneVibrator());
}
