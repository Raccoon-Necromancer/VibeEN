#include <rccfrg/script/expression_engine.hpp>

#include <doctest/doctest.h>

#include <string>

using namespace rccfrg;
using namespace rccfrg::script;

namespace {

std::vector<std::string> keys() {
    std::vector<std::string> result;
    for (const data::FormulaParam& param : data::defaultFormulaParams()) {
        result.push_back(param.key);
    }
    return result;
}

// mhp, mmp, atk, def, mat, mdf, agi, luk, hp, mp, level
gameplay::FormulaValues fighter(double atk, double def, double level) {
    return {100, 20, atk, def, 8, 6, 10, 5, 80, 15, level};
}

} // namespace

TEST_CASE("Формула урона: параметры бойцов, переменные, математика") {
    ExpressionEngine engine(keys());
    const gameplay::FormulaValues user = fighter(12, 5, 3);
    const gameplay::FormulaValues target = fighter(9, 6, 1);
    gameplay::GameState state;
    state.setVariable(12, 4);
    const gameplay::FormulaScope scope{&user, &target, &state, [] { return 0.25; }};

    CHECK(engine.compile("user.atk * 4 - target.def * 2").empty());
    CHECK(engine.evaluate("user.atk * 4 - target.def * 2", scope) == doctest::Approx(36.0));
    CHECK(engine.evaluate("user.level * 10 + vars[12]", scope) == doctest::Approx(34.0));
    CHECK(engine.evaluate("Math.max(1, target.hp - 100)", scope) == doctest::Approx(1.0));
    CHECK(engine.evaluate("Math.floor(Math.random() * 100)", scope) == doctest::Approx(25.0));
    CHECK(engine.evaluate("vars[999] + 1", scope) == doctest::Approx(1.0)); // переменной нет — 0
    CHECK(engine.evaluate("user.atk > 10", scope) == doctest::Approx(1.0)); // true — 1
    CHECK(engine.evaluate("20 // комментарий в конце", scope) == doctest::Approx(20.0));

    // Без цели — пустой объект: target.def — undefined, результат — не число.
    const gameplay::FormulaScope noTarget{&user, nullptr, &state, {}};
    CHECK(engine.evaluate("user.mat * 2 + 20", noTarget) == doctest::Approx(36.0));
    CHECK_FALSE(engine.evaluate("target.def * 2", noTarget).has_value());

    // vars только читаются.
    CHECK_FALSE(engine.evaluate("(vars[12] = 99)", scope).has_value());
    CHECK(state.variable(12) == 4);
}

TEST_CASE("Свои имена в формулах — из таблицы system.json") {
    ExpressionEngine engine({"power", "lvl"});
    const gameplay::FormulaValues user{7, 2};
    const gameplay::FormulaScope scope{&user, &user, nullptr, {}};
    CHECK(engine.evaluate("user.power * user.lvl", scope) == doctest::Approx(14.0));
    CHECK_FALSE(engine.evaluate("user.atk * 2", scope).has_value()); // такого имени нет
}

TEST_CASE("Ошибки выражений: разбор, результат, предел времени") {
    ExpressionLimits limits;
    limits.callMilliseconds = 30;
    ExpressionEngine engine(keys(), limits);
    const gameplay::FormulaValues user = fighter(10, 10, 1);
    const gameplay::FormulaScope scope{&user, &user, nullptr, {}};

    CHECK(engine.compile("user.atk * ").find("SyntaxError") != std::string::npos);
    CHECK_FALSE(engine.compile("user.atk +* 2").empty());
    CHECK_FALSE(engine.evaluate("user.atk +* 2", scope).has_value());
    CHECK_FALSE(engine.evaluate("\"много\"", scope).has_value());
    CHECK_FALSE(engine.evaluate("1 / 0", scope).has_value());
    CHECK_FALSE(engine.evaluate("nothing.here", scope).has_value());
    // API плагинов здесь нет.
    CHECK_FALSE(engine.evaluate("rccfrg.state.gold()", scope).has_value());
    // Бесконечный цикл прерывается по времени, движок работает дальше.
    CHECK_FALSE(engine.evaluate("(() => { while (true) {} })()", scope).has_value());
    CHECK(engine.evaluate("user.atk + 1", scope) == doctest::Approx(11.0));
}

