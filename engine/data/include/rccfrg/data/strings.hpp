#pragma once

#include <rccfrg/data/load_result.hpp>

#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>

namespace rccfrg::data {

// Таблица строк одного языка (data/strings/<язык>.json):
//
//   { "format": "rccfrg.strings", "version": 1, "language": "ru",
//     "strings": { "game.title": "Луговая история", "map.meadow": "Луг" } }
//
// В остальных данных вместо готового текста можно писать ключ с префиксом "str:".
class StringTable {
public:
    StringTable() = default;

    [[nodiscard]] const std::string& language() const noexcept { return m_language; }
    [[nodiscard]] std::size_t size() const noexcept { return m_strings.size(); }

    // "str:ключ" → текст из таблицы; если ключа нет — сама строка "str:ключ", чтобы пропуск
    // был заметен в игре. Строка без префикса возвращается как есть.
    [[nodiscard]] std::string text(std::string_view keyOrText) const;

    // Есть ли строка "str:ключ" (или просто "ключ") в таблице.
    [[nodiscard]] bool has(std::string_view key) const;

    void set(std::string key, std::string value);

private:
    friend LoadResult<StringTable> parseStrings(std::span<const std::uint8_t>, std::string_view);

    // Поиск по string_view без копии ключа (M12d: тексты окон — каждый кадр).
    struct KeyHash {
        using is_transparent = void;
        std::size_t operator()(std::string_view key) const noexcept { return std::hash<std::string_view>{}(key); }
    };

    std::string m_language;
    std::unordered_map<std::string, std::string, KeyHash, std::equal_to<>> m_strings;
};

inline constexpr std::string_view kStringKeyPrefix = "str:";

[[nodiscard]] LoadResult<StringTable> parseStrings(std::span<const std::uint8_t> bytes, std::string_view sourceName);

} // namespace rccfrg::data
