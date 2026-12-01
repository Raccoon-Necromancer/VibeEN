#include <rccfrg/core/log.hpp>
#include <rccfrg/input/input.hpp>

#include <SDL3/SDL_gamepad.h>
#include <SDL3/SDL_mouse.h>
#include <SDL3/SDL_touch.h>

#include <algorithm>
#include <cmath>

namespace rccfrg::input {

namespace {

constexpr float kStickDeadZone = 0.2f; // радиальная мёртвая зона стика
constexpr float kStickDigitalLimit = 0.5f; // отклонение стика, которое считается нажатием направления

std::size_t index(Action action) noexcept {
    return static_cast<std::size_t>(action);
}

// Какое действие даёт кнопка геймпада (позиционная раскладка: South — нижняя кнопка).
bool gamepadButtonAction(int button, Action& action) noexcept {
    switch (button) {
    case SDL_GAMEPAD_BUTTON_SOUTH:
        action = Action::Ok;
        return true;
    case SDL_GAMEPAD_BUTTON_EAST:
    case SDL_GAMEPAD_BUTTON_BACK:
        action = Action::Cancel;
        return true;
    case SDL_GAMEPAD_BUTTON_NORTH:
    case SDL_GAMEPAD_BUTTON_START:
        action = Action::Menu;
        return true;
    case SDL_GAMEPAD_BUTTON_WEST:
        action = Action::Dash;
        return true;
    case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER:
        action = Action::PageUp;
        return true;
    case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER:
        action = Action::PageDown;
        return true;
    case SDL_GAMEPAD_BUTTON_DPAD_UP:
        action = Action::Up;
        return true;
    case SDL_GAMEPAD_BUTTON_DPAD_DOWN:
        action = Action::Down;
        return true;
    case SDL_GAMEPAD_BUTTON_DPAD_LEFT:
        action = Action::Left;
        return true;
    case SDL_GAMEPAD_BUTTON_DPAD_RIGHT:
        action = Action::Right;
        return true;
    default:
        return false;
    }
}

} // namespace

Input::Input() = default;

Input::~Input() {
    for (auto& pad : m_gamepads) {
        if (pad.handle != nullptr) {
            SDL_CloseGamepad(pad.handle);
        }
    }
}

void Input::setWindowMetrics(int pixelWidth, int pixelHeight, float pixelDensity) noexcept {
    m_pixelWidth = std::max(1, pixelWidth);
    m_pixelHeight = std::max(1, pixelHeight);
    m_pixelDensity = pixelDensity > 0.0f ? pixelDensity : 1.0f;
}

void Input::bindKey(Action action, SDL_Scancode scancode) {
    m_keyBindings.emplace_back(scancode, action);
}

void Input::clearKeyBindings() {
    m_keyBindings.clear();
}

void Input::releaseAll() noexcept {
    m_keys.fill(false);
    for (auto& pad : m_gamepads) {
        pad.buttons.fill(false);
        pad.leftX = 0.0f;
        pad.leftY = 0.0f;
    }
    if (m_pointerRaw.down) {
        m_pointerRaw.down = false;
        m_pointerRaw.pendingRelease = true;
    }
    m_pointerRaw.fingerActive = false;
}

void Input::notePress(Action action) noexcept {
    m_actions[index(action)].pendingPress = true;
}

Input::Gamepad& Input::gamepad(SDL_JoystickID id) {
    for (auto& pad : m_gamepads) {
        if (pad.id == id) {
            return pad;
        }
    }
    // Событие от геймпада, о котором мы не знали (например, в тестах) — заводим запись.
    Gamepad pad;
    pad.id = id;
    m_gamepads.push_back(pad);
    return m_gamepads.back();
}

void Input::onKey(SDL_Scancode scancode, bool down, bool repeat) {
    if (scancode <= SDL_SCANCODE_UNKNOWN || scancode >= SDL_SCANCODE_COUNT) {
        return;
    }
    m_lastDevice = Device::Keyboard;
    if (repeat) {
        return; // автоповтор считаем сами, по логическим шагам
    }
    m_keys[static_cast<std::size_t>(scancode)] = down;
    if (down) {
        for (const auto& [key, action] : m_keyBindings) {
            if (key == scancode) {
                notePress(action);
            }
        }
    }
}

void Input::onGamepadAdded(SDL_JoystickID id) {
    Gamepad& pad = gamepad(id);
    if (pad.handle == nullptr) {
        pad.handle = SDL_OpenGamepad(id);
        if (pad.handle != nullptr) {
            const char* name = SDL_GetGamepadName(pad.handle);
            RCCFRG_LOG_INFO("input", "Подключён геймпад: %s", name != nullptr ? name : "без названия");
        }
    }
}

void Input::onGamepadRemoved(SDL_JoystickID id) {
    const auto it =
        std::find_if(m_gamepads.begin(), m_gamepads.end(), [id](const Gamepad& pad) { return pad.id == id; });
    if (it == m_gamepads.end()) {
        return;
    }
    if (it->handle != nullptr) {
        SDL_CloseGamepad(it->handle);
    }
    m_gamepads.erase(it);
    RCCFRG_LOG_INFO("input", "Геймпад отключён");
}

void Input::onGamepadButton(SDL_JoystickID id, int button, bool down) {
    if (button < 0 || button >= SDL_GAMEPAD_BUTTON_COUNT) {
        return;
    }
    Gamepad& pad = gamepad(id);
    pad.buttons[static_cast<std::size_t>(button)] = down;
    m_lastDevice = Device::Gamepad;
    Action action{};
    if (down && gamepadButtonAction(button, action)) {
        notePress(action);
    }
}

void Input::onGamepadAxis(SDL_JoystickID id, int axis, std::int16_t value) {
    Gamepad& pad = gamepad(id);
    const float normalized = std::clamp(static_cast<float>(value) / 32767.0f, -1.0f, 1.0f);
    if (axis == SDL_GAMEPAD_AXIS_LEFTX) {
        pad.leftX = normalized;
    } else if (axis == SDL_GAMEPAD_AXIS_LEFTY) {
        pad.leftY = normalized;
    } else {
        return;
    }
    if (std::abs(normalized) > kStickDeadZone) {
        m_lastDevice = Device::Gamepad;
    }
}

void Input::handleEvent(const SDL_Event& event) {
    switch (event.type) {
    case SDL_EVENT_KEY_DOWN:
    case SDL_EVENT_KEY_UP:
        onKey(event.key.scancode, event.key.down, event.key.repeat);
        break;

    case SDL_EVENT_GAMEPAD_ADDED:
        onGamepadAdded(event.gdevice.which);
        break;
    case SDL_EVENT_GAMEPAD_REMOVED:
        onGamepadRemoved(event.gdevice.which);
        break;
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
    case SDL_EVENT_GAMEPAD_BUTTON_UP:
        onGamepadButton(event.gbutton.which, event.gbutton.button, event.gbutton.down);
        break;
    case SDL_EVENT_GAMEPAD_AXIS_MOTION:
        onGamepadAxis(event.gaxis.which, event.gaxis.axis, event.gaxis.value);
        break;

    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_UP:
        if (event.button.which == SDL_TOUCH_MOUSEID || event.button.button != SDL_BUTTON_LEFT) {
            break;
        }
        m_lastDevice = Device::Mouse;
        m_pointerRaw.device = Device::Mouse;
        m_pointerRaw.x = event.button.x * m_pixelDensity;
        m_pointerRaw.y = event.button.y * m_pixelDensity;
        if (event.button.down) {
            m_pointerRaw.down = true;
            m_pointerRaw.pendingPress = true;
        } else if (m_pointerRaw.down) {
            m_pointerRaw.down = false;
            m_pointerRaw.pendingRelease = true;
        }
        break;
    case SDL_EVENT_MOUSE_MOTION:
        if (event.motion.which == SDL_TOUCH_MOUSEID || m_pointerRaw.fingerActive) {
            break;
        }
        m_pointerRaw.device = Device::Mouse;
        m_pointerRaw.x = event.motion.x * m_pixelDensity;
        m_pointerRaw.y = event.motion.y * m_pixelDensity;
        break;

    case SDL_EVENT_MOUSE_WHEEL: {
        if (event.wheel.which == SDL_TOUCH_MOUSEID) {
            break;
        }
        const float clicks = event.wheel.direction == SDL_MOUSEWHEEL_FLIPPED ? -event.wheel.y : event.wheel.y;
        m_pointerRaw.wheel += clicks;
        m_pointerRaw.device = Device::Mouse;
        m_pointerRaw.x = event.wheel.mouse_x * m_pixelDensity;
        m_pointerRaw.y = event.wheel.mouse_y * m_pixelDensity;
        m_lastDevice = Device::Mouse;
        break;
    }

    case SDL_EVENT_FINGER_DOWN:
    case SDL_EVENT_FINGER_MOTION:
    case SDL_EVENT_FINGER_UP:
    case SDL_EVENT_FINGER_CANCELED: {
        if (event.tfinger.touchID == SDL_MOUSE_TOUCHID) {
            break;
        }
        const bool isPrimary = !m_pointerRaw.fingerActive || m_pointerRaw.finger == event.tfinger.fingerID;
        if (!isPrimary) {
            break; // жесты несколькими пальцами — позже
        }
        m_lastDevice = Device::Touch;
        m_pointerRaw.device = Device::Touch;
        m_pointerRaw.x = event.tfinger.x * static_cast<float>(m_pixelWidth);
        m_pointerRaw.y = event.tfinger.y * static_cast<float>(m_pixelHeight);
        if (event.type == SDL_EVENT_FINGER_DOWN) {
            m_pointerRaw.fingerActive = true;
            m_pointerRaw.finger = event.tfinger.fingerID;
            m_pointerRaw.down = true;
            m_pointerRaw.pendingPress = true;
        } else if (event.type == SDL_EVENT_FINGER_UP || event.type == SDL_EVENT_FINGER_CANCELED) {
            m_pointerRaw.fingerActive = false;
            if (m_pointerRaw.down) {
                m_pointerRaw.down = false;
                m_pointerRaw.pendingRelease = true;
            }
        }
        break;
    }

    case SDL_EVENT_WINDOW_FOCUS_LOST:
        releaseAll();
        break;

    default:
        break;
    }
}

bool Input::keyboardHeld(Action action) const noexcept {
    for (const auto& [key, bound] : m_keyBindings) {
        if (bound == action && m_keys[static_cast<std::size_t>(key)]) {
            return true;
        }
    }
    return false;
}

bool Input::gamepadButtonHeld(Action action) const noexcept {
    for (const auto& pad : m_gamepads) {
        for (int button = 0; button < SDL_GAMEPAD_BUTTON_COUNT; ++button) {
            Action mapped{};
            if (pad.buttons[static_cast<std::size_t>(button)] && gamepadButtonAction(button, mapped) &&
                mapped == action) {
                return true;
            }
        }
    }
    return false;
}

// Стик тоже «нажимает» направления — так им можно управлять курсором в меню.
bool Input::stickHeld(Action action) const noexcept {
    for (const auto& pad : m_gamepads) {
        if ((action == Action::Left && pad.leftX < -kStickDigitalLimit) ||
            (action == Action::Right && pad.leftX > kStickDigitalLimit) ||
            (action == Action::Up && pad.leftY < -kStickDigitalLimit) ||
            (action == Action::Down && pad.leftY > kStickDigitalLimit)) {
            return true;
        }
    }
    return false;
}

bool Input::digitalHeld(Action action) const noexcept {
    return keyboardHeld(action) || gamepadButtonHeld(action);
}

Vec2 Input::stickVector() const noexcept {
    Vec2 best;
    float bestLength = 0.0f;
    for (const auto& pad : m_gamepads) {
        const float length = std::hypot(pad.leftX, pad.leftY);
        if (length > bestLength) {
            bestLength = length;
            best = {pad.leftX, pad.leftY};
        }
    }
    if (bestLength <= kStickDeadZone) {
        return {};
    }
    // Растягиваем диапазон после мёртвой зоны до [0, 1], чтобы не было скачка скорости.
    const float scaled = std::min(1.0f, (bestLength - kStickDeadZone) / (1.0f - kStickDeadZone));
    return {best.x / bestLength * scaled, best.y / bestLength * scaled};
}

void Input::injectPress(Action action) noexcept {
    notePress(action);
}

void Input::injectTap(float x, float y) noexcept {
    m_pointerRaw.x = x;
    m_pointerRaw.y = y;
    m_pointerRaw.device = Device::Touch;
    m_pointerRaw.pendingPress = true;
    m_pointerRaw.pendingRelease = !m_pointerRaw.down;
    m_lastDevice = Device::Touch;
}

void Input::injectWheel(float x, float y, float clicks) noexcept {
    m_pointerRaw.x = x;
    m_pointerRaw.y = y;
    m_pointerRaw.device = Device::Mouse;
    m_pointerRaw.wheel += clicks;
    m_lastDevice = Device::Mouse;
}

void Input::beginStep() {
    // Клавиши и кнопки (без стика) в этом шаге — для вектора движения. Короткое нажатие между
    // шагами тоже считается: иначе быстрый тап по стрелке не сдвинул бы героя.
    std::array<bool, kActionCount> digital{};
    for (std::size_t i = 0; i < kActionCount; ++i) {
        const auto action = static_cast<Action>(i);
        ActionState& state = m_actions[i];
        digital[i] = digitalHeld(action) || state.pendingPress;
        const bool held = digitalHeld(action) || stickHeld(action);
        const bool pressedNow = held || state.pendingPress;

        state.triggered = pressedNow && (!state.pressed || state.pendingPress);
        state.released = state.pressed && !pressedNow;
        state.pressed = pressedNow;
        state.pendingPress = false;

        if (state.triggered) {
            state.heldSteps = 0;
            state.repeated = true;
        } else if (state.pressed) {
            ++state.heldSteps;
            const int sinceDelay = state.heldSteps - m_repeat.firstDelaySteps;
            state.repeated = sinceDelay >= 0 && m_repeat.intervalSteps > 0 && sinceDelay % m_repeat.intervalSteps == 0;
        } else {
            state.heldSteps = 0;
            state.repeated = false;
        }
    }

    // Направление: клавиши и крестовина (8 направлений) важнее стика; без них — аналоговый стик.
    const auto axis = [&digital](Action negative, Action positive) {
        return (digital[index(positive)] ? 1.0f : 0.0f) - (digital[index(negative)] ? 1.0f : 0.0f);
    };
    const float digitalX = axis(Action::Left, Action::Right);
    const float digitalY = axis(Action::Up, Action::Down);
    if (digitalX != 0.0f || digitalY != 0.0f) {
        const float length = std::hypot(digitalX, digitalY);
        m_moveVector = {digitalX / length, digitalY / length};
    } else {
        m_moveVector = stickVector();
    }

    m_pointer.triggered = m_pointerRaw.pendingPress;
    m_pointer.released = m_pointerRaw.pendingRelease && !m_pointerRaw.down;
    m_pointer.pressed = m_pointerRaw.down || m_pointerRaw.pendingPress;
    m_pointer.x = m_pointerRaw.x;
    m_pointer.y = m_pointerRaw.y;
    m_pointer.device = m_pointerRaw.device;
    m_pointer.wheel = m_pointerRaw.wheel;
    m_pointerRaw.wheel = 0.0f;
    m_pointerRaw.pendingPress = false;
    m_pointerRaw.pendingRelease = false;
}

bool Input::isPressed(Action action) const noexcept {
    return m_actions[index(action)].pressed;
}

bool Input::isTriggered(Action action) const noexcept {
    return m_actions[index(action)].triggered;
}

bool Input::isReleased(Action action) const noexcept {
    return m_actions[index(action)].released;
}

bool Input::isRepeated(Action action) const noexcept {
    return m_actions[index(action)].repeated;
}

void applyDefaultKeyBindings(Input& input) {
    input.clearKeyBindings();
    const std::pair<Action, SDL_Scancode> bindings[] = {
        {Action::Up, SDL_SCANCODE_UP},
        {Action::Up, SDL_SCANCODE_W},
        {Action::Down, SDL_SCANCODE_DOWN},
        {Action::Down, SDL_SCANCODE_S},
        {Action::Left, SDL_SCANCODE_LEFT},
        {Action::Left, SDL_SCANCODE_A},
        {Action::Right, SDL_SCANCODE_RIGHT},
        {Action::Right, SDL_SCANCODE_D},
        {Action::Ok, SDL_SCANCODE_RETURN},
        {Action::Ok, SDL_SCANCODE_KP_ENTER},
        {Action::Ok, SDL_SCANCODE_SPACE},
        {Action::Ok, SDL_SCANCODE_Z},
        {Action::Cancel, SDL_SCANCODE_ESCAPE},
        {Action::Cancel, SDL_SCANCODE_X},
        {Action::Cancel, SDL_SCANCODE_BACKSPACE},
        {Action::Cancel, SDL_SCANCODE_AC_BACK}, // кнопка «Назад» на Android
        {Action::Menu, SDL_SCANCODE_ESCAPE},
        {Action::Menu, SDL_SCANCODE_TAB},
        {Action::Menu, SDL_SCANCODE_M},
        {Action::Dash, SDL_SCANCODE_LSHIFT},
        {Action::Dash, SDL_SCANCODE_RSHIFT},
        {Action::PageUp, SDL_SCANCODE_Q},
        {Action::PageUp, SDL_SCANCODE_PAGEUP},
        {Action::PageDown, SDL_SCANCODE_E},
        {Action::PageDown, SDL_SCANCODE_PAGEDOWN},
        {Action::Debug, SDL_SCANCODE_F3},
    };
    for (const auto& [action, key] : bindings) {
        input.bindKey(action, key);
    }
}

} // namespace rccfrg::input
