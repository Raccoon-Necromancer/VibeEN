#include <rccfrg/render/canvas.hpp>
#include <rccfrg/render/font.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace rccfrg::render {

namespace {

std::uint8_t toByte(float value) noexcept {
    return static_cast<std::uint8_t>(std::lround(std::clamp(value, 0.0f, 1.0f) * 255.0f));
}

float fromByte(std::uint8_t value) noexcept {
    return static_cast<float>(value) / 255.0f;
}

// Покрытие пикселя [p, p + 1) отрезком [from, to).
float spanCoverage(float p, float from, float to) noexcept {
    return std::clamp(std::min(p + 1.0f, to) - std::max(p, from), 0.0f, 1.0f);
}

Color lerpColor(const Color& a, const Color& b, float t) noexcept {
    return {a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t, a.a + (b.a - a.a) * t};
}

} // namespace

Color gradientAt(std::span<const GradientStop> stops, float t) noexcept {
    if (stops.empty()) {
        return {};
    }
    if (t <= stops.front().position) {
        return stops.front().color;
    }
    for (std::size_t i = 1; i < stops.size(); ++i) {
        if (t <= stops[i].position) {
            const float span = stops[i].position - stops[i - 1].position;
            const float local = span > 0.0f ? (t - stops[i - 1].position) / span : 1.0f;
            return lerpColor(stops[i - 1].color, stops[i].color, local);
        }
    }
    return stops.back().color;
}

void Canvas::blend(int x, int y, Color color, float coverage) noexcept {
    if (x < 0 || y < 0 || x >= m_image.width || y >= m_image.height) {
        return;
    }
    const float alpha = std::clamp(color.a * coverage, 0.0f, 1.0f);
    if (alpha <= 0.0f) {
        return;
    }
    std::uint8_t* p = &m_image.pixels[(static_cast<std::size_t>(y) * static_cast<std::size_t>(m_image.width) +
                                       static_cast<std::size_t>(x)) *
                                      4u];
    const float dstAlpha = fromByte(p[3]);
    const float outAlpha = alpha + dstAlpha * (1.0f - alpha);
    if (outAlpha <= 0.0f) {
        return;
    }
    // Цвета не умножены на прозрачность: результат «поверх» делится на итоговую прозрачность.
    const auto channel = [&](std::uint8_t dst, float src) {
        return toByte((src * alpha + fromByte(dst) * dstAlpha * (1.0f - alpha)) / outAlpha);
    };
    p[0] = channel(p[0], color.r);
    p[1] = channel(p[1], color.g);
    p[2] = channel(p[2], color.b);
    p[3] = toByte(outAlpha);
}

Color Canvas::pixel(int x, int y) const noexcept {
    if (x < 0 || y < 0 || x >= m_image.width || y >= m_image.height) {
        return {0.0f, 0.0f, 0.0f, 0.0f};
    }
    const std::uint8_t* p = &m_image.pixels[(static_cast<std::size_t>(y) * static_cast<std::size_t>(m_image.width) +
                                             static_cast<std::size_t>(x)) *
                                            4u];
    return {fromByte(p[0]), fromByte(p[1]), fromByte(p[2]), fromByte(p[3])};
}

void Canvas::clear(Color color) {
    const std::array<std::uint8_t, 4> bytes{toByte(color.r), toByte(color.g), toByte(color.b), toByte(color.a)};
    for (std::size_t i = 0; i + 3 < m_image.pixels.size(); i += 4) {
        std::copy(bytes.begin(), bytes.end(), m_image.pixels.begin() + static_cast<std::ptrdiff_t>(i));
    }
}

void Canvas::fillRect(const RectF& rect, Color color) {
    const float right = rect.x + rect.width;
    const float bottom = rect.y + rect.height;
    const int x0 = std::max(0, static_cast<int>(std::floor(rect.x)));
    const int y0 = std::max(0, static_cast<int>(std::floor(rect.y)));
    const int x1 = std::min(m_image.width, static_cast<int>(std::ceil(right)));
    const int y1 = std::min(m_image.height, static_cast<int>(std::ceil(bottom)));
    for (int y = y0; y < y1; ++y) {
        const float coverY = spanCoverage(static_cast<float>(y), rect.y, bottom);
        for (int x = x0; x < x1; ++x) {
            blend(x, y, color, coverY * spanCoverage(static_cast<float>(x), rect.x, right));
        }
    }
}

