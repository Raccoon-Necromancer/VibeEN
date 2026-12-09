#include <rccfrg/render/font.hpp>

#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_GLYPH_H
#include FT_MODULE_H
#include FT_STROKER_H
#include <hb.h>

#include <algorithm>
#include <cmath>
#include <utility>

namespace rccfrg::render {

namespace {

constexpr float kFixed26_6 = 64.0f;

} // namespace

struct Font::Impl {
    std::vector<std::uint8_t> bytes; // FreeType и HarfBuzz читают шрифт прямо отсюда
    FT_Library library = nullptr;
    FT_Face face = nullptr;
    hb_blob_t* blob = nullptr;
    hb_face_t* hbFace = nullptr;
    hb_font_t* hbFont = nullptr;
    hb_buffer_t* buffer = nullptr;
    FT_Stroker stroker = nullptr; // обводка глифов — при первой нужде
    bool sdfSpreadSet = false; // ширина поля модуля sdf — при первом SDF-глифе
    int currentSize = 0;

    ~Impl() {
        if (stroker != nullptr) {
            FT_Stroker_Done(stroker);
        }
        if (buffer != nullptr) {
            hb_buffer_destroy(buffer);
        }
        if (hbFont != nullptr) {
            hb_font_destroy(hbFont);
        }
        if (hbFace != nullptr) {
            hb_face_destroy(hbFace);
        }
        if (blob != nullptr) {
            hb_blob_destroy(blob);
        }
        if (face != nullptr) {
            FT_Done_Face(face);
        }
        if (library != nullptr) {
            FT_Done_FreeType(library);
        }
    }

