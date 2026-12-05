#pragma once

// Документы JSON проекта для редактора (M5, решение 2): редактор правит дерево JSON — порядок ключей
// и незнакомые движку поля сохраняются — и проверяет результат теми же разборщиками, что и игра.
// Запись — в стабильном виде, чтобы диффы в git оставались короткими:
//   * Expanded — как json.dumps(…, ensure_ascii=False, indent=2) в Python: каждый элемент на своей
//     строке (разделы базы данных, строки, общие события, скин окна);
//   * Compact — как в файлах, написанных вручную (файл проекта *.rccfrg, дерево карт, тайлмапы,
//     листы персонажей): объект глубиной до двух уровней и список из одних значений — в одну строку
//     ({ "x": 1, "f": [0, 1] }), если она не длиннее 120 символов;
//   * карта (writeMap) — заголовок по строке на поле, слои тайлов и регионы — строка карты на строку
//     файла (назначения слоя — по строке на вид), встречи — одной строкой, события — как Expanded.
// Файл всегда заканчивается переводом строки.

#include <nlohmann/json.hpp>

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace rccfrg::data {

using JsonDocument = nlohmann::ordered_json;

enum class JsonStyle { Expanded, Compact, Map };

// Разобрать JSON с сохранением порядка ключей. При ошибке — nullopt и текст в error.
[[nodiscard]] std::optional<JsonDocument> parseJsonDocument(std::span<const std::uint8_t> bytes, std::string& error);

// Стиль записи файла по его пути от корня проекта ("data/maps/meadow.json", "game.rccfrg").
[[nodiscard]] JsonStyle jsonStyleForPath(std::string_view relativePath);

[[nodiscard]] std::string writeJson(const JsonDocument& document, JsonStyle style);

// Значение одной строкой, как json.dumps(value) в Python: ", " между элементами и ": " после ключа.
[[nodiscard]] std::string writeJsonLine(const JsonDocument& value);

} // namespace rccfrg::data
