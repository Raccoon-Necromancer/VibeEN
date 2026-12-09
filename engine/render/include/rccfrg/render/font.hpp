#pragma once

#include <cstdint>
#include <memory>
#include <memory_resource>
#include <string>
#include <string_view>
#include <vector>

struct hb_buffer_t;

namespace rccfrg::render {

// Глиф строки после сборки: номер глифа в шрифте и его положение от начала строки
// на базовой линии, в пикселях (x вправо, y вниз).
struct ShapedGlyph {
    std::uint32_t glyph = 0;
    float x = 0.0f;
    float y = 0.0f;
};

struct ShapedLine {
    std::pmr::vector<ShapedGlyph> glyphs;
    float width = 0.0f; // сумма продвижений, в пикселях
};

// Метрики шрифта для размера в пикселях.
struct FontMetrics {
    float ascender = 0.0f; // от базовой линии вверх (положительное)
    float descender = 0.0f; // от базовой линии вниз (положительное)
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

// SDF-глифы (M13e): поле расстояний растеризуется один раз на базовом размере и рисуется в любом — край берётся
// порогом поля (render/text.hpp). Поле — kSdfSpread пикселей базового размера в обе стороны от контура.
inline constexpr int kSdfBaseSize = 48;
inline constexpr int kSdfSpread = 8;
// Значение поля на контуре: FreeType пишет 128 + расстояние · 128 / spread (внутри — больше).
inline constexpr float kSdfEdge = 128.0f / 255.0f;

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

    // Собрать одну строку текста (UTF-8, без переводов строки) для размера pixelSize. memory — откуда память под
    // глифы: текст кадра берёт её из кадровой арены (core/frame_arena.hpp, M12d).
    [[nodiscard]] ShapedLine shape(std::string_view utf8, int pixelSize,
                                   std::pmr::memory_resource* memory = std::pmr::get_default_resource());
    // Только ширина строки (сумма продвижений) — без списка глифов и без выделения памяти.
    [[nodiscard]] float width(std::string_view utf8, int pixelSize);
    [[nodiscard]] FontMetrics metrics(int pixelSize);
    // false — глиф не удалось растеризовать. Пустой растр (пробел) — не ошибка.
    [[nodiscard]] bool rasterize(std::uint32_t glyph, int pixelSize, GlyphBitmap& out);
    // Растр обводки глифа (M13b): контур, раздутый на thickness пикселей наружу (FT_Stroker), — силуэт под заливкой
    // глифа; положение — от той же точки на базовой линии. false — глиф не контурный (растровый шрифт) или ошибка.
    [[nodiscard]] bool rasterizeOutline(std::uint32_t glyph, int pixelSize, int thickness, GlyphBitmap& out);
    // Поле расстояний глифа (M13e) модулем sdf FreeType: размер kSdfBaseSize без выравнивания, поле kSdfSpread пикселей
    // (растр шире контура на него с каждой стороны, left/top — с учётом этого). В coverage — значения поля: kSdfEdge
    // на контуре, больше — внутри. false — глиф не контурный или ошибка; пустой растр (пробел) — не ошибка.
    [[nodiscard]] bool rasterizeSdf(std::uint32_t glyph, GlyphBitmap& out);

    [[nodiscard]] std::string familyName() const;

private:
    struct Impl;
    // Собрать строку в буфер HarfBuzz шрифта; nullptr — пусто или размер не подошёл.
    hb_buffer_t* shapeBuffer(std::string_view utf8, int pixelSize);
    explicit Font(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> m_impl;
};

} // namespace rccfrg::render
