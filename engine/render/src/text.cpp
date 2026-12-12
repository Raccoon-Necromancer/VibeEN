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

// Ширина байтов [from, to) текста text: встроенные объекты (M16e) — своей шириной, текст между ними — шрифтом.
float rangeWidth(Font& font, std::string_view text, std::size_t from, std::size_t to, int pixelSize,
                 std::span<const InlineObject> objects) {
    float width = 0.0f;
    std::size_t pos = from;
    for (const InlineObject& object : objects) {
        if (object.offset < pos) {
            continue;
        }
        if (object.offset >= to) {
            break;
        }
        width += font.width(text.substr(pos, object.offset - pos), pixelSize) + object.width;
        pos = std::min(to, object.offset + kInlineObject.size());
    }
    return width + font.width(text.substr(pos, to - pos), pixelSize);
}

// Перенос одного абзаца [begin, end) без '\n'.
void wrapParagraph(Font& font, std::string_view text, std::size_t begin, std::size_t end, int pixelSize, float maxWidth,
                   std::span<const InlineObject> objects, std::vector<TextLineRange>& lines) {
    const auto width = [&](std::size_t from, std::size_t to) {
        return objects.empty() ? font.width(text.substr(from, to - from), pixelSize)
                               : rangeWidth(font, text, from, to, pixelSize, objects);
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
    return wrapText(font, utf8, pixelSize, maxWidth, {});
}

std::vector<TextLineRange> wrapText(Font& font, std::string_view utf8, int pixelSize, float maxWidth,
                                    std::span<const InlineObject> objects) {
    std::vector<TextLineRange> lines;
    std::size_t start = 0;
    while (true) {
        const std::size_t newline = utf8.find('\n', start);
        const std::size_t end = newline == std::string_view::npos ? utf8.size() : newline;
        wrapParagraph(font, utf8, start, end, pixelSize, maxWidth, objects, lines);
        if (newline == std::string_view::npos) {
            break;
        }
        start = newline + 1;
    }
    return lines;
}

float textWidth(Font& font, std::string_view utf8, int pixelSize, std::span<const InlineObject> objects,
                std::size_t base) {
    if (objects.empty()) {
        return font.width(utf8, pixelSize);
    }
    // Объекты — по смещению в целом тексте; строка utf8 — его часть с байта base.
    std::vector<InlineObject> local;
    for (const InlineObject& object : objects) {
        if (object.offset >= base && object.offset < base + utf8.size()) {
            local.push_back({object.offset - base, object.width});
        }
    }
    return rangeWidth(font, utf8, 0, utf8.size(), pixelSize, local);
}

TextRenderer::TextRenderer(Renderer& renderer, std::unique_ptr<Font> font, const GlyphAtlas::Config& atlas)
    : m_renderer(renderer), m_font(std::move(font)), m_atlas(atlas) {
    // Первая страница растровых глифов — сразу: создание текстуры ждёт GPU, пусть это будет не посреди кадра.
    if (m_atlas.addPage(kRasterGroup) >= 0) {
        addPage(kRasterGroup);
    }
}

TextRenderer::~TextRenderer() {
    for (Page& page : m_pages) {
        m_renderer.destroyTexture(page.texture);
    }
}

bool TextRenderer::addPage(int group) {
    const int size = m_atlas.config().pageSize;
    Page page;
    page.group = group;
    // Растровые глифы рисуются в целых пикселях один к одному — фильтр «ближайший сосед»; поле SDF-глифа
    // увеличивается и уменьшается — линейная выборка.
    page.texture =
        m_renderer.createAlphaTexture(size, size, group == kSdfGroup ? TextureFilter::Linear : TextureFilter::Nearest);
    if (!page.texture.valid()) {
        RCCFRG_LOG_ERROR("render", "Не удалось создать страницу атласа глифов");
        return false;
    }
    page.pixels.assign(static_cast<std::size_t>(size) * static_cast<std::size_t>(size), 0);
    m_pages.push_back(std::move(page));
    if (group == kSdfGroup) {
        RCCFRG_LOG_INFO("render", "Атлас глифов: страница %d — SDF-глифы", static_cast<int>(m_pages.size()) - 1);
    }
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

template <typename Raster>
const GlyphAtlas::Glyph* TextRenderer::cachedGlyph(std::uint64_t key, int group, std::uint32_t id, int pixelSize,
                                                   Raster raster) {
    const std::uint64_t frame = m_renderer.frameNumber();
    if (const GlyphAtlas::Glyph* found = m_atlas.find(key, frame)) {
        return found;
    }

    GlyphBitmap bitmap;
    if (!raster(bitmap)) {
        return nullptr;
    }
    // Глифы кадров, которые GPU может ещё читать (и текущего: записи кадра идут до всех его проходов), не вытесняются.
    constexpr auto kInFlight = static_cast<std::uint64_t>(kMaxFramesInFlight - 1);
    const std::uint64_t protectFrom = frame >= kInFlight ? frame - kInFlight : 0;
    const GlyphAtlas::Insert placed =
        m_atlas.insert(key, bitmap.width, bitmap.height, bitmap.left, bitmap.top, frame, protectFrom, group);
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
    // Текстуры страниц — по порядку страниц атласа (страница не создалась раньше — создаётся сейчас).
    while (static_cast<int>(m_pages.size()) <= atlasGlyph.page) {
        if (!addPage(m_atlas.pageGroup(static_cast<int>(m_pages.size())))) {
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

const GlyphAtlas::Glyph* TextRenderer::glyph(std::uint32_t id, int pixelSize, int outline) {
    return cachedGlyph(glyphKey(id, pixelSize, outline), kRasterGroup, id, pixelSize, [&](GlyphBitmap& bitmap) {
        return outline > 0 ? m_font->rasterizeOutline(id, pixelSize, outline, bitmap)
                           : m_font->rasterize(id, pixelSize, bitmap);
    });
}

const GlyphAtlas::Glyph* TextRenderer::sdfGlyph(std::uint32_t id) {
    return cachedGlyph(glyphKey(id, kSdfBaseSize, 0, /*kind=*/1), kSdfGroup, id, kSdfBaseSize,
                       [&](GlyphBitmap& bitmap) { return m_font->rasterizeSdf(id, bitmap); });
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
    if (style.sdf || style.scale != 1.0f) {
        return drawSdf(utf8, x, y, style);
    }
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

TextSize TextRenderer::drawSdf(std::string_view utf8, float x, float y, const TextStyle& style) {
    TextSize size;
    const float scale = style.scale;
    if (utf8.empty() || !(scale > 0.0f) || !std::isfinite(scale)) {
        return size;
    }
    const int pixelSize = std::max(1, style.pixelSize);
    const FontMetrics metrics = m_font->metrics(pixelSize);

    // Раскладка — как у растрового текста размера pixelSize: те же строки HarfBuzz и базовые линии, ширины совпадают.
    // Масштаб — вокруг середины прямоугольника текста.
    const TextSize layout = measure(utf8, pixelSize);
    float pivotX = x;
    if (style.align == TextAlign::Left) {
        pivotX = x + layout.width / 2.0f;
    } else if (style.align == TextAlign::Right) {
        pivotX = x - layout.width / 2.0f;
    }
    const float pivotY = y + layout.height / 2.0f;
    // Пиксель поля базового размера → пиксели экрана.
    const float factor = static_cast<float>(pixelSize) * scale / static_cast<float>(kSdfBaseSize);

    struct Placed {
        int page;
        PixelRect source;
        RectF target;
    };
    core::FrameVector<Placed> placed(&core::frameArena());
    placed.reserve(utf8.size());
    float baseline = std::round(y + metrics.ascender);
    forEachLine(utf8, [&](std::string_view text) {
        const ShapedLine line = m_font->shape(text, pixelSize, &core::frameArena());
        float left = x;
        if (style.align == TextAlign::Center) {
            left = x - line.width / 2.0f;
        } else if (style.align == TextAlign::Right) {
            left = x - line.width;
        }
        left = std::round(left);
        for (const ShapedGlyph& shaped : line.glyphs) {
            const GlyphAtlas::Glyph* atlasGlyph = sdfGlyph(shaped.glyph);
            if (atlasGlyph == nullptr || atlasGlyph->page < 0) {
                continue;
            }
            // Точка глифа на базовой линии — в раскладке размера pixelSize, затем масштаб вокруг середины.
            const float penX = pivotX + (left + shaped.x - pivotX) * scale;
            const float penY = pivotY + (baseline + shaped.y - pivotY) * scale;
            const PixelRect& rect = atlasGlyph->rect;
            placed.push_back({atlasGlyph->page,
                              rect,
                              {penX + static_cast<float>(atlasGlyph->left) * factor,
                               penY - static_cast<float>(atlasGlyph->top) * factor,
                               static_cast<float>(rect.width) * factor, static_cast<float>(rect.height) * factor}});
        }
        baseline += std::round(metrics.lineHeight);
    });
    size.width = layout.width * scale;
    size.height = layout.height * scale;

    flushAtlas();

    // Порог поля для края, сдвинутого наружу на width пикселей экрана при scale 1: обводка и свечение растут вместе
    // с текстом. Значение поля меняется на 128/255 за kSdfSpread пикселей базового размера.
    const auto edgeOutside = [&](float width) {
        const float basePixels = width * static_cast<float>(kSdfBaseSize) / static_cast<float>(pixelSize);
        return kSdfEdge - basePixels * 128.0f / (255.0f * static_cast<float>(kSdfSpread));
    };
    const auto emit = [&](float edge, float softness, float dx, float dy, Color color) {
        for (const Placed& p : placed) {
            m_renderer.drawSdf(m_pages[static_cast<std::size_t>(p.page)].texture,
                               {static_cast<float>(p.source.x), static_cast<float>(p.source.y),
                                static_cast<float>(p.source.width), static_cast<float>(p.source.height)},
                               {p.target.x + dx, p.target.y + dy, p.target.width, p.target.height}, color, edge,
                               softness);
        }
    };
    // Поле кончается в kSdfSpread пикселях базового размера от контура: пороги — не ниже 0,02.
    constexpr float kMinEdge = 0.02f;
    // Свечение — мягкий ореол от контура до glow пикселей наружу: порог посередине, мягкость — на половину ширины.
    const int glow = std::clamp(style.glow, 0, kMaxGlow);
    if (glow > 0) {
        const float outer = std::max(edgeOutside(static_cast<float>(glow)), kMinEdge);
        const float half = (kSdfEdge - outer) / 2.0f;
        emit(outer + half, half, 0.0f, 0.0f, style.glowColor);
    }
    const int outline = std::clamp(style.outline, 0, kMaxOutline);
    const float outlineEdge = outline > 0 ? std::max(edgeOutside(static_cast<float>(outline)), kMinEdge) : kSdfEdge;
    // Тень — под обводкой: с обводкой тень отбрасывает её силуэт.
    if (style.shadow) {
        const float offset = std::max(1.0f, std::round(static_cast<float>(pixelSize) / 16.0f)) * scale;
        emit(outlineEdge, 0.0f, offset, offset, style.shadowColor);
    }
    if (outline > 0) {
        emit(outlineEdge, 0.0f, 0.0f, 0.0f, style.outlineColor);
    }
    emit(kSdfEdge, 0.0f, 0.0f, 0.0f, style.color);
    return size;
}

} // namespace rccfrg::render
