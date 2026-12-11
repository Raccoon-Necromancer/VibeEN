#pragma once

// Управление в файле проекта — объект "controls" (M16b; раскладки клавиш по умолчанию — M16d). Пока в нём — страницы
// сетки букв: набор имени с геймпада и экранного геймпада (решение 5 плана M16):
//
//   "controls": { "letterPages": ["cyrillic", "latin", "symbols",
//                                 { "label": "ÄÖÜ", "columns": 7, "letters": "ÄÖÜäöüß" }] }
//
// Страница — встроенная по ID ("cyrillic", "latin", "symbols", "hiragana", "katakana") или своя: подпись вкладки,
// колонки и буквы подряд — каждая графема (render/graphemes.hpp: «й» из двух кодовых точек — одна) занимает клетку.
// Без "letterPages" — страницы по языку игры (defaultLetterPages), пустой список — сетки нет: имя набирается только с
// клавиатуры (на телефоне — экранной).

#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace rccfrg::data {

struct LetterPage {
    std::string id; // встроенная — её ID; своя — пусто
    std::string label; // подпись вкладки: «АБВ»
    int columns = 10;
    std::string letters; // UTF-8 подряд

    friend bool operator==(const LetterPage&, const LetterPage&) = default;
};

inline constexpr int kMaxLetterColumns = 16;
inline constexpr std::size_t kMaxLetterPages = 16;
inline constexpr std::size_t kMaxLetterPageBytes = 1024; // букв своей страницы, в байтах UTF-8

struct ControlsDef {
    // Страницы сетки букв по порядку; нет — по языку игры.
    std::optional<std::vector<LetterPage>> letterPages;

    friend bool operator==(const ControlsDef&, const ControlsDef&) = default;
};

// Встроенные страницы: кириллица (33 буквы — заглавные и строчные), латиница, цифры и знаки, хирагана, катакана.
[[nodiscard]] std::span<const LetterPage> builtinLetterPages() noexcept;
// nullptr — такой встроенной страницы нет.
[[nodiscard]] const LetterPage* findBuiltinLetterPage(std::string_view id) noexcept;
// Страницы по языку ("ru", "en-US"…): кириллица, латиница и знаки — для языков на кириллице, хирагана, катакана,
// латиница и знаки — для японского, латиница и знаки — для остальных. У китайского и корейского сетки нет: иероглифы
// и хангыль набираются системным IME.
[[nodiscard]] std::vector<LetterPage> defaultLetterPages(std::string_view language);
// Страницы проекта: заданные или по языку.
[[nodiscard]] std::vector<LetterPage> letterPages(const ControlsDef& controls, std::string_view language);

} // namespace rccfrg::data
