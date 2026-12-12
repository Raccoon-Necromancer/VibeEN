#include <rccfrg/input/bindings.hpp>

#include <SDL3/SDL_keyboard.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <iterator>
#include <utility>

namespace rccfrg::input {

namespace {

constexpr std::string_view kActionNames[] = {"up",   "down", "left",   "right",    "ok",   "cancel",
                                             "menu", "dash", "pageUp", "pageDown", "debug"};
static_assert(std::size(kActionNames) == kActionCount);

struct KeyInfo {
    SDL_Scancode key;
    std::string_view name;
    std::string_view label; // пусто — подпись по раскладке клавиатуры (SDL_GetKeyName)
};

// Клавиши, которые можно назначить, по порядку списков: буквы, цифры, служебные, F, цифровой блок, знаки.
constexpr KeyInfo kKeys[] = {
    {SDL_SCANCODE_A, "a", {}},
    {SDL_SCANCODE_B, "b", {}},
    {SDL_SCANCODE_C, "c", {}},
    {SDL_SCANCODE_D, "d", {}},
    {SDL_SCANCODE_E, "e", {}},
    {SDL_SCANCODE_F, "f", {}},
    {SDL_SCANCODE_G, "g", {}},
    {SDL_SCANCODE_H, "h", {}},
    {SDL_SCANCODE_I, "i", {}},
    {SDL_SCANCODE_J, "j", {}},
    {SDL_SCANCODE_K, "k", {}},
    {SDL_SCANCODE_L, "l", {}},
    {SDL_SCANCODE_M, "m", {}},
    {SDL_SCANCODE_N, "n", {}},
    {SDL_SCANCODE_O, "o", {}},
    {SDL_SCANCODE_P, "p", {}},
    {SDL_SCANCODE_Q, "q", {}},
    {SDL_SCANCODE_R, "r", {}},
    {SDL_SCANCODE_S, "s", {}},
    {SDL_SCANCODE_T, "t", {}},
    {SDL_SCANCODE_U, "u", {}},
    {SDL_SCANCODE_V, "v", {}},
    {SDL_SCANCODE_W, "w", {}},
    {SDL_SCANCODE_X, "x", {}},
    {SDL_SCANCODE_Y, "y", {}},
    {SDL_SCANCODE_Z, "z", {}},
    {SDL_SCANCODE_1, "1", {}},
    {SDL_SCANCODE_2, "2", {}},
    {SDL_SCANCODE_3, "3", {}},
    {SDL_SCANCODE_4, "4", {}},
    {SDL_SCANCODE_5, "5", {}},
    {SDL_SCANCODE_6, "6", {}},
    {SDL_SCANCODE_7, "7", {}},
    {SDL_SCANCODE_8, "8", {}},
    {SDL_SCANCODE_9, "9", {}},
    {SDL_SCANCODE_0, "0", {}},
    {SDL_SCANCODE_SPACE, "space", "Space"},
    {SDL_SCANCODE_TAB, "tab", "Tab"},
    {SDL_SCANCODE_BACKSPACE, "backspace", "Backspace"},
    {SDL_SCANCODE_LSHIFT, "lshift", "Left Shift"},
    {SDL_SCANCODE_RSHIFT, "rshift", "Right Shift"},
    {SDL_SCANCODE_LCTRL, "lctrl", "Left Ctrl"},
    {SDL_SCANCODE_RCTRL, "rctrl", "Right Ctrl"},
    {SDL_SCANCODE_LALT, "lalt", "Left Alt"},
    {SDL_SCANCODE_RALT, "ralt", "Right Alt"},
    {SDL_SCANCODE_CAPSLOCK, "capslock", "Caps Lock"},
    {SDL_SCANCODE_INSERT, "insert", "Insert"},
    {SDL_SCANCODE_DELETE, "delete", "Delete"},
    {SDL_SCANCODE_HOME, "home", "Home"},
    {SDL_SCANCODE_END, "end", "End"},
    {SDL_SCANCODE_PAGEUP, "pageup", "Page Up"},
    {SDL_SCANCODE_PAGEDOWN, "pagedown", "Page Down"},
    {SDL_SCANCODE_F1, "f1", "F1"},
    {SDL_SCANCODE_F2, "f2", "F2"},
    {SDL_SCANCODE_F4, "f4", "F4"},
    {SDL_SCANCODE_F5, "f5", "F5"},
    {SDL_SCANCODE_F6, "f6", "F6"},
    {SDL_SCANCODE_F7, "f7", "F7"},
    {SDL_SCANCODE_F8, "f8", "F8"},
    {SDL_SCANCODE_F9, "f9", "F9"},
    {SDL_SCANCODE_F10, "f10", "F10"},
    {SDL_SCANCODE_F11, "f11", "F11"},
    {SDL_SCANCODE_F12, "f12", "F12"},
    {SDL_SCANCODE_KP_1, "kp1", "Num 1"},
    {SDL_SCANCODE_KP_2, "kp2", "Num 2"},
    {SDL_SCANCODE_KP_3, "kp3", "Num 3"},
    {SDL_SCANCODE_KP_4, "kp4", "Num 4"},
    {SDL_SCANCODE_KP_5, "kp5", "Num 5"},
    {SDL_SCANCODE_KP_6, "kp6", "Num 6"},
    {SDL_SCANCODE_KP_7, "kp7", "Num 7"},
    {SDL_SCANCODE_KP_8, "kp8", "Num 8"},
    {SDL_SCANCODE_KP_9, "kp9", "Num 9"},
    {SDL_SCANCODE_KP_0, "kp0", "Num 0"},
    {SDL_SCANCODE_KP_PLUS, "kpplus", "Num +"},
    {SDL_SCANCODE_KP_MINUS, "kpminus", "Num -"},
    {SDL_SCANCODE_KP_MULTIPLY, "kpmultiply", "Num *"},
    {SDL_SCANCODE_KP_DIVIDE, "kpdivide", "Num /"},
    {SDL_SCANCODE_KP_PERIOD, "kpperiod", "Num ."},
    {SDL_SCANCODE_MINUS, "minus", {}},
    {SDL_SCANCODE_EQUALS, "equals", {}},
    {SDL_SCANCODE_LEFTBRACKET, "leftbracket", {}},
    {SDL_SCANCODE_RIGHTBRACKET, "rightbracket", {}},
    {SDL_SCANCODE_BACKSLASH, "backslash", {}},
    {SDL_SCANCODE_SEMICOLON, "semicolon", {}},
    {SDL_SCANCODE_APOSTROPHE, "apostrophe", {}},
    {SDL_SCANCODE_GRAVE, "grave", {}},
    {SDL_SCANCODE_COMMA, "comma", {}},
    {SDL_SCANCODE_PERIOD, "period", {}},
    {SDL_SCANCODE_SLASH, "slash", {}},
};

// Системные клавиши: имя (для подписей и сообщений «системная») и действия.
struct SystemKey {
    SDL_Scancode key;
    std::string_view name;
    std::string_view label;
    Action action;
    Action second; // второе действие (Esc — Cancel и Menu); иначе — то же
};

constexpr SystemKey kSystemKeys[] = {
    {SDL_SCANCODE_UP, "up", "↑", Action::Up, Action::Up},
    {SDL_SCANCODE_DOWN, "down", "↓", Action::Down, Action::Down},
    {SDL_SCANCODE_LEFT, "left", "←", Action::Left, Action::Left},
    {SDL_SCANCODE_RIGHT, "right", "→", Action::Right, Action::Right},
    {SDL_SCANCODE_RETURN, "return", "Enter", Action::Ok, Action::Ok},
    {SDL_SCANCODE_KP_ENTER, "kpenter", "Num Enter", Action::Ok, Action::Ok},
    {SDL_SCANCODE_ESCAPE, "escape", "Esc", Action::Cancel, Action::Menu},
    {SDL_SCANCODE_AC_BACK, "back", "Back", Action::Cancel, Action::Cancel}, // кнопка «Назад» на Android
    {SDL_SCANCODE_MENU, "menu", "Menu", Action::Menu, Action::Menu}, // клавиша Menu (Android-клавиатуры и пульты)
    {SDL_SCANCODE_F3, "f3", "F3", Action::Debug, Action::Debug},
};

struct ButtonInfo {
    PadButton button;
    std::string_view name;
    std::string_view label;
};

constexpr ButtonInfo kButtons[] = {
    {SDL_GAMEPAD_BUTTON_SOUTH, "south", "A"},
    {SDL_GAMEPAD_BUTTON_EAST, "east", "B"},
    {SDL_GAMEPAD_BUTTON_WEST, "west", "X"},
    {SDL_GAMEPAD_BUTTON_NORTH, "north", "Y"},
    {SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, "leftshoulder", "LB"},
    {SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, "rightshoulder", "RB"},
    {kLeftTrigger, "lefttrigger", "LT"},
    {kRightTrigger, "righttrigger", "RT"},
    {SDL_GAMEPAD_BUTTON_LEFT_STICK, "leftstick", "L3"},
    {SDL_GAMEPAD_BUTTON_RIGHT_STICK, "rightstick", "R3"},
    {SDL_GAMEPAD_BUTTON_BACK, "back", "Back"},
    {SDL_GAMEPAD_BUTTON_MISC1, "misc1", "Share"},
    {SDL_GAMEPAD_BUTTON_RIGHT_PADDLE1, "rightpaddle1", "P1"},
    {SDL_GAMEPAD_BUTTON_LEFT_PADDLE1, "leftpaddle1", "P2"},
    {SDL_GAMEPAD_BUTTON_RIGHT_PADDLE2, "rightpaddle2", "P3"},
    {SDL_GAMEPAD_BUTTON_LEFT_PADDLE2, "leftpaddle2", "P4"},
    {SDL_GAMEPAD_BUTTON_TOUCHPAD, "touchpad", "Touchpad"},
};

constexpr ButtonInfo kSystemButtons[] = {
    {SDL_GAMEPAD_BUTTON_DPAD_UP, "dpup", "D-pad ↑"},     {SDL_GAMEPAD_BUTTON_DPAD_DOWN, "dpdown", "D-pad ↓"},
    {SDL_GAMEPAD_BUTTON_DPAD_LEFT, "dpleft", "D-pad ←"}, {SDL_GAMEPAD_BUTTON_DPAD_RIGHT, "dpright", "D-pad →"},
    {SDL_GAMEPAD_BUTTON_START, "start", "Start"},        {SDL_GAMEPAD_BUTTON_GUIDE, "guide", "Guide"},
};

constexpr auto kBindableKeys = [] {
    std::array<SDL_Scancode, std::size(kKeys)> keys{};
    for (std::size_t i = 0; i < keys.size(); ++i) {
        keys[i] = kKeys[i].key;
    }
    return keys;
}();

constexpr auto kSystemKeyList = [] {
    std::array<SDL_Scancode, std::size(kSystemKeys)> keys{};
    for (std::size_t i = 0; i < keys.size(); ++i) {
        keys[i] = kSystemKeys[i].key;
    }
    return keys;
}();

constexpr auto kBindableButtons = [] {
    std::array<PadButton, std::size(kButtons)> buttons{};
    for (std::size_t i = 0; i < buttons.size(); ++i) {
        buttons[i] = kButtons[i].button;
    }
    return buttons;
}();

// Встроенная раскладка: две клавиши и кнопка встроенных действий (решение 10 плана M16).
struct Default {
    Action action;
    SDL_Scancode first;
    SDL_Scancode second;
    PadButton button;
};

constexpr Default kDefaults[] = {
    {Action::Up, SDL_SCANCODE_W, SDL_SCANCODE_UNKNOWN, kNoButton},
    {Action::Down, SDL_SCANCODE_S, SDL_SCANCODE_UNKNOWN, kNoButton},
    {Action::Left, SDL_SCANCODE_A, SDL_SCANCODE_UNKNOWN, kNoButton},
    {Action::Right, SDL_SCANCODE_D, SDL_SCANCODE_UNKNOWN, kNoButton},
    {Action::Ok, SDL_SCANCODE_SPACE, SDL_SCANCODE_Z, SDL_GAMEPAD_BUTTON_SOUTH},
    {Action::Cancel, SDL_SCANCODE_X, SDL_SCANCODE_BACKSPACE, SDL_GAMEPAD_BUTTON_EAST},
    {Action::Menu, SDL_SCANCODE_TAB, SDL_SCANCODE_M, SDL_GAMEPAD_BUTTON_NORTH},
    {Action::Dash, SDL_SCANCODE_LSHIFT, SDL_SCANCODE_RSHIFT, SDL_GAMEPAD_BUTTON_WEST},
    {Action::PageUp, SDL_SCANCODE_Q, SDL_SCANCODE_PAGEUP, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER},
    {Action::PageDown, SDL_SCANCODE_E, SDL_SCANCODE_PAGEDOWN, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER},
};

bool equalNoCase(std::string_view a, std::string_view b) noexcept {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
               return std::tolower(static_cast<unsigned char>(x)) == std::tolower(static_cast<unsigned char>(y));
           });
}

