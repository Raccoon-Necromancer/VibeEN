#pragma once

// Пул строк форматов ресурсов Android (ResStringPool): он есть и в двоичном манифесте (AXML), и в
// таблице ресурсов resources.arsc. Внутренняя часть сборщика (axml.cpp, arsc.cpp).

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace rccfrg::build::detail {

inline constexpr std::uint16_t kStringPoolChunk = 0x0001;
inline constexpr std::uint32_t kUtf8Flag = 0x100;
inline constexpr std::uint32_t kSortedFlag = 0x1;

[[nodiscard]] inline std::uint16_t u16(std::span<const std::uint8_t> b, std::size_t at) {
    return static_cast<std::uint16_t>(b[at] | (b[at + 1] << 8));
}

[[nodiscard]] inline std::uint32_t u32(std::span<const std::uint8_t> b, std::size_t at) {
    return static_cast<std::uint32_t>(b[at]) | (static_cast<std::uint32_t>(b[at + 1]) << 8) |
           (static_cast<std::uint32_t>(b[at + 2]) << 16) | (static_cast<std::uint32_t>(b[at + 3]) << 24);
}

struct StringPool {
    std::size_t offset = 0; // начало блока в файле
    std::size_t size = 0;
    std::uint32_t flags = 0;
    std::vector<std::string> strings; // UTF-8
};

// Разобрать блок пула строк в at. allowStyles — стили строк (разметка в строковых ресурсах) пропускаются;
// иначе пул со стилями — ошибка (переписать его нельзя).
[[nodiscard]] std::optional<StringPool> parseStringPool(std::span<const std::uint8_t> bytes, std::size_t at,
                                                        bool allowStyles, std::string& error);

// Блок пула строк заново (без стилей, без флага «отсортирован»), в кодировке по flags.
[[nodiscard]] std::vector<std::uint8_t> writeStringPool(const std::vector<std::string>& strings, std::uint32_t flags);

[[nodiscard]] std::u16string toUtf16(std::string_view text);
[[nodiscard]] std::string toUtf8(std::u16string_view text);

} // namespace rccfrg::build::detail
