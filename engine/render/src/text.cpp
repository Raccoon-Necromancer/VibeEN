#include <rccfrg/render/text.hpp>

#include <rccfrg/core/frame_arena.hpp>
#include <rccfrg/core/log.hpp>

#include <algorithm>
#include <cmath>

namespace rccfrg::render {

// ---------------------------------------------------------------------------------------------
// ShelfPacker

ShelfPacker::ShelfPacker(int width, int height, int padding) : m_width(width), m_height(height), m_padding(padding) {}

std::optional<PixelRect> ShelfPacker::insert(int width, int height) {
    if (width <= 0 || height <= 0) {
        return PixelRect{0, 0, 0, 0};
    }
    const int paddedWidth = width + m_padding;
    const int paddedHeight = height + m_padding;
    if (paddedWidth + m_padding > m_width) {
        return std::nullopt;
    }
    // Самая низкая подходящая полка с местом: меньше потерь по высоте.
    Shelf* best = nullptr;
    for (Shelf& shelf : m_shelves) {
        if (shelf.height >= paddedHeight && shelf.x + paddedWidth <= m_width &&
            (best == nullptr || shelf.height < best->height)) {
            best = &shelf;
        }
    }
    if (best == nullptr) {
        if (m_nextY == 0) {
            m_nextY = m_padding;
        }
        if (m_nextY + paddedHeight > m_height) {
            return std::nullopt;
        }
        m_shelves.push_back({m_nextY, paddedHeight, m_padding});
        m_nextY += paddedHeight;
        best = &m_shelves.back();
    }
    const PixelRect rect{best->x, best->y, width, height};
    best->x += paddedWidth;
    return rect;
}

void ShelfPacker::reset() {
    m_shelves.clear();
    m_nextY = 0;
}

// ---------------------------------------------------------------------------------------------
// TextRenderer

namespace {

std::uint64_t glyphKey(std::uint32_t glyph, int pixelSize) noexcept {
    return (static_cast<std::uint64_t>(glyph) << 16) | static_cast<std::uint64_t>(pixelSize & 0xffff);
}

PixelRect unite(const PixelRect& a, const PixelRect& b) noexcept {
    if (a.width <= 0 || a.height <= 0) {
        return b;
    }
    const int x0 = std::min(a.x, b.x);
    const int y0 = std::min(a.y, b.y);
    const int x1 = std::max(a.x + a.width, b.x + b.width);
    const int y1 = std::max(a.y + a.height, b.y + b.height);
    return {x0, y0, x1 - x0, y1 - y0};
}

// Строки текста по '\n'.
template <typename Fn> void forEachLine(std::string_view text, Fn fn) {
    std::size_t start = 0;
    while (true) {
        const std::size_t end = text.find('\n', start);
        fn(text.substr(start, end == std::string_view::npos ? std::string_view::npos : end - start));
        if (end == std::string_view::npos) {
            break;
        }
        start = end + 1;
    }
}

// Длина символа UTF-8 по первому байту (битая последовательность — 1 байт).
std::size_t utf8Length(unsigned char lead) noexcept {
    if (lead < 0x80) {
        return 1;
    }
    if ((lead & 0xe0) == 0xc0) {
        return 2;
    }
    if ((lead & 0xf0) == 0xe0) {
        return 3;
    }
    if ((lead & 0xf8) == 0xf0) {
        return 4;
    }
    return 1;
}

// Перенос одного абзаца [begin, end) без '\n'.
void wrapParagraph(Font& font, std::string_view text, std::size_t begin, std::size_t end, int pixelSize, float maxWidth,
                   std::vector<TextLineRange>& lines) {
    const auto width = [&](std::size_t from, std::size_t to) {
        return font.width(text.substr(from, to - from), pixelSize);
    };
    std::size_t lineStart = begin;
    std::size_t lineEnd = begin; // конец последнего слова, уже принятого в строку
    bool hasWord = false;
    std::size_t pos = begin;
    while (pos < end) {
        // Следующее слово: [wordStart, wordEnd).
        std::size_t wordStart = pos;
        while (wordStart < end && text[wordStart] == ' ') {
            ++wordStart;
        }
        if (wordStart >= end) {
            break;
        }
        std::size_t wordEnd = wordStart;
        while (wordEnd < end && text[wordEnd] != ' ') {
            ++wordEnd;
        }
        if (width(lineStart, wordEnd) <= maxWidth) {
            lineEnd = wordEnd;
            hasWord = true;
            pos = wordEnd;
            continue;
        }
        if (hasWord) {
            // Слово не помещается: перенос перед ним.
            lines.push_back({lineStart, lineEnd});
            lineStart = wordStart;
            lineEnd = wordStart;
            hasWord = false;
            pos = wordStart;
            continue;
        }
        // Слово шире целой строки: режем по символам (хотя бы один символ на строку).
        std::size_t cut = lineStart;
        while (cut < wordEnd) {
            const std::size_t next = std::min(wordEnd, cut + utf8Length(static_cast<unsigned char>(text[cut])));
            if (cut > lineStart && width(lineStart, next) > maxWidth) {
                break;
            }
            cut = next;
        }
        if (cut >= wordEnd) {
            lineEnd = wordEnd;
            hasWord = true;
            pos = wordEnd;
            continue;
        }
        lines.push_back({lineStart, cut});
        lineStart = cut;
        lineEnd = cut;
        pos = cut;
    }
    lines.push_back({lineStart, hasWord ? lineEnd : lineStart});
}

} // namespace

std::vector<TextLineRange> wrapText(Font& font, std::string_view utf8, int pixelSize, float maxWidth) {
    std::vector<TextLineRange> lines;
    std::size_t start = 0;
    while (true) {
        const std::size_t newline = utf8.find('\n', start);
        const std::size_t end = newline == std::string_view::npos ? utf8.size() : newline;
        wrapParagraph(font, utf8, start, end, pixelSize, maxWidth, lines);
        if (newline == std::string_view::npos) {
            break;
        }
        start = newline + 1;
    }
    return lines;
}

TextRenderer::TextRenderer(Renderer& renderer, std::unique_ptr<Font> font)
    : m_renderer(renderer), m_font(std::move(font)), m_packer(kAtlasSize, kAtlasSize) {
    m_atlasImage.width = kAtlasSize;
    m_atlasImage.height = kAtlasSize;
    // Белый цвет, покрытие — в альфе: цвет текста задаёт tint спрайта.
    m_atlasImage.pixels.assign(static_cast<std::size_t>(kAtlasSize) * kAtlasSize * 4u, 0);
    for (std::size_t i = 0; i < m_atlasImage.pixels.size(); i += 4) {
        m_atlasImage.pixels[i] = 255;
        m_atlasImage.pixels[i + 1] = 255;
        m_atlasImage.pixels[i + 2] = 255;
    }
    // Глифы рисуются в целых пикселях один к одному — фильтр «ближайший сосед».
    m_atlas = m_renderer.createTexture(m_atlasImage, TextureFilter::Nearest);
    if (!m_atlas.valid()) {
        RCCFRG_LOG_ERROR("render", "Не удалось создать атлас глифов");
    }
}

TextRenderer::~TextRenderer() {
    m_renderer.destroyTexture(m_atlas);
}

int TextRenderer::pixelSizeFor(float logicalSize, double scale) noexcept {
    return std::max(1, static_cast<int>(std::lround(static_cast<double>(logicalSize) * scale)));
}

TextSize TextRenderer::measure(std::string_view utf8, int pixelSize) {
    TextSize size;
    const FontMetrics metrics = m_font->metrics(pixelSize);
    int lines = 0;
    forEachLine(utf8, [&](std::string_view line) {
        size.width = std::max(size.width, m_font->width(line, pixelSize));
        ++lines;
    });
    size.height = metrics.ascender + metrics.descender + metrics.lineHeight * static_cast<float>(lines - 1);
    return size;
}

const TextRenderer::AtlasGlyph* TextRenderer::glyph(std::uint32_t id, int pixelSize) {
    const std::uint64_t key = glyphKey(id, pixelSize);
    if (const auto found = m_glyphs.find(key); found != m_glyphs.end()) {
        return &found->second;
    }

    GlyphBitmap bitmap;
    if (!m_font->rasterize(id, pixelSize, bitmap)) {
        return nullptr;
    }
    std::optional<PixelRect> rect = m_packer.insert(bitmap.width, bitmap.height);
    if (!rect) {
        // Атлас полон: очищаем его целиком. Глифы, уже записанные в этом кадре, могут
        // на один кадр показаться неверно — при обычном интерфейсе атлас не переполняется.
        if (!m_overflowWarned) {
            RCCFRG_LOG_WARN("render", "Атлас глифов переполнен и очищен");
            m_overflowWarned = true;
        }
        resetAtlas();
        m_atlasReset = true;
        rect = m_packer.insert(bitmap.width, bitmap.height);
        if (!rect) {
            return nullptr; // глиф больше атласа
        }
    }

    for (int row = 0; row < bitmap.height; ++row) {
        for (int col = 0; col < bitmap.width; ++col) {
            const std::size_t target =
                (static_cast<std::size_t>(rect->y + row) * kAtlasSize + static_cast<std::size_t>(rect->x + col)) * 4u;
            m_atlasImage.pixels[target + 3] =
                bitmap.coverage[static_cast<std::size_t>(row) * static_cast<std::size_t>(bitmap.width) +
                                static_cast<std::size_t>(col)];
        }
    }
    if (rect->width > 0) {
        m_dirty = unite(m_dirty, *rect);
    }
    return &m_glyphs.emplace(key, AtlasGlyph{*rect, bitmap.left, bitmap.top}).first->second;
}

void TextRenderer::resetAtlas() {
    m_glyphs.clear();
    m_packer.reset();
    for (std::size_t i = 3; i < m_atlasImage.pixels.size(); i += 4) {
        m_atlasImage.pixels[i] = 0;
    }
    m_dirty = {0, 0, kAtlasSize, kAtlasSize};
}

void TextRenderer::flushAtlas() {
    if (m_dirty.width <= 0 || m_dirty.height <= 0 || !m_atlas.valid()) {
        return;
    }
    Image region;
    region.width = m_dirty.width;
    region.height = m_dirty.height;
    region.pixels.resize(static_cast<std::size_t>(region.width) * static_cast<std::size_t>(region.height) * 4u);
    const std::size_t rowBytes = static_cast<std::size_t>(region.width) * 4u;
    for (int row = 0; row < region.height; ++row) {
        const std::size_t source =
            (static_cast<std::size_t>(m_dirty.y + row) * kAtlasSize + static_cast<std::size_t>(m_dirty.x)) * 4u;
        std::copy_n(m_atlasImage.pixels.begin() + static_cast<std::ptrdiff_t>(source), rowBytes,
                    region.pixels.begin() + static_cast<std::ptrdiff_t>(static_cast<std::size_t>(row) * rowBytes));
    }
    m_renderer.updateTexture(m_atlas, m_dirty.x, m_dirty.y, region);
    m_dirty = {};
}

TextSize TextRenderer::draw(std::string_view utf8, float x, float y, const TextStyle& style) {
    TextSize size;
    if (!m_atlas.valid() || utf8.empty()) {
        return size;
    }
    const int pixelSize = std::max(1, style.pixelSize);
    const FontMetrics metrics = m_font->metrics(pixelSize);

    struct Placed {
        PixelRect source;
        float x;
        float y;
    };
    // Глифы и их места — в кадровой арене (M12d): текст рисуется каждый кадр без выделений памяти.
    core::FrameVector<Placed> placed(&core::frameArena());
    placed.reserve(utf8.size()); // глифов не больше, чем байт
    const auto layout = [&] {
        placed.clear();
        size = {};
        float baseline = std::round(y + metrics.ascender);
        int lines = 0;
        forEachLine(utf8, [&](std::string_view text) {
            const ShapedLine line = m_font->shape(text, pixelSize, &core::frameArena());
            size.width = std::max(size.width, line.width);
            float left = x;
            if (style.align == TextAlign::Center) {
                left = x - line.width / 2.0f;
            } else if (style.align == TextAlign::Right) {
                left = x - line.width;
            }
            // Начало строки — в целом пикселе: растры глифов ложатся на экран один к одному.
            left = std::round(left);
            for (const ShapedGlyph& shaped : line.glyphs) {
                const AtlasGlyph* atlasGlyph = glyph(shaped.glyph, pixelSize);
                if (atlasGlyph == nullptr || atlasGlyph->rect.width <= 0) {
                    continue;
                }
                placed.push_back({atlasGlyph->rect, std::round(left + shaped.x) + static_cast<float>(atlasGlyph->left),
                                  std::round(baseline + shaped.y) - static_cast<float>(atlasGlyph->top)});
            }
            baseline += std::round(metrics.lineHeight);
            ++lines;
        });
        size.height = metrics.ascender + metrics.descender + metrics.lineHeight * static_cast<float>(lines - 1);
    };
    m_atlasReset = false;
    layout();
    if (m_atlasReset) {
        // Атлас очистился посреди строки: положения первых глифов устарели.
        m_atlasReset = false;
        layout();
    }

    flushAtlas();

    const auto emit = [&](float dx, float dy, Color color) {
        for (const Placed& p : placed) {
            const auto w = static_cast<float>(p.source.width);
            const auto h = static_cast<float>(p.source.height);
            m_renderer.drawSprite(m_atlas, {static_cast<float>(p.source.x), static_cast<float>(p.source.y), w, h},
                                  {p.x + dx, p.y + dy, w, h}, color);
        }
    };
    if (style.shadow) {
        const float offset = std::max(1.0f, std::round(static_cast<float>(pixelSize) / 16.0f));
        emit(offset, offset, style.shadowColor);
    }
    emit(0.0f, 0.0f, style.color);
    return size;
}

} // namespace rccfrg::render