void Canvas::stroke(const RectF& rect, float thickness, Color color) {
    const float t = std::min({thickness, rect.width / 2.0f, rect.height / 2.0f});
    if (t <= 0.0f) {
        return;
    }
    fillRect({rect.x, rect.y, rect.width, t}, color);
    fillRect({rect.x, rect.y + rect.height - t, rect.width, t}, color);
    fillRect({rect.x, rect.y + t, t, rect.height - 2.0f * t}, color);
    fillRect({rect.x + rect.width - t, rect.y + t, t, rect.height - 2.0f * t}, color);
}

void Canvas::fillCircle(float centerX, float centerY, float radius, Color color, float softness) {
    if (radius <= 0.0f) {
        return;
    }
    const float soft = std::max(softness, 1e-3f);
    const int x0 = std::max(0, static_cast<int>(std::floor(centerX - radius - 1.0f)));
    const int y0 = std::max(0, static_cast<int>(std::floor(centerY - radius - 1.0f)));
    const int x1 = std::min(m_image.width, static_cast<int>(std::ceil(centerX + radius + 1.0f)));
    const int y1 = std::min(m_image.height, static_cast<int>(std::ceil(centerY + radius + 1.0f)));
    for (int y = y0; y < y1; ++y) {
        for (int x = x0; x < x1; ++x) {
            const float dx = static_cast<float>(x) + 0.5f - centerX;
            const float dy = static_cast<float>(y) + 0.5f - centerY;
            const float distance = std::sqrt(dx * dx + dy * dy);
            // Край — на радиусе: внутри (radius − soft/2) покрытие полное, снаружи (radius + soft/2) — нет.
            const float coverage = std::clamp((radius + soft / 2.0f - distance) / soft, 0.0f, 1.0f);
            blend(x, y, color, coverage);
        }
    }
}

void Canvas::linearGradient(const RectF& area, float x0, float y0, float x1, float y1,
                            std::span<const GradientStop> stops) {
    const float dx = x1 - x0;
    const float dy = y1 - y0;
    const float lengthSquared = dx * dx + dy * dy;
    if (stops.empty() || lengthSquared <= 0.0f) {
        return;
    }
    const int left = std::max(0, static_cast<int>(std::floor(area.x)));
    const int top = std::max(0, static_cast<int>(std::floor(area.y)));
    const int right = std::min(m_image.width, static_cast<int>(std::ceil(area.x + area.width)));
    const int bottom = std::min(m_image.height, static_cast<int>(std::ceil(area.y + area.height)));
    for (int y = top; y < bottom; ++y) {
        for (int x = left; x < right; ++x) {
            const float px = static_cast<float>(x) + 0.5f - x0;
            const float py = static_cast<float>(y) + 0.5f - y0;
            const float t = std::clamp((px * dx + py * dy) / lengthSquared, 0.0f, 1.0f);
            blend(x, y, gradientAt(stops, t), 1.0f);
        }
    }
}

void Canvas::radialGradient(const RectF& area, float centerX, float centerY, float radius,
                            std::span<const GradientStop> stops) {
    if (stops.empty() || radius <= 0.0f) {
        return;
    }
    const int left = std::max(0, static_cast<int>(std::floor(area.x)));
    const int top = std::max(0, static_cast<int>(std::floor(area.y)));
    const int right = std::min(m_image.width, static_cast<int>(std::ceil(area.x + area.width)));
    const int bottom = std::min(m_image.height, static_cast<int>(std::ceil(area.y + area.height)));
    for (int y = top; y < bottom; ++y) {
        for (int x = left; x < right; ++x) {
            const float dx = static_cast<float>(x) + 0.5f - centerX;
            const float dy = static_cast<float>(y) + 0.5f - centerY;
            const float t = std::clamp(std::sqrt(dx * dx + dy * dy) / radius, 0.0f, 1.0f);
            blend(x, y, gradientAt(stops, t), 1.0f);
        }
    }
}

