#include <rccfrg/core/file.hpp>
#include <rccfrg/render/font.hpp>
#include <rccfrg/render/text.hpp>
#include <rccfrg/test/fake_renderer.hpp>

#include <doctest/doctest.h>

#include <cmath>
#include <memory>
#include <string>

using namespace rccfrg::render;

namespace {

using rccfrg::test::FakeRenderer;

std::unique_ptr<Font> loadTestFont() {
    auto bytes = rccfrg::core::readFile(RCCFRG_TEST_FONT);
    REQUIRE(bytes.has_value());
    std::string error;
    auto font = Font::load(std::move(*bytes), error);
    INFO(error);
    REQUIRE(font != nullptr);
    return font;
}

TextStyle styleOf(int pixelSize, TextAlign align = TextAlign::Left, bool shadow = false) {
    TextStyle style;
    style.pixelSize = pixelSize;
    style.align = align;
    style.shadow = shadow;
    return style;
}

// Покрытие пикселя (x, y) растра глифа.
std::uint8_t coverageAt(const GlyphBitmap& bitmap, int x, int y) {
    const std::size_t row = static_cast<std::size_t>(y) * static_cast<std::size_t>(bitmap.width);
    return bitmap.coverage[row + static_cast<std::size_t>(x)];
}

} // namespace

TEST_CASE("шрифт: загрузка и имя") {
    auto font = loadTestFont();
    CHECK(font->familyName().find("Inter") != std::string::npos);

    std::string error;
    CHECK(Font::load({}, error) == nullptr);
    CHECK_FALSE(error.empty());
    CHECK(Font::load({'n', 'o', 't', ' ', 'a', ' ', 'f', 'o', 'n', 't'}, error) == nullptr);
}

TEST_CASE("шрифт: кириллица собирается в глифы, ширина растёт с размером") {
    auto font = loadTestFont();
    const ShapedLine small = font->shape("Луговая поляна", 16);
    const ShapedLine large = font->shape("Луговая поляна", 32);
    CHECK(small.glyphs.size() == 14); // 13 букв и пробел
    for (const ShapedGlyph& glyph : small.glyphs) {
        CHECK(glyph.glyph != 0); // 0 — «нет такого символа в шрифте»
    }
    CHECK(small.width > 50.0f);
    CHECK(large.width == doctest::Approx(small.width * 2.0f).epsilon(0.02));
    // Позиции идут слева направо.
    CHECK(small.glyphs.back().x > small.glyphs.front().x);

    const FontMetrics metrics = font->metrics(32);
    CHECK(metrics.ascender > 20.0f);
    CHECK(metrics.descender > 0.0f);
    CHECK(metrics.lineHeight >= metrics.ascender + metrics.descender - 1.0f);
}

TEST_CASE("шрифт: растр глифа") {
    auto font = loadTestFont();
    const ShapedLine line = font->shape("Ж ", 24);
    REQUIRE(line.glyphs.size() == 2);

    GlyphBitmap letter;
    REQUIRE(font->rasterize(line.glyphs[0].glyph, 24, letter));
    CHECK(letter.width > 5);
    CHECK(letter.height > 5);
    CHECK(letter.top > 0);
    CHECK(letter.coverage.size() == static_cast<std::size_t>(letter.width * letter.height));
    bool anyInk = false;
    for (std::uint8_t value : letter.coverage) {
        anyInk = anyInk || value > 128;
    }
    CHECK(anyInk);

    GlyphBitmap space;
    REQUIRE(font->rasterize(line.glyphs[1].glyph, 24, space));
    CHECK(space.width == 0);
}

