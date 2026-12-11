// Поле ввода (M16a): правки по графемам, предел длины, чистка текста.

#include <rccfrg/ui/text_field.hpp>

#include <doctest/doctest.h>

#include <string>
#include <vector>

using rccfrg::input::TextEdit;
using rccfrg::input::TextEditKind;
using rccfrg::ui::TextField;

namespace {

TextEdit typed(std::string text) {
    return {TextEditKind::Insert, std::move(text)};
}

TextEdit key(TextEditKind kind) {
    return {kind, {}};
}

const std::string kShortI = "и\xCC\x86"; // «й» из «и» и краткой
const std::string kThumb = "\xF0\x9F\x91\x8D\xF0\x9F\x8F\xBD"; // 👍🏽
const std::string kFlag = "\xF0\x9F\x87\xB7\xF0\x9F\x87\xBA"; // 🇷🇺

} // namespace

TEST_CASE("поле ввода: набор у каретки, каретка по графемам, Home и End") {
    TextField field(16);
    field.setText("Енот");
    CHECK(field.caret() == field.text().size());
    CHECK(field.length() == 4);
    const std::vector<TextEdit> edits = {key(TextEditKind::Home), typed("Ж"), key(TextEditKind::End), typed("!")};
    CHECK(field.apply(edits));
    CHECK(field.text() == "ЖЕнот!");
    CHECK_FALSE(field.apply(key(TextEditKind::Right))); // в конце — некуда
    CHECK(field.apply(key(TextEditKind::Left)));
    CHECK(field.apply(key(TextEditKind::Left)));
    CHECK(field.apply(typed(kShortI)));
    CHECK(field.text() == "ЖЕно" + kShortI + "т!");
    CHECK(field.length() == 7);
    // Каретка обходит «й» целиком.
    CHECK(field.apply(key(TextEditKind::Left)));
    CHECK(field.caret() == std::string("ЖЕно").size());
}

TEST_CASE("поле ввода: Backspace и Delete стирают графему целиком") {
    TextField field(16);
    field.setText("Ан" + kShortI + kThumb + kFlag);
    CHECK(field.length() == 5);
    CHECK(field.apply(key(TextEditKind::Backspace)));
    CHECK(field.text() == "Ан" + kShortI + kThumb);
    CHECK(field.apply(key(TextEditKind::Backspace)));
    CHECK(field.text() == "Ан" + kShortI);
    CHECK(field.apply(key(TextEditKind::Backspace)));
    CHECK(field.text() == "Ан");
    CHECK(field.apply(key(TextEditKind::Home)));
    CHECK(field.apply(key(TextEditKind::Delete)));
    CHECK(field.text() == "н");
    CHECK_FALSE(field.apply(key(TextEditKind::Backspace))); // в начале — нечего
    CHECK(field.apply(key(TextEditKind::Delete)));
    CHECK(field.text().empty());
    CHECK_FALSE(field.apply(key(TextEditKind::Delete)));
}

TEST_CASE("поле ввода: предел длины — в графемах, вставка сверх предела — сколько помещается") {
    TextField field(4);
    CHECK(field.apply(typed("Аня")));
    CHECK(field.apply(typed("ЛиС")));
    CHECK(field.text() == "АняЛ");
    CHECK(field.length() == 4);
    CHECK_FALSE(field.apply(typed("x")));
    // Знак, пристающий к последней букве, длины не прибавляет: «Л» + краткая.
    CHECK(field.apply(typed("\xCC\x86")));
    CHECK(field.length() == 4);
    // Эмодзи с тоном кожи и флаг — по одной букве.
    TextField emoji(2);
    CHECK(emoji.apply(typed(kThumb + kFlag + "a")));
    CHECK(emoji.text() == kThumb + kFlag);
    // Текст длиннее предела в setText отрезается по графемам.
    TextField shortField(3);
    shortField.setText("Ан" + kShortI + "на");
    CHECK(shortField.text() == "Ан" + kShortI);
    shortField.setMaxLength(2);
    CHECK(shortField.text() == "Ан");
}

TEST_CASE("поле ввода: переводы строк, управляющие символы и неверный UTF-8 не набираются") {
    TextField field(16);
    CHECK(field.apply(typed("Ан\nя\t\r\x7F\xE2\x80\xA8\xFF")));
    CHECK(field.text() == "Аня");
    CHECK_FALSE(field.apply(typed("\n")));
    CHECK(rccfrg::ui::sanitizeFieldText("a\xC2\x85"
                                        "b") == "ab"); // U+0085 — управляющий C1
    CHECK(rccfrg::ui::sanitizeFieldText(kFlag) == kFlag);
}

TEST_CASE("поле ввода: буква перед знаком без основы — каретка за собранной графемой") {
    TextField field(16);
    field.setText("\xCC\x86"
                  "a"); // знак в начале — своя графема
    CHECK(field.apply(key(TextEditKind::Home)));
    CHECK(field.apply(typed("и")));
    CHECK(field.text() == kShortI + "a");
    CHECK(field.caret() == kShortI.size());
    CHECK(field.length() == 2);
}
