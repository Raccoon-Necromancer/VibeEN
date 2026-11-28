#pragma once

#include <rccfrg/render/renderer.hpp>

#include <cstddef>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace rccfrg::ui {

// Разметка текста сообщений (docs/architecture/11-ui.md, 11.4):
//
//   [color=accent]…[/color], [color=#ffcc00]…[/color]  цвет (имя из скина или #rrggbb[aa]), вложенный
//   [instant]…[/instant]                                фрагмент появляется сразу целиком
//   [wait=30]                                           пауза вывода в логических шагах
//   [pause]                                             ждать нажатия «действия»
//   {var:12}                                            значение переменной
//   {t:menu.items}                                      строка из таблицы строк
//   [[ и {{                                             сами символы «[» и «{»
//
// Ошибки не останавливают показ: незакрытый или неизвестный тег и неверная вставка выводятся
// как текст, а описание ошибки попадает в warnings (его пишут в лог).

// Откуда берутся значения для разметки.
struct MarkupContext {
    std::function<std::optional<render::Color>(std::string_view name)> namedColor;
    std::function<std::optional<std::string>(int variableId)> variable;
    std::function<std::optional<std::string>(std::string_view key)> translate;
};

// Диапазон байтов готового текста [begin, end).
struct TextRange {
    std::size_t begin = 0;
    std::size_t end = 0;

    friend bool operator==(const TextRange&, const TextRange&) = default;
};

struct ColorSpan {
    TextRange range;
    render::Color color;
};

enum class TextStopKind { Wait, Pause };

// Остановка вывода перед байтом offset готового текста.
struct TextStop {
    std::size_t offset = 0;
    TextStopKind kind = TextStopKind::Wait;
    int frames = 0; // для Wait

    friend bool operator==(const TextStop&, const TextStop&) = default;
};

struct MarkedText {
    std::string text;               // текст без разметки, UTF-8
    std::vector<ColorSpan> colors;  // по возрастанию, не пересекаются; вне них — цвет по умолчанию
    std::vector<TextStop> stops;    // по возрастанию offset
    std::vector<TextRange> instant; // по возрастанию, не пересекаются
    std::vector<std::string> warnings;

    // Цвет байта offset (nullopt — цвет по умолчанию).
    [[nodiscard]] std::optional<render::Color> colorAt(std::size_t offset) const noexcept;
    // Конец мгновенного фрагмента, в который попадает offset (или сам offset).
    [[nodiscard]] std::size_t instantEnd(std::size_t offset) const noexcept;
};

[[nodiscard]] MarkedText parseMarkup(std::string_view source, const MarkupContext& context);

} // namespace rccfrg::ui
