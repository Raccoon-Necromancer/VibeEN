#include <rccfrg/core/file.hpp>
#include <rccfrg/render/font.hpp>
#include <rccfrg/render/text.hpp>

#include <doctest/doctest.h>

#include <cmath>
#include <memory>
#include <string>

using namespace rccfrg::render;

namespace {

std::unique_ptr<Font> loadTestFont() {
    auto bytes = rccfrg::core::readFile(RCCFRG_TEST_FONT);
    REQUIRE(bytes.has_value());
    std::string error;
    auto font = Font::load(std::move(*bytes), error);
    INFO(error);
    REQUIRE(font != nullptr);
    return font;
}

// Рендерер без GPU: запоминает спрайты и обновления текстур.
class FakeRenderer final : public Renderer {
public:
    struct Sprite {
        RectF source;
        RectF target;
    };
    std::vector<Sprite> sprites;
    int textureUpdates = 0;
    Viewport vp = computeViewport(1920, 1080);

    Texture createTexture(const Image& image, TextureFilter) override {
        return {++m_nextId, image.width, image.height};
    }
    bool updateTexture(const Texture&, int, int, const Image&) override {
        ++textureUpdates;
        return true;
    }
    Texture whiteTexture() const override { return {1000, 1, 1}; }
    void destroyTexture(Texture& texture) override {
        if (texture.valid()) {
            ++destroyedTextures;
        }
        texture = {};
    }
    int destroyedTextures = 0;
    SpriteMesh createSpriteMesh(const Texture&, std::span<const SpriteQuad>) override { return {}; }
    void destroySpriteMesh(SpriteMesh& mesh) override { mesh = {}; }
    void setWorldScaling(WorldScaling) override {}
    WorldScaling worldScaling() const override { return WorldScaling::PixelArt; }
    double worldSnapScale() const override { return 1.0; }
    bool beginFrame(Color) override { return true; }
    const Viewport& viewport() const override { return vp; }
    void setView(const RectF&) override {}
    void drawSprite(const Texture&, const RectF& source, const RectF& target, Color) override {
        sprites.push_back({source, target});
    }
    void drawSpriteMesh(const SpriteMesh&) override {}
    GeometryRange uploadGeometry(std::span<const Vertex2D>, std::span<const std::uint32_t>) override { return {}; }
    void drawGeometry(const Texture&, const GeometryRange&, std::uint32_t, std::uint32_t) override {}
    void setClip(const PixelRect&) override {}
    void resetClip() override {}
    void beginUi() override {}
    void endFrame() override {}
    void onWindowResized() override {}
    void onSurfaceLost() override {}
    void onSurfaceRestored() override {}
    void requestScreenshot(const std::string&) override {}
    std::string deviceName() const override { return "fake"; }
    FrameStats frameStats() const override { return {}; }

private:
    std::uint32_t m_nextId = 0;
};

TextStyle styleOf(int pixelSize, TextAlign align = TextAlign::Left, bool shadow = false) {
    TextStyle style;
    style.pixelSize = pixelSize;
    style.align = align;
    style.shadow = shadow;
    return style;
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

TEST_CASE("упаковка полками") {
    ShelfPacker packer(64, 32, 1);
    const auto a = packer.insert(20, 10);
    const auto b = packer.insert(20, 10);
    REQUIRE(a);
    REQUIRE(b);
    CHECK(a->x == 1);
    CHECK(a->y == 1);
    CHECK(b->x == 22); // 1 + 20 + отступ
    CHECK(b->y == 1);

    // Не помещается в полку по ширине — новая полка ниже.
    const auto c = packer.insert(30, 10);
    REQUIRE(c);
    CHECK(c->y == 12);
    CHECK(c->x == 1);

    // Места по высоте больше нет.
    CHECK_FALSE(packer.insert(10, 20));
    // Шире атласа.
    CHECK_FALSE(packer.insert(100, 5));
    // Пустой прямоугольник (пробел) помещается всегда.
    CHECK(packer.insert(0, 0).has_value());

    packer.reset();
    const auto again = packer.insert(10, 20);
    REQUIRE(again);
    CHECK(again->y == 1);
}

TEST_CASE("текст: глифы растеризуются один раз, пробелы не рисуются") {
    FakeRenderer renderer;
    TextRenderer text(renderer, loadTestFont());

    const TextSize size = text.draw("Луговая поляна", 10.0f, 20.0f, styleOf(24));
    CHECK(renderer.sprites.size() == 13);
    CHECK(renderer.textureUpdates == 1); // все новые глифы — одной областью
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
    CHECK(renderer.textureUpdates == 1);

    // Тень — второй набор спрайтов.
    renderer.sprites.clear();
    text.draw("поляна", 0.0f, 0.0f, styleOf(24, TextAlign::Left, true));
    CHECK(renderer.sprites.size() == 12);
}

TEST_CASE("текст: атлас глифов освобождается вместе с TextRenderer") {
    // Без деструктора окно сообщения редактора на каждый открытый проект занимало слот текстуры навсегда.
    FakeRenderer renderer;
    {
        TextRenderer text(renderer, loadTestFont());
        text.draw("Енот", 0.0f, 0.0f, styleOf(24));
        CHECK(renderer.destroyedTextures == 0);
    }
    CHECK(renderer.destroyedTextures == 1);
}

TEST_CASE("текст: выравнивание и несколько строк") {
    FakeRenderer renderer;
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

TEST_CASE("текст: переполненный атлас очищается, строка рисуется целиком") {
    FakeRenderer renderer;
    TextRenderer text(renderer, loadTestFont());
    // Крупные глифы разных размеров быстро заполняют атлас 1024×1024.
    const std::string alphabet = "АБВГДЕЖЗИЙКЛМНОПРСТУФХЦЧШЩЭЮЯ";
    for (int size = 100; size < 200; size += 10) {
        renderer.sprites.clear();
        text.draw(alphabet, 0.0f, 0.0f, styleOf(size));
        CHECK(renderer.sprites.size() == 29);
    }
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
