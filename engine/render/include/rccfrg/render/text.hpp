#pragma once

#include <rccfrg/render/font.hpp>
#include <rccfrg/render/glyph_atlas.hpp>
#include <rccfrg/render/renderer.hpp>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string_view>
#include <vector>

namespace rccfrg::render {

enum class TextAlign { Left, Center, Right };

struct TextStyle {
    int pixelSize = 24;
    Color color;
    TextAlign align = TextAlign::Left;
    bool shadow = false;
    Color shadowColor{0.0f, 0.0f, 0.0f, 0.6f};
    // Обводка (M13b): толщина в пикселях экрана (0 — без обводки, больше kMaxOutline — kMaxOutline) и цвет.
    // Строка рисуется тенью (с обводкой — тенью силуэта обводки), обводкой, затем заливкой.
    int outline = 0;
    Color outlineColor{0.0f, 0.0f, 0.0f, 1.0f};
    // SDF (M13e): глифы — полями расстояний базового размера (Font::rasterizeSdf), край — порогом поля: текст чёткий
    // при любом увеличении. Для текста с анимацией масштаба (числа урона, баннер карты, титул); обычный текст окон —
    // растровый: на мелком кегле он резче. scale ≠ 1 включает SDF сам.
    bool sdf = false;
    // Масштаб (M13e): строки раскладываются размером pixelSize (ширины — как у растрового текста) и рисуются
    // увеличенными в scale раз вокруг середины своего прямоугольника. Обводка, тень и свечение растут вместе с текстом.
    float scale = 1.0f;
    // Свечение SDF-текста (M13e): ширина ореола в пикселях экрана при scale 1 (0 — без свечения, больше kMaxGlow —
    // kMaxGlow) и цвет. Мягкий ореол — порогом поля, под тенью и обводкой. У растрового текста не рисуется.
    int glow = 0;
    Color glowColor{1.0f, 0.9f, 0.5f, 0.6f};
};

inline constexpr int kMaxOutline = 4;
inline constexpr int kMaxGlow = 8;

struct TextSize {
    float width = 0.0f;
    float height = 0.0f;
};

// Строка после переноса: байты [begin, end) исходного текста, без пробелов на месте переноса
// и без '\n'.
struct TextLineRange {
    std::size_t begin = 0;
    std::size_t end = 0;

    friend bool operator==(const TextLineRange&, const TextLineRange&) = default;
};

// Встроенный объект строки (M16e): картинка шириной width пикселей на месте символа-заместителя kInlineObject (U+FFFC,
// три байта UTF-8) с байта offset текста — значок кнопки в сообщении ([key=ok], ui/markup.hpp). Ширина строки и перенос
// по словам считают заместитель этой шириной (он — часть слова, как буква); рисует картинку вызывающий, а текст —
// кусками между заместителями (сам заместитель шрифтом не рисуется). Объекты — по возрастанию offset.
struct InlineObject {
    std::size_t offset = 0;
    float width = 0.0f;

    friend bool operator==(const InlineObject&, const InlineObject&) = default;
};
inline constexpr std::string_view kInlineObject = "\xEF\xBF\xBC";

// Перенос по словам: строки не шире maxWidth пикселей при размере pixelSize. Строки рвутся
// по '\n' и по обычным пробелам (неразрывный пробел U+00A0 не рвёт), пробелы на месте переноса
// отбрасываются. Слово шире строки режется по символам. Пустой текст — одна пустая строка.
[[nodiscard]] std::vector<TextLineRange> wrapText(Font& font, std::string_view utf8, int pixelSize, float maxWidth);
// То же со встроенными объектами (M16e): их ширина — из objects.
[[nodiscard]] std::vector<TextLineRange> wrapText(Font& font, std::string_view utf8, int pixelSize, float maxWidth,
                                                  std::span<const InlineObject> objects);
// Ширина строки utf8 (без '\n') со встроенными объектами; utf8 — часть текста с байта base (offset объектов — в целом
// тексте, объекты вне строки не считаются).
[[nodiscard]] float textWidth(Font& font, std::string_view utf8, int pixelSize, std::span<const InlineObject> objects,
                              std::size_t base = 0);

// Текст в проходе интерфейса: строки собираются шрифтом, глифы растеризуются по требованию
// в атлас и рисуются обычными спрайтами с цветом в tint. Координаты и размеры — физические пиксели.
// Переводы строки — '\n'.
//
// Атлас (M13b, glyph_atlas.hpp) — до 4 страниц 1024×1024 формата R8 (createAlphaTexture); глифы обводки
// (Font::rasterizeOutline) — в нём же, под ключом «глиф + размер + толщина». Новые глифы пишутся
// в копию страницы в памяти, а в GPU — без ожидания (writeTexture): в кадре — командами перед его проходами.
// Когда места нет, вытесняется давно не нужная полка глифов (глифы кадров в полёте — никогда); не помог и этот
// шаг — глиф не рисуется, предупреждение — один раз в лог.
//
// SDF-текст (M13e, TextStyle::sdf и scale) — тем же атласом, в своей группе страниц (до 4, линейная выборка): поле
// глифа одно на все размеры, ключ — «глиф + вид SDF». Глифы рисуются Renderer::drawSdf: заливка — порогом kSdfEdge,
// обводка и свечение — порогами ниже (шире контура), без второго растра. Ширина строки — та же, что у растрового
// текста того же размера.
class TextRenderer {
public:
    static constexpr int kAtlasPageSize = 1024;

