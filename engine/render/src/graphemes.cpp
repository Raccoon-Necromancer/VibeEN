#include <rccfrg/render/graphemes.hpp>

#include <hb.h>

namespace rccfrg::render {

namespace {

// Кодовая точка с байта offset и её длина в байтах. Неверная последовательность — один байт, U+FFFD.
char32_t decode(std::string_view text, std::size_t offset, std::size_t& length) noexcept {
    const auto byte = [&](std::size_t i) { return static_cast<unsigned char>(text[i]); };
    const unsigned char lead = byte(offset);
    length = 1;
    if (lead < 0x80U) {
        return lead;
    }
    std::size_t count = 0;
    char32_t value = 0;
    char32_t minimum = 0;
    if ((lead & 0xE0U) == 0xC0U) {
        count = 2;
        value = lead & 0x1FU;
        minimum = 0x80;
    } else if ((lead & 0xF0U) == 0xE0U) {
        count = 3;
        value = lead & 0x0FU;
        minimum = 0x800;
    } else if ((lead & 0xF8U) == 0xF0U) {
        count = 4;
        value = lead & 0x07U;
        minimum = 0x10000;
    } else {
        return 0xFFFD;
    }
    if (offset + count > text.size()) {
        return 0xFFFD;
    }
    for (std::size_t i = 1; i < count; ++i) {
        const unsigned char next = byte(offset + i);
        if ((next & 0xC0U) != 0x80U) {
            return 0xFFFD;
        }
        value = (value << 6U) | (next & 0x3FU);
    }
    if (value < minimum || value > 0x10FFFF || (value >= 0xD800 && value <= 0xDFFF)) {
        return 0xFFFD;
    }
    length = count;
    return value;
}

// Вид символа для правил границ (UAX #29, упрощённо).
enum class Kind { Other, Picture, Control, CR, LF, Extend, Zwj, Regional, L, V, T, LV, LVT };

bool inRange(char32_t c, char32_t from, char32_t to) noexcept {
    return c >= from && c <= to;
}

Kind kindOf(char32_t c) noexcept {
    if (c == U'\r') {
        return Kind::CR;
    }
    if (c == U'\n') {
        return Kind::LF;
    }
    if (c == 0x200D) {
        return Kind::Zwj;
    }
    if (c == 0x200C || inRange(c, 0x1F3FB, 0x1F3FF) || inRange(c, 0xE0020, 0xE007F)) {
        return Kind::Extend; // ZWNJ, тон кожи, теги флагов регионов
    }
    if (inRange(c, 0x1F1E6, 0x1F1FF)) {
        return Kind::Regional;
    }
    // Хангыль: чамо и слоги (LV — слог без конечной согласной: каждые 28 слогов от U+AC00).
    if (inRange(c, 0x1100, 0x115F) || inRange(c, 0xA960, 0xA97C)) {
        return Kind::L;
    }
    if (inRange(c, 0x1160, 0x11A7) || inRange(c, 0xD7B0, 0xD7C6)) {
        return Kind::V;
    }
    if (inRange(c, 0x11A8, 0x11FF) || inRange(c, 0xD7CB, 0xD7FB)) {
        return Kind::T;
    }
    if (inRange(c, 0xAC00, 0xD7A3)) {
        return (c - 0xAC00) % 28 == 0 ? Kind::LV : Kind::LVT;
    }
    switch (hb_unicode_general_category(hb_unicode_funcs_get_default(), c)) {
    case HB_UNICODE_GENERAL_CATEGORY_NON_SPACING_MARK:
    case HB_UNICODE_GENERAL_CATEGORY_ENCLOSING_MARK:
    case HB_UNICODE_GENERAL_CATEGORY_SPACING_MARK:
        return Kind::Extend;
    case HB_UNICODE_GENERAL_CATEGORY_CONTROL:
    case HB_UNICODE_GENERAL_CATEGORY_FORMAT:
    case HB_UNICODE_GENERAL_CATEGORY_LINE_SEPARATOR:
    case HB_UNICODE_GENERAL_CATEGORY_PARAGRAPH_SEPARATOR:
        return Kind::Control;
    case HB_UNICODE_GENERAL_CATEGORY_OTHER_SYMBOL:
        return Kind::Picture;
    default:
        return Kind::Other;
    }
}

// Нет ли границы между символами вида before и after. regionalRun — сколько региональных индикаторов подряд стоит
// до after (включая before).
bool joined(Kind before, Kind after, int regionalRun) noexcept {
    if (before == Kind::CR && after == Kind::LF) {
        return true;
    }
    const auto control = [](Kind kind) { return kind == Kind::Control || kind == Kind::CR || kind == Kind::LF; };
    if (control(before) || control(after)) {
        return false;
    }
    if (before == Kind::L && (after == Kind::L || after == Kind::V || after == Kind::LV || after == Kind::LVT)) {
        return true;
    }
    if ((before == Kind::LV || before == Kind::V) && (after == Kind::V || after == Kind::T)) {
        return true;
    }
    if ((before == Kind::LVT || before == Kind::T) && after == Kind::T) {
        return true;
    }
    if (after == Kind::Extend || after == Kind::Zwj) {
        return true;
    }
    if (before == Kind::Zwj && after == Kind::Picture) {
        return true;
    }
    if (before == Kind::Regional && after == Kind::Regional) {
        return regionalRun % 2 == 1; // флаг — пара: третий индикатор начинает новый
    }
    return false;
}

} // namespace

std::size_t nextGrapheme(std::string_view utf8, std::size_t offset) {
    if (offset >= utf8.size()) {
        return utf8.size();
    }
    std::size_t length = 0;
    Kind before = kindOf(decode(utf8, offset, length));
    int regionalRun = before == Kind::Regional ? 1 : 0;
    std::size_t position = offset + length;
    while (position < utf8.size()) {
        const Kind after = kindOf(decode(utf8, position, length));
        if (!joined(before, after, regionalRun)) {
            break;
        }
        regionalRun = after == Kind::Regional ? regionalRun + 1 : 0;
        before = after;
        position += length;
    }
    return position;
}

std::size_t previousGrapheme(std::string_view utf8, std::size_t offset) {
    std::size_t start = 0;
    std::size_t position = 0;
    while (position < offset && position < utf8.size()) {
        start = position;
        position = nextGrapheme(utf8, position);
    }
    return start;
}

std::vector<std::size_t> graphemeBoundaries(std::string_view utf8) {
    std::vector<std::size_t> boundaries{0};
    for (std::size_t position = 0; position < utf8.size();) {
        position = nextGrapheme(utf8, position);
        boundaries.push_back(position);
    }
    return boundaries;
}

int graphemeCount(std::string_view utf8) {
    int count = 0;
    for (std::size_t position = 0; position < utf8.size(); position = nextGrapheme(utf8, position)) {
        ++count;
    }
    return count;
}

} // namespace rccfrg::render
