#pragma once

#include <rccfrg/data/direction.hpp>
#include <rccfrg/data/load_result.hpp>

#include <cstdint>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace rccfrg::data {

enum class LoopMode : std::uint8_t {
    Once, // остановиться на последнем кадре
    Loop, // 0 1 2 3 0 1 2 3 …
    PingPong // 0 1 2 3 2 1 0 1 …
};

struct ClipDef {
    std::vector<int> frames; // номера столбцов в листе
    int frameTime = 1; // логических шагов на кадр
    LoopMode loop = LoopMode::Loop;
    // Именованные события на кадрах (позиция в frames → имя), например звук шага.
    std::map<int, std::string> events;
};

// Метаданные листа персонажа (<имя>.meta.json рядом с <имя>.png), см. docs/architecture/06-animation.md:
//
//   { "format": "rccfrg.character", "version": 1,
//     "frame": { "width": 48, "height": 48 },
//     "directions": ["down", "left", "right", "up"],
//     "clips": { "idle": { "frames": [0], "loop": true },
//                "walk": { "frames": [0, 1, 2, 3], "frameTime": 8, "loop": true, "events": { "1": "footstep" } } } }
//
// Один персонаж на файл. Строка листа — направление (в порядке "directions"), столбец — кадр.
// anchor (необязательная) — точка кадра, которая стоит на земле посередине нижнего края клетки персонажа;
// по умолчанию — середина нижнего края кадра, и кадр размером с клетку занимает её целиком (решение 2
// плана M9). "loop": true | false | "pingpong".
//
// Сторона кадра — до kMaxFrameSide: лист-картинка 2048×2048 может быть и одним кадром (план M9).
inline constexpr int kMaxFrameSide = 4096;

struct CharacterSheetDef {
    int frameWidth = 0;
    int frameHeight = 0;
    int anchorX = 0;
    int anchorY = 0;
    std::vector<Direction> directions;
    std::map<std::string, ClipDef, std::less<>> clips;

    // Строка листа для направления; если направления нет в листе — 0.
    [[nodiscard]] int rowFor(Direction direction) const noexcept;
    [[nodiscard]] const ClipDef* clip(std::string_view name) const noexcept;
};

[[nodiscard]] LoadResult<CharacterSheetDef> parseCharacterSheet(std::span<const std::uint8_t> bytes,
                                                                std::string_view sourceName);

} // namespace rccfrg::data
