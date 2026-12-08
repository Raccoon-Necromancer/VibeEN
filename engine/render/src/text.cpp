#include <rccfrg/render/text.hpp>

#include <rccfrg/core/frame_arena.hpp>
#include <rccfrg/core/log.hpp>

#include <algorithm>
#include <cmath>
#include <span>

namespace rccfrg::render {

// ---------------------------------------------------------------------------------------------
// TextRenderer

namespace {

// Ключ глифа в атласе: номер глифа, размер, толщина обводки (M13b) и вид растра (0 — обычный; с M13e — SDF).
std::uint64_t glyphKey(std::uint32_t glyph, int pixelSize, int outline = 0, int kind = 0) noexcept {
    return static_cast<std::uint64_t>(glyph & 0xffffffffu) | (static_cast<std::uint64_t>(pixelSize & 0xffff) << 32) |
           (static_cast<std::uint64_t>(outline & 0xff) << 48) | (static_cast<std::uint64_t>(kind & 0xff) << 56);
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

TextRenderer::TextRenderer(Renderer& renderer, std::unique_ptr<Font> font, const GlyphAtlas::Config& atlas)
    : m_renderer(renderer), m_font(std::move(font)), m_atlas(atlas) {
    // Первая страница — сразу: создание текстуры ждёт GPU, пусть это будет не посреди кадра.
    addPage();
}

TextRenderer::~TextRenderer() {
    for (Page& page : m_pages) {
        m_renderer.destroyTexture(page.texture);
    }
}

bool TextRenderer::addPage() {
    const int size = m_atlas.config().pageSize;
    Page page;
    // Глифы рисуются в целых пикселях один к одному — фильтр «ближайший сосед».
    page.texture = m_renderer.createAlphaTexture(size, size, TextureFilter::Nearest);
    if (!page.texture.valid()) {
        RCCFRG_LOG_ERROR("render", "Не удалось создать страницу атласа глифов");
        return false;
    }
    page.pixels.assign(static_cast<std::size_t>(size) * static_cast<std::size_t>(size), 0);
    m_pages.push_back(std::move(page));
    return true;
}

int TextRenderer::pixelSizeFor(float logicalSize, double scale) noexcept {
    return std::max(1, static_cast<int>(std::lround(static_cast<double>(logicalSize) * scale)));
}

int TextRenderer::outlineFor(float logicalWidth, double scale) noexcept {
    if (!(logicalWidth > 0.0f)) {
        return 0;
    }
    return std::clamp(static_cast<int>(std::lround(static_cast<double>(logicalWidth) * scale)), 1, kMaxOutline);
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

const GlyphAtlas::Glyph* TextRenderer::glyph(std::uint32_t id, int pixelSize, int outline) {
    const std::uint64_t key = glyphKey(id, pixelSize, outline);
    const std::uint64_t frame = m_renderer.frameNumber();
    if (const GlyphAtlas::Glyph* found = m_atlas.find(key, frame)) {
        return found;
    }

    GlyphBitmap bitmap;
    if (outline > 0 ? !m_font->rasterizeOutline(id, pixelSize, outline, bitmap)
                    : !m_font->rasterize(id, pixelSize, bitmap)) {
        return nullptr;
    }
    // Глифы кадров, которые GPU может ещё читать (и текущего: записи кадра идут до всех его проходов), не вытесняются.
    constexpr auto kInFlight = static_cast<std::uint64_t>(kMaxFramesInFlight - 1);
    const std::uint64_t protectFrom = frame >= kInFlight ? frame - kInFlight : 0;
    const GlyphAtlas::Insert placed =
        m_atlas.insert(key, bitmap.width, bitmap.height, bitmap.left, bitmap.top, frame, protectFrom);
    if (placed.glyph == nullptr) {
        if (!m_overflowWarned) {
            RCCFRG_LOG_WARN("render", "Атлас глифов полон: глиф %u размера %d не нарисован (предупреждение — один раз)",
                            id, pixelSize);
            m_overflowWarned = true;
        }
        return nullptr;
    }
    const GlyphAtlas::Glyph& atlasGlyph = *placed.glyph;
    if (atlasGlyph.page < 0) {
        return &atlasGlyph; // без растра
    }
    while (static_cast<int>(m_pages.size()) <= atlasGlyph.page) {
        if (!addPage()) {
            return nullptr;
        }
    }
    const auto pageSize = static_cast<std::size_t>(m_atlas.config().pageSize);
    if (placed.clearedPage >= 0 && placed.clearedPage < static_cast<int>(m_pages.size())) {
        // Полка освобождена: старые растры стираются, чтобы не проступали у краёв новых глифов.
        Page& cleared = m_pages[static_cast<std::size_t>(placed.clearedPage)];
        for (int row = 0; row < placed.cleared.height; ++row) {
            const std::size_t start = static_cast<std::size_t>(placed.cleared.y + row) * pageSize +
                                      static_cast<std::size_t>(placed.cleared.x);
            std::fill_n(cleared.pixels.begin() + static_cast<std::ptrdiff_t>(start), placed.cleared.width, 0);
        }
        cleared.dirty = unite(cleared.dirty, placed.cleared);
    }
    Page& page = m_pages[static_cast<std::size_t>(atlasGlyph.page)];
    const PixelRect& rect = atlasGlyph.rect;
    for (int row = 0; row < rect.height; ++row) {
        std::copy_n(bitmap.coverage.begin() + static_cast<std::ptrdiff_t>(row) * rect.width, rect.width,
                    page.pixels.begin() +
                        static_cast<std::ptrdiff_t>(static_cast<std::size_t>(rect.y + row) * pageSize +
                                                    static_cast<std::size_t>(rect.x)));
    }
    page.dirty = unite(page.dirty, rect);
    return &atlasGlyph;
}

void TextRenderer::flushAtlas() {
    const auto pageSize = static_cast<std::size_t>(m_atlas.config().pageSize);
    for (Page& page : m_pages) {
        if (page.dirty.width <= 0 || page.dirty.height <= 0) {
            continue;
        }
        const std::size_t offset =
            static_cast<std::size_t>(page.dirty.y) * pageSize + static_cast<std::size_t>(page.dirty.x);
        m_renderer.writeTexture(page.texture, page.dirty, std::span<const std::uint8_t>(page.pixels).subspan(offset),
                                pageSize);
        page.dirty = {};
    }
}

TextSize TextRenderer::draw(std::string_view utf8, float x, float y, const TextStyle& style) {
    TextSize size;
    if (m_pages.empty() || utf8.empty()) {
        return size;
    }
    const int pixelSize = std::max(1, style.pixelSize);
    const int outline = std::clamp(style.outline, 0, kMaxOutline);
    const FontMetrics metrics = m_font->metrics(pixelSize);

    struct Placed {
        int page;
        PixelRect source;
        float x;
        float y;
    };
    // Глифы и их места — в кадровой арене (M12d): текст рисуется каждый кадр без выделений памяти. Глиф, уже
    // разложенный в этой строке, вытеснен быть не может (его полка — в текущем кадре), раскладка — за один проход.
    core::FrameVector<Placed> placed(&core::frameArena());
    core::FrameVector<Placed> outlined(&core::frameArena()); // глифы обводки
    placed.reserve(utf8.size()); // глифов не больше, чем байт
    if (outline > 0) {
        outlined.reserve(utf8.size());
    }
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
            const float penX = std::round(left + shaped.x);
            const float penY = std::round(baseline + shaped.y);
            const GlyphAtlas::Glyph* atlasGlyph = glyph(shaped.glyph, pixelSize);
            if (atlasGlyph == nullptr || atlasGlyph->page < 0) {
                continue;
            }
            placed.push_back({atlasGlyph->page, atlasGlyph->rect, penX + static_cast<float>(atlasGlyph->left),
                              penY - static_cast<float>(atlasGlyph->top)});
            if (outline > 0) {
                const GlyphAtlas::Glyph* border = glyph(shaped.glyph, pixelSize, outline);
                if (border != nullptr && border->page >= 0) {
                    outlined.push_back({border->page, border->rect, penX + static_cast<float>(border->left),
                                        penY - static_cast<float>(border->top)});
                }
            }
        }
        baseline += std::round(metrics.lineHeight);
        ++lines;
    });
    size.height = metrics.ascender + metrics.descender + metrics.lineHeight * static_cast<float>(lines - 1);

    flushAtlas();

    const auto emit = [&](const core::FrameVector<Placed>& glyphs, float dx, float dy, Color color) {
        for (const Placed& p : glyphs) {
            const auto w = static_cast<float>(p.source.width);
            const auto h = static_cast<float>(p.source.height);
            m_renderer.drawSprite(m_pages[static_cast<std::size_t>(p.page)].texture,
                                  {static_cast<float>(p.source.x), static_cast<float>(p.source.y), w, h},
                                  {p.x + dx, p.y + dy, w, h}, color);
        }
    };
    // Тень — под обводкой: с обводкой тень отбрасывает её силуэт.
    if (style.shadow) {
        const float offset = std::max(1.0f, std::round(static_cast<float>(pixelSize) / 16.0f));
        emit(outlined.empty() ? placed : outlined, offset, offset, style.shadowColor);
    }
    emit(outlined, 0.0f, 0.0f, style.outlineColor);
    emit(placed, 0.0f, 0.0f, style.color);
    return size;
}

} // namespace rccfrg::render
