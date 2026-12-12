#include "virtual_pad.hpp"

#include <rccfrg/core/log.hpp>
#include <rccfrg/input/input.hpp>

#include <SDL3/SDL_gamepad.h>
#include <SDL3/SDL_init.h>
#include <SDL3/SDL_mouse.h>
#include <SDL3/SDL_touch.h>

#include <algorithm>
#include <cmath>
#include <string>
#include <string_view>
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
// Геймпад автоматического ввода (--press button:…): номер, которого у настоящих геймпадов SDL не бывает.
constexpr SDL_JoystickID kInjectedPad = 0x7fffffffu;

// Системные клавиши в контексте «текст» (поле ввода): только они нажимают действия.
constexpr std::pair<SDL_Scancode, Action> kTextContextKeys[] = {
    {SDL_SCANCODE_RETURN, Action::Ok},      {SDL_SCANCODE_KP_ENTER, Action::Ok}, {SDL_SCANCODE_ESCAPE, Action::Cancel},
    {SDL_SCANCODE_AC_BACK, Action::Cancel}, {SDL_SCANCODE_UP, Action::Up},       {SDL_SCANCODE_DOWN, Action::Down},
    {SDL_SCANCODE_F3, Action::Debug},
};

constexpr float kTriggerLimit = 0.5f; // курок дальше половины хода — нажатая кнопка (раскладки M16d)

std::uint64_t bit(std::size_t index) noexcept {
    return std::uint64_t{1} << index;
}

} // namespace

Input::Input() : m_pad(std::make_unique<detail::VirtualPad>()) {}

Input::~Input() {
    for (auto& pad : m_gamepads) {
        if (pad.handle != nullptr) {
            SDL_CloseGamepad(pad.handle);
        }
    }
    if (m_phoneHaptic != nullptr) {
        SDL_CloseHaptic(m_phoneHaptic);
    }
}

bool Input::openPhoneVibrator() {
    if (m_phoneHaptic != nullptr) {
        return true;
    }
#if defined(SDL_PLATFORM_ANDROID)
    if (!SDL_InitSubSystem(SDL_INIT_HAPTIC)) {
        RCCFRG_LOG_WARN("input", "Вибрация телефона: подсистема SDL не запустилась: %s", SDL_GetError());
        return false;
    }
    int count = 0;
    SDL_HapticID* ids = SDL_GetHaptics(&count);
    for (int i = 0; ids != nullptr && i < count && m_phoneHaptic == nullptr; ++i) {
        // Обвязка SDL для Android (SDLHapticHandler) называет вибромотор самого телефона так.
        const char* name = SDL_GetHapticNameForID(ids[i]);
        if (name == nullptr || std::string_view(name) != "VIBRATOR_SERVICE") {
            continue;
        }
        m_phoneHaptic = SDL_OpenHaptic(ids[i]);
        if (m_phoneHaptic != nullptr && !SDL_InitHapticRumble(m_phoneHaptic)) {
            RCCFRG_LOG_WARN("input", "Вибрация телефона недоступна: %s", SDL_GetError());
            SDL_CloseHaptic(m_phoneHaptic);
            m_phoneHaptic = nullptr;
        }
    }
    SDL_free(ids);
    RCCFRG_LOG_INFO("input", "Вибромотор телефона: %s", m_phoneHaptic != nullptr ? "есть" : "нет");
#endif
    return m_phoneHaptic != nullptr;
}

RumbleTarget Input::rumble(float strength, int durationMs) {
    const auto padIt = std::find_if(m_gamepads.begin(), m_gamepads.end(), [this](const Gamepad& pad) {
        return pad.id == m_lastGamepad && pad.handle != nullptr;
    });
    const RumbleTarget target = rumbleTarget(m_lastDevice, padIt != m_gamepads.end(), m_phoneHaptic != nullptr);
    const int duration = std::max(0, durationMs);
    switch (target) {
    case RumbleTarget::Gamepad: {
        const std::uint16_t motor = rumbleMotor(strength);
        if (!SDL_RumbleGamepad(padIt->handle, motor, motor, static_cast<Uint32>(duration))) {
            RCCFRG_LOG_DEBUG("input", "Геймпад не вибрирует: %s", SDL_GetError());
        }
        break;
    }
    case RumbleTarget::Phone:
        if (!SDL_PlayHapticRumble(m_phoneHaptic, std::clamp(strength, 0.0f, 1.0f), static_cast<Uint32>(duration))) {
            RCCFRG_LOG_DEBUG("input", "Телефон не вибрирует: %s", SDL_GetError());
        }
        break;
    case RumbleTarget::None:
        break;
    }
    return target;
}

