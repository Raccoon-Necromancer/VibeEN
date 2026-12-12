#pragma once

#include <rccfrg/render/renderer.hpp>
#include <rccfrg/render/text.hpp>
#include <rccfrg/render/viewport.hpp>
#include <rccfrg/ui/window_skin.hpp>

#include <string>
#include <string_view>

namespace rccfrg::audio {
class AudioSystem;
}

namespace rccfrg::input {
class Input;
}

namespace rccfrg::ui {

class VirtualGamepad;
class ButtonPrompts;

// Звуки интерфейса: полные пути (как для core::readFile); пустой — без звука.
struct UiSounds {
    std::string cursor;
    std::string ok;
    std::string cancel;
    std::string error; // «нельзя»
    std::string buy;
    std::string use;
    std::string equip;
};

// Лист иконок предметов: квадратные клетки size пикселей, номер — слева направо, сверху вниз.
struct IconSheet {
    core::Handle<render::Texture> image; // в реестре ресурсов (M12c)
    int size = 64;

    [[nodiscard]] render::Texture texture() const noexcept {
        const render::Texture* loaded = image.get();
        return loaded != nullptr ? *loaded : render::Texture{};
    }
};

// Всё, что нужно окнам интерфейса (меню, магазин). Принадлежит плееру; ссылки живут дольше окон.
// text, skin, audio, icons могут быть nullptr: тогда окна рисуются без надписей, со встроенной
// рамкой, без звука и без иконок.
struct UiContext {
    input::Input& input;
    render::TextRenderer* text = nullptr;
    const WindowSkin* skin = nullptr;
    audio::AudioSystem* audio = nullptr;
    const render::UiMetrics* metrics = nullptr; // nullptr — масштаб 1, без системной области
    const IconSheet* icons = nullptr;
    UiSounds sounds;
    // Экранный геймпад (телефон, --virtual-gamepad); nullptr — его нет: в «Настройках» нет его строк.
    VirtualGamepad* virtualGamepad = nullptr;
    // Строка «Панель отладки» в «Настройках»: нет в собранной игре с выключенной возможностью (M14b).
    bool debugPanel = true;
    // Есть экранная клавиатура (телефон; на компьютере — с флагом плеера --screen-keyboard, M16b): экран ввода имени
    // набирает ею, а в сетке букв есть команда «Клавиатура». Где она на экране — UiMetrics::screenKeyboardTop.
    bool screenKeyboard = false;
    // Значки кнопок и строка подсказок внизу экранов (M16e); nullptr — без строки.
    ButtonPrompts* prompts = nullptr;

    void play(const std::string& sound, float volume = 1.0f) const;

    [[nodiscard]] render::UiArea area(const render::Viewport& viewport) const;
    // Цвет скина по имени ("text", "accent", "muted"…) или fallback.
    [[nodiscard]] render::Color color(std::string_view name, render::Color fallback) const;
    // Обводка текста по умолчанию (M13b): цвет и толщина в лп — из скина (outline) или встроенные.
    [[nodiscard]] render::Color outlineColor() const;
    [[nodiscard]] float outlineWidth() const;
    // Отступы содержимого окна от рамки, в лп интерфейса.
    [[nodiscard]] float paddingX() const;
    [[nodiscard]] float paddingY() const;
};

// Стандартные цвета интерфейса (если в скине их нет).
namespace colors {
inline constexpr render::Color kText{0.96f, 0.95f, 0.91f, 1.0f};
inline constexpr render::Color kAccent{1.0f, 0.84f, 0.37f, 1.0f};
inline constexpr render::Color kMuted{0.79f, 0.76f, 0.71f, 1.0f};
inline constexpr render::Color kDisabled{0.6f, 0.58f, 0.55f, 0.6f};
inline constexpr render::Color kShadow{0.0f, 0.0f, 0.0f, 0.6f};
inline constexpr render::Color kUp{0.55f, 0.92f, 0.55f, 1.0f}; // параметр растёт
inline constexpr render::Color kDown{1.0f, 0.55f, 0.5f, 1.0f}; // параметр падает
inline constexpr render::Color kHpFrom{0.85f, 0.35f, 0.3f, 1.0f};
inline constexpr render::Color kHpTo{1.0f, 0.7f, 0.35f, 1.0f};
inline constexpr render::Color kMpFrom{0.3f, 0.5f, 0.95f, 1.0f};
inline constexpr render::Color kMpTo{0.45f, 0.8f, 1.0f, 1.0f};
} // namespace colors

[[nodiscard]] render::Color withOpacity(render::Color color, float opacity) noexcept;

// Рисование в проходе интерфейса. Прямоугольники — физические пиксели (координаты прохода UI),
// размеры шрифта и отступы — лп интерфейса (переводятся через area.unit).
class UiPainter {
public:
    UiPainter(render::Renderer& renderer, const UiContext& context, const render::UiArea& area, float opacity = 1.0f)
        : m_renderer(renderer), m_context(context), m_area(area), m_opacity(opacity) {}

