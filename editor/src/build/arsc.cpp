#include <rccfrg/build/arsc.hpp>

#include <rccfrg/core/message.hpp>

#include "string_pool.hpp"

#include <string_view>

namespace rccfrg::build {

namespace {

using detail::u16;
using detail::u32;

constexpr std::uint16_t kTableChunk = 0x0002;
constexpr std::uint16_t kPackageChunk = 0x0200;
constexpr std::uint16_t kTypeChunk = 0x0201;
constexpr std::size_t kTypeHeaderMin = 20; // заголовок блока типа до конфигурации (ResTable_config)
constexpr std::uint8_t kFlagSparse = 0x01;
constexpr std::uint8_t kFlagOffset16 = 0x02;
constexpr std::uint16_t kEntryComplex = 0x0001;
constexpr std::uint16_t kEntryCompact = 0x0008;
constexpr std::uint8_t kTypeString = 0x03;

std::string densityName(std::uint16_t density) {
    switch (density) {
    case 160:
        return "mdpi";
    case 240:
        return "hdpi";
    case 320:
        return "xhdpi";
    case 480:
        return "xxhdpi";
    case 640:
        return "xxxhdpi";
    default:
        return {};
    }
}

std::string iconKind(std::string_view key) {
    if (key == "ic_launcher") {
        return "legacy";
    }
    if (key == "ic_launcher_round") {
        return "round";
    }
    if (key == "ic_launcher_foreground") {
        return "foreground";
    }
    return {};
}

} // namespace

std::optional<std::vector<LauncherIconFile>> launcherIconFiles(std::span<const std::uint8_t> arsc, std::string& error) {
    const std::span<const std::uint8_t> b = arsc;
    if (b.size() < 12 || u16(b, 0) != kTableChunk || u32(b, 4) > b.size()) {
        error = core::msg("arsc.notArsc", "это не таблица ресурсов Android (resources.arsc)");
        return std::nullopt;
    }
    std::optional<detail::StringPool> values;
    std::vector<LauncherIconFile> result;
    std::size_t at = u16(b, 2);
    const std::size_t end = u32(b, 4);
    while (at + 8 <= end) {
        const std::uint16_t type = u16(b, at);
        const std::size_t size = u32(b, at + 4);
        if (size < 8 || at + size > end) {
            error = core::msg("arsc.badChunkSize", "таблица ресурсов повреждена (размер блока)");
            return std::nullopt;
        }
        if (type == detail::kStringPoolChunk && !values) {
            values = detail::parseStringPool(b, at, true, error);
            if (!values) {
                return std::nullopt;
            }
        } else if (type == kPackageChunk) {
            // Заголовок пакета — внутри блока: в нём смещения пулов типов и ключей (поля на 268 и 276).
            const std::size_t header = u16(b, at + 2);
            if (header < 284 || header > size || !values) {
                error = core::msg("arsc.badPackage", "таблица ресурсов повреждена (пакет)");
                return std::nullopt;
            }
            const std::optional<detail::StringPool> types =
                detail::parseStringPool(b, at + u32(b, at + 268), true, error);
            const std::optional<detail::StringPool> keys =
                detail::parseStringPool(b, at + u32(b, at + 276), true, error);
            if (!types || !keys) {
                return std::nullopt;
            }
            std::size_t chunk = at + header;
            while (chunk + 8 <= at + size) {
                const std::uint16_t chunkType = u16(b, chunk);
                const std::size_t chunkSize = u32(b, chunk + 4);
                if (chunkSize < 8 || chunk + chunkSize > at + size) {
                    error = core::msg("arsc.badPackageChunk", "таблица ресурсов повреждена (блок пакета)");
                    return std::nullopt;
                }
                if (chunkType == kTypeChunk) {
                    // Размер заголовка, число записей и начало записей — из файла: таблица смещений записей
                    // (сразу за заголовком) и начало записей — внутри блока, иначе цикл ниже читал за его концом.
                    const std::size_t headerSize = u16(b, chunk + 2);
                    if (headerSize < kTypeHeaderMin || headerSize > chunkSize) {
                        error = core::msg("arsc.badTypeChunk", "таблица ресурсов повреждена (блок типа)");
                        return std::nullopt;
                    }
                    const std::uint8_t id = b[chunk + 8];
                    const std::uint8_t flags = b[chunk + 9];
                    const std::uint32_t count = u32(b, chunk + 12);
                    const std::size_t entriesStart = u32(b, chunk + 16);
                    const std::uint64_t offsetSize = (flags & kFlagSparse) == 0 && (flags & kFlagOffset16) != 0 ? 2 : 4;
                    if (entriesStart > chunkSize || headerSize + offsetSize * count > chunkSize) {
                        error = core::msg("arsc.badTypeChunk", "таблица ресурсов повреждена (блок типа)");
                        return std::nullopt;
                    }
                    const std::size_t entries = chunk + entriesStart;
                    // Плотность — поле конфигурации (ResTable_config с chunk + 20) на её смещении 14; в более
                    // короткой конфигурации поля нет — у блока нет плотности.
                    const std::string density = headerSize >= kTypeHeaderMin + 16
                                                    ? densityName(u16(b, chunk + kTypeHeaderMin + 14))
                                                    : std::string();
                    const bool mipmap = id >= 1 && id <= types->strings.size() && types->strings[id - 1u] == "mipmap";
                    if (mipmap && !density.empty()) {
                        for (std::uint32_t i = 0; i < count; ++i) {
                            std::size_t offset = 0;
                            if ((flags & kFlagSparse) != 0) {
                                offset =
                                    static_cast<std::size_t>(u16(b, chunk + headerSize + std::size_t{4} * i + 2)) * 4u;
                            } else if ((flags & kFlagOffset16) != 0) {
                                const std::uint16_t raw = u16(b, chunk + headerSize + std::size_t{2} * i);
                                if (raw == 0xFFFF) {
                                    continue;
                                }
                                offset = static_cast<std::size_t>(raw) * 4u;
                            } else {
                                const std::uint32_t raw = u32(b, chunk + headerSize + std::size_t{4} * i);
                                if (raw == 0xFFFFFFFFu) {
                                    continue;
                                }
                                offset = raw;
                            }
                            const std::size_t entry = entries + offset;
                            if (entry + 8 > chunk + chunkSize) {
                                error = core::msg("arsc.badEntry", "таблица ресурсов повреждена (запись)");
                                return std::nullopt;
                            }
                            const std::uint16_t entryFlags = u16(b, entry + 2);
                            std::uint32_t key = 0;
                            std::uint8_t dataType = 0;
                            std::uint32_t data = 0;
                            if ((entryFlags & kEntryCompact) != 0) {
                                key = u16(b, entry);
                                dataType = static_cast<std::uint8_t>(entryFlags >> 8);
                                data = u32(b, entry + 4);
                            } else if ((entryFlags & kEntryComplex) == 0) {
                                const std::size_t value = entry + u16(b, entry);
                                if (value + 8 > chunk + chunkSize) {
                                    error = core::msg("arsc.badValue", "таблица ресурсов повреждена (значение)");
                                    return std::nullopt;
                                }
                                key = u32(b, entry + 4);
                                dataType = b[value + 3];
                                data = u32(b, value + 4);
                            } else {
                                continue;
                            }
                            if (key >= keys->strings.size() || dataType != kTypeString ||
                                data >= values->strings.size()) {
                                continue;
                            }
                            const std::string kind = iconKind(keys->strings[key]);
                            const std::string& path = values->strings[data];
                            if (!kind.empty() && path.ends_with(".png")) {
                                result.push_back({path, density, kind});
                            }
                        }
                    }
                }
                chunk += chunkSize;
            }
        }
        at += size;
    }
    return result;
}

} // namespace rccfrg::build
