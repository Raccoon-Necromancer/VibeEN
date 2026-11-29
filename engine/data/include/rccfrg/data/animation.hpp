#pragma once

#include <rccfrg/data/load_result.hpp>
#include <rccfrg/data/window_skin.hpp>

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace rccfrg::data {

// Анимация эффекта (animations.json, модуль 6, таймлайн эффектов):
//
//   { "format": "rccfrg.animations", "version": 1,
//     "animations": [ { "id": 1, "name": "Удар", "image": "assets/animations/slash.png",
//                       "cellWidth": 192, "cellHeight": 192, "frameSteps": 3, "position": "target",
//                       "scale": 100, "hit": 2,
//                       "frames": [ 0, 1, [ { "cell": 2, "x": 0, "y": -10, "scale": 120, "opacity": 200,
//                                            "blend": "add" } ], -1 ],
//                       "events": [ { "frame": 0, "type": "sound", "file": "assets/audio/sounds/slash.ogg",
//                                     "volume": 90, "pitch": 100 },
//                                   { "frame": 2, "type": "flash-target", "color": "#ffffffc0", "steps": 8 },
//                                   { "frame": 2, "type": "flash-screen", "color": "#ffffff60", "steps": 6 },
//                                   { "frame": 2, "type": "shake", "power": 6, "steps": 12 } ] } ] }
//
// Лист — клетки cellWidth × cellHeight пикселей слева направо, сверху вниз (без полей — квадратные
// клетки по высоте изображения). Кадр — номер клетки (по центру точки привязки), список ячеек или
// -1 (пустой кадр). Кадр держится "frameSteps" логических шагов (60 в секунду). "position":
// "target" — на цели (центр изображения врага, ячейка бойца партии), "screen" — по центру поля
// боя один раз на все цели. "hit" — кадр удара: на нём появляются цифры урона (без поля —
// середина анимации). Сдвиги ячеек — в пикселях листа, масштаб "scale" — для всей анимации.
struct AnimationCell {
    int cell = 0;
    int x = 0;
    int y = 0;
    int scale = 100;   // %
    int opacity = 255; // 0…255
    bool add = false;  // "blend": "add" — сложение цветов (свечение); иначе "normal"
};

enum class AnimationEventType : std::uint8_t {
    Sound,       // "sound": file, volume (0…100), pitch (50…200, %)
    FlashTarget, // "flash-target": цель заливается цветом color и гаснет за steps шагов
    FlashScreen, // "flash-screen": весь экран
    Shake        // "shake": тряска экрана силой power (пиксели интерфейса) за steps шагов
};

struct AnimationEvent {
    int frame = 0;
    AnimationEventType type = AnimationEventType::Sound;
    std::string file;
    int volume = 100;
    int pitch = 100;
    Rgba8 color{255, 255, 255, 160};
    int steps = 8;
    int power = 5;
};

enum class AnimationPosition : std::uint8_t {
    Target, // "target"
    Screen  // "screen"
};

struct AnimationDef {
    int id = 0;
    std::string name;
    std::string image; // путь от корня проекта; пусто — только события (звук, вспышки)
    int cellWidth = 0; // 0 — по высоте изображения
    int cellHeight = 0;
    int frameSteps = 4;
    AnimationPosition position = AnimationPosition::Target;
    int scale = 100;
    int hit = -1; // -1 — середина
    std::vector<std::vector<AnimationCell>> frames;
    std::vector<AnimationEvent> events;

    // Кадр удара с учётом значения по умолчанию.
    [[nodiscard]] int hitFrame() const noexcept {
        if (hit >= 0) {
            return hit;
        }
        return frames.empty() ? 0 : static_cast<int>(frames.size() - 1) / 2;
    }
    // Длительность в логических шагах (кадры, но не меньше последнего события и его вспышки).
    [[nodiscard]] int durationSteps() const noexcept;
};

[[nodiscard]] LoadResult<std::vector<AnimationDef>> parseAnimations(std::span<const std::uint8_t> bytes,
                                                                   std::string_view sourceName);

} // namespace rccfrg::data
