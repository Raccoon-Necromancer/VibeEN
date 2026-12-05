#pragma once

#include <rccfrg/render/font.hpp>
#include <rccfrg/render/renderer.hpp>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace rccfrg::render {

// Упаковка прямоугольников полками: строки одинаковой высоты слева направо, затем вниз.
// Для глифов одного размера почти без потерь места.
class ShelfPacker {
public:
    ShelfPacker(int width, int height, int padding = 1);

    // Место под прямоугольник width × height (без учёта отступа). nullopt — не помещается.
    [[nodiscard]] std::optional<PixelRect> insert(int width, int height);
    void reset();

private:
    struct Shelf {
        int y = 0;
        int height = 0;
        int x = 0; // следующая свободная позиция
    };
    int m_width;
    int m_height;
    int m_padding;
    int m_nextY = 0;
    std::vector<Shelf> m_shelves;
};

enum class TextAlign { Left, Center, Right };

struct TextStyle {
    int pixelSize = 24;
    Color color;
    TextAlign align = TextAlign::Left;
    bool shadow = false;
    Color shadowColor{0.0f, 0.0f, 0.0f, 0.6f};
};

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
// в атлас (текстура 1024×1024) и рисуются обычными спрайтами с цветом в tint.
// Координаты и размеры — физические пиксели. Переводы строки — '\n'.
//
// Новые глифы попадают в текстуру сразу (Renderer::updateTexture ждёт GPU), поэтому первый
// показ нового текста дороже повторных. Если атлас переполнен, он очищается целиком.
class TextRenderer {
public:
    static constexpr int kAtlasSize = 1024;

    TextRenderer(Renderer& renderer, std::unique_ptr<Font> font);
    // Атлас — текстура рендера: без деструктора каждый TextRenderer (окно сообщения в редакторе —
    // на каждый открытый проект) навсегда занимал слот текстуры и 4 МБ памяти GPU.
    ~TextRenderer();
    TextRenderer(const TextRenderer&) = delete;
    TextRenderer& operator=(const TextRenderer&) = delete;

    // Размер в физических пикселях для размера в логических при масштабе scale (Viewport::scale).
    [[nodiscard]] static int pixelSizeFor(float logicalSize, double scale) noexcept;

    [[nodiscard]] TextSize measure(std::string_view utf8, int pixelSize);
    // Ширина одной строки (без '\n') в пикселях.
    [[nodiscard]] float lineWidth(std::string_view utf8, int pixelSize) { return m_font->shape(utf8, pixelSize).width; }
    [[nodiscard]] std::vector<TextLineRange> wrap(std::string_view utf8, int pixelSize, float maxWidth) {
        return wrapText(*m_font, utf8, pixelSize, maxWidth);
    }
    [[nodiscard]] FontMetrics metrics(int pixelSize) { return m_font->metrics(pixelSize); }

    // (x, y) — левый верхний угол первой строки (по выравниванию Center и Right — середина или
    // правый край). Возвращает размер нарисованного текста.
    TextSize draw(std::string_view utf8, float x, float y, const TextStyle& style);

    [[nodiscard]] Font& font() noexcept { return *m_font; }

private:
    struct AtlasGlyph {
        PixelRect rect; // в атласе; пустой — глиф без растра (пробел)
        int left = 0;
        int top = 0;
    };

    const AtlasGlyph* glyph(std::uint32_t id, int pixelSize);
    void flushAtlas();
    void resetAtlas();

    Renderer& m_renderer;
    std::unique_ptr<Font> m_font;
    Texture m_atlas;
    Image m_atlasImage; // копия атласа в памяти: обновлённая область отправляется в GPU одним куском
    ShelfPacker m_packer;
    std::unordered_map<std::uint64_t, AtlasGlyph> m_glyphs;
    PixelRect m_dirty; // пустой — нечего отправлять
    bool m_atlasReset = false; // атлас очищен во время текущего draw()
    bool m_overflowWarned = false;
};

} // namespace rccfrg::render
