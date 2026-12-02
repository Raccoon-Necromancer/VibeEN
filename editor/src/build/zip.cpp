#include <rccfrg/build/zip.hpp>

#include <rccfrg/core/pak.hpp>

#include <limits>

namespace rccfrg::build {

namespace {

constexpr std::uint32_t kLocalHeader = 0x04034b50;
constexpr std::uint32_t kCentralHeader = 0x02014b50;
constexpr std::uint32_t kEndOfCentral = 0x06054b50;
constexpr std::uint16_t kAlignExtraId = 0xD935;

std::uint16_t u16(std::span<const std::uint8_t> b, std::size_t at) {
    return static_cast<std::uint16_t>(b[at] | (b[at + 1] << 8));
}

std::uint32_t u32(std::span<const std::uint8_t> b, std::size_t at) {
    return static_cast<std::uint32_t>(b[at]) | (static_cast<std::uint32_t>(b[at + 1]) << 8) |
           (static_cast<std::uint32_t>(b[at + 2]) << 16) | (static_cast<std::uint32_t>(b[at + 3]) << 24);
}

void put16(std::vector<std::uint8_t>& out, std::uint32_t v) {
    out.push_back(static_cast<std::uint8_t>(v & 0xFF));
    out.push_back(static_cast<std::uint8_t>((v >> 8) & 0xFF));
}

void put32(std::vector<std::uint8_t>& out, std::uint32_t v) {
    put16(out, v & 0xFFFF);
    put16(out, v >> 16);
}

// Конец центрального каталога: ищем подпись с конца (после неё — комментарий до 64 КБ).
std::optional<std::size_t> findEnd(std::span<const std::uint8_t> bytes) {
    if (bytes.size() < 22) {
        return std::nullopt;
    }
    const std::size_t lowest = bytes.size() > 22 + 65535 ? bytes.size() - 22 - 65535 : 0;
    for (std::size_t at = bytes.size() - 22 + 1; at-- > lowest;) {
        if (u32(bytes, at) == kEndOfCentral) {
            return at;
        }
    }
    return std::nullopt;
}

} // namespace

std::optional<std::vector<ZipEntry>> readZip(std::span<const std::uint8_t> bytes, std::string& error) {
    const std::optional<std::size_t> end = findEnd(bytes);
    if (!end) {
        error = "это не ZIP (нет конца центрального каталога)";
        return std::nullopt;
    }
    const std::uint16_t count = u16(bytes, *end + 10);
    const std::uint32_t directorySize = u32(bytes, *end + 12);
    const std::uint32_t directoryOffset = u32(bytes, *end + 16);
    if (count == 0xFFFF || directoryOffset == 0xFFFFFFFFu) {
        error = "ZIP64 не поддерживается";
        return std::nullopt;
    }
    if (static_cast<std::uint64_t>(directoryOffset) + directorySize > *end) {
        error = "центральный каталог за концом файла";
        return std::nullopt;
    }
    std::vector<ZipEntry> entries;
    std::size_t at = directoryOffset;
    for (std::uint16_t i = 0; i < count; ++i) {
        if (at + 46 > *end || u32(bytes, at) != kCentralHeader) {
            error = "повреждён центральный каталог";
            return std::nullopt;
        }
        ZipEntry entry;
        entry.versionMadeBy = u16(bytes, at + 4);
        const std::uint16_t flags = u16(bytes, at + 8);
        entry.method = u16(bytes, at + 10);
        entry.time = u16(bytes, at + 12);
        entry.date = u16(bytes, at + 14);
        entry.crc = u32(bytes, at + 16);
        entry.compressedSize = u32(bytes, at + 20);
        entry.size = u32(bytes, at + 24);
        const std::uint16_t nameLength = u16(bytes, at + 28);
        const std::uint16_t extraLength = u16(bytes, at + 30);
        const std::uint16_t commentLength = u16(bytes, at + 32);
        entry.externalAttributes = u32(bytes, at + 38);
        const std::uint32_t local = u32(bytes, at + 42);
        if (at + 46 + nameLength > *end) {
            error = "повреждён центральный каталог";
            return std::nullopt;
        }
        entry.name.assign(reinterpret_cast<const char*>(bytes.data() + at + 46), nameLength);
        if ((flags & 1u) != 0) {
            error = entry.name + ": зашифрованные файлы не поддерживаются";
            return std::nullopt;
        }
        if (entry.compressedSize == 0xFFFFFFFFu || entry.size == 0xFFFFFFFFu || local == 0xFFFFFFFFu) {
            error = "ZIP64 не поддерживается";
            return std::nullopt;
        }
        if (static_cast<std::uint64_t>(local) + 30 > directoryOffset || u32(bytes, local) != kLocalHeader) {
            error = entry.name + ": нет локального заголовка";
            return std::nullopt;
        }
        const std::size_t dataStart = local + 30u + u16(bytes, local + 26) + u16(bytes, local + 28);
        if (dataStart + entry.compressedSize > directoryOffset) {
            error = entry.name + ": данные за концом файла";
            return std::nullopt;
        }
        entry.data.assign(bytes.begin() + static_cast<std::ptrdiff_t>(dataStart),
                          bytes.begin() + static_cast<std::ptrdiff_t>(dataStart + entry.compressedSize));
        entries.push_back(std::move(entry));
        at += 46u + nameLength + extraLength + commentLength;
    }
    return entries;
}

ZipEntry storedEntry(std::string name, std::vector<std::uint8_t> data) {
    ZipEntry entry;
    entry.name = std::move(name);
    entry.method = 0;
    entry.crc = core::crc32(data);
    entry.size = data.size();
    entry.compressedSize = data.size();
    entry.time = 0;
    entry.date = (1 << 5) | 1; // 1980-01-01: одинаковые байты при одинаковых данных
    entry.data = std::move(data);
    return entry;
}

std::uint32_t zipAlignment(std::string_view name) noexcept {
    return name.ends_with(".so") ? 16384u : 4u;
}

std::vector<std::uint8_t> writeZip(const std::vector<ZipEntry>& entries) {
    // Пределы ZIP без zip64: число записей — 16 бит, размеры и смещения — 32 бита (с запасом на заголовки).
    constexpr std::uint64_t kLimit = 0xFFFFFFFFu;
    std::uint64_t total = 22;
    for (const ZipEntry& entry : entries) {
        if (entry.size > kLimit || entry.compressedSize > kLimit || entry.name.size() > 0xFFFFu) {
            return {};
        }
        total += 30 + 46 + 2 * entry.name.size() + entry.data.size() + 16384 + 6;
    }
    if (entries.size() > 0xFFFFu || total > kLimit) {
        return {};
    }
    std::vector<std::uint8_t> out;
    std::vector<std::uint32_t> offsets;
    for (const ZipEntry& entry : entries) {
        offsets.push_back(static_cast<std::uint32_t>(out.size()));
        std::vector<std::uint8_t> extra;
        if (entry.method == 0) {
            const std::uint32_t alignment = zipAlignment(entry.name);
            const std::size_t dataStart = out.size() + 30 + entry.name.size() + 6; // 6 — заголовок поля 0xD935
            const std::size_t padding = (alignment - dataStart % alignment) % alignment;
            put16(extra, kAlignExtraId);
            put16(extra, static_cast<std::uint32_t>(2 + padding));
            put16(extra, alignment);
            extra.insert(extra.end(), padding, 0);
        }
        put32(out, kLocalHeader);
        put16(out, entry.method == 0 ? 10 : 20); // версия для распаковки
        put16(out, 0x0800); // флаги: имя в UTF-8
        put16(out, entry.method);
        put16(out, entry.time);
        put16(out, entry.date);
        put32(out, entry.crc);
        put32(out, static_cast<std::uint32_t>(entry.compressedSize));
        put32(out, static_cast<std::uint32_t>(entry.size));
        put16(out, static_cast<std::uint32_t>(entry.name.size()));
        put16(out, static_cast<std::uint32_t>(extra.size()));
        out.insert(out.end(), entry.name.begin(), entry.name.end());
        out.insert(out.end(), extra.begin(), extra.end());
        out.insert(out.end(), entry.data.begin(), entry.data.end());
    }
    const auto directoryOffset = static_cast<std::uint32_t>(out.size());
    for (std::size_t i = 0; i < entries.size(); ++i) {
        const ZipEntry& entry = entries[i];
        put32(out, kCentralHeader);
        put16(out, entry.versionMadeBy);
        put16(out, entry.method == 0 ? 10 : 20);
        put16(out, 0x0800);
        put16(out, entry.method);
        put16(out, entry.time);
        put16(out, entry.date);
        put32(out, entry.crc);
        put32(out, static_cast<std::uint32_t>(entry.compressedSize));
        put32(out, static_cast<std::uint32_t>(entry.size));
        put16(out, static_cast<std::uint32_t>(entry.name.size()));
        put16(out, 0); // extra
        put16(out, 0); // комментарий
        put16(out, 0); // диск
        put16(out, 0); // внутренние атрибуты
        put32(out, entry.externalAttributes);
        put32(out, offsets[i]);
        out.insert(out.end(), entry.name.begin(), entry.name.end());
    }
    const auto directorySize = static_cast<std::uint32_t>(out.size() - directoryOffset);
    put32(out, kEndOfCentral);
    put16(out, 0);
    put16(out, 0);
    put16(out, static_cast<std::uint32_t>(entries.size()));
    put16(out, static_cast<std::uint32_t>(entries.size()));
    put32(out, directorySize);
    put32(out, directoryOffset);
    put16(out, 0);
    return out;
}

bool zipAligned(std::span<const std::uint8_t> bytes, std::string& error) {
    const std::optional<std::size_t> end = findEnd(bytes);
    if (!end) {
        error = "это не ZIP";
        return false;
    }
    const std::uint16_t count = u16(bytes, *end + 10);
    std::size_t at = u32(bytes, *end + 16);
    for (std::uint16_t i = 0; i < count; ++i) {
        // Смещения и длины — из файла: заголовки и имя — до конца каталога, как в readZip.
        if (at + 46 > *end || u32(bytes, at) != kCentralHeader || at + 46 + u16(bytes, at + 28) > *end) {
            error = "повреждён центральный каталог";
            return false;
        }
        const std::uint16_t method = u16(bytes, at + 10);
        const std::uint16_t nameLength = u16(bytes, at + 28);
        const std::uint16_t extraLength = u16(bytes, at + 30);
        const std::uint16_t commentLength = u16(bytes, at + 32);
        const std::uint32_t local = u32(bytes, at + 42);
        const std::string name(reinterpret_cast<const char*>(bytes.data() + at + 46), nameLength);
        if (method == 0) {
            if (static_cast<std::uint64_t>(local) + 30 > *end || u32(bytes, local) != kLocalHeader) {
                error = name + ": нет локального заголовка";
                return false;
            }
            const std::size_t dataStart = local + 30u + u16(bytes, local + 26) + u16(bytes, local + 28);
            if (dataStart % zipAlignment(name) != 0) {
                error = name + ": данные не выровнены по " + std::to_string(zipAlignment(name)) + " байт";
                return false;
            }
        }
        at += 46u + nameLength + extraLength + commentLength;
    }
    return true;
}

} // namespace rccfrg::build