void Canvas::blit(const Image& source, const RectF& sourceRect, const RectF& target, float opacity, bool smooth) {
    if (source.width <= 0 || source.height <= 0 || target.width <= 0.0f || target.height <= 0.0f ||
        sourceRect.width <= 0.0f || sourceRect.height <= 0.0f ||
        source.pixels.size() != static_cast<std::size_t>(source.width) * static_cast<std::size_t>(source.height) * 4u) {
        return;
    }
    const auto texel = [&](int x, int y) {
        x = std::clamp(x, 0, source.width - 1);
        y = std::clamp(y, 0, source.height - 1);
        const std::uint8_t* p = &source.pixels[(static_cast<std::size_t>(y) * static_cast<std::size_t>(source.width) +
                                                static_cast<std::size_t>(x)) *
                                               4u];
        return Color{fromByte(p[0]), fromByte(p[1]), fromByte(p[2]), fromByte(p[3])};
    };
    const float scaleX = sourceRect.width / target.width;
    const float scaleY = sourceRect.height / target.height;
    const int left = std::max(0, static_cast<int>(std::floor(target.x)));
    const int top = std::max(0, static_cast<int>(std::floor(target.y)));
    const int right = std::min(m_image.width, static_cast<int>(std::ceil(target.x + target.width)));
    const int bottom = std::min(m_image.height, static_cast<int>(std::ceil(target.y + target.height)));
    for (int y = top; y < bottom; ++y) {
        const float coverY = spanCoverage(static_cast<float>(y), target.y, target.y + target.height);
        const float sy = sourceRect.y + (static_cast<float>(y) + 0.5f - target.y) * scaleY;
        for (int x = left; x < right; ++x) {
            const float coverage =
                coverY * spanCoverage(static_cast<float>(x), target.x, target.x + target.width) * opacity;
            const float sx = sourceRect.x + (static_cast<float>(x) + 0.5f - target.x) * scaleX;
            Color color;
            if (smooth) {
                // Билинейно, цвета взвешены прозрачностью: прозрачные соседи не темнят край.
                const float fx = sx - 0.5f;
                const float fy = sy - 0.5f;
                const int ix = static_cast<int>(std::floor(fx));
                const int iy = static_cast<int>(std::floor(fy));
                const float tx = fx - static_cast<float>(ix);
                const float ty = fy - static_cast<float>(iy);
                const std::array<Color, 4> c{texel(ix, iy), texel(ix + 1, iy), texel(ix, iy + 1),
                                             texel(ix + 1, iy + 1)};
                const std::array<float, 4> w{(1 - tx) * (1 - ty), tx * (1 - ty), (1 - tx) * ty, tx * ty};
                float alpha = 0.0f;
                Color sum{0.0f, 0.0f, 0.0f, 0.0f};
                for (std::size_t i = 0; i < 4; ++i) {
                    const float weight = w[i] * c[i].a;
                    sum.r += c[i].r * weight;
                    sum.g += c[i].g * weight;
                    sum.b += c[i].b * weight;
                    alpha += weight;
                }
                color = alpha > 0.0f ? Color{sum.r / alpha, sum.g / alpha, sum.b / alpha, alpha}
                                     : Color{0.0f, 0.0f, 0.0f, 0.0f};
            } else {
                color = texel(static_cast<int>(std::floor(sx)), static_cast<int>(std::floor(sy)));
            }
            blend(x, y, color, coverage);
        }
    }
}

