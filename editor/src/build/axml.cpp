#include <rccfrg/build/axml.hpp>

#include <cstdio>
#include <cstring>
#include <string_view>

namespace rccfrg::build {

namespace {

constexpr std::uint16_t kXmlChunk = 0x0003;
constexpr std::uint16_t kStringPool = 0x0001;
constexpr std::uint16_t kStartElement = 0x0102;
constexpr std::uint32_t kUtf8Flag = 0x100;
constexpr std::uint32_t kSortedFlag = 0x1;
constexpr std::uint32_t kNoIndex = 0xFFFFFFFFu;
constexpr std::uint8_t kTypeReference = 0x01;
constexpr std::uint8_t kTypeString = 0x03;
constexpr std::uint8_t kTypeIntDec = 0x10;
constexpr std::string_view kAndroidNs = "http://schemas.android.com/apk/res/android";

std::uint16_t u16(std::span<const std::uint8_t> b, std::size_t at) {
    return static_cast<std::uint16_t>(b[at] | (b[at + 1] << 8));
}

std::uint32_t u32(std::span<const std::uint8_t> b, std::size_t at) {
    return static_cast<std::uint32_t>(b[at]) | (static_cast<std::uint32_t>(b[at + 1]) << 8) |
           (static_cast<std::uint32_t>(b[at + 2]) << 16) | (static_cast<std::uint32_t>(b[at + 3]) << 24);
}

void set16(std::vector<std::uint8_t>& b, std::size_t at, std::uint32_t v) {
    b[at] = static_cast<std::uint8_t>(v & 0xFF);
    b[at + 1] = static_cast<std::uint8_t>((v >> 8) & 0xFF);
}

void set32(std::vector<std::uint8_t>& b, std::size_t at, std::uint32_t v) {
    set16(b, at, v & 0xFFFF);
    set16(b, at + 2, v >> 16);
}

void put16(std::vector<std::uint8_t>& out, std::uint32_t v) {
    out.push_back(static_cast<std::uint8_t>(v & 0xFF));
    out.push_back(static_cast<std::uint8_t>((v >> 8) & 0xFF));
}

void put32(std::vector<std::uint8_t>& out, std::uint32_t v) {
    put16(out, v & 0xFFFF);
    put16(out, v >> 16);
}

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
                 ((static_cast<unsigned char>(text[i + 2]) & 0x3Fu) << 6) | (static_cast<unsigned char>(text[i + 3]) & 0x3Fu);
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

struct Pool {
    std::size_t offset = 0; // начало блока в файле
    std::size_t size = 0;
    std::uint32_t flags = 0;
    std::vector<std::string> strings; // UTF-8
};

struct Attribute {
    std::size_t offset = 0; // начало атрибута в файле
    std::string ns;
    std::string name;
};

struct Element {
    std::string name;
    std::vector<Attribute> attributes;
};

struct Parsed {
    Pool pool;
    std::vector<Element> elements;
};

std::optional<Pool> parsePool(std::span<const std::uint8_t> b, std::size_t at, std::string& error) {
    Pool pool;
    pool.offset = at;
    pool.size = u32(b, at + 4);
    const std::uint32_t count = u32(b, at + 8);
    const std::uint32_t styles = u32(b, at + 12);
    pool.flags = u32(b, at + 16);
    const std::uint32_t stringsStart = u32(b, at + 20);
    const std::uint16_t headerSize = u16(b, at + 2);
    if (styles != 0) {
        error = "манифест со стилями строк не поддерживается";
        return std::nullopt;
    }
    if (at + pool.size > b.size() || headerSize + 4ull * count > pool.size || stringsStart > pool.size) {
        error = "манифест повреждён (пул строк)";
        return std::nullopt;
    }
    const bool utf8 = (pool.flags & kUtf8Flag) != 0;
    for (std::uint32_t i = 0; i < count; ++i) {
        std::size_t p = at + stringsStart + u32(b, at + headerSize + 4u * i);
        if (p >= at + pool.size) {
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

std::optional<Parsed> parse(std::span<const std::uint8_t> b, std::string& error) {
    if (b.size() < 8 || u16(b, 0) != kXmlChunk || u32(b, 4) != b.size()) {
        error = "это не двоичный манифест Android (AXML)";
        return std::nullopt;
    }
    Parsed parsed;
    bool havePool = false;
    std::size_t at = u16(b, 2);
    while (at + 8 <= b.size()) {
        const std::uint16_t type = u16(b, at);
        const std::uint32_t size = u32(b, at + 4);
        if (size < 8 || at + size > b.size()) {
            error = "манифест повреждён (размер блока)";
            return std::nullopt;
        }
        if (type == kStringPool && !havePool) {
            std::optional<Pool> pool = parsePool(b, at, error);
            if (!pool) {
                return std::nullopt;
            }
            parsed.pool = std::move(*pool);
            havePool = true;
        } else if (type == kStartElement) {
            if (!havePool) {
                error = "манифест повреждён (элемент до пула строк)";
                return std::nullopt;
            }
            const std::size_t ext = at + u16(b, at + 2);
            const auto string = [&](std::uint32_t index) -> std::string {
                return index < parsed.pool.strings.size() ? parsed.pool.strings[index] : std::string();
            };
            Element element;
            element.name = string(u32(b, ext + 4));
            const std::uint16_t start = u16(b, ext + 8);
            const std::uint16_t attrSize = u16(b, ext + 10);
            const std::uint16_t attrCount = u16(b, ext + 12);
            for (std::uint16_t i = 0; i < attrCount; ++i) {
                Attribute attribute;
                attribute.offset = ext + start + static_cast<std::size_t>(i) * attrSize;
                if (attribute.offset + 20 > at + size) {
                    error = "манифест повреждён (атрибут)";
                    return std::nullopt;
                }
                const std::uint32_t ns = u32(b, attribute.offset);
                attribute.ns = ns == kNoIndex ? std::string() : string(ns);
                attribute.name = string(u32(b, attribute.offset + 4));
                element.attributes.push_back(std::move(attribute));
            }
            parsed.elements.push_back(std::move(element));
        }
        at += size;
    }
    if (!havePool) {
        error = "в манифесте нет пула строк";
        return std::nullopt;
    }
    return parsed;
}

const Attribute* findAttribute(const Element& element, std::string_view ns, std::string_view name) {
    for (const Attribute& attribute : element.attributes) {
        if (attribute.ns == ns && attribute.name == name) {
            return &attribute;
        }
    }
    return nullptr;
}

std::string attributeText(std::span<const std::uint8_t> b, const Attribute& attribute, const Pool& pool) {
    const std::uint8_t type = b[attribute.offset + 15];
    const std::uint32_t data = u32(b, attribute.offset + 16);
    if (type == kTypeString) {
        return data < pool.strings.size() ? pool.strings[data] : std::string();
    }
    if (type == kTypeReference) {
        char text[16];
        std::snprintf(text, sizeof(text), "@0x%08x", data);
        return text;
    }
    return std::to_string(data);
}

// Пул строк заново (те же строки и новые в конце), в той же кодировке.
std::vector<std::uint8_t> writePool(const std::vector<std::string>& strings, std::uint32_t flags) {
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
    put16(out, kStringPool);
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

} // namespace

std::optional<ManifestInfo> readManifest(std::span<const std::uint8_t> axml, std::string& error) {
    const std::optional<Parsed> parsed = parse(axml, error);
    if (!parsed) {
        return std::nullopt;
    }
    ManifestInfo info;
    for (const Element& element : parsed->elements) {
        if (element.name == "manifest") {
            if (const Attribute* a = findAttribute(element, "", "package")) {
                info.package = attributeText(axml, *a, parsed->pool);
            }
            if (const Attribute* a = findAttribute(element, kAndroidNs, "versionName")) {
                info.versionName = attributeText(axml, *a, parsed->pool);
            }
            if (const Attribute* a = findAttribute(element, kAndroidNs, "versionCode")) {
                info.versionCode = static_cast<int>(u32(axml, a->offset + 16));
            }
        }
        if (const Attribute* a = findAttribute(element, kAndroidNs, "label")) {
            info.labels.push_back(attributeText(axml, *a, parsed->pool));
        }
    }
    return info;
}

std::optional<std::vector<std::uint8_t>> patchManifest(std::span<const std::uint8_t> axml, const ManifestPatch& patch,
                                                       std::string& error) {
    const std::optional<Parsed> parsed = parse(axml, error);
    if (!parsed) {
        return std::nullopt;
    }
    std::vector<std::uint8_t> bytes(axml.begin(), axml.end());
    std::vector<std::string> strings = parsed->pool.strings;
    const auto addString = [&](const std::string& text) {
        strings.push_back(text);
        return static_cast<std::uint32_t>(strings.size() - 1);
    };
    const auto setString = [&](const Attribute& attribute, std::uint32_t index) {
        set32(bytes, attribute.offset + 8, index); // rawValue
        set16(bytes, attribute.offset + 12, 8);
        bytes[attribute.offset + 14] = 0;
        bytes[attribute.offset + 15] = kTypeString;
        set32(bytes, attribute.offset + 16, index);
    };
    bool manifestFound = false;
    std::optional<std::uint32_t> labelIndex;
    for (const Element& element : parsed->elements) {
        if (element.name == "manifest") {
            manifestFound = true;
            if (!patch.package.empty()) {
                const Attribute* a = findAttribute(element, "", "package");
                if (a == nullptr) {
                    error = "в манифесте нет атрибута package";
                    return std::nullopt;
                }
                setString(*a, addString(patch.package));
            }
            if (!patch.versionName.empty()) {
                const Attribute* a = findAttribute(element, kAndroidNs, "versionName");
                if (a == nullptr) {
                    error = "в манифесте нет android:versionName";
                    return std::nullopt;
                }
                setString(*a, addString(patch.versionName));
            }
            if (patch.versionCode > 0) {
                const Attribute* a = findAttribute(element, kAndroidNs, "versionCode");
                if (a == nullptr) {
                    error = "в манифесте нет android:versionCode";
                    return std::nullopt;
                }
                set32(bytes, a->offset + 8, kNoIndex);
                set16(bytes, a->offset + 12, 8);
                bytes[a->offset + 14] = 0;
                bytes[a->offset + 15] = kTypeIntDec;
                set32(bytes, a->offset + 16, static_cast<std::uint32_t>(patch.versionCode));
            }
        }
        if (!patch.label.empty() &&
            (element.name == "application" || element.name == "activity" || element.name == "activity-alias")) {
            if (const Attribute* a = findAttribute(element, kAndroidNs, "label")) {
                if (!labelIndex) {
                    labelIndex = addString(patch.label);
                }
                setString(*a, *labelIndex);
            }
        }
    }
    if (!manifestFound) {
        error = "в манифесте нет элемента <manifest>";
        return std::nullopt;
    }
    // Новый пул вместо прежнего; размер всего файла — в заголовке.
    const std::vector<std::uint8_t> pool = writePool(strings, parsed->pool.flags);
    std::vector<std::uint8_t> out(bytes.begin(), bytes.begin() + static_cast<std::ptrdiff_t>(parsed->pool.offset));
    out.insert(out.end(), pool.begin(), pool.end());
    out.insert(out.end(), bytes.begin() + static_cast<std::ptrdiff_t>(parsed->pool.offset + parsed->pool.size), bytes.end());
    set32(out, 4, static_cast<std::uint32_t>(out.size()));
    return out;
}

} // namespace rccfrg::build
