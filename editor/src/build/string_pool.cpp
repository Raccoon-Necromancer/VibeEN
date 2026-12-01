#include "string_pool.hpp"

namespace rccfrg::build::detail {

namespace {

void put16(std::vector<std::uint8_t>& out, std::uint32_t v) {
    out.push_back(static_cast<std::uint8_t>(v & 0xFF));
    out.push_back(static_cast<std::uint8_t>((v >> 8) & 0xFF));
}

void put32(std::vector<std::uint8_t>& out, std::uint32_t v) {
    put16(out, v & 0xFFFF);
    put16(out, v >> 16);
}

} // namespace

std::u16string toUtf16(std::string_view text) {
    std::u16string out;
    for (std::size_t i = 0; i < text.size();) {
        const auto c = static_cast<unsigned char>(text[i]);
        char32_t cp = 0;
        std::size_t n = 1;
        if (c < 0x80) {
            cp = c;
        } else if ((c >> 5) == 0x6 && i + 1 < text.size()) {
            cp = ((c & 0x1Fu) << 6) | (static_cast<unsigned char>(text[i + 1]) & 0x3Fu);
            n = 2;
        } else if ((c >> 4) == 0xE && i + 2 < text.size()) {
            cp = ((c & 0x0Fu) << 12) | ((static_cast<unsigned char>(text[i + 1]) & 0x3Fu) << 6) |
                 (static_cast<unsigned char>(text[i + 2]) & 0x3Fu);
            n = 3;
        } else if ((c >> 3) == 0x1E && i + 3 < text.size()) {
            cp = ((c & 0x07u) << 18) | ((static_cast<unsigned char>(text[i + 1]) & 0x3Fu) << 12) |
                 ((static_cast<unsigned char>(text[i + 2]) & 0x3Fu) << 6) |
                 (static_cast<unsigned char>(text[i + 3]) & 0x3Fu);
            n = 4;
        } else {
            cp = 0xFFFD;
        }
        i += n;
        if (cp >= 0x10000) {
            cp -= 0x10000;
            out.push_back(static_cast<char16_t>(0xD800 + (cp >> 10)));
            out.push_back(static_cast<char16_t>(0xDC00 + (cp & 0x3FF)));
        } else {
            out.push_back(static_cast<char16_t>(cp));
        }
    }
    return out;
}

std::string toUtf8(std::u16string_view text) {
    std::string out;
    for (std::size_t i = 0; i < text.size(); ++i) {
        char32_t cp = text[i];
        if (cp >= 0xD800 && cp < 0xDC00 && i + 1 < text.size()) {
            cp = 0x10000 + ((cp - 0xD800) << 10) + (text[i + 1] - 0xDC00u);
            ++i;
        }
        if (cp < 0x80) {
            out.push_back(static_cast<char>(cp));
        } else if (cp < 0x800) {
            out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else if (cp < 0x10000) {
            out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else {
            out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
    }
    return out;
}

std::optional<StringPool> parseStringPool(std::span<const std::uint8_t> b, std::size_t at, bool allowStyles,
                                          std::string& error) {
    StringPool pool;
    pool.offset = at;
    // Заголовок пула (28 байт) — до чтения его полей (чужой шаблон APK мог быть обрезан).
    if (at > b.size() || b.size() - at < 28) {
        error = "манифест повреждён (пул строк)";
        return std::nullopt;
    }
    pool.size = u32(b, at + 4);
    const std::uint32_t count = u32(b, at + 8);
    const std::uint32_t styles = u32(b, at + 12);
    pool.flags = u32(b, at + 16);
    const std::uint32_t stringsStart = u32(b, at + 20);
    const std::uint16_t headerSize = u16(b, at + 2);
    if (styles != 0 && !allowStyles) {
        error = "манифест со стилями строк не поддерживается";
        return std::nullopt;
    }
    if (at + pool.size > b.size() || headerSize + 4ull * count > pool.size || stringsStart > pool.size) {
        error = "манифест повреждён (пул строк)";
        return std::nullopt;
    }
    const bool utf8 = (pool.flags & kUtf8Flag) != 0;
    const std::size_t end = at + pool.size;
    for (std::uint32_t i = 0; i < count; ++i) {
        std::size_t p = at + stringsStart + u32(b, at + headerSize + std::size_t{4} * i);
        // Длина строки — 2–4 байта: все они внутри пула (смещение на последний байт пула читало за концом).
        if (p + 4 > end) {
            error = "манифест повреждён (строка за концом пула)";
            return std::nullopt;
        }
        if (utf8) {
            std::size_t length = b[p];
            p += (length & 0x80) != 0 ? 2 : 1; // длина в UTF-16 — пропускаем
            length = b[p];
            if ((length & 0x80) != 0) {
                length = ((length & 0x7F) << 8) | b[p + 1];
                p += 2;
            } else {
                p += 1;
            }
            if (p + length > at + pool.size) {
                error = "манифест повреждён (строка)";
                return std::nullopt;
            }
            pool.strings.emplace_back(reinterpret_cast<const char*>(b.data() + p), length);
        } else {
            std::size_t length = u16(b, p);
            p += 2;
            if ((length & 0x8000) != 0) {
                length = ((length & 0x7FFF) << 16) | u16(b, p);
                p += 2;
            }
            if (p + 2 * length > at + pool.size) {
                error = "манифест повреждён (строка)";
                return std::nullopt;
            }
            std::u16string text;
            for (std::size_t k = 0; k < length; ++k) {
                text.push_back(static_cast<char16_t>(u16(b, p + 2 * k)));
            }
            pool.strings.push_back(toUtf8(text));
        }
    }
    return pool;
}

std::vector<std::uint8_t> writeStringPool(const std::vector<std::string>& strings, std::uint32_t flags) {
    const bool utf8 = (flags & kUtf8Flag) != 0;
    std::vector<std::uint8_t> data;
    std::vector<std::uint32_t> offsets;
    for (const std::string& text : strings) {
        offsets.push_back(static_cast<std::uint32_t>(data.size()));
        const std::u16string wide = toUtf16(text);
        if (utf8) {
            const auto putLength = [&](std::size_t length) {
                if (length >= 0x80) {
                    data.push_back(static_cast<std::uint8_t>(0x80 | (length >> 8)));
                }
                data.push_back(static_cast<std::uint8_t>(length & 0xFF));
            };
            putLength(wide.size());
            putLength(text.size());
            data.insert(data.end(), text.begin(), text.end());
            data.push_back(0);
        } else {
            if (wide.size() >= 0x8000) {
                put16(data, 0x8000 | static_cast<std::uint32_t>(wide.size() >> 16));
            }
            put16(data, static_cast<std::uint32_t>(wide.size() & 0xFFFF));
            for (const char16_t c : wide) {
                put16(data, c);
            }
            put16(data, 0);
        }
    }
    while (data.size() % 4 != 0) {
        data.push_back(0);
    }
    const std::uint32_t headerSize = 28;
    const auto stringsStart = static_cast<std::uint32_t>(headerSize + 4 * strings.size());
    std::vector<std::uint8_t> out;
    put16(out, kStringPoolChunk);
    put16(out, headerSize);
    put32(out, static_cast<std::uint32_t>(stringsStart + data.size()));
    put32(out, static_cast<std::uint32_t>(strings.size()));
    put32(out, 0); // стилей нет
    put32(out, flags & ~kSortedFlag);
    put32(out, stringsStart);
    put32(out, 0);
    for (const std::uint32_t offset : offsets) {
        put32(out, offset);
    }
    out.insert(out.end(), data.begin(), data.end());
    return out;
}

} // namespace rccfrg::build::detail
