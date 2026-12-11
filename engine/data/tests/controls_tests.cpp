// Управление в файле проекта (M16b): страницы сетки букв.

#include <rccfrg/data/controls.hpp>
#include <rccfrg/data/project.hpp>

#include <doctest/doctest.h>

#include <string>
#include <string_view>

using namespace rccfrg::data;

namespace {

std::span<const std::uint8_t> bytes(std::string_view text) {
    return {reinterpret_cast<const std::uint8_t*>(text.data()), text.size()};
}

LoadResult<ProjectDef> project(std::string_view tail, std::string_view language = "ru") {
    const std::string text = std::string(R"({ "format": "rccfrg.project", "version": 1, "title": "Т", "tileSize": 48,
                             "language": ")") +
                             std::string(language) + R"(", "start": { "map": "m", "x": 0, "y": 0 },
                             "player": { "sheet": "hero" })" +
                             std::string(tail) + "}";
    return parseProject(bytes(text), "game.rccfrg");
}

std::string ids(const std::vector<LetterPage>& pages) {
    std::string result;
    for (const LetterPage& page : pages) {
        result += (result.empty() ? "" : ",") + (page.id.empty() ? "(" + page.label + ")" : page.id);
    }
    return result;
}

} // namespace

TEST_CASE("Сетка букв: встроенные страницы") {
    REQUIRE(builtinLetterPages().size() == 5);
    const LetterPage* cyrillic = findBuiltinLetterPage("cyrillic");
    REQUIRE(cyrillic != nullptr);
    CHECK(cyrillic->label == "АБВ");
    CHECK(cyrillic->columns == 11);
    CHECK(cyrillic->letters.starts_with("АБВГДЕЁ"));
    CHECK(cyrillic->letters.ends_with("эюя"));
    CHECK(findBuiltinLetterPage("latin")->letters.size() == 52); // 26 заглавных и 26 строчных
    CHECK(findBuiltinLetterPage("symbols")->letters.size() == 30);
    // Кана — по 3 байта на знак: 85 знаков.
    CHECK(findBuiltinLetterPage("hiragana")->letters.size() == 85 * 3);
    CHECK(findBuiltinLetterPage("katakana")->letters.size() == 85 * 3);
    CHECK(findBuiltinLetterPage("greek") == nullptr);
}

TEST_CASE("Сетка букв: страницы по языку") {
    CHECK(ids(defaultLetterPages("ru")) == "cyrillic,latin,symbols");
    CHECK(ids(defaultLetterPages("uk-UA")) == "cyrillic,latin,symbols");
    CHECK(ids(defaultLetterPages("en")) == "latin,symbols");
    CHECK(ids(defaultLetterPages("de_DE")) == "latin,symbols");
    CHECK(ids(defaultLetterPages("ja")) == "hiragana,katakana,latin,symbols");
    // Китайский и корейский — только системный IME.
    CHECK(defaultLetterPages("zh-Hans").empty());
    CHECK(defaultLetterPages("ko").empty());
    CHECK(ids(defaultLetterPages("")) == "latin,symbols");
}

TEST_CASE("Сетка букв: поле \"controls\" файла проекта") {
    // Без "controls" — страницы по языку игры.
    const LoadResult<ProjectDef> plain = project("", "ja");
    REQUIRE_MESSAGE(plain.ok(), plain.error);
    CHECK_FALSE(plain.value->controls.letterPages);
    CHECK(ids(letterPages(plain.value->controls, plain.value->language)) == "hiragana,katakana,latin,symbols");

    const LoadResult<ProjectDef> own = project(
        R"(, "controls": { "letterPages": ["latin", { "label": "ÄÖÜ", "columns": 7, "letters": "ÄÖÜäöüß" }] })");
    REQUIRE_MESSAGE(own.ok(), own.error);
    REQUIRE(own.value->controls.letterPages);
    const std::vector<LetterPage> pages = letterPages(own.value->controls, "ru");
    CHECK(ids(pages) == "latin,(ÄÖÜ)");
    CHECK(pages[1].columns == 7);
    CHECK(pages[1].letters == "ÄÖÜäöüß");
    CHECK(project(R"(, "controls": { "letterPages": [{ "label": "X", "letters": "xyz" }] })")
              .value->controls.letterPages->front()
              .columns == 10);

    // Пустой список — сетки нет.
    const LoadResult<ProjectDef> none = project(R"(, "controls": { "letterPages": [] })");
    REQUIRE_MESSAGE(none.ok(), none.error);
    CHECK(letterPages(none.value->controls, "ru").empty());
    // Пустой объект — как без него.
    CHECK_FALSE(project(R"(, "controls": {})").value->controls.letterPages);
}