TEST_CASE("шрифт: растр обводки — силуэт глифа, раздутый наружу") {
    auto font = loadTestFont();
    const ShapedLine line = font->shape("О ", 24);
    REQUIRE(line.glyphs.size() == 2);
    const std::uint32_t id = line.glyphs[0].glyph;

    GlyphBitmap fill;
    REQUIRE(font->rasterize(id, 24, fill));
    for (const int thickness : {1, 2, 4}) {
        CAPTURE(thickness);
        GlyphBitmap border;
        REQUIRE(font->rasterizeOutline(id, 24, thickness, border));
        CHECK(border.coverage.size() == static_cast<std::size_t>(border.width * border.height));
        // Шире и выше на толщину с каждой стороны (± пиксель сглаживания).
        CHECK(std::abs(border.width - (fill.width + 2 * thickness)) <= 1);
        CHECK(std::abs(border.height - (fill.height + 2 * thickness)) <= 1);
        CHECK(std::abs(border.left - (fill.left - thickness)) <= 1);
        CHECK(std::abs(border.top - (fill.top + thickness)) <= 1);
        // Под каждым закрашенным пикселем глифа обводка тоже закрашена: заливка ложится на силуэт без щелей.
        int uncovered = 0;
        for (int y = 0; y < fill.height; ++y) {
            for (int x = 0; x < fill.width; ++x) {
                const int bx = x + fill.left - border.left;
                const int by = y + border.top - fill.top;
                if (coverageAt(fill, x, y) < 255) {
                    continue;
                }
                const bool inside = bx >= 0 && by >= 0 && bx < border.width && by < border.height;
                if (!inside || coverageAt(border, bx, by) < 200) {
                    ++uncovered;
                }
            }
        }
        CHECK(uncovered == 0);
        // Дыра «О» при тонкой обводке остаётся: середина растра пустая.
        if (thickness == 1) {
            CHECK(coverageAt(border, border.width / 2, border.height / 2) < 64);
        }
    }

    GlyphBitmap space;
    REQUIRE(font->rasterizeOutline(line.glyphs[1].glyph, 24, 2, space));
    CHECK(space.width == 0);
    CHECK_FALSE(font->rasterizeOutline(id, 24, 0, space));
}

TEST_CASE("текст: обводка — второй набор спрайтов под заливкой, тень — под обводкой") {
    FakeRenderer renderer(1920, 1080, true);
    TextRenderer text(renderer, loadTestFont());
    TextStyle style = styleOf(24, TextAlign::Left, true);
    style.color = Color{1.0f, 1.0f, 1.0f, 1.0f};
    style.outline = 2;
    style.outlineColor = Color{0.0f, 0.0f, 1.0f, 1.0f};
    style.shadowColor = Color{0.0f, 0.0f, 0.0f, 0.5f};
    text.draw("Енот", 0.0f, 0.0f, style);
    REQUIRE(renderer.sprites.size() == 12);
    for (std::size_t i = 0; i < 4; ++i) {
        const auto& shadow = renderer.sprites[i];
        const auto& border = renderer.sprites[i + 4];
        const auto& fill = renderer.sprites[i + 8];
        CHECK(shadow.tint.a == doctest::Approx(0.5f));
        CHECK(border.tint.b == doctest::Approx(1.0f));
        CHECK(border.tint.r == doctest::Approx(0.0f));
        CHECK(fill.tint.r == doctest::Approx(1.0f));
        // Тень — силуэт обводки со сдвигом; обводка шире заливки.
        CHECK(shadow.source.width == doctest::Approx(border.source.width));
        CHECK(shadow.target.x > border.target.x);
        CHECK(border.target.width > fill.target.width);
        CHECK(border.target.x < fill.target.x);
    }
    CHECK(renderer.textureWrites == 1); // заливка и обводка — в одном атласе, одной областью

    // Толщина ограничена, ключ атласа — «глиф + размер + толщина».
    style.outline = 99;
    renderer.sprites.clear();
    text.draw("Енот", 0.0f, 0.0f, style);
    CHECK(renderer.sprites.size() == 12);
    CHECK(text.atlasStats().glyphs == 12); // 4 заливки, 4 обводки 2 px и 4 — 4 px
    CHECK(TextRenderer::outlineFor(1.5f, 2.0) == 3);
    CHECK(TextRenderer::outlineFor(10.0f, 2.0) == kMaxOutline);
    CHECK(TextRenderer::outlineFor(0.2f, 1.0) == 1);
    CHECK(TextRenderer::outlineFor(0.0f, 2.0) == 0);
}

