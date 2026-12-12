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

TEST_CASE("Лимит времени: подготовка движка выражений — без лимита") {
    // Подготовка vars — код движка, не формула. Счётчик проверок QuickJS начинается с нуля: часы смотрятся на
    // первой же проверке, и пауза процесса дольше лимита (нагрузка, свёрнутое приложение) оставляла движок без
    // vars на весь сеанс: «vars[12]» — TypeError. Лимит 0 мс — такая пауза наверняка.
    ExpressionLimits limits;
    limits.callMilliseconds = 0;
    ExpressionEngine engine(keys(), limits);
    gameplay::GameState state;
    state.setVariable(3, 7);
    const gameplay::FormulaScope scope{nullptr, nullptr, &state, {}};
    // Короткая формула успевает до следующей проверки часов (раз в 100 проверок, правка 3 в
    // cmake/PatchQuickJS.cmake) — лимит 0 мс её не прерывает.
    ExpressionError error;
    CHECK(engine.evaluateChecked("vars[3]", scope, error) == doctest::Approx(7.0));
    CHECK(error.message.empty());
}

TEST_CASE("Формулы базы данных компилируются при загрузке с путём до поля") {
    ExpressionEngine engine(keys());
    data::Database db;
    db.skills.resize(3);
    db.skills[0].damage.formula = "user.atk * 4 - target.def * 2";
    db.skills[2].damage.formula = "user.mat * (";
    const data::DataIssue error = gameplay::compileDatabaseFormulas(engine, db, "data/database/skills.json");
    CHECK(error.message.find("data/database/skills.json: поле «skills[2].damage.formula»: SyntaxError") == 0);
    CHECK(error.field == "skills[2].damage.formula");
    CHECK(error.file == "data/database/skills.json");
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

TEST_CASE("Формула: normalize и localeCompare — без вызова функции через указатель чужого типа") {
    // Функция выделения памяти, приведённая к чужому типу, — неопределённое поведение: сборка с санитайзерами
    // останавливалась на первом же normalize в формуле (правка 13 в cmake/PatchQuickJS.cmake).
    ExpressionEngine engine(keys());
    const gameplay::FormulaValues user = fighter(10, 4, 1);
    const gameplay::FormulaScope scope{&user, &user, nullptr, {}};
    CHECK(engine.evaluate("\"\\u00e9\".normalize(\"NFD\").length + \"a\".localeCompare(\"b\")", scope) ==
          doctest::Approx(1.0));
}

TEST_CASE("Формула: for (await using …) в статическом блоке класса — SyntaxError, а не кадр, который вернулся "
          "посреди цикла") {
    // await — слово языка и в статическом блоке класса: await using там приостанавливал кадр, который
    // приостановить нельзя, и замыкание над его переменной читало освободившийся стек (правка 14 в
    // cmake/PatchQuickJS.cmake).
    ExpressionEngine engine(keys());
    const gameplay::FormulaValues user = fighter(10, 4, 1);
    const gameplay::FormulaScope scope{&user, &user, nullptr, {}};
    ExpressionError error;
    CHECK_FALSE(engine
                    .evaluateChecked("(() => {\n"
                                     "    let leaked;\n"
                                     "    class C {\n"
                                     "        static {\n"
                                     "            let local = { tag: 1 };\n"
                                     "            leaked = () => local;\n"
                                     "            for (await using x of [{ async [Symbol.asyncDispose]() {} }]) {\n"
                                     "                local = { tag: 2 };\n"
                                     "            }\n"
                                     "        }\n"
                                     "    }\n"
                                     "    const spray = (n, o) => (n ? spray(n - 1, o) : leaked());\n"
                                     "    return spray(10, { tag: 3 }).tag;\n"
                                     "})()",
                                     scope, error)
                    .has_value());
    CHECK(error.message.find("SyntaxError") == 0);
}

TEST_CASE("Формула: new super() — SyntaxError, а не переход по байт-коду с произвольного места") {
    // Правка 15 в cmake/PatchQuickJS.cmake: без неё new super() в блоке finally забирал со стека адрес возврата
    // из блока (SEGV).
    ExpressionEngine engine(keys());
    const gameplay::FormulaValues user = fighter(10, 4, 1);
    const gameplay::FormulaScope scope{&user, &user, nullptr, {}};
    ExpressionError error;
    CHECK_FALSE(engine
                    .evaluateChecked("(() => {\n"
                                     "    class A extends Object {\n"
                                     "        constructor() {\n"
                                     "            super();\n"
                                     "            try { throw 1; } finally { switch (Object) { case new super(): } }\n"
                                     "        }\n"
                                     "    }\n"
                                     "    new A();\n"
                                     "    return 1;\n"
                                     "})()",
                                     scope, error)
                    .has_value());
    CHECK(error.message.find("SyntaxError") == 0);
}

TEST_CASE("Формула: больше 65 535 захваченных переменных — SyntaxError, а не чтение за концом массива ссылок") {
    // Генератор с 65 535 параметрами, объектом arguments и замыканием: счётчик захваченных переменных
    // переходил через 0 (heap-buffer-overflow; правка 17 в cmake/PatchQuickJS.cmake). Хватает памяти формул.
    ExpressionLimits limits;
    limits.callMilliseconds = 60000; // 65 535 параметров в сборке с санитайзерами — не быстро
    ExpressionEngine engine(keys(), limits);
    const gameplay::FormulaValues user = fighter(10, 4, 1);
    const gameplay::FormulaScope scope{&user, &user, nullptr, {}};
    ExpressionError error;
    CHECK_FALSE(
        engine
            .evaluateChecked("(() => {\n"
                             "    const generator = (0, eval)(\"(function* (\" + \"a,\".repeat(65534) +\n"
                             "        \"a) { var x = { v: 1 }; const c = () => x; yield arguments.length; \" +\n"
                             "        \"yield c().v; })\");\n"
                             "    const it = generator();\n"
                             "    return it.next().value + it.next().value;\n"
                             "})()",
                             scope, error)
            .has_value());
    CHECK(error.message.find("SyntaxError: too many captured variables") == 0);
}

TEST_CASE("Формула: прямой eval с больше чем 65 535 переменными замыкания — SyntaxError, а не чтение за концом "
          "массива") {
    // Число переменных замыкания прямого eval усекалось до 16 бит (SEGV; правка 18 в cmake/PatchQuickJS.cmake).
    // Хватает памяти формул.
    ExpressionLimits limits;
    limits.callMilliseconds = 60000; // 65 535 параметров в сборке с санитайзерами — не быстро
    ExpressionEngine engine(keys(), limits);
    const gameplay::FormulaValues user = fighter(10, 4, 1);
    const gameplay::FormulaScope scope{&user, &user, nullptr, {}};
    ExpressionError error;
    CHECK_FALSE(
        engine
            .evaluateChecked("(() => {\n"
                             "    const inner = (0, eval)(\"(function () {\" +\n"
                             "        \"var y1 = 1, y2 = 2, y3 = 3, y4 = 4, y5 = 5, y6 = 6, y7 = 7, y8 = 8; \" +\n"
                             "        \"return function* (z,\" + \"a,\".repeat(65529) + \"a) { \" +\n"
                             "        \"yield eval('z + y1'); }; })()\");\n"
                             "    return inner(37).next().value;\n"
                             "})()",
                             scope, error)
            .has_value());
    CHECK(error.message.find("SyntaxError: too many closure variables used") == 0);
}

TEST_CASE("Формула: прямой eval в значении параметра без имён — конец области параметров, а не номер переменной") {
    // Отметка конца области параметров читалась как номер переменной 65 534 (SEGV; правка 19 в
    // cmake/PatchQuickJS.cmake).
    ExpressionEngine engine(keys());
    const gameplay::FormulaValues user = fighter(10, 4, 1);
    const gameplay::FormulaScope scope{&user, &user, nullptr, {}};
    CHECK(engine.evaluate("(() => {\n"
                          "    const g = ({} = eval(\"1\")) => 1;\n"
                          "    function h({} = eval(\"1\")) { return 3; }\n"
                          "    return g() + h();\n"
                          "})()",
                          scope) == doctest::Approx(4.0));
}

TEST_CASE("Формула: длинная подстрока — ключ свойства и описание символа, без чтения за концом копии") {
    // Атом из среза строки копировался без нуля в конце: parseFloat читал следующий символ строки (17 вместо 1,
    // heap-buffer-overflow; правка 20 в cmake/PatchQuickJS.cmake).
    ExpressionEngine engine(keys());
    const gameplay::FormulaValues user = fighter(10, 4, 1);
    const gameplay::FormulaScope scope{&user, &user, nullptr, {}};
    CHECK(engine.evaluate("(() => {\n"
                          "    const parent = \"0\".repeat(1999) + \"1\" + \"7\".repeat(1000);\n"
                          "    const slice = parent.substring(0, 2000);\n"
                          "    const holder = {};\n"
                          "    holder[slice] = 1;\n"
                          "    return parseFloat(Symbol(slice).description);\n"
                          "})()",
                          scope) == doctest::Approx(1.0));
}

TEST_CASE("Формула: Error.stackTraceLimit — объект, потом число: освобождение движка без утечки") {
    // Сеттер Error.stackTraceLimit не освобождал прежнее значение: объект, который заменили, утекал, и
    // JS_FreeRuntime в отладочной сборке падал на assert — при выходе из игры и редактора и при горячей
    // перезагрузке формул. У плагинов свойство постоянное (prepareGlobals), а формулы его меняют. Теперь
    // прежнее значение освобождается (правка 21 в cmake/PatchQuickJS.cmake). Случаи — как в тесте QuickJS-ng
    // bug858.js; valueOf, который меняет предел, пока стек ошибки его читает, — без обращения к освобождённому.
    const gameplay::FormulaValues user = fighter(10, 4, 1);
    const gameplay::FormulaScope scope{&user, &user, nullptr, {}};
    {
        ExpressionEngine engine(keys());
        CHECK(engine.evaluate("(Error.stackTraceLimit = {}, Error.stackTraceLimit = 10, 1)", scope) ==
              doctest::Approx(1.0));
    } // освобождение движка — JS_FreeRuntime
    {
        ExpressionEngine engine(keys());
        CHECK(engine.evaluate("(Error.stackTraceLimit = { valueOf() { Error.stackTraceLimit = 10; return 10; } },\n"
                              " new Error(\"e\").stack.length > 0 && Error.stackTraceLimit === 10 ? 1 : 0)",
                              scope) == doctest::Approx(1.0));
    }
}

TEST_CASE("Формула: метка или область, которой не хватило памяти, — ошибка компиляции, а не запись перед массивом") {
    // Те же места разбора, что в тесте плагинов «Метка или область, которой не хватило памяти…» (правки 26–29 в
    // cmake/PatchQuickJS.cmake): формуле хватает её 4 МБ. Формула занимает vars[1] кусков по 16 КБ и компилирует
    // функцию с тысячами меток, областей или констант: сначала кусков столько, сколько помещается, потом с каждым
    // вычислением на кусок меньше, и нехватка приходится на рост каждого массива по очереди. Каждая неудача — ошибка
    // вычисления, а движок работает дальше и освобождается без утечки.
    ExpressionLimits limits;
    limits.callMilliseconds = 60000; // сотни компиляций в сборке с санитайзерами — не быстро
    ExpressionEngine engine(keys(), limits);
    const gameplay::FormulaValues user = fighter(10, 4, 1);
    gameplay::GameState state;
    const gameplay::FormulaScope scope{&user, &user, &state, {}};
    const std::vector<std::string> sources = {
        R"js("(function (" + "[],".repeat(10000) + ") {})")js",
        R"js("(function () {" + "for (;x;x);".repeat(3000) + "})")js",
        R"js("(function () {" + "for (var k in o);".repeat(3000) + "})")js",
        R"js("(function () {" + "switch (x) { case 1: default: }".repeat(3000) + "})")js",
        R"js("(function () {" + "{ let a; }if (x) { let b; }".repeat(2000) + "})")js",
        R"js("(function () {" + "while (x);".repeat(4000) + "})")js",
        R"js("(function () {" + "(class { #a; m() { return this.#a; } });".repeat(600) + "})")js",
        R"js("(function () {" + "with (o) { x = y; }".repeat(2000) + "})")js",
        // вложенная функция — 8093-я константа: пул констант растёт на ней
        R"js("(function () {" + [...Array(8092).keys()].join(".5;") + ".5;(function () {}); })")js",
    };
    const std::string fill = "(() => {\n"
                             "    const hold = [];\n"
                             "    for (let i = 0, n = vars[1]; i < n; i++) {\n"
                             "        hold.push(new Array(1000).fill(1.5));\n"
                             "    }\n";
    const std::string probe = fill + "    return 1;\n})()";
    REQUIRE(engine.compile(probe).empty());
    for (const std::string& source : sources) {
        CAPTURE(source);
        const std::string formula = fill + "    (0, eval)(" + source + ");\n    return 1;\n})()";
        REQUIRE(engine.compile(formula).empty());
        // Сколько кусков помещается в память формул без кода eval (обе формулы уже скомпилированы и занимают
        // память): 256 кусков — вся память формул.
        int fits = 255;
        for (;; --fits) {
            REQUIRE(fits >= 0);
            state.setVariable(1, fits);
            ExpressionError error;
            if (engine.evaluateChecked(probe, scope, error).has_value()) {
                break;
            }
        }
        CHECK(fits < 255);
        // От этого числа кусков — к меньшему, пока функция не скомпилируется: неудачи теперь — только после
        // заполнения памяти.
        bool compiled = false;
        int failed = 0;
        for (int chunks = fits; chunks >= 0 && !compiled; --chunks) {
            state.setVariable(1, chunks);
            ExpressionError error;
            compiled = engine.evaluateChecked(formula, scope, error).has_value();
            failed += compiled ? 0 : 1;
        }
        CHECK(compiled);
        CHECK(failed > 0);
    }
    CHECK(engine.evaluate("user.atk + 1", scope) == doctest::Approx(11.0));
}

TEST_CASE("Формула: нехватка памяти при компиляции кода eval — переменная замыкания и константа без утечки") {
    // Те же места, что в тесте плагинов «Нехватка памяти при компиляции кода eval…» (правки 30 и 31 в
    // cmake/PatchQuickJS.cmake): формуле хватает её 4 МБ. Формула занимает буфер из vars[1] байт: сначала самый
    // длинный, какой помещается, — почти всю память формул, потом с каждым вычислением на 8 байт короче, и
    // нехватка памяти приходится на каждое выделение компиляции кода eval по очереди. Каждая неудача — ошибка
    // вычисления, потом код компилируется, а движок работает дальше и освобождается без assert в JS_FreeRuntime и
    // без утечки.
    ExpressionLimits limits;
    limits.callMilliseconds = 60000; // сотни вычислений в сборке с санитайзерами — не быстро
    ExpressionEngine engine(keys(), limits);
    const gameplay::FormulaValues user = fighter(10, 4, 1);
    gameplay::GameState state;
    const gameplay::FormulaScope scope{&user, &user, &state, {}};
    const std::string probe = "new ArrayBuffer(vars[1]).byteLength";
    const std::vector<std::string> formulas = {
        // прямой eval: a и b — переменные замыкания кода eval
        R"js((() => {
            const pad = new ArrayBuffer(vars[1]);
            const a = 1;
            const b = 2;
            return eval("(function () { return a + b; })")();
        })())js",
        R"js((() => {
            const pad = new ArrayBuffer(vars[1]);
            return (0, eval)("(function () { return tag`a${1}b`; })").length;
        })())js",
        R"js((() => {
            const pad = new ArrayBuffer(vars[1]);
            return (0, eval)("(function () { return /ab+c/g.test(x) + /d(e)f/.source; })").length;
        })())js",
    };
    REQUIRE(engine.compile(probe).empty());
    for (const std::string& formula : formulas) {
        CAPTURE(formula);
        REQUIRE(engine.compile(formula).empty());
        // Самый длинный буфер, какой помещается в память формул.
        int fits = 0;
        int fails = 4 * 1024 * 1024;
        while (fails - fits > 1) {
            const int middle = fits + ((fails - fits) / 2);
            state.setVariable(1, middle);
            ExpressionError error;
            (engine.evaluateChecked(probe, scope, error).has_value() ? fits : fails) = middle;
        }
        bool compiled = false;
        int failed = 0;
        for (int pad = fits; pad >= 0 && !compiled && failed < 5000; pad -= 8) {
            state.setVariable(1, pad);
            ExpressionError error;
            compiled = engine.evaluateChecked(formula, scope, error).has_value();
            failed += compiled ? 0 : 1;
        }
        CHECK(compiled);
        CHECK(failed > 0);
    }
    CHECK(engine.evaluate("user.atk + 1", scope) == doctest::Approx(11.0));
}
