#include <rccfrg/ui/markup.hpp>
#include <rccfrg/ui/message_window.hpp>

#include <doctest/doctest.h>

#include <string>

using namespace rccfrg;
using namespace rccfrg::ui;

namespace {

const render::Color kAccent = render::Color::rgba8(255, 215, 94);

MarkupContext context() {
    MarkupContext ctx;
    ctx.namedColor = [](std::string_view name) -> std::optional<render::Color> {
        if (name == "accent") {
            return kAccent;
        }
        return std::nullopt;
    };
    ctx.variable = [](int id) -> std::optional<std::string> { return std::to_string(id * 10); };
    ctx.translate = [](std::string_view key) -> std::optional<std::string> {
        if (key == "map.meadow") {
            return "Луговая поляна";
        }
        return std::nullopt;
    };
    return ctx;
}

bool sameColor(const render::Color& a, const render::Color& b) {
    return a.r == b.r && a.g == b.g && a.b == b.b && a.a == b.a;
}

bool hasWarning(const MarkedText& text, std::string_view part) {
    for (const std::string& warning : text.warnings) {
        if (warning.find(part) != std::string::npos) {
            return true;
        }
    }
    return false;
}

} // namespace

TEST_CASE("Разметка: обычный текст без изменений") {
    const MarkedText text = parseMarkup("Привет, мир!", context());
    CHECK(text.text == "Привет, мир!");
    CHECK(text.colors.empty());
    CHECK(text.stops.empty());
    CHECK(text.warnings.empty());
}

TEST_CASE("Разметка: цвета по имени и #rrggbb, вложенность") {
    const MarkedText text = parseMarkup("a[color=accent]b[color=#ff0000]c[/color]d[/color]e", context());
    CHECK(text.text == "abcde");
    CHECK(text.warnings.empty());
    REQUIRE(text.colors.size() == 3);
    CHECK(text.colors[0].range == TextRange{1, 2});
    CHECK(sameColor(text.colors[0].color, kAccent));
    CHECK(text.colors[1].range == TextRange{2, 3});
    CHECK(sameColor(text.colors[1].color, render::Color::rgba8(255, 0, 0)));
    CHECK(text.colors[2].range == TextRange{3, 4});
    CHECK(sameColor(text.colors[2].color, kAccent));
    CHECK_FALSE(text.colorAt(0).has_value());
    CHECK(text.colorAt(2).has_value());
    CHECK_FALSE(text.colorAt(4).has_value());
}

TEST_CASE("Разметка: обводка [outline] — цвет скина или заданный, куски по цвету и обводке (M13b)") {
    MarkupContext ctx = context();
    const render::Color skinOutline = render::Color::rgba8(42, 28, 16, 224);
    ctx.namedColor = [&](std::string_view name) -> std::optional<render::Color> {
        if (name == "accent") {
            return kAccent;
        }
        if (name == "outline") {
            return skinOutline;
        }
        return std::nullopt;
    };
    const MarkedText text =
        parseMarkup("a[outline]b[color=accent]c[/color][/outline]d[outline=#0000ff]e[/outline]", ctx);
    CHECK(text.text == "abcde");
    CHECK(text.warnings.empty());
    REQUIRE(text.outlines.size() == 2);
    CHECK(text.outlines[0].range == TextRange{1, 3});
    CHECK(sameColor(text.outlines[0].color, skinOutline));
    CHECK(text.outlines[1].range == TextRange{4, 5});
    CHECK(sameColor(text.outlines[1].color, render::Color::rgba8(0, 0, 255)));
    CHECK_FALSE(text.outlineAt(0).has_value());
    CHECK(text.outlineAt(2).has_value());
    CHECK_FALSE(text.outlineAt(3).has_value());
    // Куски для рисования: a | b | c | d | e — граница там, где меняется цвет или обводка.
    CHECK(text.pieceEnd(0, 5) == 1);
    CHECK(text.pieceEnd(1, 5) == 2);
    CHECK(text.pieceEnd(2, 5) == 3);
    CHECK(text.pieceEnd(3, 5) == 4);
    CHECK(text.pieceEnd(4, 5) == 5);
    CHECK(text.pieceEnd(1, 2) == 2);

    // Без цвета у скина — встроенный тёмный; незакрытый тег — текстом с предупреждением.
    const MarkedText plain = parseMarkup("[outline]x[/outline]", context());
    REQUIRE(plain.outlines.size() == 1);
    CHECK(plain.outlines[0].color.a > 0.5f);
    const MarkedText broken = parseMarkup("[outline]x", context());
    CHECK(broken.text == "[outline]x");
    CHECK(hasWarning(broken, "не закрыт"));
    CHECK(hasWarning(parseMarkup("[outline=зелёный]x[/outline]", context()), "неизвестный цвет"));
}

