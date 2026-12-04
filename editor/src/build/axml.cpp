#include <rccfrg/build/axml.hpp>

#include <rccfrg/core/message.hpp>

#include "string_pool.hpp"

#include <cstdio>
#include <cstring>
#include <string_view>

namespace rccfrg::build {

namespace {

using detail::set16;
using detail::set32;
using detail::StringPool;
using detail::u16;
using detail::u32;
using Pool = StringPool;

constexpr std::uint16_t kXmlChunk = 0x0003;
constexpr std::uint16_t kStartElement = 0x0102;
constexpr std::uint32_t kNoIndex = 0xFFFFFFFFu;
// Заголовок узла XML (ResXMLTree_node): заголовок блока (8 байт), номер строки и комментарий. Android не
// читает узел с заголовком короче (ResXMLParser::nextNode: validate_chunk с наименьшим заголовком
// sizeof(ResXMLTree_node)).
constexpr std::size_t kNodeHeaderSize = 16;
constexpr std::size_t kElementExtSize = 20; // ResXMLTree_attrExt: имя, атрибуты (начало, размер, число) и др.
constexpr std::uint8_t kTypeReference = 0x01;
constexpr std::uint8_t kTypeString = 0x03;
constexpr std::uint8_t kTypeIntDec = 0x10;
constexpr std::string_view kAndroidNs = "http://schemas.android.com/apk/res/android";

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

std::optional<Parsed> parse(std::span<const std::uint8_t> b, std::string& error) {
    if (b.size() < 8 || u16(b, 0) != kXmlChunk || u32(b, 4) != b.size()) {
        error = core::msg("axml.notAxml", "это не двоичный манифест Android (AXML)");
        return std::nullopt;
    }
    Parsed parsed;
    bool havePool = false;
    std::size_t at = u16(b, 2);
    while (at + 8 <= b.size()) {
        const std::uint16_t type = u16(b, at);
        const std::uint32_t size = u32(b, at + 4);
        if (size < 8 || at + size > b.size()) {
            error = core::msg("axml.badChunkSize", "манифест повреждён (размер блока)");
            return std::nullopt;
        }
        if (type == detail::kStringPoolChunk && !havePool) {
            std::optional<Pool> pool = detail::parseStringPool(b, at, false, error);
            if (!pool) {
                return std::nullopt;
            }
            parsed.pool = std::move(*pool);
            havePool = true;
        } else if (type == kStartElement) {
            if (!havePool) {
                error = core::msg("axml.elementBeforePool", "манифест повреждён (элемент до пула строк)");
                return std::nullopt;
            }
            // Поля элемента (ResXMLTree_attrExt, 20 байт) — сразу за заголовком, размер которого — из файла:
            // всё это внутри блока (а блок — внутри файла), иначе чтение уходило за конец файла. Заголовок —
            // не короче заголовка узла, как у Android: иначе поля элемента ложились на сам заголовок (тип,
            // размер, номер строки, комментарий).
            const std::size_t headerSize = u16(b, at + 2);
            const std::size_t ext = at + headerSize;
            if (headerSize < kNodeHeaderSize || ext + kElementExtSize > at + size) {
                error = core::msg("axml.badElement", "манифест повреждён (элемент)");
                return std::nullopt;
            }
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
                    error = core::msg("axml.badAttribute", "манифест повреждён (атрибут)");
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
        error = core::msg("axml.noPool", "в манифесте нет пула строк");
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
                    error = core::msg("axml.noPackage", "в манифесте нет атрибута package");
                    return std::nullopt;
                }
                setString(*a, addString(patch.package));
            }
            if (!patch.versionName.empty()) {
                const Attribute* a = findAttribute(element, kAndroidNs, "versionName");
                if (a == nullptr) {
                    error = core::msg("axml.noVersionName", "в манифесте нет android:versionName");
                    return std::nullopt;
                }
                setString(*a, addString(patch.versionName));
            }
            if (patch.versionCode > 0) {
                const Attribute* a = findAttribute(element, kAndroidNs, "versionCode");
                if (a == nullptr) {
                    error = core::msg("axml.noVersionCode", "в манифесте нет android:versionCode");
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
        error = core::msg("axml.noManifest", "в манифесте нет элемента <manifest>");
        return std::nullopt;
    }
    // Новый пул вместо прежнего; размер всего файла — в заголовке.
    const std::vector<std::uint8_t> pool = detail::writeStringPool(strings, parsed->pool.flags);
    std::vector<std::uint8_t> out(bytes.begin(), bytes.begin() + static_cast<std::ptrdiff_t>(parsed->pool.offset));
    out.insert(out.end(), pool.begin(), pool.end());
    out.insert(out.end(), bytes.begin() + static_cast<std::ptrdiff_t>(parsed->pool.offset + parsed->pool.size),
               bytes.end());
    set32(out, 4, static_cast<std::uint32_t>(out.size()));
    return out;
}

} // namespace rccfrg::build
