#pragma once

#include <rccfrg/data/save_file.hpp>
#include <rccfrg/input/input.hpp>
#include <rccfrg/render/renderer.hpp>

#include <optional>

namespace rccfrg::ui {

// Экранный геймпад (M8, 11.8): раскладка в миллиметрах экрана и рисование поверх кадра. Касания
// разбирает ввод (input::Input) по кругам элементов, которые считает эта раскладка.
//
// По умолчанию: крестовина ⌀20 мм — слева внизу, три кнопки ⌀10 мм — справа внизу на местах кнопок
// геймпада (нижняя — «действие», правая — «отмена», левая — «бег»), «≡» ⌀9 мм — в левом верхнем углу
// области интерфейса; от края экрана — 4 мм, вырез камеры обходится. Игрок меняет размер всего
// геймпада, место и размер каждого элемента (data::VirtualGamepadSettings).

inline constexpr double kPadDPadMm = 20.0; // диаметры
inline constexpr double kPadButtonMm = 10.0;
inline constexpr double kPadMenuMm = 9.0;
inline constexpr double kPadEdgeMm = 4.0; // отступ от края экрана
inline constexpr double kPadSpacingMm = 10.5; // от середины ромба кнопок до середины кнопки
// На компьютере (--virtual-gamepad) окно считается экраном телефона такой высоты.
inline constexpr double kDesktopPadScreenMm = 66.0;

// Экран, на который раскладывается геймпад. Всё — в физических пикселях окна.
struct VirtualGamepadScreen {
    render::PixelRect bounds; // область вывода игры: геймпад — внутри неё, доли места — от неё
    std::optional<render::PixelRect> deviceSafeArea; // без выреза камеры; nullopt — весь экран
    double pixelsPerMm = 1.0;
    // Левый верхний угол «≡» по умолчанию (угол области интерфейса с отступом).
    float menuX = 0.0f;
    float menuY = 0.0f;
};

// Круги элементов в пикселях окна (у всех радиус больше нуля; «≡», которой нет, прячет вызывающий).
[[nodiscard]] input::PadLayout virtualGamepadLayout(const VirtualGamepadScreen& screen,
                                                    const data::VirtualGamepadSettings& settings);
// Место по умолчанию (без мест игрока) — для правки расположения и «Сбросить».
[[nodiscard]] input::PadCircle defaultPadCircle(const VirtualGamepadScreen& screen,
                                                const data::VirtualGamepadSettings& settings,
                                                input::PadElement element);

// Непрозрачность элемента по прозрачности из настроек (проценты); нажатый — ярче.
[[nodiscard]] float virtualGamepadOpacity(int transparency, bool pressed) noexcept;

// Значки и круги экранного геймпада: белые с прозрачностью, ячейки cell×cell в сетке 4×3 (рисует
// движок, а не шрифт проекта). Ячейки — по порядку PadArt.
enum class PadArt { Disc, Ring, Check, Cross, Dash, Menu, Plus, ArrowUp, ArrowRight, ArrowDown, ArrowLeft, Count };
[[nodiscard]] render::Image makeVirtualGamepadArt(int cell);
// Расстояние со знаком до значка art в точке (x, y) — доли ячейки −1…1, y вниз; внутри — меньше нуля. Те же значки
// рисуют подсказки кнопок экранного геймпада (button_prompts.hpp, M16e).
[[nodiscard]] double padArtDistance(PadArt art, double x, double y);

class VirtualGamepad {
public:
    VirtualGamepad() = default;
    VirtualGamepad(const VirtualGamepad&) = delete;
    VirtualGamepad& operator=(const VirtualGamepad&) = delete;

    // Экран — каждый кадр (поворот, смена окна, масштаб интерфейса).
    void setScreen(const VirtualGamepadScreen& screen) noexcept { m_screen = screen; }
    [[nodiscard]] const VirtualGamepadScreen& screen() const noexcept { return m_screen; }
    [[nodiscard]] input::PadLayout layout(const data::VirtualGamepadSettings& settings) const {
        return virtualGamepadLayout(m_screen, settings);
    }

    // Видимый геймпад поверх кадра (проход UI) — по раскладке и нажатиям ввода. Во время правки
    // расположения не рисуется: элементы рисует сама правка.
    void draw(render::Renderer& renderer, const input::Input& input, int transparency);
    // Один элемент: круг — в пикселях окна; direction — нажатое направление крестовины;
    // selected — выбран в правке расположения.
    void drawElement(render::Renderer& renderer, input::PadElement element, const input::PadCircle& circle,
                     float opacity, bool pressed, input::Vec2 direction = {}, bool selected = false);

private:
    bool ensureArt(render::Renderer& renderer);
    void drawArt(render::Renderer& renderer, PadArt art, const render::RectF& target, render::Color tint) const;

    VirtualGamepadScreen m_screen;
    render::Texture m_art;
    int m_cell = 0;
    bool m_artFailed = false;
};

} // namespace rccfrg::ui
