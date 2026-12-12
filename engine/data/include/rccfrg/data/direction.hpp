#pragma once

#include <rccfrg/core/reflect.hpp>

#include <cstdint>
#include <optional>
#include <string_view>

namespace rccfrg::data {

// Направление взгляда и шага по сетке. Порядок совпадает с порядком строк в листе персонажа
// по умолчанию (вниз, влево, вправо, вверх).
enum class Direction : std::uint8_t { Down, Left, Right, Up };
RCCFRG_ENUM(Direction, {Direction::Down, "down"}, {Direction::Left, "left"}, {Direction::Right, "right"},
            {Direction::Up, "up"})

inline constexpr int kDirectionCount = 4;

// Набор сторон клетки: бит (1 << Direction).
using SideMask = std::uint8_t;

[[nodiscard]] constexpr SideMask sideBit(Direction direction) noexcept {
    return static_cast<SideMask>(1u << static_cast<unsigned>(direction));
}

[[nodiscard]] constexpr int directionDx(Direction direction) noexcept {
    return direction == Direction::Left ? -1 : direction == Direction::Right ? 1 : 0;
}

[[nodiscard]] constexpr int directionDy(Direction direction) noexcept {
    return direction == Direction::Up ? -1 : direction == Direction::Down ? 1 : 0;
}

[[nodiscard]] constexpr Direction opposite(Direction direction) noexcept {
    switch (direction) {
    case Direction::Down:
        return Direction::Up;
    case Direction::Left:
        return Direction::Right;
    case Direction::Right:
        return Direction::Left;
    case Direction::Up:
        return Direction::Down;
    }
    return Direction::Down;
}

[[nodiscard]] constexpr bool isHorizontal(Direction direction) noexcept {
    return direction == Direction::Left || direction == Direction::Right;
}

// Имена в файлах данных: "down", "left", "right", "up".
[[nodiscard]] std::optional<Direction> parseDirection(std::string_view name) noexcept;
[[nodiscard]] const char* directionName(Direction direction) noexcept;

} // namespace rccfrg::data