const KeyInfo* findKey(SDL_Scancode key) noexcept {
    const auto* it = std::find_if(std::begin(kKeys), std::end(kKeys), [key](const KeyInfo& k) { return k.key == key; });
    return it == std::end(kKeys) ? nullptr : it;
}

const ButtonInfo* findButton(PadButton button) noexcept {
    for (const ButtonInfo& info : kButtons) {
        if (info.button == button) {
            return &info;
        }
    }
    for (const ButtonInfo& info : kSystemButtons) {
        if (info.button == button) {
            return &info;
        }
    }
    return nullptr;
}

bool bindable(SDL_Scancode key) noexcept {
    return findKey(key) != nullptr;
}

bool bindableButton(PadButton button) noexcept {
    return std::find(std::begin(kBindableButtons), std::end(kBindableButtons), button) != std::end(kBindableButtons);
}

std::uint64_t bit(std::size_t index) noexcept {
    return std::uint64_t{1} << index;
}

} // namespace

std::string_view actionName(Action action) noexcept {
    const auto index = static_cast<std::size_t>(action);
    return index < kActionCount ? kActionNames[index] : std::string_view{};
}

std::optional<Action> actionFromName(std::string_view name) noexcept {
    for (std::size_t i = 0; i < kActionCount; ++i) {
        if (equalNoCase(kActionNames[i], name)) {
            return static_cast<Action>(i);
        }
    }
    return std::nullopt;
}

