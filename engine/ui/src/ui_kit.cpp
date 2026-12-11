#include <rccfrg/ui/ui_kit.hpp>

#include <rccfrg/audio/audio.hpp>

#include <algorithm>
#include <cmath>

namespace rccfrg::ui {

using render::Color;
using render::RectF;

Color withOpacity(Color color, float opacity) noexcept {
    color.a *= opacity;
    return color;
}

void UiContext::play(const std::string& sound, float volume) const {
    if (audio != nullptr && !sound.empty()) {
        audio->playSound(sound, volume, 1.0f, 0.0f, audio::SoundBus::Interface);
    }
}

render::UiArea UiContext::area(const render::Viewport& viewport) const {
    return render::computeUiArea(viewport, metrics != nullptr ? *metrics : render::UiMetrics{});
}

Color UiContext::color(std::string_view name, Color fallback) const {
    if (skin == nullptr) {
        return fallback;
    }
    const auto it = skin->def.colors.find(name);
    return it == skin->def.colors.end() ? fallback : toColor(it->second);
}

Color UiContext::outlineColor() const {
    return skin != nullptr ? toColor(skin->def.outlineColor) : Color{0.0f, 0.0f, 0.0f, 0.86f};
}

float UiContext::outlineWidth() const {
    return skin != nullptr ? skin->def.outlineWidth : 1.0f;
}

float UiContext::paddingX() const {
    return skin != nullptr ? static_cast<float>(skin->def.paddingX) : 20.0f;
}

float UiContext::paddingY() const {
    return skin != nullptr ? static_cast<float>(skin->def.paddingY) : 14.0f;
}

RectF UiPainter::toPixels(const RectF& logical) const noexcept {
    const float x = std::round(m_area.x + logical.x * m_area.unit);
    const float y = std::round(m_area.y + logical.y * m_area.unit);
    const float right = std::round(m_area.x + (logical.x + logical.width) * m_area.unit);
    const float bottom = std::round(m_area.y + (logical.y + logical.height) * m_area.unit);
    return {x, y, right - x, bottom - y};
}

void UiPainter::frame(const RectF& rect) const {
    if (const WindowSkin* skin = m_context.skin) {
        drawNineSlice(m_renderer, skin->texture(), skin->def.frame, rect,
                      m_area.unit / static_cast<float>(skin->def.scale), withOpacity({}, m_opacity));
        return;
    }
    m_renderer.drawRect(rect, {0.07f, 0.09f, 0.16f, 0.88f * m_opacity});
    const float line = std::max(1.0f, std::round(2.0f * m_area.unit));
    const Color border{0.9f, 0.86f, 0.7f, m_opacity};
    m_renderer.drawRect({rect.x, rect.y, rect.width, line}, border);
    m_renderer.drawRect({rect.x, rect.y + rect.height - line, rect.width, line}, border);
    m_renderer.drawRect({rect.x, rect.y, line, rect.height}, border);
    m_renderer.drawRect({rect.x + rect.width - line, rect.y, line, rect.height}, border);
}

void UiPainter::cursor(const RectF& rect, float pulse, bool dim) const {
    const float strength = (dim ? 0.45f : 0.8f + 0.2f * std::clamp(pulse, 0.0f, 1.0f)) * m_opacity;
    if (const WindowSkin* skin = m_context.skin) {
        drawNineSlice(m_renderer, skin->texture(), skin->def.cursor, rect,
                      m_area.unit / static_cast<float>(skin->def.scale), withOpacity({}, strength));
        return;
    }
    m_renderer.drawRect(rect, {1.0f, 0.9f, 0.5f, 0.25f * strength});
}

void UiPainter::fill(const RectF& rect, Color color) const {
    m_renderer.drawRect(rect, withOpacity(color, m_opacity));
}

void UiPainter::icon(int index, float x, float y, float sizeLogical) const {
    const IconSheet* icons = m_context.icons;
    const render::Texture texture = icons != nullptr ? icons->texture() : render::Texture{};
    if (icons == nullptr || index < 0 || !texture.valid() || icons->size <= 0) {
        return;
    }
    const int columns = std::max(1, texture.width / icons->size);
    const int column = index % columns;
    const int row = index / columns;
    if ((row + 1) * icons->size > texture.height) {
        return;
    }
    const auto size = static_cast<float>(icons->size);
    const float target = px(sizeLogical);
    m_renderer.drawSprite(texture, {static_cast<float>(column) * size, static_cast<float>(row) * size, size, size},
                          {std::round(x), std::round(y), target, target}, withOpacity({}, m_opacity));
}

void UiPainter::image(const render::Texture& texture, const RectF& rect) const {
    if (!texture.valid()) {
        return;
    }
    m_renderer.drawSprite(texture, {0.0f, 0.0f, static_cast<float>(texture.width), static_cast<float>(texture.height)},
                          rect, withOpacity({}, m_opacity));
}

void UiPainter::gauge(const RectF& rect, float ratio, Color from, Color to) const {
    ratio = std::clamp(ratio, 0.0f, 1.0f);
    m_renderer.drawRect(rect, withOpacity({0.05f, 0.05f, 0.08f, 0.8f}, m_opacity));
    const float inset = std::max(1.0f, std::round(m_area.unit));
    const RectF inner{rect.x + inset, rect.y + inset, rect.width - inset * 2.0f, rect.height - inset * 2.0f};
    const float filled = std::round(inner.width * ratio);
    if (filled <= 0.0f) {
        return;
    }
    // Переход цвета — несколькими полосками (у рендера нет градиентов).
    constexpr int kSteps = 8;
    for (int i = 0; i < kSteps; ++i) {
        const float a = static_cast<float>(i) / kSteps;
        const float b = static_cast<float>(i + 1) / kSteps;
        const float left = inner.x + std::round(inner.width * a);
        const float right = std::min(inner.x + filled, inner.x + std::round(inner.width * b));
        if (right <= left) {
            break;
        }
        const float t = (a + b) / 2.0f;
        const Color color{from.r + (to.r - from.r) * t, from.g + (to.g - from.g) * t, from.b + (to.b - from.b) * t,
                          from.a + (to.a - from.a) * t};
        m_renderer.drawRect({left, inner.y, right - left, inner.height}, withOpacity(color, m_opacity));
    }
}

void UiPainter::button(const RectF& rect, std::string_view label, float sizeLogical) const {
    m_renderer.drawRect(rect, withOpacity({0.05f, 0.06f, 0.09f, 0.7f}, m_opacity));
    const float line = std::max(1.0f, std::round(m_area.unit * 2.0f));
    const Color frame = withOpacity({1.0f, 0.86f, 0.3f, 0.85f}, m_opacity);
    m_renderer.drawRect({rect.x, rect.y, rect.width, line}, frame);
    m_renderer.drawRect({rect.x, rect.y + rect.height - line, rect.width, line}, frame);
    m_renderer.drawRect({rect.x, rect.y, line, rect.height}, frame);
    m_renderer.drawRect({rect.x + rect.width - line, rect.y, line, rect.height}, frame);
    textIn(label, rect, sizeLogical, {1.0f, 0.95f, 0.8f, 1.0f}, render::TextAlign::Center);
}

void UiPainter::arrow(float centerX, float centerY, float sizeLogical, bool up) const {
    // Треугольник из полосок по одному пикселю: рендер рисует только прямоугольники.
    const float size = std::max(4.0f, px(sizeLogical));
    const int rows = static_cast<int>(size / 2.0f);
    const Color color = withOpacity(m_context.color("accent", colors::kAccent), m_opacity * 0.9f);
    for (int i = 0; i < rows; ++i) {
        const float width = size * static_cast<float>(i + 1) / static_cast<float>(rows);
        const float y = up ? centerY - static_cast<float>(rows) / 2.0f + static_cast<float>(i)
                           : centerY + static_cast<float>(rows) / 2.0f - static_cast<float>(i);
        m_renderer.drawRect({std::round(centerX - width / 2.0f), std::round(y), std::round(width), 1.0f}, color);
    }
}

float UiPainter::text(std::string_view utf8, float x, float y, float sizeLogical, Color color, render::TextAlign align,
                      bool outline) const {
    if (m_context.text == nullptr || utf8.empty()) {
        return 0.0f;
    }
    render::TextStyle style;
    style.pixelSize = render::TextRenderer::pixelSizeFor(sizeLogical, m_area.unit);
    style.color = withOpacity(color, m_opacity);
    style.align = align;
    style.shadow = true;
    style.shadowColor = withOpacity(m_context.color("shadow", colors::kShadow), m_opacity);
    if (outline) {
        style.outline = render::TextRenderer::outlineFor(m_context.outlineWidth(), m_area.unit);
        style.outlineColor = withOpacity(m_context.outlineColor(), m_opacity);
    }
    return m_context.text->draw(utf8, std::round(x), std::round(y), style).width;
}

float UiPainter::scaledText(std::string_view utf8, float x, float y, float sizeLogical, Color color, float scale,
                            render::TextAlign align, Color glow) const {
    if (m_context.text == nullptr || utf8.empty()) {
        return 0.0f;
    }
    render::TextStyle style;
    style.pixelSize = render::TextRenderer::pixelSizeFor(sizeLogical, m_area.unit);
    style.color = withOpacity(color, m_opacity);
    style.align = align;
    style.shadow = true;
    style.shadowColor = withOpacity(m_context.color("shadow", colors::kShadow), m_opacity);
    style.outline = render::TextRenderer::outlineFor(m_context.outlineWidth(), m_area.unit);
    style.outlineColor = withOpacity(m_context.outlineColor(), m_opacity);
    style.sdf = true;
    style.scale = scale;
    if (glow.a > 0.0f) {
        // Ореол — в треть кегля, не шире kMaxGlow.
        style.glow = std::clamp(static_cast<int>(std::lround(static_cast<double>(sizeLogical) * m_area.unit / 3.0)), 1,
                                render::kMaxGlow);
        style.glowColor = withOpacity(glow, m_opacity);
    }
    return m_context.text->draw(utf8, x, y, style).width;
}

namespace {

struct TextOrigin {
    float x = 0.0f;
    float y = 0.0f;
};

// Точка текста (x — по выравниванию, y — верх строки) для строки посередине rect по вертикали.
TextOrigin textOrigin(render::TextRenderer& text, const RectF& rect, float sizeLogical, float unit,
                      render::TextAlign align) {
    const int pixelSize = render::TextRenderer::pixelSizeFor(sizeLogical, unit);
    const render::FontMetrics metrics = text.metrics(pixelSize);
    const float height = metrics.ascender + metrics.descender;
    float x = rect.x;
    if (align == render::TextAlign::Center) {
        x = rect.x + rect.width / 2.0f;
    } else if (align == render::TextAlign::Right) {
        x = rect.x + rect.width;
    }
    return {x, rect.y + (rect.height - height) / 2.0f};
}

} // namespace

float UiPainter::textIn(std::string_view utf8, const RectF& rect, float sizeLogical, Color color,
                        render::TextAlign align, bool outline) const {
    if (m_context.text == nullptr) {
        return 0.0f;
    }
    const TextOrigin at = textOrigin(*m_context.text, rect, sizeLogical, m_area.unit, align);
    return text(utf8, at.x, at.y, sizeLogical, color, align, outline);
}

float UiPainter::scaledTextIn(std::string_view utf8, const RectF& rect, float sizeLogical, Color color, float scale,
                              render::TextAlign align, Color glow) const {
    if (m_context.text == nullptr) {
        return 0.0f;
    }
    const TextOrigin at = textOrigin(*m_context.text, rect, sizeLogical, m_area.unit, align);
    return scaledText(utf8, at.x, at.y, sizeLogical, color, scale, align, glow);
}

float UiPainter::textWidth(std::string_view utf8, float sizeLogical) const {
    if (m_context.text == nullptr || utf8.empty()) {
        return 0.0f;
    }
    return m_context.text->lineWidth(utf8, render::TextRenderer::pixelSizeFor(sizeLogical, m_area.unit));
}

float UiPainter::lineHeight(float sizeLogical) const {
    if (m_context.text == nullptr) {
        return px(sizeLogical);
    }
    const render::FontMetrics metrics =
        m_context.text->metrics(render::TextRenderer::pixelSizeFor(sizeLogical, m_area.unit));
    return metrics.ascender + metrics.descender;
}

} // namespace rccfrg::ui
