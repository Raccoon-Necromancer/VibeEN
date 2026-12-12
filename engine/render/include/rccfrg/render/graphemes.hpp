#pragma once

#include <cstddef>
#include <string_view>
#include <vector>

namespace rccfrg::render {

// Графемы (M16a, решение 15 плана M16) — то, что человек видит одной буквой: «й» из «и» и знака краткой, эмодзи с тоном
// кожи, флаг из двух региональных индикаторов, семья эмодзи через ZWJ, слог хангыля из чамо. Каретка, Backspace и
// предел длины поля ввода (ui::TextField) идут по ним.
//
// Правила — свои, поверх данных Юникода HarfBuzz (общая категория символа), без таблиц в репозитории; это упрощённое
// разбиение UAX #29:
//   - CR LF — одна графема; до и после прочих управляющих (Cc, Zl, Zp, Cf, кроме ZWJ, ZWNJ и тегов) — граница;
//   - хангыль: чамо L, V, T и слоги LV, LVT складываются в слог;
//   - к предыдущему символу пристают комбинирующие знаки (Mn, Me, Mc — в том числе селекторы вариантов), ZWNJ, ZWJ,
//     модификаторы тона кожи U+1F3FB–U+1F3FF и теги U+E0020–U+E007F (флаги регионов);
//   - после ZWJ символ-картинка (категория So) пристаёт к последовательности (семья, профессии эмодзи);
//   - региональные индикаторы — парами (флаг).
// Редкие случаи — сочетания согласных индийских письменностей, Prepend — делятся на две графемы. Неверный UTF-8: каждый
// неверный байт — своя графема.

// Конец графемы, которая начинается с байта offset (offset ≥ size — size).
[[nodiscard]] std::size_t nextGrapheme(std::string_view utf8, std::size_t offset);
// Начало графемы перед байтом offset (offset — граница графем; 0 — 0).
[[nodiscard]] std::size_t previousGrapheme(std::string_view utf8, std::size_t offset);
// Границы графем по порядку: 0, …, size (у пустого текста — только 0).
[[nodiscard]] std::vector<std::size_t> graphemeBoundaries(std::string_view utf8);
[[nodiscard]] int graphemeCount(std::string_view utf8);

} // namespace rccfrg::render