bool remappable(ActionId action) noexcept {
    return action != actionId(Action::Debug) && action < kMaxActions;
}

bool buttonRemappable(ActionId action) noexcept {
    return remappable(action) && action > actionId(Action::Right);
}

std::string_view keyName(SDL_Scancode key) noexcept {
    if (const KeyInfo* info = findKey(key)) {
        return info->name;
    }
    for (const SystemKey& system : kSystemKeys) {
        if (system.key == key) {
            return system.name;
        }
    }
    return {};
}

SDL_Scancode keyFromName(std::string_view name) noexcept {
    for (const KeyInfo& info : kKeys) {
        if (equalNoCase(info.name, name)) {
            return info.key;
        }
    }
    for (const SystemKey& system : kSystemKeys) {
        if (equalNoCase(system.name, name)) {
            return system.key;
        }
    }
    return SDL_SCANCODE_UNKNOWN;
}

bool systemKey(SDL_Scancode key) noexcept {
    return std::any_of(std::begin(kSystemKeys), std::end(kSystemKeys),
                       [key](const SystemKey& system) { return system.key == key; });
}

std::span<const SDL_Scancode> bindableKeys() noexcept {
    return kBindableKeys;
}

std::span<const SDL_Scancode> systemKeyList() noexcept {
    return kSystemKeyList;
}