    [[nodiscard]] render::Renderer& renderer() const noexcept { return m_renderer; }
    [[nodiscard]] const render::UiArea& area() const noexcept { return m_area; }
    [[nodiscard]] float opacity() const noexcept { return m_opacity; }
    [[nodiscard]] const UiContext& context() const noexcept { return m_context; }
    // Прямоугольник в лп интерфейса (от угла области UI) → физические пиксели.
    [[nodiscard]] render::RectF toPixels(const render::RectF& logical) const noexcept;
    [[nodiscard]] float px(float logical) const noexcept { return m_area.px(logical); }
    // Тот же рисовальщик с прозрачностью, умноженной на opacity (гаснущие надписи).
    [[nodiscard]] UiPainter faded(float opacity) const noexcept {
        return {m_renderer, m_context, m_area, m_opacity * opacity};
    }

    // Рамка и фон окна по скину (или встроенные).
    void frame(const render::RectF& rect) const;
    // Курсор выбора; pulse — 0…1 (мягкое «дыхание»), dim — неактивный список.
    void cursor(const render::RectF& rect, float pulse, bool dim = false) const;
    void fill(const render::RectF& rect, render::Color color) const;
    // Иконка номер index квадратом size лп с левым верхним углом (x, y) в пикселях.
    void icon(int index, float x, float y, float sizeLogical) const;
    // Изображение целиком в прямоугольник (портрет).
    void image(const render::Texture& texture, const render::RectF& rect) const;
    // Шкала: доля ratio (0…1) с переходом цвета from → to.
    void gauge(const render::RectF& rect, float ratio, render::Color from, render::Color to) const;
    // Экранная кнопка (как «≡» и «dbg» на карте): тёмный фон, рамка, надпись по центру.
    void button(const render::RectF& rect, std::string_view label, float sizeLogical = 26.0f) const;
    // Треугольник-стрелка прокрутки: up — вершиной вверх.
    void arrow(float centerX, float centerY, float sizeLogical, bool up) const;

    // Текст размером sizeLogical лп. (x, y) — верх строки; по выравниванию Center и Right — середина
    // или правый край. outline — с обводкой скина (M13b: заголовки, числа урона). Возвращает ширину в пикселях.
    float text(std::string_view utf8, float x, float y, float sizeLogical, render::Color color,
               render::TextAlign align = render::TextAlign::Left, bool outline = false) const;
    // SDF-текст (M13e) с обводкой скина, увеличенный в scale раз вокруг середины строки: числа урона, титул — чёткие
    // при любом увеличении. glow — цвет свечения (прозрачный — без свечения). Возвращает ширину в пикселях с масштабом.
    float scaledText(std::string_view utf8, float x, float y, float sizeLogical, render::Color color, float scale,
                     render::TextAlign align = render::TextAlign::Center,
                     render::Color glow = {0.0f, 0.0f, 0.0f, 0.0f}) const;
    // Тот же SDF-текст по вертикали посередине прямоугольника rect (надпись титула).
    float scaledTextIn(std::string_view utf8, const render::RectF& rect, float sizeLogical, render::Color color,
                       float scale, render::TextAlign align = render::TextAlign::Center,
                       render::Color glow = {0.0f, 0.0f, 0.0f, 0.0f}) const;
    // Текст по вертикали посередине прямоугольника rect (по высоте строк шрифта).
    float textIn(std::string_view utf8, const render::RectF& rect, float sizeLogical, render::Color color,
                 render::TextAlign align = render::TextAlign::Left, bool outline = false) const;
    [[nodiscard]] float textWidth(std::string_view utf8, float sizeLogical) const;
    // Высота строки шрифта размером sizeLogical лп (над и под базовой линией), в пикселях.
    [[nodiscard]] float lineHeight(float sizeLogical) const;
    // Цвет скина по имени или fallback (UiContext::color).
    [[nodiscard]] render::Color color(std::string_view name, render::Color fallback) const {
        return m_context.color(name, fallback);
    }

private:
    render::Renderer& m_renderer;
    const UiContext& m_context;
    render::UiArea m_area;
    float m_opacity;
};

} // namespace rccfrg::ui
