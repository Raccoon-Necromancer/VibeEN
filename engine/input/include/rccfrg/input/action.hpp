#pragma once

#include <cstddef>
#include <cstdint>

namespace rccfrg::input {

// Игровые действия. Игра работает с ними, а не с конкретными клавишами и кнопками.
enum class Action : std::uint8_t {
    Up,
    Down,
    Left,
    Right,
    Ok,
    Cancel,
    Menu,
    Dash,
    PageUp,
    PageDown,
    Debug, // панель отладки (F3); не игровое действие, геймпадом не вызывается
    Count
};

inline constexpr std::size_t kActionCount = static_cast<std::size_t>(Action::Count);

// Номер действия (M16d): встроенные — по Action, за ними — действия плагинов (gameplay/controls.hpp). Состояние
// действий шага — по биту на действие в 64 битах (StepInput).
using ActionId = std::uint8_t;
inline constexpr std::size_t kMaxActions = 64;
// Действий плагинов — не больше.
inline constexpr std::size_t kMaxPluginActions = kMaxActions - kActionCount;

[[nodiscard]] constexpr ActionId actionId(Action action) noexcept {
    return static_cast<ActionId>(action);
}

// Устройство, которым игрок пользовался последним (для подсказок на экране). Touch — экранный геймпад.
enum class Device : std::uint8_t { Keyboard, Gamepad, Touch };

// Семейство геймпада (M16e): от него — значки кнопок на экране (gamepad.hpp: по типу SDL).
enum class GamepadFamily : std::uint8_t { Generic, Xbox, PlayStation, Nintendo };

} // namespace rccfrg::input