std::string keyLabel(SDL_Scancode key) {
    if (const KeyInfo* info = findKey(key)) {
        if (!info->label.empty()) {
            return std::string(info->label);
        }
        // Буквы и знаки — по раскладке клавиатуры (на кириллической SDL3 даёт латиницу: KEYCODE_OPTIONS по умолчанию).
        const SDL_Keycode code = SDL_GetKeyFromScancode(key, SDL_KMOD_NONE, false);
        const char* name = code != SDLK_UNKNOWN ? SDL_GetKeyName(code) : nullptr;
        if (name != nullptr && name[0] != '\0') {
            return name;
        }
        std::string fallback(info->name);
        for (char& c : fallback) {
            c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        }
        return fallback;
    }
    for (const SystemKey& system : kSystemKeys) {
        if (system.key == key) {
            return std::string(system.label);
        }
    }
    return {};
}

std::string_view buttonName(PadButton button) noexcept {
    const ButtonInfo* info = findButton(button);
    return info != nullptr ? info->name : std::string_view{};
}

PadButton buttonFromName(std::string_view name) noexcept {
    for (const ButtonInfo& info : kButtons) {
        if (equalNoCase(info.name, name)) {
            return info.button;
        }
    }
    for (const ButtonInfo& info : kSystemButtons) {
        if (equalNoCase(info.name, name)) {
            return info.button;
        }
    }
    return kNoButton;
}