TEST_CASE("текст: глифы растеризуются один раз, пробелы не рисуются") {
    FakeRenderer renderer(1920, 1080, true);
    TextRenderer text(renderer, loadTestFont());

    const TextSize size = text.draw("Луговая поляна", 10.0f, 20.0f, styleOf(24));
    CHECK(renderer.sprites.size() == 13);
    CHECK(renderer.textureWrites == 1); // все новые глифы — одной областью, без ожидания GPU
    CHECK(renderer.textureUpdates == 0);
    CHECK(size.width > 100.0f);
    CHECK(size.width == doctest::Approx(text.measure("Луговая поляна", 24).width));
    for (const auto& sprite : renderer.sprites) {
        // Целые пиксели — растр глифа ложится на экран один к одному.
        CHECK(sprite.target.x == doctest::Approx(std::round(sprite.target.x)));
        CHECK(sprite.target.y == doctest::Approx(std::round(sprite.target.y)));
        CHECK(sprite.target.width == doctest::Approx(sprite.source.width));
        CHECK(sprite.target.x >= 10.0f);
    }

    // Те же глифы — без обновления атласа.
    renderer.sprites.clear();
    text.draw("поляна", 0.0f, 0.0f, styleOf(24));
    CHECK(renderer.sprites.size() == 6);
    CHECK(renderer.textureWrites == 1);

    // Тень — второй набор спрайтов.
    renderer.sprites.clear();
    text.draw("поляна", 0.0f, 0.0f, styleOf(24, TextAlign::Left, true));
    CHECK(renderer.sprites.size() == 12);
}

TEST_CASE("текст: атлас глифов освобождается вместе с TextRenderer") {
    // Без деструктора окно сообщения редактора на каждый открытый проект занимало слот текстуры навсегда.
    FakeRenderer renderer(1920, 1080, true);
    {
        TextRenderer text(renderer, loadTestFont());
        text.draw("Енот", 0.0f, 0.0f, styleOf(24));
        CHECK(renderer.destroyedTextures == 0);
    }
    CHECK(renderer.destroyedTextures == 1);
}

TEST_CASE("текст: выравнивание и несколько строк") {
    FakeRenderer renderer(1920, 1080, true);
    TextRenderer text(renderer, loadTestFont());

    text.draw("Поляна", 500.0f, 0.0f, styleOf(20, TextAlign::Right));
    float right = 0.0f;
    for (const auto& sprite : renderer.sprites) {
        right = std::max(right, sprite.target.x + sprite.target.width);
    }
    CHECK(right <= 501.0f);
    CHECK(right > 490.0f);

    const TextSize one = text.measure("строка", 20);
    const TextSize two = text.measure("строка\nещё одна строка", 20);
    CHECK(two.height == doctest::Approx(one.height + text.metrics(20).lineHeight));
    CHECK(two.width > one.width);

    CHECK(TextRenderer::pixelSizeFor(16.0f, 1.5) == 24);
    CHECK(TextRenderer::pixelSizeFor(16.0f, 0.01) == 1);
}

TEST_CASE("текст: при нехватке места старые глифы вытесняются, строка рисуется целиком") {
    FakeRenderer renderer(1920, 1080, true);
    TextRenderer text(renderer, loadTestFont());
    // Крупные глифы десяти размеров не помещаются в 4 страницы 1024×1024 все сразу.
    const std::string alphabet = "АБВГДЕЖЗИЙКЛМНОПРСТУФХЦЧШЩЭЮЯ";
    for (int size = 100; size < 200; size += 10) {
        REQUIRE(renderer.beginFrame({}));
        renderer.sprites.clear();
        text.draw(alphabet, 0.0f, 0.0f, styleOf(size));
        CHECK(renderer.sprites.size() == 29);
        renderer.endFrame();
        // Кадр без текста: глифы прошлого кадра выходят из полёта.
        REQUIRE(renderer.beginFrame({}));
        renderer.endFrame();
    }
    const GlyphAtlas::Stats stats = text.atlasStats();
    CHECK(stats.pages == 4);
    CHECK(stats.evicted > 0);
    // Записи — областями новых глифов и освобождённых полок, внутри страниц.
    for (const PixelRect& area : renderer.writtenAreas) {
        CHECK(area.x + area.width <= TextRenderer::kAtlasPageSize);
        CHECK(area.y + area.height <= TextRenderer::kAtlasPageSize);
    }

    // Глифы, вытесненные раньше, растеризуются заново.
    REQUIRE(renderer.beginFrame({}));
    renderer.sprites.clear();
    text.draw(alphabet, 0.0f, 0.0f, styleOf(100));
    CHECK(renderer.sprites.size() == 29);
}

namespace {

std::vector<std::string> wrapped(Font& font, std::string_view text, float maxWidth) {
    std::vector<std::string> lines;
    for (const TextLineRange& line : wrapText(font, text, 20, maxWidth)) {
        lines.emplace_back(text.substr(line.begin, line.end - line.begin));
    }
    return lines;
}

} // namespace

