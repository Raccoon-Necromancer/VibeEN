#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace rccfrg::render {

// Глиф строки после сборки: номер глифа в шрифте и его положение от начала строки
// на базовой линии, в пикселях (x вправо, y вниз).
struct ShapedGlyph {
    std::uint32_t glyph = 0;
    float x = 0.0f;
    float y = 0.0f;
};

struct ShapedLine {
    std::vector<ShapedGlyph> glyphs;
    float width = 0.0f; // сумма продвижений, в пикселях
};

// Метрики шрифта для размера в пикселях.
struct FontMetrics {
    float ascender = 0.0f;   // от базовой линии вверх (положительное)
    float descender = 0.0f;  // от базовой линии вниз (положительное)
    float lineHeight = 0.0f; // расстояние между базовыми линиями соседних строк
};

// Растр глифа: покрытие 0–255, строки сверху вниз. left/top — положение левого верхнего
// угла растра относительно точки глифа на базовой линии (top — вверх).
struct GlyphBitmap {
    int width = 0;
    int height = 0;
    int left = 0;
    int top = 0;
    std::vector<std::uint8_t> coverage;
};

// Шрифт TTF/OTF. HarfBuzz собирает строку из глифов (кернинг, лигатуры, сложные
// письменности), FreeType растеризует глифы под точный размер в физических пикселях,
// поэтому текст чёткий на любом экране.
class Font {
public:
    // bytes — содержимое файла шрифта. При ошибке — nullptr и причина в error.
    [[nodiscard]] static std::unique_ptr<Font> load(std::vector<std::uint8_t> bytes, std::string& error);

    ~Font();
    Font(const Font&) = delete;
    Font& operator=(const Font&) = delete;

    // Собрать одну строку текста (UTF-8, без переводов строки) для размера pixelSize.
    [[nodiscard]] ShapedLine shape(std::string_view utf8, int pixelSize);
    [[nodiscard]] FontMetrics metrics(int pixelSize);
    // false — глиф не удалось растеризовать. Пустой растр (пробел) — не ошибка.
    [[nodiscard]] bool rasterize(std::uint32_t glyph, int pixelSize, GlyphBitmap& out);

    [[nodiscard]] std::string familyName() const;

private:
    struct Impl;
    explicit Font(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> m_impl;
};

} // namespace rccfrg::render