void Input::noteGamepad(const Gamepad& pad) noexcept {
    m_lastDevice = Device::Gamepad;
    if (pad.id == kInjectedPad) {
        return; // геймпад автоматического ввода — без типа: семейство остаётся заданным (--device gamepad:ps)
    }
    m_lastGamepad = pad.id;
    m_lastGamepadType = pad.type;
}

void Input::setWindowMetrics(int pixelWidth, int pixelHeight, float pixelDensity) noexcept {
    m_pixelWidth = std::max(1, pixelWidth);
    m_pixelHeight = std::max(1, pixelHeight);
    m_pixelDensity = pixelDensity > 0.0f ? pixelDensity : 1.0f;
}

void Input::setBindings(const Bindings& bindings) {
    m_bindings = bindings;
    for (std::size_t i = m_bindings.actionCount(); i < kMaxActions; ++i) {
        m_actions[i] = {};
    }
}

void Input::setCapturing(bool capturing) noexcept {
    m_capturing = capturing;
    m_pendingCapture.clear();
    m_captured.clear();
}

void Input::noteCapture(bool button, int code, bool down) {
    if (m_capturing) {
        m_pendingCapture.push_back({button, static_cast<std::int16_t>(code), down});
    }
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

void Input::notePress(ActionId action) noexcept {
    if (action < m_bindings.actionCount()) {
        m_actions[action].pendingPress = true;
    }
}

void Input::notePresses(std::uint64_t actions) noexcept {
    for (std::size_t i = 0; i < m_bindings.actionCount(); ++i) {
        if ((actions & bit(i)) != 0) {
            m_actions[i].pendingPress = true;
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
    if (!repeat) {
        noteCapture(false, scancode, down);
    }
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
    std::uint64_t actions = 0;
    if (text) {
        Action action{};
        if (textContextAction(scancode, action)) {
            actions = bit(actionId(action));
        }
    } else {
        actions = systemKeyActions(scancode) | m_bindings.keyActions(scancode);
    }
    notePresses(actions);
    // Играют клавиатурой — экранный геймпад не нужен. «Назад» на Android — жест или кнопка самого
    // телефона, а не клавиатура: геймпад остаётся.
    if (actions != 0 && scancode != SDL_SCANCODE_AC_BACK) {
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
            pad.type = SDL_GetGamepadType(pad.handle);
            const char* name = SDL_GetGamepadName(pad.handle);
            const char* type = SDL_GetGamepadStringForType(pad.type);
            RCCFRG_LOG_INFO("input", "Подключён геймпад: %s (тип %s, значки — %s)",
                            name != nullptr ? name : "без названия", type != nullptr ? type : "unknown",
                            std::string(gamepadFamilyName(gamepadFamily(pad.type))).c_str());
            if (m_lastGamepad == 0) {
                // Значки — по нему, пока не нажали кнопку другого.
                m_lastGamepadType = pad.type;
            }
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

void Input::onGamepadButton(SDL_JoystickID id, PadButton button, bool down) {
    if (button < 0 || static_cast<std::size_t>(button) >= kPadButtonCount) {
        return;
    }
    Gamepad& pad = gamepad(id);
    pad.buttons[static_cast<std::size_t>(button)] = down;
    noteGamepad(pad);
    noteCapture(true, button, down);
    if (!down) {
        return;
    }
    hideVirtualPad();
    notePresses(systemButtonActions(button) | m_bindings.buttonActions(button));
}

void Input::onGamepadAxis(SDL_JoystickID id, int axis, std::int16_t value) {
    const float normalized = std::clamp(static_cast<float>(value) / 32767.0f, -1.0f, 1.0f);
    if (axis == SDL_GAMEPAD_AXIS_LEFT_TRIGGER || axis == SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) {
        // Курок — кнопка раскладки (M16d): нажат дальше половины хода.
        const PadButton button = axis == SDL_GAMEPAD_AXIS_LEFT_TRIGGER ? kLeftTrigger : kRightTrigger;
        const bool down = normalized > kTriggerLimit;
        if (down != gamepad(id).buttons[static_cast<std::size_t>(button)]) {
            onGamepadButton(id, button, down);
        }
        return;
    }
    Gamepad& pad = gamepad(id);
    if (axis == SDL_GAMEPAD_AXIS_LEFTX) {
        pad.leftX = normalized;
    } else if (axis == SDL_GAMEPAD_AXIS_LEFTY) {
        pad.leftY = normalized;
    } else {
        return;
    }
    if (std::abs(normalized) > kStickDeadZone) {
        noteGamepad(pad);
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

std::uint64_t Input::keyboardHeld() const noexcept {
    std::uint64_t actions = 0;
    if (context() == Context::Text) {
        // В поле ввода действия дают только системные клавиши; пока идёт составление IME — ни одна.
        if (m_text.composing()) {
            return 0;
        }
        for (const auto& [key, mapped] : kTextContextKeys) {
            if (keyActive(key)) {
                actions |= bit(actionId(mapped));
            }
        }
        return actions;
    }
    // Только клавиши, у которых могут быть действия: системные и переназначаемые.
    const auto held = [this](SDL_Scancode key) {
        const auto index = static_cast<std::size_t>(key);
        return index < m_keys.size() && m_keys[index] && !m_suppressedKeys[index];
    };
    for (const SDL_Scancode key : systemKeyList()) {
        if (held(key)) {
            actions |= systemKeyActions(key);
        }
    }
    for (const SDL_Scancode key : bindableKeys()) {
        if (held(key)) {
            actions |= m_bindings.keyActions(key);
        }
    }
    return actions;
}

std::uint64_t Input::gamepadButtonsHeld() const noexcept {
    std::uint64_t actions = 0;
    for (const auto& pad : m_gamepads) {
        for (std::size_t button = 0; button < kPadButtonCount; ++button) {
            if (pad.buttons[button]) {
                const auto padButton = static_cast<PadButton>(button);
                actions |= systemButtonActions(padButton) | m_bindings.buttonActions(padButton);
            }
        }
    }
    return actions;
}

// Стик тоже «нажимает» направления — так им можно управлять курсором в меню.
std::uint64_t Input::stickHeld() const noexcept {
    std::uint64_t actions = 0;
    for (const auto& pad : m_gamepads) {
        if (pad.leftX < -kStickDigitalLimit) {
            actions |= bit(actionId(Action::Left));
        }
        if (pad.leftX > kStickDigitalLimit) {
            actions |= bit(actionId(Action::Right));
        }
        if (pad.leftY < -kStickDigitalLimit) {
            actions |= bit(actionId(Action::Up));
        }
        if (pad.leftY > kStickDigitalLimit) {
            actions |= bit(actionId(Action::Down));
        }
    }
    return actions;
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

void Input::injectPress(ActionId action, std::optional<Device> device) noexcept {
    notePress(action);
    if (device) {
        m_lastDevice = *device;
        if (*device == Device::Gamepad) {
            hideVirtualPad(); // как кнопка настоящего геймпада
        }
    }
}

void Input::injectKey(SDL_Scancode key, bool down) {
    onKey(key, down, false);
}

void Input::injectButton(PadButton button, bool down) {
    onGamepadButton(kInjectedPad, button, down);
}

void Input::injectTouch(float x, float y) {
    // Палец касается экрана и сразу поднимается; каждое касание — новый палец.
    const std::uint64_t finger = m_injectedTouches++;
    onFingerDown(kInjectedTouch, finger, x, y);
    onFingerUp(kInjectedTouch, finger, x, y);
}

void Input::beginStep() {
    m_text.beginStep();
    m_captured = std::exchange(m_pendingCapture, {});
    // Клавиши и кнопки (без стика) в этом шаге — для вектора движения. Короткое нажатие между
    // шагами тоже считается: иначе быстрый тап по стрелке не сдвинул бы героя.
    const std::uint64_t held = keyboardHeld() | gamepadButtonsHeld() | m_pad->held();
    const std::uint64_t stick = stickHeld();
    std::array<bool, kActionCount> digital{};
    for (std::size_t i = 0; i < m_bindings.actionCount(); ++i) {
        ActionState& state = m_actions[i];
        const bool digitalNow = (held & bit(i)) != 0;
        if (i < kActionCount) {
            digital[i] = digitalNow || state.pendingPress;
        }
        const bool pressedNow = digitalNow || (stick & bit(i)) != 0 || state.pendingPress;

        state.triggered = pressedNow && (!state.pressed || state.pendingPress);
        state.released = state.pressed && !pressedNow;
        state.pressed = pressedNow;
        state.pendingPress = false;
        state.longPressed = false;

        if (state.triggered) {
            state.heldSteps = 0;
            state.repeated = true;
        } else if (state.pressed) {
            ++state.heldSteps;
            const int sinceDelay = state.heldSteps - m_repeat.firstDelaySteps;
            state.repeated = sinceDelay >= 0 && m_repeat.intervalSteps > 0 && sinceDelay % m_repeat.intervalSteps == 0;
            state.longPressed = state.heldSteps == m_longPressSteps;
        } else {
            state.heldSteps = 0;
            state.repeated = false;
        }
    }

    // Направление: клавиши и крестовина (8 направлений) важнее стика; без них — аналоговый стик.
    const auto axis = [&digital](Action negative, Action positive) {
        return (digital[actionId(positive)] ? 1.0f : 0.0f) - (digital[actionId(negative)] ? 1.0f : 0.0f);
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
    for (std::size_t i = 0; i < m_bindings.actionCount(); ++i) {
        const std::uint64_t mask = bit(i);
        const ActionState& state = m_actions[i];
        step.pressed |= state.pressed ? mask : 0u;
        step.triggered |= state.triggered ? mask : 0u;
        step.released |= state.released ? mask : 0u;
        step.repeated |= state.repeated ? mask : 0u;
        step.longPressed |= state.longPressed ? mask : 0u;
    }
    step.moveX = m_moveX;
    step.moveY = m_moveY;
    step.lastDevice = m_lastDevice;
    step.screenKeyboardShown = m_text.screenKeyboardShown();
    step.editTouch = m_editTouch;
    step.edits.assign(m_text.edits().begin(), m_text.edits().end());
    step.composition = m_text.composition();
    step.captured = m_captured;
    return step;
}

void Input::applyStep(const StepInput& step) {
    for (std::size_t i = 0; i < kMaxActions; ++i) {
        const std::uint64_t mask = i < m_bindings.actionCount() ? bit(i) : 0u;
        ActionState& state = m_actions[i];
        state.pressed = (step.pressed & mask) != 0;
        state.triggered = (step.triggered & mask) != 0;
        state.released = (step.released & mask) != 0;
        state.repeated = (step.repeated & mask) != 0;
        state.longPressed = (step.longPressed & mask) != 0;
    }
    m_moveX = step.moveX;
    m_moveY = step.moveY;
    m_moveVector = {static_cast<float>(m_moveX) / 127.0f, static_cast<float>(m_moveY) / 127.0f};
    m_lastDevice = step.lastDevice;
    m_editTouch = step.editTouch;
    m_text.applyStep(step.edits, step.composition, step.screenKeyboardShown);
    m_captured = step.captured;
}

bool Input::isPressed(ActionId action) const noexcept {
    return action < kMaxActions && m_actions[action].pressed;
}

bool Input::isTriggered(ActionId action) const noexcept {
    return action < kMaxActions && m_actions[action].triggered;
}

bool Input::isReleased(ActionId action) const noexcept {
    return action < kMaxActions && m_actions[action].released;
}

bool Input::isRepeated(ActionId action) const noexcept {
    return action < kMaxActions && m_actions[action].repeated;
}

bool Input::isLongPressed(ActionId action) const noexcept {
    return action < kMaxActions && m_actions[action].longPressed;
}

void applyDefaultKeyBindings(Input& input) {
    input.setBindings(Bindings{});
}

} // namespace rccfrg::input