TEST_CASE("Перенос по словам") {
    auto font = loadTestFont();
    const float word = font->shape("слово", 20).width;
    const float twoWords = font->shape("слово слово", 20).width;

    SUBCASE("всё помещается — одна строка") {
        CHECK(wrapped(*font, "слово слово", twoWords + 1.0f) == std::vector<std::string>{"слово слово"});
    }
    SUBCASE("перенос по пробелу, пробелы на месте переноса отброшены") {
        CHECK(wrapped(*font, "слово   слово слово", twoWords + 1.0f) ==
              std::vector<std::string>{"слово", "слово слово"});
        CHECK(wrapped(*font, "слово слово слово", word + 1.0f) == std::vector<std::string>{"слово", "слово", "слово"});
    }
    SUBCASE("переводы строки и пустые строки сохраняются") {
        CHECK(wrapped(*font, "слово\n\nслово", 1000.0f) == std::vector<std::string>{"слово", "", "слово"});
        CHECK(wrapped(*font, "", 1000.0f) == std::vector<std::string>{""});
    }
    SUBCASE("неразрывный пробел не рвёт строку") {
        CHECK(wrapped(*font, "слово слово\u00a0слово", twoWords + 1.0f) ==
              std::vector<std::string>{"слово", "слово\u00a0слово"});
    }
    SUBCASE("слово шире строки режется по символам, UTF-8 не ломается") {
        const std::vector<std::string> lines = wrapped(*font, "длинноеслово", word);
        REQUIRE(lines.size() >= 2);
        std::string joined;
        for (const std::string& line : lines) {
            CHECK_FALSE(line.empty());
            CHECK(font->shape(line, 20).width <= word);
            joined += line;
        }
        CHECK(joined == "длинноеслово");
    }
    SUBCASE("ширина меньше символа — по символу на строку") {
        CHECK(wrapped(*font, "аб", 1.0f) == std::vector<std::string>{"а", "б"});
    }
}

// --- SDF-текст (M13e) -------------------------------------------------------------------------

TEST_CASE("шрифт: поле расстояний глифа — внутри больше края, снаружи меньше") {
    auto font = loadTestFont();
    const ShapedLine line = font->shape("Ж О", 24);
    REQUIRE(line.glyphs.size() == 3);

    for (const std::uint32_t id : {line.glyphs[0].glyph, line.glyphs[2].glyph}) {
        GlyphBitmap field;
        REQUIRE(font->rasterizeSdf(id, field));
        GlyphBitmap raster;
        REQUIRE(font->rasterize(id, kSdfBaseSize, raster));
        // Поле шире глифа на kSdfSpread с каждой стороны.
        CHECK(field.width >= raster.width + kSdfSpread * 2 - 2);
        CHECK(field.height >= raster.height + kSdfSpread * 2 - 2);
        CHECK(std::abs(field.left - (raster.left - kSdfSpread)) <= 2);
        CHECK(std::abs(field.top - (raster.top + kSdfSpread)) <= 2);
        // Углы поля — далеко снаружи.
        CHECK(coverageAt(field, 0, 0) < 64);
        CHECK(coverageAt(field, field.width - 1, field.height - 1) < 64);

        // Сверка с растром того же размера: где растр сплошной (пиксель и соседи), поле — внутри; где пусто — снаружи.
        const auto rasterAt = [&](int x, int y) -> int {
            if (x < 0 || y < 0 || x >= raster.width || y >= raster.height) {
                return 0;
            }
            return coverageAt(raster, x, y);
        };
        int inside = 0;
        int outside = 0;
        int wrong = 0;
        for (int y = 0; y < field.height; ++y) {
            for (int x = 0; x < field.width; ++x) {
                const int rx = x + field.left - raster.left;
                const int ry = y - field.top + raster.top;
                int lowest = 255;
                int highest = 0;
                for (int dy = -1; dy <= 1; ++dy) {
                    for (int dx = -1; dx <= 1; ++dx) {
                        lowest = std::min(lowest, rasterAt(rx + dx, ry + dy));
                        highest = std::max(highest, rasterAt(rx + dx, ry + dy));
                    }
                }
                const int value = coverageAt(field, x, y);
                if (lowest == 255) {
                    ++inside;
                    wrong += value > 128 ? 0 : 1;
                } else if (highest == 0) {
                    ++outside;
                    wrong += value < 128 ? 0 : 1;
                }
            }
        }
        CHECK(inside > 20);
        CHECK(outside > 200);
        CHECK(wrong == 0);
    }

    // Пробел — пустое поле, не ошибка.
    GlyphBitmap space;
    CHECK(font->rasterizeSdf(line.glyphs[1].glyph, space));
    CHECK(space.width == 0);
}

