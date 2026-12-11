// Графемы (M16a): упрощённое разбиение UAX #29 поверх данных Юникода HarfBuzz.

#include <rccfrg/render/graphemes.hpp>

#include <doctest/doctest.h>

#include <string>
#include <vector>

using rccfrg::render::graphemeBoundaries;
using rccfrg::render::graphemeCount;
using rccfrg::render::nextGrapheme;
using rccfrg::render::previousGrapheme;

TEST_CASE("графемы: буквы, кириллица, иероглифы — по одной на кодовую точку") {
    CHECK(graphemeCount("") == 0);
    CHECK(graphemeBoundaries("") == std::vector<std::size_t>{0});
    CHECK(graphemeCount("Енот") == 4);
    CHECK(graphemeCount("日本語") == 3);
    CHECK(graphemeBoundaries("aЯ日") == std::vector<std::size_t>{0, 1, 3, 6});
}

TEST_CASE("графемы: «й» из «и» и краткой, буква с ударением — одна графема") {
    const std::string decomposed = "и\xCC\x86"; // и + U+0306
    CHECK(graphemeCount(decomposed) == 1);
    CHECK(graphemeCount("Ан" + decomposed + "а") == 4);
    CHECK(graphemeCount("e\xCC\x81\xCC\x82") == 1); // два знака подряд
    // Знак в начале текста — сам по себе графема.
    CHECK(graphemeCount("\xCC\x81") == 1);
}

TEST_CASE("графемы: эмодзи с тоном кожи, селектор варианта, ZWJ-последовательности, флаги") {
    CHECK(graphemeCount("\xF0\x9F\x91\x8D\xF0\x9F\x8F\xBD") == 1); // 👍🏽
    CHECK(graphemeCount("\xE2\x9D\xA4\xEF\xB8\x8F") == 1); // ❤️ (U+2764 U+FE0F)
    // 👨‍👩‍👧 — мужчина ZWJ женщина ZWJ девочка.
    CHECK(graphemeCount("\xF0\x9F\x91\xA8\xE2\x80\x8D\xF0\x9F\x91\xA9\xE2\x80\x8D\xF0\x9F\x91\xA7") == 1);
    // 🇷🇺🇯🇵 — два флага; три индикатора — флаг и одиночный.
    const std::string ru = "\xF0\x9F\x87\xB7\xF0\x9F\x87\xBA";
    const std::string jp = "\xF0\x9F\x87\xAF\xF0\x9F\x87\xB5";
    CHECK(graphemeCount(ru) == 1);
    CHECK(graphemeCount(ru + jp) == 2);
    CHECK(graphemeCount(ru + "\xF0\x9F\x87\xAF") == 2);
    // Флаг Англии: 🏴 и теги.
    CHECK(graphemeCount("\xF0\x9F\x8F\xB4\xF3\xA0\x81\xA7\xF3\xA0\x81\xA2\xF3\xA0\x81\xA5\xF3\xA0\x81\xAE\xF3\xA0\x81"
                        "\xA7\xF3\xA0\x81\xBF") == 1);
}

TEST_CASE("графемы: хангыль — слог из чамо и готовые слоги") {
    CHECK(graphemeCount("\xE1\x84\x92\xE1\x85\xA1\xE1\x86\xAB") == 1); // ᄒ ᅡ ᆫ → 한
    CHECK(graphemeCount("한국") == 2);
    CHECK(graphemeCount("\xEA\xB0\x80\xE1\x86\xA8") == 1); // 가 + конечная ᆨ
}

TEST_CASE("графемы: CR LF вместе, прочие управляющие — отдельно; неверный UTF-8 — по байту") {
    CHECK(graphemeCount("a\r\nb") == 3);
    CHECK(graphemeCount("a\n\xCC\x81") == 3); // знак после перевода строки к нему не пристаёт
    CHECK(graphemeCount("\xFF\xFE"
                        "a") == 3);
    CHECK(graphemeCount("\xD0") == 1); // обрезанная последовательность
}

TEST_CASE("графемы: соседние границы с любого места") {
    const std::string text = "Ан" + std::string("и\xCC\x86") + "\xF0\x9F\x91\x8D\xF0\x9F\x8F\xBD";
    const std::vector<std::size_t> bounds = graphemeBoundaries(text);
    REQUIRE(bounds.size() == 5);
    CHECK(nextGrapheme(text, bounds[2]) == bounds[3]);
    CHECK(previousGrapheme(text, bounds[3]) == bounds[2]);
    CHECK(previousGrapheme(text, bounds[4]) == bounds[3]);
    CHECK(previousGrapheme(text, 0) == 0);
    CHECK(nextGrapheme(text, text.size()) == text.size());
}
