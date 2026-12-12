// Значки строк меню редактора: строка system (меню «Проект · Правка · Карта · Вид · Игра») и строка engineer
// (окна «База данных · Геймплей · Технологии · Графика · Тайлмаппер · Строки · Ресурсы · Плагины»). Атлас
// editor/icons/menu.png делает tools/make_app_icons.py из листа appicons/EditorMenuIcons.webp: строка атласа на каждый
// размер kMenuIconSizes (сверху вниз), в строке — значки в порядке MenuIcon, у каждого прозрачная рамка в 1 пиксель.
// Значков «Геймплей», «Технологии» и «Графика» (M14a) на листе пока нет — в атласе затычки скрипта, последними.

#pragma once

#include <rccfrg/render/renderer.hpp>

#include <imgui.h>

#include <string>

namespace rccfrg::editor {

enum class MenuIcon {
    Project,
    Edit,
    Map,
    View,
    Game,
    Database,
    Tilemapper,
    Strings,
    Assets,
    Plugins,
    Gameplay, // окна возможностей (M14a): в строке — за «Базой данных», в атласе — последними
    Technology,
    Graphics
};

// Размеры значков в атласе, пиксели (как MENU_ICON_SIZES в tools/make_app_icons.py).
inline constexpr int kMenuIconSizes[] = {16, 20, 24, 32, 40, 48, 64, 80, 96, 128};
inline constexpr int kMenuIconCount = 13;
inline constexpr int kMenuIconBorder = 1;

// Размер значка атласа для стороны pixels (в пикселях кадра): наименьший не меньше, иначе наибольший — значок
// только уменьшается, и не больше чем вдвое.
[[nodiscard]] int menuIconSize(float pixels) noexcept;

class MenuIcons {
public:
    // Загрузить атлас из PNG path. false — нет файла, он не разбирается или другого размера (error — почему):
    // строки меню тогда остаются текстовыми.
    bool load(render::Renderer& renderer, const std::string& path, std::string& error);
    void destroy(render::Renderer& renderer);
    [[nodiscard]] bool loaded() const noexcept { return m_texture.valid(); }
    // Значок icon в квадрате min–max; pixels — сторона квадрата в пикселях кадра, alpha — непрозрачность
    // (недоступный пункт бледнее).
    void draw(ImDrawList& list, MenuIcon icon, ImVec2 min, ImVec2 max, float pixels, float alpha) const;

private:
    render::Texture m_texture;
};

} // namespace rccfrg::editor
