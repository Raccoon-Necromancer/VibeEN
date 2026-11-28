#include <rccfrg/ui/typewriter.hpp>

#include <doctest/doctest.h>

#include <string>

using namespace rccfrg::ui;

namespace {

MarkedText marked(std::string_view source) {
    return parseMarkup(source, {});
}

} // namespace

TEST_CASE("Посимвольный вывод: по символу UTF-8 за шаг") {
    const MarkedText text = marked("Ёж!");
    Typewriter writer;
    writer.start(&text, 1.0f);
    CHECK(writer.revealed() == 0);
    writer.step();
    CHECK(writer.revealed() == std::string("Ё").size());
    writer.step();
    CHECK(writer.revealed() == std::string("Ёж").size());
    CHECK_FALSE(writer.done());
    writer.step();
    CHECK(writer.done());
}

TEST_CASE("Посимвольный вывод: дробная скорость") {
    const MarkedText text = marked("abcd");
    Typewriter writer;
    writer.start(&text, 0.5f);
    writer.step();
    CHECK(writer.revealed() == 0);
    writer.step();
    CHECK(writer.revealed() == 1);
    for (int i = 0; i < 6; ++i) {
        writer.step();
    }
    CHECK(writer.done());
}

TEST_CASE("Посимвольный вывод: [wait] держит вывод заданное число шагов") {
    const MarkedText text = marked("a[wait=3]b");
    Typewriter writer;
    writer.start(&text, 1.0f);
    writer.step(); // «a», сразу за ней начинается пауза
    CHECK(writer.revealed() == 1);
    writer.step();
    writer.step();
    writer.step();
    CHECK(writer.revealed() == 1);
    writer.step(); // «b»
    CHECK(writer.revealed() == 2);
    CHECK(writer.done());
}

TEST_CASE("Посимвольный вывод: [pause] ждёт нажатия, нажатие показывает всё до следующей паузы") {
    const MarkedText text = marked("ab[pause]cd[wait=50]ef[pause]gh");
    Typewriter writer;
    writer.start(&text, 1.0f);
    for (int i = 0; i < 10; ++i) {
        writer.step();
    }
    CHECK(writer.revealed() == 2);
    CHECK(writer.paused());
    CHECK_FALSE(writer.done());

    writer.advance(); // снять паузу
    CHECK_FALSE(writer.paused());
    writer.step();
    CHECK(writer.revealed() == 3);

    writer.advance(); // показать всё до [pause], пропустив [wait]
    CHECK(writer.revealed() == 6);
    CHECK(writer.paused());
    writer.advance();
    writer.advance(); // показать остаток
    CHECK(writer.revealed() == text.text.size());
    CHECK(writer.done());
}

TEST_CASE("Посимвольный вывод: [instant] появляется за один шаг") {
    const MarkedText text = marked("a[instant]длинный[/instant]b");
    Typewriter writer;
    writer.start(&text, 1.0f);
    writer.step(); // «a» и сразу весь мгновенный фрагмент
    CHECK(writer.revealed() == std::string("aдлинный").size());
    writer.step();
    CHECK(writer.revealed() == text.text.size());
    CHECK(writer.done());
}

TEST_CASE("Посимвольный вывод: пустой текст сразу готов") {
    const MarkedText text = marked("");
    Typewriter writer;
    writer.start(&text, 1.0f);
    CHECK(writer.done());
}