bool systemButton(PadButton button) noexcept {
    return std::any_of(std::begin(kSystemButtons), std::end(kSystemButtons),
                       [button](const ButtonInfo& info) { return info.button == button; });
}

std::span<const PadButton> bindableButtons() noexcept {
    return kBindableButtons;
}

std::string_view buttonLabel(PadButton button) noexcept {
    const ButtonInfo* info = findButton(button);
    return info != nullptr ? info->label : std::string_view{};
}

std::uint64_t systemKeyActions(SDL_Scancode key) noexcept {
    for (const SystemKey& system : kSystemKeys) {
        if (system.key == key) {
            return bit(static_cast<std::size_t>(system.action)) | bit(static_cast<std::size_t>(system.second));
        }
    }
    return 0;
}

std::uint64_t systemButtonActions(PadButton button) noexcept {
    switch (button) {
    case SDL_GAMEPAD_BUTTON_DPAD_UP:
        return bit(static_cast<std::size_t>(Action::Up));
    case SDL_GAMEPAD_BUTTON_DPAD_DOWN:
        return bit(static_cast<std::size_t>(Action::Down));
    case SDL_GAMEPAD_BUTTON_DPAD_LEFT:
        return bit(static_cast<std::size_t>(Action::Left));
    case SDL_GAMEPAD_BUTTON_DPAD_RIGHT:
        return bit(static_cast<std::size_t>(Action::Right));
    case SDL_GAMEPAD_BUTTON_START:
        return bit(static_cast<std::size_t>(Action::Menu));
    default:
        return 0;
    }
}

std::vector<SDL_Scancode> systemKeys(Action action) {
    std::vector<SDL_Scancode> keys;
    for (const SystemKey& system : kSystemKeys) {
        if (system.action == action || system.second == action) {
            keys.push_back(system.key);
        }
    }
    return keys;
}

std::vector<PadButton> systemButtons(Action action) {
    switch (action) {
    case Action::Up:
        return {SDL_GAMEPAD_BUTTON_DPAD_UP};
    case Action::Down:
        return {SDL_GAMEPAD_BUTTON_DPAD_DOWN};
    case Action::Left:
        return {SDL_GAMEPAD_BUTTON_DPAD_LEFT};
    case Action::Right:
        return {SDL_GAMEPAD_BUTTON_DPAD_RIGHT};
    case Action::Menu:
        return {SDL_GAMEPAD_BUTTON_START};
    default:
        return {};
    }
}

// --- Bindings ---

Bindings::Bindings(std::size_t actionCount) : m_entries(std::clamp(actionCount, kActionCount, kMaxActions)) {
    for (const Default& entry : kDefaults) {
        Entry& target = m_entries[static_cast<std::size_t>(entry.action)];
        target.keys = {entry.first, entry.second};
        target.button = entry.button;
    }
}

const std::array<SDL_Scancode, kKeySlots>& Bindings::keys(ActionId action) const {
    return m_entries.at(action).keys;
}

PadButton Bindings::button(ActionId action) const {
    return m_entries.at(action).button;
}

bool Bindings::setKey(ActionId action, std::size_t slot, SDL_Scancode key) {
    if (action >= m_entries.size() || slot >= kKeySlots || !remappable(action) ||
        (key != SDL_SCANCODE_UNKNOWN && !bindable(key))) {
        return false;
    }
    SDL_Scancode& cell = m_entries[action].keys[slot];
    const SDL_Scancode previous = cell;
    if (key != SDL_SCANCODE_UNKNOWN) {
        // Конфликт — обмен: в ячейке, где клавиша была, встаёт прежняя клавиша этой.
        for (Entry& entry : m_entries) {
            for (SDL_Scancode& other : entry.keys) {
                if (other == key && &other != &cell) {
                    other = previous;
                }
            }
        }
    }
    cell = key;
    return true;
}