TEST_CASE("Разметка: паузы, ожидание нажатия и мгновенный фрагмент") {
    const MarkedText text = parseMarkup("Раз,[wait=30] два…[pause] [instant]три![/instant]", context());
    CHECK(text.text == "Раз, два… три!");
    REQUIRE(text.stops.size() == 2);
    CHECK(text.stops[0] == TextStop{std::string("Раз,").size(), TextStopKind::Wait, 30});
    CHECK(text.stops[1] == TextStop{std::string("Раз, два…").size(), TextStopKind::Pause, 0});
    REQUIRE(text.instant.size() == 1);
    const std::size_t three = std::string("Раз, два… ").size();
    CHECK(text.instant[0] == TextRange{three, text.text.size()});
    CHECK(text.instantEnd(three + 2) == text.text.size());
    CHECK(text.instantEnd(0) == 0);
}

TEST_CASE("Разметка: вставки переменных и строк, экранирование") {
    const MarkedText text = parseMarkup("Монет: {var:12}, место: {t:map.meadow}, скобки: [[ и {{", context());
    CHECK(text.text == "Монет: 120, место: Луговая поляна, скобки: [ и {");
    CHECK(text.warnings.empty());

    // Цвет вокруг вставки окрашивает и её.
    const MarkedText colored = parseMarkup("[color=accent]{var:1}[/color]", context());
    CHECK(colored.text == "10");
    REQUIRE(colored.colors.size() == 1);
    CHECK(colored.colors[0].range == TextRange{0, 2});
}

TEST_CASE("Разметка: ошибки выводятся как текст и попадают в предупреждения") {
    SUBCASE("незакрытый тег") {
        const MarkedText text = parseMarkup("[color=accent]жёлтый", context());
        CHECK(text.text == "[color=accent]жёлтый");
        CHECK(text.colors.empty());
        CHECK(hasWarning(text, "тег не закрыт"));
    }
    SUBCASE("закрывающий без открывающего") {
        const MarkedText text = parseMarkup("текст[/color]", context());
        CHECK(text.text == "текст[/color]");
        CHECK(hasWarning(text, "без открывающего"));
    }
    SUBCASE("лишний открывающий внутри пары") {
        const MarkedText text = parseMarkup("[color=accent]a[color=#00ff00]b[/color]", context());
        CHECK(text.text == "[color=accent]ab");
        REQUIRE(text.colors.size() == 1);
        CHECK(text.colors[0].range == TextRange{std::string("[color=accent]a").size(), text.text.size()});
    }
    SUBCASE("неизвестный тег и цвет") {
        const MarkedText text = parseMarkup("[b]жирный[/b] [color=purple]x[/color]", context());
        CHECK(text.text == "[b]жирный[/b] [color=purple]x[/color]");
        CHECK(hasWarning(text, "неизвестный тег: [b]"));
        CHECK(hasWarning(text, "неизвестный цвет: [color=purple]"));
        CHECK(hasWarning(text, "без открывающего: [/color]"));
    }
    SUBCASE("неверные пауза и вставки") {
        const MarkedText text = parseMarkup("[wait=0][wait=abc]{var:x}{t:нет}{gold}", context());
        CHECK(text.text == "[wait=0][wait=abc]{var:x}{t:нет}{gold}");
        CHECK(text.stops.empty());
        CHECK(text.warnings.size() == 5);
    }
    SUBCASE("нет закрывающей скобки") {
        const MarkedText text = parseMarkup("ой [color=accent", context());
        CHECK(text.text == "ой [color=accent");
        CHECK(hasWarning(text, "нет закрывающей"));
    }
}

