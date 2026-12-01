#pragma once

// Значки собранной игры (решения 4 и 5 плана M6d) из одного PNG проекта ("icon"): размеры для .ico
// Windows, меню Linux и APK Android (обычный, круглый, адаптивный) — так же, как tools/make_app_icons.py
// делает значки редактора и плеера (M6a).

#include <rccfrg/render/renderer.hpp>

#include <cstdint>
#include <string>
#include <vector>

namespace rccfrg::build {

// Значок как квадрат без пустых полей: прозрачные края обрезаются, рисунок — посередине квадрата.
[[nodiscard]] render::Image squareIcon(const render::Image& image);

// Масштаб до size × size: уменьшение — усреднением по площади, увеличение — билинейно (с
// premultiplied alpha, чтобы прозрачные пиксели не темнили край).
[[nodiscard]] render::Image resizeImage(const render::Image& image, int width, int height);

// Цвет края рисунка: медиана непрозрачных пикселей у края (по строкам и столбцам) — фон адаптивного
// значка Android.
[[nodiscard]] std::uint32_t edgeColor(const render::Image& image); // 0xRRGGBB

// Доля стороны слоя 108 dp, которую займёт рисунок, чтобы весь лёг в круг безопасной зоны 66 dp.
[[nodiscard]] double safeZoneFraction(const render::Image& image);

// Файл .ico: картинки PNG размеров sizes (16…256).
[[nodiscard]] std::vector<std::uint8_t> makeIco(const render::Image& square, const std::vector<int>& sizes);

inline const std::vector<int> kIcoSizes = {16, 24, 32, 48, 64, 128, 256};
inline const std::vector<int> kLinuxIconSizes = {16, 24, 32, 48, 64, 128, 256, 512};

// Значки APK одной плотности.
struct AndroidIconSet {
    std::string density; // "mdpi" … "xxxhdpi"
    std::vector<std::uint8_t> legacy;     // ic_launcher.png, 48 dp
    std::vector<std::uint8_t> round;      // ic_launcher_round.png, 48 dp в круге
    std::vector<std::uint8_t> foreground; // ic_launcher_foreground.png, слой 108 dp — непрозрачный: рисунок в
                                          // безопасной зоне на фоне цвета края (фон шаблона не виден)
};

[[nodiscard]] std::vector<AndroidIconSet> makeAndroidIcons(const render::Image& square);

} // namespace rccfrg::build