bool Bindings::setButton(ActionId action, PadButton button, ActionId* taken) {
    if (action >= m_entries.size() || !buttonRemappable(action) || !bindableButton(button)) {
        return false;
    }
    PadButton& cell = m_entries[action].button;
    for (std::size_t i = 0; i < m_entries.size(); ++i) {
        Entry& entry = m_entries[i];
        if (i != action && entry.button == button) {
            if (cell == kNoButton) {
                if (taken != nullptr) {
                    *taken = static_cast<ActionId>(i);
                }
                return false; // обмен оставил бы то действие без кнопки
            }
            entry.button = cell;
        }
    }
    cell = button;
    return true;
}

bool Bindings::assignKeys(ActionId action, std::span<const SDL_Scancode> keys) {
    if (action >= m_entries.size() || !remappable(action)) {
        return false;
    }
    bool all = keys.size() <= kKeySlots;
    std::array<SDL_Scancode, kKeySlots> cells{};
    std::size_t used = 0;
    for (const SDL_Scancode key : keys) {
        if (!bindable(key) || used == kKeySlots) {
            all = false;
            continue;
        }
        if (std::find(cells.begin(), cells.begin() + static_cast<std::ptrdiff_t>(used), key) ==
            cells.begin() + static_cast<std::ptrdiff_t>(used)) {
            cells[used++] = key;
        }
    }
    for (std::size_t i = 0; i < m_entries.size(); ++i) {
        if (i == action) {
            continue;
        }
        for (SDL_Scancode& other : m_entries[i].keys) {
            if (other != SDL_SCANCODE_UNKNOWN && std::find(cells.begin(), cells.end(), other) != cells.end()) {
                other = SDL_SCANCODE_UNKNOWN;
            }
        }
    }
    m_entries[action].keys = cells;
    return all;
}

bool Bindings::assignButton(ActionId action, PadButton button) {
    if (action >= m_entries.size() || !buttonRemappable(action)) {
        return false;
    }
    if (button == kNoButton) {
        m_entries[action].button = kNoButton;
        return true;
    }
    if (!bindableButton(button)) {
        return false;
    }
    PadButton& cell = m_entries[action].button;
    if (cell != kNoButton) {
        for (std::size_t i = 0; i < m_entries.size(); ++i) {
            if (i != action && m_entries[i].button == button) {
                m_entries[i].button = cell;
            }
        }
    }
    cell = button;
    return true;
}

void Bindings::assignIfFree(ActionId action, std::span<const SDL_Scancode> keys, PadButton button) {
    if (action >= m_entries.size() || !remappable(action)) {
        return;
    }
    Entry& target = m_entries[action];
    std::size_t slot = 0;
    for (const SDL_Scancode key : keys) {
        if (slot == kKeySlots) {
            break;
        }
        if (bindable(key) && keyActions(key) == 0) {
            target.keys[slot++] = key;
        }
    }
    if (buttonRemappable(action) && bindableButton(button) && buttonActions(button) == 0) {
        target.button = button;
    }
}

std::uint64_t Bindings::keyActions(SDL_Scancode key) const noexcept {
    std::uint64_t actions = 0;
    if (key == SDL_SCANCODE_UNKNOWN) {
        return actions;
    }
    for (std::size_t i = 0; i < m_entries.size(); ++i) {
        if (std::find(m_entries[i].keys.begin(), m_entries[i].keys.end(), key) != m_entries[i].keys.end()) {
            actions |= bit(i);
        }
    }
    return actions;
}

std::uint64_t Bindings::buttonActions(PadButton button) const noexcept {
    std::uint64_t actions = 0;
    if (button == kNoButton) {
        return actions;
    }
    for (std::size_t i = 0; i < m_entries.size(); ++i) {
        if (m_entries[i].button == button) {
            actions |= bit(i);
        }
    }
    return actions;
}

} // namespace rccfrg::input