TEST_CASE("Разметка: переменная по имени, персонажи, предметы, золото") {
    MarkupContext ctx = context();
    ctx.variableId = [](std::string_view name) -> std::optional<int> {
        return name == "garden_answer" ? std::optional<int>(3) : std::nullopt;
    };
    ctx.lookup = [](std::string_view key, std::string_view arg) -> std::optional<std::string> {
        if (key == "actor" && arg == "2") {
            return "Енотёнок";
        }
        if (key == "item" && arg == "1") {
            return "Морковка";
        }
        if (key == "gold" && arg.empty()) {
            return "25";
        }
        if (key == "currency" && arg.empty()) {
            return "желудей";
        }
        return std::nullopt;
    };
    const MarkedText text =
        parseMarkup("{actor:2} нашёл {item:1}! У тебя {gold} {currency}, ответ {var:garden_answer}", ctx);
    CHECK(text.text == "Енотёнок нашёл Морковка! У тебя 25 желудей, ответ 30");
    CHECK(text.warnings.empty());

    const MarkedText wrong = parseMarkup("{actor:9}{var:nope}{equip:x}", ctx);
    CHECK(wrong.text == "{actor:9}{var:nope}{equip:x}");
    CHECK(wrong.warnings.size() == 3);
}

TEST_CASE("Теги плагинов {p:имя} и {p:имя:аргумент} (M6c)") {
    struct Tags : gameplay::PluginHost {
        std::optional<std::string> runCommand(const std::string&, const std::string&,
                                              const gameplay::PluginCallContext&) override {
            return std::nullopt;
        }
        void runScript(const std::string&, const gameplay::PluginCallContext&) override {}
        std::optional<std::string> markupTag(std::string_view name, std::string_view arg) override {
            if (name == "weather") {
                return arg.empty() ? std::string("ясно") : "завтра " + std::string(arg);
            }
            return std::nullopt;
        }
    } tags;
    const gameplay::GameData game;
    const gameplay::GameState state;
    const MarkupContext ctx = makeMarkupContext(game, state, nullptr, &tags);
    CHECK(parseMarkup("Погода: {p:weather}.", ctx).text == "Погода: ясно.");
    CHECK(parseMarkup("{p:weather:дождь}", ctx).text == "завтра дождь");
    const MarkedText unknown = parseMarkup("{p:moon}", ctx);
    CHECK(unknown.text == "{p:moon}");
    CHECK(!unknown.warnings.empty());
    // Без плагинов тег показывается как текст.
    CHECK(parseMarkup("{p:weather}", makeMarkupContext(game, state, nullptr)).text == "{p:weather}");
}

TEST_CASE("Разметка: значок кнопки [key=…] (M16e) — заместитель в тексте, действие и вид значков") {
    MarkupContext ctx = context();
    ctx.actionExists = [](std::string_view action) {
        return action == "menu" || action == "ok" || action == "camera.snap";
    };
    const MarkedText text =
        parseMarkup("Нажмите [key=menu], чтобы открыть меню; [key=ok,keyboard] — [key=camera.snap]", ctx);
    CHECK(text.warnings.empty());
    REQUIRE(text.images.size() == 3);
    const std::string mark(render::kInlineObject);
    CHECK(text.text == "Нажмите " + mark + ", чтобы открыть меню; " + mark + " — " + mark);
    CHECK(text.images[0].action == "menu");
    CHECK(text.images[0].style.empty());
    CHECK(text.images[0].offset == std::string("Нажмите ").size());
    CHECK(text.images[1].action == "ok");
    CHECK(text.images[1].style == "keyboard");
    CHECK(text.images[2].action == "camera.snap");
    // Картинка — отдельный кусок строки.
    const std::size_t at = text.images[0].offset;
    CHECK(text.pieceEnd(0, text.text.size()) == at);
    CHECK(text.imageAt(at) == &text.images[0]);
    CHECK(text.pieceEnd(at, text.text.size()) == at + mark.size());
    CHECK(text.imageAt(0) == nullptr);

    // Внутри цвета заместитель — того же цвета; неизвестное действие и вид — текстом с предупреждением.
    const MarkedText colored = parseMarkup("[color=accent][key=ok][/color]", ctx);
    REQUIRE(colored.images.size() == 1);
    REQUIRE(colored.colorAt(0).has_value());
    const MarkedText unknown = parseMarkup("[key=jump] [key=ok,sega] [key=]", ctx);
    CHECK(unknown.images.empty());
    CHECK(unknown.text == "[key=jump] [key=ok,sega] [key=]");
    CHECK(hasWarning(unknown, "неизвестное действие: [key=jump]"));
    CHECK(hasWarning(unknown, "неизвестный вид значков"));
    // Без проверки действий (контекст без actionExists) — любое непустое.
    CHECK(parseMarkup("[key=jump]", context()).images.size() == 1);
}