void Canvas::drawTextPass(Font& font, std::string_view utf8, float x, float y, const TextStyle& style, float maxWidth,
                          Color color, float offset) {
    const int pixelSize = std::max(1, style.pixelSize);
    const FontMetrics metrics = font.metrics(pixelSize);
    const std::vector<TextLineRange> lines =
        maxWidth > 0.0f ? wrapText(font, utf8, pixelSize, maxWidth) : wrapText(font, utf8, pixelSize, 1.0e9f);
    float baseline = std::round(y + metrics.ascender) + offset;
    GlyphBitmap bitmap;
    for (const TextLineRange& range : lines) {
        const std::string_view text = utf8.substr(range.begin, range.end - range.begin);
        const ShapedLine line = font.shape(text, pixelSize);
        float left = x;
        const float box = maxWidth > 0.0f ? maxWidth : 0.0f;
        if (style.align == TextAlign::Center) {
            left = x + box / 2.0f - line.width / 2.0f;
        } else if (style.align == TextAlign::Right) {
            left = x + box - line.width;
        }
        left = std::round(left) + offset;
        for (const ShapedGlyph& glyph : line.glyphs) {
            if (!font.rasterize(glyph.glyph, pixelSize, bitmap) || bitmap.width <= 0) {
                continue;
            }
            const int gx = static_cast<int>(std::round(left + glyph.x)) + bitmap.left;
            const int gy = static_cast<int>(std::round(baseline + glyph.y)) - bitmap.top;
            for (int row = 0; row < bitmap.height; ++row) {
                for (int column = 0; column < bitmap.width; ++column) {
                    const std::uint8_t cover =
                        bitmap.coverage[static_cast<std::size_t>(row) * static_cast<std::size_t>(bitmap.width) +
                                        static_cast<std::size_t>(column)];
                    if (cover != 0) {
                        blend(gx + column, gy + row, color, fromByte(cover));
                    }
                }
            }
        }
        baseline += std::round(metrics.lineHeight);
    }
}

TextSize Canvas::drawText(Font& font, std::string_view utf8, float x, float y, const TextStyle& style, float maxWidth) {
    TextSize size;
    if (utf8.empty() || m_image.width <= 0) {
        return size;
    }
    const int pixelSize = std::max(1, style.pixelSize);
    if (style.shadow) {
        const float offset = std::max(1.0f, std::round(static_cast<float>(pixelSize) / 16.0f));
        drawTextPass(font, utf8, x, y, style, maxWidth, style.shadowColor, offset);
    }
    drawTextPass(font, utf8, x, y, style, maxWidth, style.color, 0.0f);
    const FontMetrics metrics = font.metrics(pixelSize);
    const std::vector<TextLineRange> lines =
        maxWidth > 0.0f ? wrapText(font, utf8, pixelSize, maxWidth) : wrapText(font, utf8, pixelSize, 1.0e9f);
    for (const TextLineRange& range : lines) {
        size.width = std::max(size.width, font.width(utf8.substr(range.begin, range.end - range.begin), pixelSize));
    }
    size.height = metrics.ascender + metrics.descender + metrics.lineHeight * static_cast<float>(lines.size() - 1);
    return size;
}

// ---------------------------------------------------------------------------------------------
// Текстуры по умолчанию

namespace {

Image blankImage(int width, int height) {
    Image image;
    image.width = width;
    image.height = height;
    image.pixels.assign(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4u, 0);
    return image;
}

} // namespace

