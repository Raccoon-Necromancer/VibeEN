#pragma once

#include <rccfrg/render/font.hpp>
#include <rccfrg/render/glyph_atlas.hpp>
#include <rccfrg/render/renderer.hpp>

#include <cstddef>
#include <cstdint>
#include <memory>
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
};

inline constexpr int kMaxOutline = 4;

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

// Перенос по словам: строки не шире maxWidth пикселей при размере pixelSize. Строки рвутся
// по '\n' и по обычным пробелам (неразрывный пробел U+00A0 не рвёт), пробелы на месте переноса
// отбрасываются. Слово шире строки режется по символам. Пустой текст — одна пустая строка.
[[nodiscard]] std::vector<TextLineRange> wrapText(Font& font, std::string_view utf8, int pixelSize, float maxWidth);

// Текст в проходе интерфейса: строки собираются шрифтом, глифы растеризуются по требованию
// в атлас и рисуются обычными спрайтами с цветом в tint. Координаты и размеры — физические пиксели.
// Переводы строки — '\n'.
//
// Атлас (M13b, glyph_atlas.hpp) — до 4 страниц 1024×1024 формата R8 (createAlphaTexture); глифы обводки
// (Font::rasterizeOutline) — в нём же, под ключом «глиф + размер + толщина». Новые глифы пишутся
// в копию страницы в памяти, а в GPU — без ожидания (writeTexture): в кадре — командами перед его проходами.
// Когда места нет, вытесняется давно не нужная полка глифов (глифы кадров в полёте — никогда); не помог и этот
// шаг — глиф не рисуется, предупреждение — один раз в лог.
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
    [[nodiscard]] FontMetrics metrics(int pixelSize) { return m_font->metrics(pixelSize); }

    // (x, y) — левый верхний угол первой строки (по выравниванию Center и Right — середина или
    // правый край). Возвращает размер нарисованного текста.
    TextSize draw(std::string_view utf8, float x, float y, const TextStyle& style);

    [[nodiscard]] Font& font() noexcept { return *m_font; }
    // Глифы в атласе, его страницы и вытесненные глифы — для профайлера (F3).
    [[nodiscard]] GlyphAtlas::Stats atlasStats() const noexcept { return m_atlas.stats(); }

private:
    // Страница атласа: текстура покрытия и её копия в памяти (новые глифы уходят в GPU областью dirty).
    struct Page {
        Texture texture;
        std::vector<std::uint8_t> pixels;
        PixelRect dirty; // пустой — нечего отправлять
    };

    // Глиф в атласе (outline > 0 — его обводка этой толщины); nullptr — растр не удался или места нет.
    const GlyphAtlas::Glyph* glyph(std::uint32_t id, int pixelSize, int outline = 0);
    bool addPage();
    void flushAtlas();

    Renderer& m_renderer;
    std::unique_ptr<Font> m_font;
    GlyphAtlas m_atlas;
    std::vector<Page> m_pages;
    bool m_overflowWarned = false;
};

} // namespace rccfrg::render