TEST_CASE("Формулы базы данных компилируются при загрузке с путём до поля") {
    ExpressionEngine engine(keys());
    data::Database db;
    db.skills.resize(3);
    db.skills[0].damage.formula = "user.atk * 4 - target.def * 2";
    db.skills[2].damage.formula = "user.mat * (";
    const std::string error = gameplay::compileDatabaseFormulas(engine, db, "data/database/skills.json");
    CHECK(error.find("data/database/skills.json: поле «skills[2].damage.formula»: SyntaxError") == 0);
    db.skills[2].damage.formula = "user.mat * 2";
    CHECK(gameplay::compileDatabaseFormulas(engine, db).empty());
}

TEST_CASE("Проверка в редакторе: ошибка с местом в формуле, без лога") {
    ExpressionEngine engine(keys());
    const gameplay::FormulaValues user = fighter(10, 4, 1);
    const gameplay::FormulaScope scope{&user, &user, nullptr, {}};
    ExpressionError error;

    CHECK(engine.evaluateChecked("user.atk * 4 - target.def * 2", scope, error) == doctest::Approx(32.0));
    CHECK(error.message.empty());

    // «*» после «+» — байт 10 формулы.
    CHECK_FALSE(engine.evaluateChecked("user.atk +* 2", scope, error).has_value());
    CHECK(error.message.find("SyntaxError") == 0);
    REQUIRE(error.offset.has_value());
    CHECK(*error.offset == 10);
    // Кириллица в комментарии: место — в байтах.
    const std::string withComment = "user.atk /* яя */ +* 2";
    CHECK_FALSE(engine.evaluateChecked(withComment, scope, error).has_value());
    REQUIRE(error.offset.has_value());
    CHECK(withComment.substr(*error.offset, 1) == "*");
    // Вторая строка формулы.
    CHECK_FALSE(engine.evaluateChecked("1 +\n2 +* 3", scope, error).has_value());
    REQUIRE(error.offset.has_value());
    CHECK(*error.offset == 7);
    // Оборванное выражение — ошибка в конце.
    const std::string cut = "user.atk * 4 - ";
    CHECK_FALSE(engine.evaluateChecked(cut, scope, error).has_value());
    REQUIRE(error.offset.has_value());
    CHECK(*error.offset == cut.size());
    // Ошибки вычисления — без места.
    CHECK_FALSE(engine.evaluateChecked("foo + 1", scope, error).has_value());
    CHECK(error.message.find("foo") != std::string::npos);
    CHECK_FALSE(error.offset.has_value());
    CHECK_FALSE(engine.evaluateChecked("user.nothing * 2", scope, error).has_value());
    CHECK(error.message == "результат — не конечное число");
}

TEST_CASE("Формула: FinalizationRegistry.unregister, когда удерживаемое значение — цель другой записи, — без "
          "обращения к освобождённой памяти") {
    // У плагинов FinalizationRegistry нет, а у формул — есть (контекст QuickJS со всеми встроенными). unregister
    // шёл по записям, запомнив следующую, и освобождал удерживаемое значение подходящей записи — а оно бывает
    // целью следующей записи того же реестра, и та освобождалась вместе с ним: unregister брал её из
    // освобождённой памяти (heap-use-after-free; ловит сборка с санитайзерами). Хватало формулы в базе данных.
    // Теперь записи сначала снимаются из списка, потом освобождаются (правка 9 в cmake/PatchQuickJS.cmake). Случай
    // — как в тесте QuickJS-ng finalization-registry-unregister.js.
    ExpressionEngine engine(keys());
    const gameplay::FormulaValues user = fighter(10, 4, 1);
    const gameplay::FormulaScope scope{&user, &user, nullptr, {}};
    CHECK(engine.evaluate("(() => {\n"
                          "    const registry = new FinalizationRegistry(() => {});\n"
                          "    const token = {};\n"
                          "    const first = {};\n"
                          "    let second = {};\n"
                          "    registry.register(first, second, token); // удерживает second\n"
                          "    registry.register(second, 42, token); // second — и цель\n"
                          "    second = undefined; // second держит только первая запись\n"
                          "    return (registry.unregister(token) ? 1 : 0) + (registry.unregister(token) ? 10 : 0);\n"
                          "})()",
                          scope) == doctest::Approx(1.0));
}