Image makeDefaultImage(DefaultTexture kind, int size) {
    size = std::max(4, size);
    const auto s = static_cast<float>(size);
    const Color white{1.0f, 1.0f, 1.0f, 1.0f};
    const Color clear{1.0f, 1.0f, 1.0f, 0.0f};
    switch (kind) {
    case DefaultTexture::SoftDot: {
        Image image = blankImage(size, size);
        Canvas canvas(image);
        const std::array<GradientStop, 3> stops{{{0.0f, white}, {0.45f, {1.0f, 1.0f, 1.0f, 0.75f}}, {1.0f, clear}}};
        canvas.radialGradient({0.0f, 0.0f, s, s}, s / 2.0f, s / 2.0f, s / 2.0f, stops);
        return image;
    }
    case DefaultTexture::Drop: {
        // Узкий вертикальный штрих: сверху прозрачный, книзу плотнее (капля летит вниз).
        const int width = std::max(2, size / 4);
        Image image = blankImage(width, size);
        Canvas canvas(image);
        const auto w = static_cast<float>(width);
        const std::array<GradientStop, 2> stops{{{0.0f, clear}, {1.0f, {1.0f, 1.0f, 1.0f, 0.9f}}}};
        canvas.linearGradient({w * 0.25f, 0.0f, w * 0.5f, s}, 0.0f, 0.0f, 0.0f, s, stops);
        return image;
    }
    case DefaultTexture::Snowflake: {
        Image image = blankImage(size, size);
        Canvas canvas(image);
        canvas.fillCircle(s / 2.0f, s / 2.0f, s * 0.22f, white, s * 0.12f);
        canvas.fillCircle(s / 2.0f, s / 2.0f, s * 0.42f, {1.0f, 1.0f, 1.0f, 0.25f}, s * 0.2f);
        return image;
    }
    case DefaultTexture::Light: {
        // Спад, похожий на 1 / (1 + k·d²): мягкий край без кольца.
        Image image = blankImage(size, size);
        Canvas canvas(image);
        std::array<GradientStop, 8> stops{};
        for (std::size_t i = 0; i < stops.size(); ++i) {
            const float t = static_cast<float>(i) / static_cast<float>(stops.size() - 1);
            const float falloff = (1.0f - t * t) / (1.0f + 8.0f * t * t);
            stops[i] = {t, {1.0f, 1.0f, 1.0f, std::clamp(falloff, 0.0f, 1.0f)}};
        }
        canvas.radialGradient({0.0f, 0.0f, s, s}, s / 2.0f, s / 2.0f, s / 2.0f, stops);
        return image;
    }
    case DefaultTexture::Spark: {
        Image image = blankImage(size, size);
        Canvas canvas(image);
        const std::array<GradientStop, 3> glow{{{0.0f, white}, {0.3f, {1.0f, 1.0f, 1.0f, 0.5f}}, {1.0f, clear}}};
        canvas.radialGradient({0.0f, 0.0f, s, s}, s / 2.0f, s / 2.0f, s / 2.0f, glow);
        // Лучи — крест из тонких полос.
        canvas.fillRect({s / 2.0f - 0.5f, s * 0.1f, 1.0f, s * 0.8f}, {1.0f, 1.0f, 1.0f, 0.7f});
        canvas.fillRect({s * 0.1f, s / 2.0f - 0.5f, s * 0.8f, 1.0f}, {1.0f, 1.0f, 1.0f, 0.7f});
        return image;
    }
    }
    return blankImage(size, size);
}

std::string_view defaultTextureName(DefaultTexture kind) noexcept {
    switch (kind) {
    case DefaultTexture::SoftDot:
        return "softDot";
    case DefaultTexture::Drop:
        return "drop";
    case DefaultTexture::Snowflake:
        return "snowflake";
    case DefaultTexture::Light:
        return "light";
    case DefaultTexture::Spark:
        return "spark";
    }
    return "softDot";
}

std::optional<DefaultTexture> defaultTextureFromName(std::string_view name) noexcept {
    for (int i = 0; i < kDefaultTextureCount; ++i) {
        const auto kind = static_cast<DefaultTexture>(i);
        if (defaultTextureName(kind) == name) {
            return kind;
        }
    }
    return std::nullopt;
}

DefaultTextures::DefaultTextures(Renderer& renderer) : m_renderer(renderer) {
    for (int i = 0; i < kDefaultTextureCount; ++i) {
        const auto kind = static_cast<DefaultTexture>(i);
        m_textures[static_cast<std::size_t>(i)] = renderer.createTexture(
            makeDefaultImage(kind, kind == DefaultTexture::Light ? 64 : 32), TextureFilter::Linear);
    }
}

DefaultTextures::~DefaultTextures() {
    for (Texture& texture : m_textures) {
        m_renderer.destroyTexture(texture);
    }
}

} // namespace rccfrg::render
