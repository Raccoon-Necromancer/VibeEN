#pragma once

#include <rccfrg/input/text_input.hpp>
#include <rccfrg/render/renderer.hpp>
#include <rccfrg/ui/ui_kit.hpp>

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace rccfrg::ui {

// Однострочное поле ввода текста (M16a, docs/architecture/11-ui.md): текст, каретка, предел длины в графемах
// (render/graphemes.hpp: «й» из двух кодовых точек, эмодзи с тоном кожи и флаг — по одной букве).
//
// Правки приходят шагами логики (input::TextInput::edits): набор вставляет текст у каретки — сверх предела вставляется
// столько графем, сколько помещается; переводы строк и прочие управляющие символы убираются. ←/→ ведут каретку по
// графемам, Home и End — в начало и конец, Backspace и Delete стирают графему перед кареткой и после неё.
//
// Рисуется тем же TextRenderer (HarfBuzz), что и весь интерфейс. Строка составления IME — на месте каретки,
// подчёркнутая; каретка — в ней, где её держит IME. Место поля для окна кандидатов (TextArea) поле возвращает из draw —
// экран сообщает его вводу (input::Input::setTextArea).
class TextField {
public:
    static constexpr int kMaxLength = 64;

    explicit TextField(int maxLength = 16);

    // Предел длины в графемах, 1…kMaxLength; текст длиннее — отрезается.
    void setMaxLength(int maxLength);
    [[nodiscard]] int maxLength() const noexcept { return m_maxLength; }

    // Заменить текст (каретка — в конце): без управляющих символов, не длиннее предела.
    void setText(std::string_view utf8);
    [[nodiscard]] const std::string& text() const noexcept { return m_text; }
    // Каретка — байт текста на границе графем.
    [[nodiscard]] std::size_t caret() const noexcept { return m_caret; }
    // Длина в графемах.
    [[nodiscard]] int length() const { return m_length; }

    // Правки шага по порядку; true — текст или каретка изменились.
    bool apply(std::span<const input::TextEdit> edits);
    bool apply(const input::TextEdit& edit);

    // Рамка поля и текст шрифтом fontLogical лп в rect (пиксели прохода UI); composition — строка составления IME.
    // Каретка видна у поля с фокусом и мигает по ticks (шаги логики, 60 в секунду). Возвращает место поля и каретки
    // для окна кандидатов IME (пиксели).
    input::TextArea draw(const UiPainter& painter, const render::RectF& rect, float fontLogical,
                         const input::TextComposition& composition, bool focused, std::uint64_t ticks) const;

private:
    bool insert(std::string_view utf8);

    std::string m_text;
    std::size_t m_caret = 0;
    int m_length = 0;
    int m_maxLength;
};

// Текст для поля ввода: только верный UTF-8, без управляющих символов (Cc), переводов строк и разделителей строк и
// абзацев (U+2028, U+2029).
[[nodiscard]] std::string sanitizeFieldText(std::string_view utf8);

} // namespace rccfrg::ui
