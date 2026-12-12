#pragma once

// Геймпады: семейство по типу SDL и выбор вибрации (M16e, решения 12 и 17 плана M16).
//
// Семейство решает, какие значки кнопок показывать (ui/button_prompts.hpp): Xbox (A, B, X, Y), PlayStation (✕, ○, □,
// △), Nintendo (B, A, Y, X — по положению) или общий геймпад — кнопки по положению, без букв. Тип — от SDL
// (SDL_GetGamepadType: драйвер HIDAPI или база геймпадов по VID и PID):
//
//   Xbox 360, Xbox One и Series, Steam Controller           — Xbox;
//   PS3, PS4, PS5                                           — PlayStation;
//   Switch Pro, Switch 2 Pro, Joy-Con и Joy-Con 2 парой     — Nintendo;
//   одиночный Joy-Con (боком), GameCube, остальные          — общий: буквы одиночного Joy-Con боком повёрнуты (у
//                                                             левого — стрелки), у GameCube кнопки стоят иначе.
//
// Вибрация трясёт то, чем играют: геймпад — последний геймпад, экранный геймпад — сам телефон (вибромотор), клавиатура
// — ничего (решение 17).

#include <rccfrg/input/action.hpp>

#include <optional>
#include <string_view>

#include <SDL3/SDL_gamepad.h>

namespace rccfrg::input {

[[nodiscard]] GamepadFamily gamepadFamily(SDL_GamepadType type) noexcept;
// "generic", "xbox", "playstation", "nintendo".
[[nodiscard]] std::string_view gamepadFamilyName(GamepadFamily family) noexcept;
// Имя семейства; ещё "ps" — PlayStation. Регистр букв не важен. nullopt — нет такого.
[[nodiscard]] std::optional<GamepadFamily> gamepadFamilyFromName(std::string_view name) noexcept;
// Тип SDL — представитель семейства (флаг плеера --device gamepad:ps, тесты): Xbox One, PS5, Switch Pro, обычный.
[[nodiscard]] SDL_GamepadType gamepadTypeFor(GamepadFamily family) noexcept;

// Что трясти.
enum class RumbleTarget : std::uint8_t { None, Gamepad, Phone };

// Вибрация по последнему устройству: геймпад — геймпад (если он есть), экранный геймпад — телефон (если у него есть
// вибромотор), клавиатура — ничего.
[[nodiscard]] RumbleTarget rumbleTarget(Device lastDevice, bool gamepadAvailable, bool phoneVibrator) noexcept;

// Сила вибрации 0…1 → мотор SDL (0…0xFFFF).
[[nodiscard]] std::uint16_t rumbleMotor(float strength) noexcept;

} // namespace rccfrg::input