    // atlas — раскладка атласа (тестам — маленькие страницы).
    TextRenderer(Renderer& renderer, std::unique_ptr<Font> font, const GlyphAtlas::Config& atlas = {});
    // Страницы атласа — текстуры рендера: без деструктора каждый TextRenderer (окно сообщения в редакторе —
    // на каждый открытый проект) навсегда занимал слоты текстур и память GPU.
    ~TextRenderer();
    TextRenderer(const TextRenderer&) = delete;
    TextRenderer& operator=(const TextRenderer&) = delete;

    // Размер в физических пикселях для размера в логических при масштабе scale (Viewport::scale).
    [[nodiscard]] static int pixelSizeFor(float logicalSize, double scale) noexcept;
    // Толщина обводки в пикселях экрана для толщины в логических: 0 — без обводки, иначе 1…kMaxOutline.
    [[nodiscard]] static int outlineFor(float logicalWidth, double scale) noexcept;

    [[nodiscard]] TextSize measure(std::string_view utf8, int pixelSize);
    // Ширина одной строки (без '\n') в пикселях.
    [[nodiscard]] float lineWidth(std::string_view utf8, int pixelSize) { return m_font->width(utf8, pixelSize); }
    [[nodiscard]] std::vector<TextLineRange> wrap(std::string_view utf8, int pixelSize, float maxWidth) {
        return wrapText(*m_font, utf8, pixelSize, maxWidth);
    }
    // Со встроенными объектами (M16e).
    [[nodiscard]] std::vector<TextLineRange> wrap(std::string_view utf8, int pixelSize, float maxWidth,
                                                  std::span<const InlineObject> objects) {
        return wrapText(*m_font, utf8, pixelSize, maxWidth, objects);
    }
    [[nodiscard]] FontMetrics metrics(int pixelSize) { return m_font->metrics(pixelSize); }

    // (x, y) — левый верхний угол первой строки (по выравниванию Center и Right — середина или
    // правый край). Возвращает размер нарисованного текста.
    TextSize draw(std::string_view utf8, float x, float y, const TextStyle& style);

    [[nodiscard]] Font& font() noexcept { return *m_font; }
    // Глифы в атласе, его страницы и вытесненные глифы — для профайлера (F3).
    [[nodiscard]] GlyphAtlas::Stats atlasStats() const noexcept { return m_atlas.stats(); }

private:
    // Группы страниц атласа.
    static constexpr int kRasterGroup = 0;
    static constexpr int kSdfGroup = 1;

    // Страница атласа: текстура покрытия и её копия в памяти (новые глифы уходят в GPU областью dirty).
    struct Page {
        int group = kRasterGroup;
        Texture texture;
        std::vector<std::uint8_t> pixels;
        PixelRect dirty; // пустой — нечего отправлять
    };

    // Глиф в атласе (outline > 0 — его обводка этой толщины); nullptr — растр не удался или места нет.
    const GlyphAtlas::Glyph* glyph(std::uint32_t id, int pixelSize, int outline = 0);
    // SDF-глиф (поле базового размера kSdfBaseSize).
    const GlyphAtlas::Glyph* sdfGlyph(std::uint32_t id);
    // Глиф по ключу: из атласа или растром raster в страницу группы group.
    template <typename Raster>
    const GlyphAtlas::Glyph* cachedGlyph(std::uint64_t key, int group, std::uint32_t id, int pixelSize, Raster raster);
    // Текстура страницы атласа (линейная выборка — у страниц SDF).
    bool addPage(int group);
    void flushAtlas();
    TextSize drawSdf(std::string_view utf8, float x, float y, const TextStyle& style);

    Renderer& m_renderer;
    std::unique_ptr<Font> m_font;
    GlyphAtlas m_atlas;
    std::vector<Page> m_pages;
    bool m_overflowWarned = false;
};

} // namespace rccfrg::render
