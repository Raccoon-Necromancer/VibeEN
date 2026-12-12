#include <rccfrg/input/gamepad.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>

namespace rccfrg::input {

namespace {

constexpr std::array<std::string_view, 4> kFamilyNames = {"generic", "xbox", "playstation", "nintendo"};

bool equalNoCase(std::string_view a, std::string_view b) noexcept {
    if (a.size() != b.size()) {
        return false;
    }
    for (std::size_t i = 0; i < a.size(); ++i) {
        const auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; };
        if (lower(a[i]) != lower(b[i])) {
            return false;
        }
    }
    return true;
}

} // namespace

GamepadFamily gamepadFamily(SDL_GamepadType type) noexcept {
    switch (type) {
    case SDL_GAMEPAD_TYPE_XBOX360:
    case SDL_GAMEPAD_TYPE_XBOXONE:
    case SDL_GAMEPAD_TYPE_STEAM:
        return GamepadFamily::Xbox;
    case SDL_GAMEPAD_TYPE_PS3:
    case SDL_GAMEPAD_TYPE_PS4:
    case SDL_GAMEPAD_TYPE_PS5:
        return GamepadFamily::PlayStation;
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO:
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_PAIR:
        return GamepadFamily::Nintendo;
    default:
        // Одиночный Joy-Con боком, GameCube, обычный и неизвестный — кнопки по положению.
        return GamepadFamily::Generic;
    }
}

std::string_view gamepadFamilyName(GamepadFamily family) noexcept {
    const auto index = static_cast<std::size_t>(family);
    return index < kFamilyNames.size() ? kFamilyNames[index] : kFamilyNames[0];
}

std::optional<GamepadFamily> gamepadFamilyFromName(std::string_view name) noexcept {
    for (std::size_t i = 0; i < kFamilyNames.size(); ++i) {
        if (equalNoCase(kFamilyNames[i], name)) {
            return static_cast<GamepadFamily>(i);
        }
    }
    if (equalNoCase(name, "ps")) {
        return GamepadFamily::PlayStation;
    }
    return std::nullopt;
}

SDL_GamepadType gamepadTypeFor(GamepadFamily family) noexcept {
    switch (family) {
    case GamepadFamily::Xbox:
        return SDL_GAMEPAD_TYPE_XBOXONE;
    case GamepadFamily::PlayStation:
        return SDL_GAMEPAD_TYPE_PS5;
    case GamepadFamily::Nintendo:
        return SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO;
    case GamepadFamily::Generic:
        break;
    }
    return SDL_GAMEPAD_TYPE_STANDARD;
}

RumbleTarget rumbleTarget(Device lastDevice, bool gamepadAvailable, bool phoneVibrator) noexcept {
    switch (lastDevice) {
    case Device::Gamepad:
        return gamepadAvailable ? RumbleTarget::Gamepad : RumbleTarget::None;
    case Device::Touch:
        return phoneVibrator ? RumbleTarget::Phone : RumbleTarget::None;
    case Device::Keyboard:
        break;
    }
    return RumbleTarget::None;
}

std::uint16_t rumbleMotor(float strength) noexcept {
    if (!(strength > 0.0f)) {
        return 0;
    }
    return static_cast<std::uint16_t>(std::lround(std::min(strength, 1.0f) * 65535.0f));
}

} // namespace rccfrg::input