    bool setSize(int pixelSize) {
        if (pixelSize == currentSize) {
            return true;
        }
        if (FT_Set_Pixel_Sizes(face, 0, static_cast<FT_UInt>(pixelSize)) != 0) {
            return false;
        }
        const int scale = pixelSize * static_cast<int>(kFixed26_6);
        hb_font_set_scale(hbFont, scale, scale);
        currentSize = pixelSize;
        return true;
    }
};

Font::Font(std::unique_ptr<Impl> impl) : m_impl(std::move(impl)) {}

Font::~Font() = default;

std::unique_ptr<Font> Font::load(std::vector<std::uint8_t> bytes, std::string& error) {
    auto impl = std::make_unique<Impl>();
    impl->bytes = std::move(bytes);
    if (impl->bytes.empty()) {
        error = "файл шрифта пуст";
        return nullptr;
    }
    if (FT_Init_FreeType(&impl->library) != 0) {
        error = "не удалось инициализировать FreeType";
        return nullptr;
    }
    if (FT_New_Memory_Face(impl->library, impl->bytes.data(), static_cast<FT_Long>(impl->bytes.size()), 0,
                           &impl->face) != 0) {
        error = "файл не похож на шрифт TTF или OTF";
        return nullptr;
    }
    if ((impl->face->face_flags & FT_FACE_FLAG_SCALABLE) == 0) {
        error = "растровые шрифты не поддерживаются";
        return nullptr;
    }

    impl->blob =
        hb_blob_create(reinterpret_cast<const char*>(impl->bytes.data()), static_cast<unsigned int>(impl->bytes.size()),
                       HB_MEMORY_MODE_READONLY, nullptr, nullptr);
    impl->hbFace = hb_face_create(impl->blob, 0);
    impl->hbFont = hb_font_create(impl->hbFace);
    impl->buffer = hb_buffer_create();
    if (hb_face_get_glyph_count(impl->hbFace) == 0 || !hb_buffer_allocation_successful(impl->buffer)) {
        error = "HarfBuzz не смог прочитать шрифт";
        return nullptr;
    }
    return std::unique_ptr<Font>(new Font(std::move(impl)));
}

hb_buffer_t* Font::shapeBuffer(std::string_view utf8, int pixelSize) {
    if (utf8.empty() || pixelSize <= 0 || !m_impl->setSize(pixelSize)) {
        return nullptr;
    }
    hb_buffer_t* buffer = m_impl->buffer;
    hb_buffer_reset(buffer);
    hb_buffer_add_utf8(buffer, utf8.data(), static_cast<int>(utf8.size()), 0, static_cast<int>(utf8.size()));
    hb_buffer_guess_segment_properties(buffer);
    hb_shape(m_impl->hbFont, buffer, nullptr, 0);
    return buffer;
}

float Font::width(std::string_view utf8, int pixelSize) {
    hb_buffer_t* buffer = shapeBuffer(utf8, pixelSize);
    if (buffer == nullptr) {
        return 0.0f;
    }
    unsigned int count = 0;
    const hb_glyph_position_t* positions = hb_buffer_get_glyph_positions(buffer, &count);
    float penX = 0.0f;
    for (unsigned int i = 0; i < count; ++i) {
        penX += static_cast<float>(positions[i].x_advance) / kFixed26_6;
    }
    return penX;
}

ShapedLine Font::shape(std::string_view utf8, int pixelSize, std::pmr::memory_resource* memory) {
    ShapedLine line{std::pmr::vector<ShapedGlyph>(memory), 0.0f};
    hb_buffer_t* buffer = shapeBuffer(utf8, pixelSize);
    if (buffer == nullptr) {
        return line;
    }
    unsigned int count = 0;
    const hb_glyph_info_t* infos = hb_buffer_get_glyph_infos(buffer, &count);
    const hb_glyph_position_t* positions = hb_buffer_get_glyph_positions(buffer, &count);
    line.glyphs.reserve(count);
    float penX = 0.0f;
    float penY = 0.0f;
    for (unsigned int i = 0; i < count; ++i) {
        const hb_glyph_position_t& pos = positions[i];
        line.glyphs.push_back({infos[i].codepoint, penX + static_cast<float>(pos.x_offset) / kFixed26_6,
                               penY - static_cast<float>(pos.y_offset) / kFixed26_6});
        penX += static_cast<float>(pos.x_advance) / kFixed26_6;
        penY -= static_cast<float>(pos.y_advance) / kFixed26_6;
    }
    line.width = penX;
    return line;
}

FontMetrics Font::metrics(int pixelSize) {
    FontMetrics metrics;
    if (pixelSize <= 0 || !m_impl->setSize(pixelSize)) {
        return metrics;
    }
    const FT_Size_Metrics& size = m_impl->face->size->metrics;
    metrics.ascender = static_cast<float>(size.ascender) / kFixed26_6;
    metrics.descender = -static_cast<float>(size.descender) / kFixed26_6;
    metrics.lineHeight = static_cast<float>(size.height) / kFixed26_6;
    return metrics;
}

bool Font::rasterize(std::uint32_t glyph, int pixelSize, GlyphBitmap& out) {
    out = {};
    if (pixelSize <= 0 || !m_impl->setSize(pixelSize)) {
        return false;
    }
    // Лёгкое выравнивание по вертикали: буквы чёткие, а ширины совпадают с HarfBuzz.
    if (FT_Load_Glyph(m_impl->face, glyph, FT_LOAD_RENDER | FT_LOAD_TARGET_LIGHT) != 0) {
        return false;
    }
    const FT_GlyphSlot slot = m_impl->face->glyph;
    const FT_Bitmap& bitmap = slot->bitmap;
    if (bitmap.pixel_mode != FT_PIXEL_MODE_GRAY && bitmap.width > 0) {
        return false;
    }
    out.width = static_cast<int>(bitmap.width);
    out.height = static_cast<int>(bitmap.rows);
    out.left = slot->bitmap_left;
    out.top = slot->bitmap_top;
    out.coverage.resize(static_cast<std::size_t>(out.width) * static_cast<std::size_t>(out.height));
    for (int row = 0; row < out.height; ++row) {
        const unsigned char* source = bitmap.buffer + static_cast<std::ptrdiff_t>(row) * bitmap.pitch;
        std::copy(source, source + out.width, out.coverage.begin() + static_cast<std::ptrdiff_t>(row) * out.width);
    }
    return true;
}

bool Font::rasterizeOutline(std::uint32_t glyph, int pixelSize, int thickness, GlyphBitmap& out) {
    out = {};
    if (pixelSize <= 0 || thickness <= 0 || !m_impl->setSize(pixelSize)) {
        return false;
    }
    // Тот же контур, что у заливки (лёгкое выравнивание), — растры совпадают.
    if (FT_Load_Glyph(m_impl->face, glyph, FT_LOAD_NO_BITMAP | FT_LOAD_TARGET_LIGHT) != 0) {
        return false;
    }
    const FT_GlyphSlot slot = m_impl->face->glyph;
    if (slot->format != FT_GLYPH_FORMAT_OUTLINE) {
        return false;
    }
    if (slot->outline.n_points == 0) {
        return true; // пробел
    }
    if (m_impl->stroker == nullptr && FT_Stroker_New(m_impl->library, &m_impl->stroker) != 0) {
        m_impl->stroker = nullptr;
        return false;
    }
    FT_Stroker_Set(m_impl->stroker, static_cast<FT_Fixed>(thickness) * 64, FT_STROKER_LINECAP_ROUND,
                   FT_STROKER_LINEJOIN_ROUND, 0);
    FT_Glyph stroked = nullptr;
    if (FT_Get_Glyph(slot, &stroked) != 0) {
        return false;
    }
    // Внешняя граница обводки — контур глифа, раздутый наружу (у дыр «О» — внутрь дыры): залитый, он и есть
    // силуэт обводки, заливка глифа ложится поверх.
    bool ok = FT_Glyph_StrokeBorder(&stroked, m_impl->stroker, /*inside=*/0, /*destroy=*/1) == 0 &&
              FT_Glyph_To_Bitmap(&stroked, FT_RENDER_MODE_NORMAL, nullptr, /*destroy=*/1) == 0;
    if (ok) {
        const auto* bitmapGlyph = reinterpret_cast<const FT_BitmapGlyphRec*>(stroked);
        const FT_Bitmap& bitmap = bitmapGlyph->bitmap;
        ok = bitmap.pixel_mode == FT_PIXEL_MODE_GRAY || bitmap.width == 0;
        if (ok) {
            out.width = static_cast<int>(bitmap.width);
            out.height = static_cast<int>(bitmap.rows);
            out.left = bitmapGlyph->left;
            out.top = bitmapGlyph->top;
            out.coverage.resize(static_cast<std::size_t>(out.width) * static_cast<std::size_t>(out.height));
            for (int row = 0; row < out.height; ++row) {
                const unsigned char* source = bitmap.buffer + static_cast<std::ptrdiff_t>(row) * bitmap.pitch;
                std::copy(source, source + out.width,
                          out.coverage.begin() + static_cast<std::ptrdiff_t>(row) * out.width);
            }
        }
    }
    FT_Done_Glyph(stroked);
    return ok;
}

bool Font::rasterizeSdf(std::uint32_t glyph, GlyphBitmap& out) {
    out = {};
    if (!m_impl->setSize(kSdfBaseSize)) {
        return false;
    }
    if (!m_impl->sdfSpreadSet) {
        // Свойство модуля — общее для библиотеки шрифта; у каждого Font она своя.
        FT_Int spread = kSdfSpread;
        if (FT_Property_Set(m_impl->library, "sdf", "spread", &spread) != 0) {
            return false;
        }
        m_impl->sdfSpreadSet = true;
    }
    // Без выравнивания: поле рисуется в любом размере, сетка базового размера ему ни к чему.
    if (FT_Load_Glyph(m_impl->face, glyph, FT_LOAD_NO_HINTING | FT_LOAD_NO_BITMAP) != 0) {
        return false;
    }
    const FT_GlyphSlot slot = m_impl->face->glyph;
    if (slot->format != FT_GLYPH_FORMAT_OUTLINE) {
        return false;
    }
    if (slot->outline.n_points == 0) {
        return true; // пробел
    }
    if (FT_Render_Glyph(slot, FT_RENDER_MODE_SDF) != 0) {
        return false;
    }
    const FT_Bitmap& bitmap = slot->bitmap;
    if (bitmap.pixel_mode != FT_PIXEL_MODE_GRAY && bitmap.width > 0) {
        return false;
    }
    out.width = static_cast<int>(bitmap.width);
    out.height = static_cast<int>(bitmap.rows);
    out.left = slot->bitmap_left;
    out.top = slot->bitmap_top;
    out.coverage.resize(static_cast<std::size_t>(out.width) * static_cast<std::size_t>(out.height));
    for (int row = 0; row < out.height; ++row) {
        const unsigned char* source = bitmap.buffer + static_cast<std::ptrdiff_t>(row) * bitmap.pitch;
        std::copy(source, source + out.width, out.coverage.begin() + static_cast<std::ptrdiff_t>(row) * out.width);
    }
    return true;
}

std::string Font::familyName() const {
    const char* family = m_impl->face->family_name;
    const char* style = m_impl->face->style_name;
    std::string name = family != nullptr ? family : "?";
    if (style != nullptr) {
        name += std::string(" ") + style;
    }
    return name;
}

} // namespace rccfrg::render