namespace {

// Прямоугольник, охватывающий спрайты [from, to).
RectF spriteBounds(const std::vector<FakeRenderer::Sprite>& sprites, std::size_t from, std::size_t to) {
    float x0 = 1e9f;
    float y0 = 1e9f;
    float x1 = -1e9f;
    float y1 = -1e9f;
    for (std::size_t i = from; i < to; ++i) {
        const RectF& target = sprites[i].target;
        x0 = std::min(x0, target.x);
        y0 = std::min(y0, target.y);
        x1 = std::max(x1, target.x + target.width);
        y1 = std::max(y1, target.y + target.height);
    }
    return {x0, y0, x1 - x0, y1 - y0};
}

} // namespace

TEST_CASE("текст: SDF-строка той же ширины, что растровая, масштаб — вокруг середины") {
    FakeRenderer renderer(1920, 1080, true);
    TextRenderer text(renderer, loadTestFont());
    const std::string line = "Луговая поляна";

    const TextSize raster = text.draw(line, 100.0f, 50.0f, styleOf(24, TextAlign::Center));
    REQUIRE(renderer.sprites.size() == 13);
    const std::uint32_t rasterPage = renderer.sprites.front().texture;
    renderer.sprites.clear();

    TextStyle style = styleOf(24, TextAlign::Center);
    style.sdf = true;
    const TextSize sdf = text.draw(line, 100.0f, 50.0f, style);
    CHECK(sdf.width == doctest::Approx(raster.width));
    CHECK(sdf.height == doctest::Approx(raster.height));
    REQUIRE(renderer.sprites.size() == 13); // пробел не рисуется
    // SDF-глифы — своей страницей атласа и порогом края kSdfEdge; поле базового размера уменьшено до 24 px.
    for (const auto& sprite : renderer.sprites) {
        CHECK(sprite.texture != rasterPage);
        CHECK(sprite.sdfEdge == doctest::Approx(kSdfEdge));
        CHECK(sprite.target.width == doctest::Approx(sprite.source.width * 24.0f / kSdfBaseSize));
    }
    CHECK(text.atlasStats().pages == 2);
    // Без поля по краям глифы занимают ширину строки.
    const RectF one = spriteBounds(renderer.sprites, 0, renderer.sprites.size());
    const float pad = static_cast<float>(kSdfSpread) * 24.0f / static_cast<float>(kSdfBaseSize);
    CHECK(one.width - pad * 2.0f == doctest::Approx(raster.width).epsilon(0.08));
    CHECK(one.x + one.width / 2.0f == doctest::Approx(100.0f).epsilon(0.02));

    // Вдвое крупнее — те же глифы атласа (без новых записей), вокруг той же середины.
    const int writes = renderer.textureWrites;
    renderer.sprites.clear();
    style.scale = 2.0f;
    const TextSize twice = text.draw(line, 100.0f, 50.0f, style);
    CHECK(renderer.textureWrites == writes);
    CHECK(twice.width == doctest::Approx(raster.width * 2.0f));
    REQUIRE(renderer.sprites.size() == 13);
    const RectF two = spriteBounds(renderer.sprites, 0, renderer.sprites.size());
    CHECK(two.width == doctest::Approx(one.width * 2.0f).epsilon(0.01));
    CHECK(two.x + two.width / 2.0f == doctest::Approx(one.x + one.width / 2.0f).epsilon(0.01));
    // Середина по вертикали — середина прямоугольника строки (верх 50, высота строки шрифта).
    const float pivotY = 50.0f + raster.height / 2.0f;
    CHECK(two.y + two.height / 2.0f == doctest::Approx(pivotY + (one.y + one.height / 2.0f - pivotY) * 2.0f));

    // Масштаб ≠ 1 включает SDF сам.
    renderer.sprites.clear();
    TextStyle zoomed = styleOf(24, TextAlign::Center);
    zoomed.scale = 1.5f;
    text.draw(line, 100.0f, 50.0f, zoomed);
    REQUIRE(renderer.sprites.size() == 13);
    CHECK(renderer.sprites.front().sdfEdge >= 0.0f);
}

