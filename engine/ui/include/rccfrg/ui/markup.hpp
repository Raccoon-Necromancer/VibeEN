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
//   [outline]…[/outline], [outline=#402000]…[/outline] обводка (M13b): цвет обводки скина или заданный, вложенная
//   [instant]…[/instant]                                фрагмент появляется сразу целиком
//   [wait=30]                                           пауза вывода в логических шагах
//   [pause]                                             ждать нажатия «действия»
//   [key=menu], [key=ok,keyboard]                       значок кнопки действия (M16e): на устройстве, которым играют,
//                                                       по раскладке; после запятой — всегда этот вид: keyboard, xbox,
//                                                       playstation, nintendo, generic, touch
//   {var:12}, {var:garden_answer}                       значение переменной (по ID или имени)
//   {t:menu.items}                                      строка из таблицы строк
//   {actor:1}, {item:3}                                 имя персонажа, название предмета
//   {weapon:1}, {armor:2}, {accessory:3}                название оружия, экипировки, аксессуара
//   {gold}, {currency}                                  золото партии, название валюты
//   {p:weather}, {p:weather:завтра}                     тег плагина (markup.register, M6c)
//   [[ и {{                                             сами символы «[» и «{»
//
// Ошибки не останавливают показ: незакрытый или неизвестный тег и неверная вставка выводятся
// как текст, а описание ошибки попадает в warnings (его пишут в лог).

// Откуда берутся значения для разметки.
struct MarkupContext {
    std::function<std::optional<render::Color>(std::string_view name)> namedColor;
    std::function<std::optional<std::string>(int variableId)> variable;
    // Имя переменной → ID (для {var:имя}).
    std::function<std::optional<int>(std::string_view name)> variableId;
    std::function<std::optional<std::string>(std::string_view key)> translate;
    // Остальные вставки: {key:arg} или {key} (arg пустой) — actor, item, weapon, armor, accessory, gold,
    // currency.
    // nullopt — вставка неизвестна или неверна (выводится как текст, с предупреждением).
    std::function<std::optional<std::string>(std::string_view key, std::string_view arg)> lookup;
    // Есть ли действие с таким ID ([key=…], M16e): встроенное или плагина. Нет функции — любое непустое.
    std::function<bool(std::string_view action)> actionExists;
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

// Картинка внутри текста (M16e): на её месте в тексте — заместитель render::kInlineObject (U+FFFC, три байта) с байта
// offset. Что рисовать, решает окно: [key=…] — значок кнопки (ui::ButtonPrompts), action — ID действия, style — вид
// значков после запятой (пусто — по устройству). Тег [icon] (M23a) встанет на тот же механизм.
struct InlineImage {
    std::size_t offset = 0;
    std::string action;
    std::string style;

    friend bool operator==(const InlineImage&, const InlineImage&) = default;
};

struct MarkedText {
    std::string text; // текст без разметки, UTF-8
    std::vector<ColorSpan> colors; // по возрастанию, не пересекаются; вне них — цвет по умолчанию
    std::vector<ColorSpan> outlines; // цвет обводки; так же; вне них — без обводки
    std::vector<TextStop> stops; // по возрастанию offset
    std::vector<TextRange> instant; // по возрастанию, не пересекаются
    std::vector<InlineImage> images; // по возрастанию offset
    std::vector<std::string> warnings;

    // Цвет байта offset (nullopt — цвет по умолчанию).
    [[nodiscard]] std::optional<render::Color> colorAt(std::size_t offset) const noexcept;
    // Цвет обводки байта offset (nullopt — без обводки).
    [[nodiscard]] std::optional<render::Color> outlineAt(std::size_t offset) const noexcept;
    // Начало следующего куска одного цвета и одной обводки после offset (не дальше end); картинка — отдельный кусок.
    [[nodiscard]] std::size_t pieceEnd(std::size_t offset, std::size_t end) const noexcept;
    // Картинка, заместитель которой начинается на байте offset; nullptr — нет.
    [[nodiscard]] const InlineImage* imageAt(std::size_t offset) const noexcept;
    // Конец мгновенного фрагмента, в который попадает offset (или сам offset).
    [[nodiscard]] std::size_t instantEnd(std::size_t offset) const noexcept;
};

[[nodiscard]] MarkedText parseMarkup(std::string_view source, const MarkupContext& context);

} // namespace rccfrg::ui
