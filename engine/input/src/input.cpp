#include "virtual_pad.hpp"

#include <rccfrg/core/log.hpp>
#include <rccfrg/input/input.hpp>

#include <SDL3/SDL_gamepad.h>
#include <SDL3/SDL_mouse.h>
#include <SDL3/SDL_touch.h>

#include <algorithm>
#include <cmath>
#include <utility>

namespace rccfrg::input {

namespace {

constexpr float kStickDeadZone = 0.2f; // радиальная мёртвая зона стика
constexpr float kStickDigitalLimit = 0.5f; // отклонение стика, которое считается нажатием направления

// «Устройства касаний» для пальцев не с экрана: мышь (с экранным геймпадом она — палец) и касания
// автоматического ввода. Синтетические касания SDL из мыши (SDL_MOUSE_TOUCHID) игнорируются, так что
// этот номер ни с чем не путается; номер автоматических — свой.
constexpr std::uint64_t kMouseTouch = static_cast<std::uint64_t>(SDL_MOUSE_TOUCHID);
constexpr std::uint64_t kInjectedTouch = kMouseTouch - 1;

// Системные клавиши в контексте «текст» (поле ввода): только они нажимают действия.
constexpr std::pair<SDL_Scancode, Action> kTextContextKeys[] = {
    {SDL_SCANCODE_RETURN, Action::Ok},      {SDL_SCANCODE_KP_ENTER, Action::Ok}, {SDL_SCANCODE_ESCAPE, Action::Cancel},
    {SDL_SCANCODE_AC_BACK, Action::Cancel}, {SDL_SCANCODE_UP, Action::Up},       {SDL_SCANCODE_DOWN, Action::Down},
    {SDL_SCANCODE_F3, Action::Debug},
};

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

Input::Input() : m_pad(std::make_unique<detail::VirtualPad>()) {}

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
    m_suppressedKeys.fill(false);
    for (auto& pad : m_gamepads) {
        pad.buttons.fill(false);
        pad.leftX = 0.0f;
        pad.leftY = 0.0f;
    }
    m_pad->clear();
    m_mouseDown = false;
    if (m_editRaw.down) {
        m_editRaw.down = false;
        m_editRaw.pendingRelease = true;
    }
    m_editRaw.active = false;
}

void Input::notePress(Action action) noexcept {
    m_actions[index(action)].pendingPress = true;
}

void Input::notePresses(std::uint32_t actions) noexcept {
    for (std::size_t i = 0; i < kActionCount; ++i) {
        if ((actions & detail::actionBit(static_cast<Action>(i))) != 0) {
            notePress(static_cast<Action>(i));
        }
    }
}

void Input::setVirtualPadEnabled(bool enabled) noexcept {
    m_padEnabled = enabled;
    m_pad->clear();
    m_editRaw = {};
}

void Input::setVirtualPadLayout(const PadLayout& layout) noexcept {
    m_pad->setLayout(layout);
}

const PadLayout& Input::virtualPadLayout() const noexcept {
    return m_pad->layout();
}

bool Input::virtualPadPressed(PadElement element) const noexcept {
    return m_pad->pressed(element);
}

Vec2 Input::virtualPadDirection() const noexcept {
    return m_pad->direction();
}

void Input::setVirtualPadEditing(bool editing) noexcept {
    if (editing == m_padEditing) {
        return;
    }
    m_padEditing = editing;
    // Пальцы, которые уже на экране, не нажимают ни кнопок, ни правки: правку открыли кнопкой
    // геймпада, а закрыли касанием «Готово».
    m_pad->clear();
    m_editRaw = {};
    m_editTouch = {};
    if (editing) {
        m_padVisible = true;
    }
}

void Input::hideVirtualPad() noexcept {
    if (m_padVisible) {
        m_padVisible = false;
        m_pad->clear();
    }
}

void Input::onFingerDown(std::uint64_t touch, std::uint64_t finger, float x, float y) {
    if (!m_padEnabled) {
        return;
    }
    m_lastDevice = Device::Touch;
    if (m_padEditing) {
        if (!m_editRaw.active) {
            m_editRaw = {.active = true,
                         .touch = touch,
                         .finger = finger,
                         .down = true,
                         .pendingPress = true,
                         .pendingRelease = false,
                         .x = x,
                         .y = y};
        }
        return;
    }
    if (!m_padVisible) {
        m_padVisible = true; // это касание только показывает геймпад
        return;
    }
    notePresses(m_pad->touch(touch, finger, x, y));
}

void Input::onFingerMove(std::uint64_t touch, std::uint64_t finger, float x, float y) {
    if (m_editRaw.active && m_editRaw.touch == touch && m_editRaw.finger == finger) {
        m_editRaw.x = x;
        m_editRaw.y = y;
        return;
    }
    notePresses(m_pad->move(touch, finger, x, y));
}

void Input::onFingerUp(std::uint64_t touch, std::uint64_t finger, float x, float y) {
    if (m_editRaw.active && m_editRaw.touch == touch && m_editRaw.finger == finger) {
        m_editRaw.active = false;
        m_editRaw.x = x;
        m_editRaw.y = y;
        if (m_editRaw.down) {
            m_editRaw.down = false;
            m_editRaw.pendingRelease = true;
        }
        return;
    }
    m_pad->lift(touch, finger);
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
    const auto key = static_cast<std::size_t>(scancode);
    const bool text = context() == Context::Text;
    if (text && down && (m_text.composing() || m_text.handleKey(scancode))) {
        // Клавиша правки поля (с автоповтором системы) или клавиша, которую забрал IME: действий не нажимает.
        if (!repeat) {
            m_keys[key] = true;
            m_suppressedKeys[key] = true;
        }
        return;
    }
    if (repeat) {
        return; // автоповтор действий считаем сами, по логическим шагам
    }
    m_keys[key] = down;
    if (!down) {
        m_suppressedKeys[key] = false;
        return;
    }
    bool bound = false;
    if (text) {
        Action action{};
        if (textContextAction(scancode, action)) {
            notePress(action);
            bound = true;
        }
    } else {
        for (const auto& [bindingKey, action] : m_keyBindings) {
            if (bindingKey == scancode) {
                notePress(action);
                bound = true;
            }
        }
    }
    // Играют клавиатурой — экранный геймпад не нужен. «Назад» на Android — жест или кнопка самого
    // телефона, а не клавиатура: геймпад остаётся.
    if (bound && scancode != SDL_SCANCODE_AC_BACK) {
        hideVirtualPad();
    }
}

bool Input::textContextAction(SDL_Scancode scancode, Action& action) noexcept {
    for (const auto& [key, mapped] : kTextContextKeys) {
        if (key == scancode) {
            action = mapped;
            return true;
        }
    }
    return false;
}

bool Input::keyActive(SDL_Scancode scancode) const noexcept {
    const auto key = static_cast<std::size_t>(scancode);
    return m_keys[key] && !m_suppressedKeys[key];
}

ContextId Input::pushContext(Context context) {
    const Context previous = this->context();
    const ContextId id = m_nextContext++;
    m_contexts.push_back({id, context});
    onContextChanged(previous);
    return id;
}

void Input::removeContext(ContextId id) noexcept {
    const auto it =
        std::find_if(m_contexts.begin(), m_contexts.end(), [id](const ContextEntry& entry) { return entry.id == id; });
    if (it == m_contexts.end()) {
        return;
    }
    const Context previous = context();
    m_contexts.erase(it);
    onContextChanged(previous);
}

Context Input::context() const noexcept {
    return m_contexts.empty() ? Context::Map : m_contexts.back().context;
}

void Input::onContextChanged(Context previous) {
    const bool text = context() == Context::Text;
    if (text == (previous == Context::Text)) {
        return;
    }
    // Клавиши, которые держат при входе в поле и выходе из него, не нажимают действий, пока их не отпустят.
    for (std::size_t key = 0; key < m_keys.size(); ++key) {
        if (m_keys[key]) {
            m_suppressedKeys[key] = true;
        }
    }
    m_text.setActive(text);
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
    hideVirtualPad(); // и при запуске игры с подключённым геймпадом: SDL сообщает о нём событием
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
    if (!down) {
        return;
    }
    hideVirtualPad();
    Action action{};
    if (gamepadButtonAction(button, action)) {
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
    if (std::abs(normalized) > kStickDigitalLimit) {
        hideVirtualPad();
    }
}

void Input::handleEvent(const SDL_Event& event) {
    switch (event.type) {
    case SDL_EVENT_KEY_DOWN:
    case SDL_EVENT_KEY_UP:
        onKey(event.key.scancode, event.key.down, event.key.repeat);
        break;
    case SDL_EVENT_TEXT_INPUT:
    case SDL_EVENT_TEXT_EDITING:
        if (m_text.handleEvent(event)) {
            m_lastDevice = Device::Keyboard;
        }
        break;
    case SDL_EVENT_SCREEN_KEYBOARD_SHOWN:
    case SDL_EVENT_SCREEN_KEYBOARD_HIDDEN:
        (void)m_text.handleEvent(event);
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

    // Мышь — палец экранного геймпада (на компьютере с --virtual-gamepad). Мышь, которую SDL
    // изображает из касаний (SDL_TOUCH_MOUSEID), и касания из мыши (SDL_MOUSE_TOUCHID) не считаются.
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_UP: {
        if (event.button.which == SDL_TOUCH_MOUSEID || event.button.button != SDL_BUTTON_LEFT) {
            break;
        }
        const float x = event.button.x * m_pixelDensity;
        const float y = event.button.y * m_pixelDensity;
        if (event.button.down) {
            m_mouseDown = true;
            onFingerDown(kMouseTouch, 0, x, y);
        } else if (m_mouseDown) {
            m_mouseDown = false;
            onFingerUp(kMouseTouch, 0, x, y);
        }
        break;
    }
    case SDL_EVENT_MOUSE_MOTION:
        if (event.motion.which != SDL_TOUCH_MOUSEID && m_mouseDown) {
            onFingerMove(kMouseTouch, 0, event.motion.x * m_pixelDensity, event.motion.y * m_pixelDensity);
        }
        break;

    case SDL_EVENT_FINGER_DOWN:
    case SDL_EVENT_FINGER_MOTION:
    case SDL_EVENT_FINGER_UP:
    case SDL_EVENT_FINGER_CANCELED: {
        if (event.tfinger.touchID == SDL_MOUSE_TOUCHID) {
            break;
        }
        const auto touch = static_cast<std::uint64_t>(event.tfinger.touchID);
        const auto finger = static_cast<std::uint64_t>(event.tfinger.fingerID);
        const float x = event.tfinger.x * static_cast<float>(m_pixelWidth);
        const float y = event.tfinger.y * static_cast<float>(m_pixelHeight);
        if (event.type == SDL_EVENT_FINGER_DOWN) {
            onFingerDown(touch, finger, x, y);
        } else if (event.type == SDL_EVENT_FINGER_MOTION) {
            onFingerMove(touch, finger, x, y);
        } else {
            onFingerUp(touch, finger, x, y);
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
    if (context() == Context::Text) {
        // В поле ввода действия дают только системные клавиши; пока идёт составление IME — ни одна.
        if (m_text.composing()) {
            return false;
        }
        for (const auto& [key, mapped] : kTextContextKeys) {
            if (mapped == action && keyActive(key)) {
                return true;
            }
        }
        return false;
    }
    for (const auto& [key, bound] : m_keyBindings) {
        if (bound == action && keyActive(key)) {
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
    return keyboardHeld(action) || gamepadButtonHeld(action) || (m_pad->held() & detail::actionBit(action)) != 0;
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

void Input::injectPress(Action action, std::optional<Device> device) noexcept {
    notePress(action);
    if (device) {
        m_lastDevice = *device;
        if (*device == Device::Gamepad) {
            hideVirtualPad(); // как кнопка настоящего геймпада
        }
    }
}

void Input::injectTouch(float x, float y) {
    // Палец касается экрана и сразу поднимается; каждое касание — новый палец.
    const std::uint64_t finger = m_injectedTouches++;
    onFingerDown(kInjectedTouch, finger, x, y);
    onFingerUp(kInjectedTouch, finger, x, y);
}

void Input::beginStep() {
    m_text.beginStep();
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
    Vec2 move;
    if (digitalX != 0.0f || digitalY != 0.0f) {
        const float length = std::hypot(digitalX, digitalY);
        move = {digitalX / length, digitalY / length};
    } else {
        move = stickVector();
    }
    // По байту на ось (M16c): то, что видит игра, запись ввода хранит без потерь.
    const auto quantize = [](float value) {
        return static_cast<std::int8_t>(std::lround(std::clamp(value, -1.0f, 1.0f) * 127.0f));
    };
    m_moveX = quantize(move.x);
    m_moveY = quantize(move.y);
    m_moveVector = {static_cast<float>(m_moveX) / 127.0f, static_cast<float>(m_moveY) / 127.0f};

    m_editTouch.triggered = m_editRaw.pendingPress;
    m_editTouch.released = m_editRaw.pendingRelease && !m_editRaw.down;
    m_editTouch.pressed = m_editRaw.down || m_editRaw.pendingPress;
    m_editTouch.x = m_editRaw.x;
    m_editTouch.y = m_editRaw.y;
    m_editRaw.pendingPress = false;
    m_editRaw.pendingRelease = false;
}

StepInput Input::stepInput() const {
    StepInput step;
    for (std::size_t i = 0; i < kActionCount; ++i) {
        const auto bit = static_cast<std::uint16_t>(1u << i);
        const ActionState& state = m_actions[i];
        step.pressed |= state.pressed ? bit : 0u;
        step.triggered |= state.triggered ? bit : 0u;
        step.released |= state.released ? bit : 0u;
        step.repeated |= state.repeated ? bit : 0u;
    }
    step.moveX = m_moveX;
    step.moveY = m_moveY;
    step.lastDevice = m_lastDevice;
    step.screenKeyboardShown = m_text.screenKeyboardShown();
    step.editTouch = m_editTouch;
    step.edits.assign(m_text.edits().begin(), m_text.edits().end());
    step.composition = m_text.composition();
    return step;
}

void Input::applyStep(const StepInput& step) {
    for (std::size_t i = 0; i < kActionCount; ++i) {
        const auto bit = static_cast<std::uint16_t>(1u << i);
        ActionState& state = m_actions[i];
        state.pressed = (step.pressed & bit) != 0;
        state.triggered = (step.triggered & bit) != 0;
        state.released = (step.released & bit) != 0;
        state.repeated = (step.repeated & bit) != 0;
    }
    m_moveX = step.moveX;
    m_moveY = step.moveY;
    m_moveVector = {static_cast<float>(m_moveX) / 127.0f, static_cast<float>(m_moveY) / 127.0f};
    m_lastDevice = step.lastDevice;
    m_editTouch = step.editTouch;
    m_text.applyStep(step.edits, step.composition, step.screenKeyboardShown);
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
        {Action::Menu, SDL_SCANCODE_MENU}, // клавиша Menu (Android-клавиатуры и пульты)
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