TEST_CASE("текст: обводка, тень и свечение SDF-текста — порогами поля, без второго растра") {
    FakeRenderer renderer(1920, 1080, true);
    TextRenderer text(renderer, loadTestFont());
    TextStyle style = styleOf(32, TextAlign::Left, /*shadow=*/true);
    style.sdf = true;
    style.color = {1.0f, 1.0f, 1.0f, 1.0f};
    style.outline = 2;
    style.outlineColor = {0.0f, 0.0f, 1.0f, 1.0f};
    style.glow = 6;
    style.glowColor = {1.0f, 0.8f, 0.2f, 0.5f};
    text.draw("Енот", 10.0f, 10.0f, style);
    // Свечение, тень, обводка, заливка — по 4 глифа.
    REQUIRE(renderer.sprites.size() == 16);
    const auto& glow = renderer.sprites[0];
    const auto& shadow = renderer.sprites[4];
    const auto& border = renderer.sprites[8];
    const auto& fill = renderer.sprites[12];
    CHECK(fill.sdfEdge == doctest::Approx(kSdfEdge));
    CHECK(fill.sdfSoftness == doctest::Approx(0.0f));
    CHECK(border.sdfEdge < fill.sdfEdge);
    CHECK(border.tint.b == doctest::Approx(1.0f));
    CHECK(shadow.sdfEdge == doctest::Approx(border.sdfEdge)); // тень — силуэт обводки
    CHECK(shadow.target.x > border.target.x);
    CHECK(glow.sdfSoftness > 0.0f);
    CHECK(glow.sdfEdge - glow.sdfSoftness < border.sdfEdge); // ореол шире обводки
    CHECK(glow.sdfEdge + glow.sdfSoftness == doctest::Approx(kSdfEdge)); // и доходит до контура
    // Все слои — из одних и тех же глифов атласа.
    CHECK(glow.source.x == doctest::Approx(fill.source.x));
    CHECK(border.source.width == doctest::Approx(fill.source.width));
    CHECK(text.atlasStats().glyphs == 4);

    // Обводка растёт вместе с текстом: порог поля от масштаба не зависит.
    const float edge = border.sdfEdge;
    renderer.sprites.clear();
    style.scale = 3.0f;
    text.draw("Енот", 10.0f, 10.0f, style);
    REQUIRE(renderer.sprites.size() == 16);
    CHECK(renderer.sprites[8].sdfEdge == doctest::Approx(edge));
    // Толстая обводка мелкого текста упирается в край поля, а не выходит за него.
    renderer.sprites.clear();
    style = styleOf(8);
    style.sdf = true;
    style.outline = kMaxOutline;
    text.draw("Енот", 10.0f, 10.0f, style);
    REQUIRE(renderer.sprites.size() == 8);
    CHECK(renderer.sprites[0].sdfEdge > 0.0f);
}

TEST_CASE("встроенные объекты строки (M16e): ширина и перенос по словам их учитывают") {
    auto font = loadTestFont();
    // «Нажмите ▢, чтобы» — значок шириной 40 пикселей на месте U+FFFC.
    const std::string text = "Нажмите " + std::string(kInlineObject) + ", чтобы";
    const std::size_t at = text.find(kInlineObject);
    const InlineObject objects[] = {{at, 40.0f}};

    const float before = font->width("Нажмите ", 20);
    const float after = font->width(", чтобы", 20);
    CHECK(textWidth(*font, text, 20, objects) == doctest::Approx(before + 40.0f + after));
    // Часть текста с байта base: объект — по смещению в целом тексте.
    const std::string_view tail = std::string_view(text).substr(at);
    CHECK(textWidth(*font, tail, 20, objects, at) == doctest::Approx(40.0f + after));
    // Без объектов — как раньше.
    CHECK(textWidth(*font, "слово", 20, {}) == doctest::Approx(font->width("слово", 20)));

    const auto lines = [&](float maxWidth, float objectWidth) {
        const InlineObject wide[] = {{at, objectWidth}};
        std::vector<std::string> result;
        for (const TextLineRange& line : wrapText(*font, text, 20, maxWidth, wide)) {
            result.emplace_back(std::string_view(text).substr(line.begin, line.end - line.begin));
        }
        return result;
    };
    // Значок — часть слова «▢,»: широкий значок переносит слово целиком.
    const float all = before + 40.0f + after;
    CHECK(lines(all + 1.0f, 40.0f) == std::vector<std::string>{text});
    // Значок шире на длину «, чтобы»: «Нажмите ▢,» уже не помещается, а «▢, чтобы» — ещё да.
    REQUIRE(after <= before);
    CHECK(lines(all + 1.0f, 40.0f + after) ==
          std::vector<std::string>{"Нажмите", std::string(kInlineObject) + ", чтобы"});
}
