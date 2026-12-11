#pragma once

// Управление в файле проекта — объект "controls": страницы сетки букв (M16b) — набор имени с геймпада и экранного
// геймпада (решение 5 плана M16), раскладка по умолчанию и порог долгого нажатия (M16d, решение 10):
//
//   "controls": { "letterPages": ["cyrillic", "latin", "symbols",
//                                 { "label": "ÄÖÜ", "columns": 7, "letters": "ÄÖÜäöüß" }],
//                 "bindings": [ { "action": "ok", "keys": ["space", "f"] },
//                               { "action": "camera.snap", "keys": ["p"], "button": "back" } ],
//                 "longPress": 0.5 }
//
// Страница — встроенная по ID ("cyrillic", "latin", "symbols", "hiragana", "katakana") или своя: подпись вкладки,
// колонки и буквы подряд — каждая графема (render/graphemes.hpp: «й» из двух кодовых точек — одна) занимает клетку.
// Без "letterPages" — страницы по языку игры (defaultLetterPages), пустой список — сетки нет: имя набирается только с
// клавиатуры (на телефоне — экранной).

#include <rccfrg/core/reflect.hpp>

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

// Привязка действия в слое раскладки (M16d): проект ("controls.bindings") поверх встроенной, игрок (settings.json,
// "controls") — поверх проекта. Действие — ID встроенного ("ok", "pageUp") или действия плагина ("camera.snap").
// Клавиши — до двух имён (input/bindings.hpp: "space", "lshift", "f5"…), пустой список — без клавиш; кнопка геймпада —
// имя по положению ("south", "back", "lefttrigger"…), пустая строка — без кнопки. Чего нет — как в слое ниже. Имена
// здесь только хранятся: их проверяет «Проверка» (gameplay/controls.hpp), а неизвестные игра пропускает.
struct ActionBinding {
    std::string action;
    std::optional<std::vector<std::string>> keys;
    std::optional<std::string> button;

    friend bool operator==(const ActionBinding&, const ActionBinding&) = default;
};

RCCFRG_REFLECT(ActionBinding, RCCFRG_FIELD(action), RCCFRG_FIELD(keys), RCCFRG_FIELD(button))

// Порог долгого нажатия (M16d), секунды.
inline constexpr double kDefaultLongPress = 0.5;
inline constexpr double kMinLongPress = 0.2;
inline constexpr double kMaxLongPress = 2.0;
// Привязок в слое — не больше (встроенные и действия плагинов: 64 действия).
inline constexpr std::size_t kMaxBindings = 64;

struct ControlsDef {
    // Страницы сетки букв по порядку; нет — по языку игры.
    std::optional<std::vector<LetterPage>> letterPages;
    // Раскладка проекта поверх встроенной (M16d).
    std::vector<ActionBinding> bindings;
    double longPress = kDefaultLongPress;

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
