#pragma once

#include <rccfrg/data/load_result.hpp>

#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace rccfrg::data {

// Цвет 8 бит на канал.
struct Rgba8 {
    std::uint8_t r = 255;
    std::uint8_t g = 255;
    std::uint8_t b = 255;
    std::uint8_t a = 255;

    friend bool operator==(const Rgba8&, const Rgba8&) = default;
};

// "#rrggbb" или "#rrggbbaa" (регистр не важен). nullopt — строка не цвет.
[[nodiscard]] std::optional<Rgba8> parseHexColor(std::string_view text) noexcept;

// Прямоугольник в изображении скина (пиксели изображения).
struct SkinRect {
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
};

// Часть скина, которая растягивается по правилу 9-slice: углы не меняются, края тянутся
// вдоль, середина — в обе стороны. border — ширина краёв в пикселях изображения.
struct NineSlice {
    SkinRect rect;
    int left = 0;
    int top = 0;
    int right = 0;
    int bottom = 0;
};

// Скин окна (docs/architecture/11-ui.md, 11.1), файл <имя>.meta.json:
//
//   { "format": "rccfrg.window-skin", "version": 1,
//     "image": "assets/system/window.png", "scale": 2,
//     "frame":     { "x": 0, "y": 0, "width": 96, "height": 96, "border": [24, 24, 24, 24] },
//     "cursor":    { "x": 100, "y": 0, "width": 48, "height": 48, "border": [12, 12, 12, 12] },
//     "nextArrow": { "x": 100, "y": 52, "width": 32, "height": 24 },
//     "padding":   { "x": 24, "y": 16 },
//     "colors":    { "text": "#f4f1e8", "speaker": "#ffd75e", "accent": "#ffd75e" },
//     "outline":   { "color": "#2a1c10e0", "width": 1.5, "speaker": true } }
//
// "image" — путь от корня проекта. "scale" — сколько пикселей изображения приходится на один
// логический пиксель (2 — скин нарисован с запасом и чёткий на экранах высокой плотности).
// "border" — [слева, сверху, справа, снизу]. "padding" — отступ содержимого от края окна в лп.
// "colors" — именованные цвета: "text" (обычный текст), "speaker" (имя говорящего); остальные
// имена доступны в разметке как [color=имя]. "outline" (M13b, необязательно) — обводка текста по умолчанию:
// цвет ([outline]…[/outline] в разметке, заголовки и числа урона), толщина в лп (0–4) и обводка имени говорящего.
struct WindowSkinDef {
    std::string image;
    int scale = 1;
    NineSlice frame;
    NineSlice cursor;
    SkinRect nextArrow;
    int paddingX = 0;
    int paddingY = 0;
    std::map<std::string, Rgba8, std::less<>> colors;
    Rgba8 outlineColor{0, 0, 0, 220};
    float outlineWidth = 1.0f; // лп
    bool outlineSpeaker = false;

    // Цвет по имени или fallback.
    [[nodiscard]] Rgba8 color(std::string_view name, Rgba8 fallback) const;
};

[[nodiscard]] LoadResult<WindowSkinDef> parseWindowSkin(std::span<const std::uint8_t> bytes,
                                                        std::string_view sourceName);

} // namespace rccfrg::data