TEST_CASE("Сетка букв: ошибки в \"controls\" — с полем в сообщении") {
    const auto error = [](std::string_view tail) { return project(tail).error; };
    CHECK(error(R"(, "controls": [])").find("«controls»") != std::string::npos);
    CHECK(error(R"(, "controls": { "letterPages": "latin" })").find("«controls.letterPages»") != std::string::npos);
    const std::string unknown = error(R"(, "controls": { "letterPages": ["greek"] })");
    CHECK(unknown.find("«controls.letterPages[0]»") != std::string::npos);
    CHECK(unknown.find("greek") != std::string::npos);
    CHECK(error(R"(, "controls": { "letterPages": ["latin", "latin"] })").find("«controls.letterPages[1]»") !=
          std::string::npos);
    CHECK(error(R"(, "controls": { "letterPages": [{ "label": "", "letters": "a" }] })")
              .find("«controls.letterPages[0].label»") != std::string::npos);
    CHECK(error(R"(, "controls": { "letterPages": [{ "label": "A" }] })").find("letters") != std::string::npos);
    CHECK(error(R"(, "controls": { "letterPages": [{ "label": "A", "letters": "a", "columns": 17 }] })")
              .find("«controls.letterPages[0].columns»") != std::string::npos);
    CHECK(error(R"(, "controls": { "letterPages": [3] })").find("«controls.letterPages[0]»") != std::string::npos);
    const std::string big =
        R"(, "controls": { "letterPages": [{ "label": "A", "letters": ")" + std::string(1025, 'a') + R"(" }] })";
    CHECK(error(big).find("«controls.letterPages[0].letters»") != std::string::npos);
}

TEST_CASE("Раскладка проекта (M16d): привязки и долгое нажатие, ошибки с местом") {
    const auto parsed = project(R"(, "controls": { "bindings": [
        { "action": "ok", "keys": ["space", "f"] },
        { "action": "cancel", "button": "south" },
        { "action": "camera.snap", "keys": [], "button": "" } ], "longPress": 0.8 })");
    REQUIRE_MESSAGE(parsed.ok(), parsed.error);
    const ControlsDef& controls = parsed.value->controls;
    REQUIRE(controls.bindings.size() == 3);
    CHECK(controls.bindings[0].action == "ok");
    CHECK(controls.bindings[0].keys == std::vector<std::string>{"space", "f"});
    CHECK_FALSE(controls.bindings[0].button.has_value());
    CHECK_FALSE(controls.bindings[1].keys.has_value());
    CHECK(controls.bindings[1].button == "south");
    CHECK(controls.bindings[2].keys == std::vector<std::string>{});
    CHECK(controls.bindings[2].button == "");
    CHECK(controls.longPress == doctest::Approx(0.8));
    CHECK(project("").value->controls.longPress == doctest::Approx(kDefaultLongPress));
    CHECK(project("").value->controls.bindings.empty());

    const auto error = [](std::string_view object) {
        return project(std::string(R"(, "controls": )") + std::string(object)).error;
    };
    CHECK(error(R"({ "bindings": [{ "keys": ["a"] }] })").find("«controls.bindings[0].action»") != std::string::npos);
    CHECK(error(R"({ "bindings": [{ "action": "ok" }, { "action": "ok" }] })").find("«controls.bindings[1].action»") !=
          std::string::npos);
    CHECK(
        error(R"({ "bindings": [{ "action": "ok", "keys": ["a", "b", "c"] }] })").find("«controls.bindings[0].keys»") !=
        std::string::npos);
    CHECK(error(R"({ "bindings": [{ "action": "ok", "button": 3 }] })").find("«controls.bindings[0].button»") !=
          std::string::npos);
    CHECK(error(R"({ "longPress": 5 })").find("«controls.longPress»") != std::string::npos);
    CHECK(error(R"({ "bindings": {} })").find("«controls.bindings»") != std::string::npos);
}
