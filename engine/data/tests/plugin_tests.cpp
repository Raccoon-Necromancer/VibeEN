// Манифест плагина версии 2, версии и диапазоны, значения параметров и аргументов, список плагинов
// проекта (план M6c, решения 1, 4, 9).

#include <rccfrg/data/plugin.hpp>
#include <rccfrg/data/project.hpp>

#include <doctest/doctest.h>

#include <map>
#include <span>
#include <string>
#include <string_view>
#include <vector>

using namespace rccfrg::data;

namespace {

std::span<const std::uint8_t> bytes(std::string_view text) {
    return {reinterpret_cast<const std::uint8_t*>(text.data()), text.size()};
}

bool contains(const std::string& text, std::string_view part) {
    return text.find(part) != std::string::npos;
}

constexpr std::string_view kChatter = R"({
  "format": "rccfrg.plugin", "version": 2, "id": "chatter", "name": "Болтовня", "main": "main.js",
  "pluginVersion": "2.0.0", "author": "Енот", "api": 2, "engine": ">=0.1",
  "permissions": ["state"],
  "params": [
    { "id": "stepsVariable", "type": "variable", "default": 5, "label": "Переменная шагов" },
    { "id": "noRepeat", "type": "bool", "default": true },
    { "id": "chance", "type": "int", "min": 0, "max": 100, "default": 50 },
    { "id": "speed", "type": "number", "min": 0.5 },
    { "id": "hero", "type": "record", "record": "actor" },
    { "id": "jingle", "type": "file", "folder": "assets/audio/sounds/" },
    { "id": "tint", "type": "color" }
  ],
  "commands": [
    { "id": "chatter.phrase", "label": "Фраза", "description": "Случайная фраза",
      "args": [ { "id": "topic", "type": "choice", "label": "Тема",
                  "values": [ { "value": "any", "label": "любая" }, "weather", "pond" ] } ] }
  ]
})";

} // namespace

TEST_CASE("Версии и диапазоны версий") {
    CHECK(parseVersion("1.2.3") == Version{1, 2, 3});
    CHECK(parseVersion("1") == Version{1, 0, 0});
    CHECK(parseVersion("0.1") == Version{0, 1, 0});
    CHECK_FALSE(parseVersion(""));
    CHECK_FALSE(parseVersion("1.2.3.4"));
    CHECK_FALSE(parseVersion("1.x"));
    CHECK_FALSE(parseVersion("v1"));

    std::string error;
    const auto range = [&](std::string_view text) { return *parseVersionRange(text, error); };
    CHECK(range(">=1.0").contains({1, 0, 0}));
    CHECK_FALSE(range(">=1.0").contains({0, 9, 9}));
    CHECK(range(">=1.0 <2").contains({1, 9, 0}));
    CHECK_FALSE(range(">=1.0 <2").contains({2, 0, 0}));
    CHECK(range("^1.2").contains({1, 7, 0}));
    CHECK_FALSE(range("^1.2").contains({1, 1, 9}));
    CHECK_FALSE(range("^1.2").contains({2, 0, 0}));
    CHECK(range("^0.1").contains({0, 1, 5}));
    CHECK_FALSE(range("^0.1").contains({0, 2, 0}));
    CHECK(range("~1.2").contains({1, 2, 9}));
    CHECK_FALSE(range("~1.2").contains({1, 3, 0}));
    CHECK(range("~1").contains({1, 9, 0}));
    CHECK(range("1.2.0").contains({1, 2, 0}));
    CHECK_FALSE(range("1.2.0").contains({1, 2, 1}));
    CHECK(range("*").any());
    CHECK(range("").any());
    CHECK_FALSE(parseVersionRange(">=one", error));
    CHECK(contains(error, ">=one"));

    // Одни нули (M7a): растёт последняя написанная часть, как в npm — ^0 и ~0 — до 1, ^0.0 — до 0.1.
    CHECK(range("^0").contains({0, 1, 0}));
    CHECK_FALSE(range("^0").contains({1, 0, 0}));
    CHECK(range("~0").contains({0, 9, 9}));
    CHECK_FALSE(range("~0").contains({1, 0, 0}));
    CHECK(range("^0.0").contains({0, 0, 7}));
    CHECK_FALSE(range("^0.0").contains({0, 1, 0}));
    CHECK(range("^0.0.3").contains({0, 0, 3}));
    CHECK_FALSE(range("^0.0.3").contains({0, 0, 4}));
    // Части версии — до 999999: «следующая версия» не переполняет int.
    CHECK(parseVersion("999999.0.1"));
    CHECK_FALSE(parseVersion("2147483647"));
    CHECK_FALSE(parseVersionRange("^1.2147483647", error));
}

TEST_CASE("Манифест плагина версии 2") {
    const auto plugin = parsePlugin(bytes(kChatter), "plugins/chatter/plugin.json");
    REQUIRE_MESSAGE(plugin.ok(), plugin.error);
    const PluginDef& p = *plugin.value;
    CHECK(p.manifestVersion == 2);
    CHECK(p.version == "2.0.0");
    CHECK(p.author == "Енот");
    CHECK(p.api == 2);
    CHECK(p.engine.text == ">=0.1");
    CHECK(p.permissions == std::vector<std::string>{"state"});
    CHECK(p.allows("state"));
    CHECK_FALSE(p.allows("storage"));
    REQUIRE(p.params.size() == 7);
    CHECK(p.param("stepsVariable")->defaultValue == 5);
    CHECK(p.param("stepsVariable")->title() == "Переменная шагов");
    CHECK(p.param("noRepeat")->defaultValue == true);
    CHECK(p.param("speed")->defaultValue == 0.5); // без default — не ниже min
    CHECK(p.param("hero")->record == PluginRecord::Actor);
    CHECK(p.param("hero")->defaultValue == 1);
    CHECK(p.param("jingle")->folder == "assets/audio/sounds");
    CHECK(p.param("jingle")->defaultValue == "");
    CHECK(p.param("tint")->defaultValue == "#ffffff");
    const PluginCommandDef* phrase = p.command("chatter.phrase");
    REQUIRE(phrase != nullptr);
    CHECK(phrase->label == "Фраза");
    REQUIRE(phrase->args.size() == 1);
    CHECK(phrase->args[0].values.size() == 3);
    CHECK(phrase->args[0].values[0].label == "любая");
    CHECK(phrase->args[0].values[1].value == "weather");
    CHECK(phrase->args[0].defaultValue == "any");

    // Плагин уровня 1 (манифест M2c): разрешения API 1 — без объявления.
    const auto old = parsePlugin(bytes(R"({ "format": "rccfrg.plugin", "version": 1, "id": "old" })"), "plugin.json");
    REQUIRE(old.ok());
    CHECK(old.value->api == 1);
    CHECK(old.value->allows("state"));
    CHECK(old.value->allows("storage"));
    CHECK_FALSE(old.value->allows("inventory"));
}

TEST_CASE("Манифест плагина: ошибки с местом") {
    const auto error = [](std::string_view from, std::string_view to) {
        std::string text(kChatter);
        const std::size_t at = text.find(from);
        REQUIRE(at != std::string::npos);
        text.replace(at, from.size(), to);
        return parsePlugin(bytes(text), "plugin.json").error;
    };
    CHECK(contains(error(R"("default": 50)", R"("default": 500)"), "«params[2].default»"));
    CHECK(contains(error(R"("default": 50)", R"("default": 500)"), "от 0 до 100"));
    CHECK(contains(error(R"("type": "color")", R"("type": "vector")"), "неизвестный тип"));
    CHECK(contains(error(R"("permissions": ["state"])", R"("permissions": ["network"])"), "«permissions[0]»"));
    CHECK(contains(error(R"("id": "chatter.phrase")", R"("id": "phrase")"), "\"chatter.<имя>\""));
    CHECK(contains(error(R"("id": "noRepeat")", R"("id": "stepsVariable")"), "уже есть"));
    CHECK(contains(error(R"("id": "noRepeat")", R"("id": "no-repeat")"), "«params[1].id»"));
    CHECK(contains(error(R"("pluginVersion": "2.0.0")", R"("pluginVersion": "два")"), "«pluginVersion»"));
    CHECK(contains(error(R"("engine": ">=0.1")", R"("engine": "новый")"), "«engine»"));
    CHECK(contains(error(R"("record": "actor")", R"("record": "hero")"), "«params[4].record»"));
    CHECK(contains(error(R"("api": 2,)", R"("api": 2, "requires": ["chatter"],)"), "от себя"));
    // Разрешение уровня новее плагина — с какого уровня оно есть.
    CHECK(contains(error(R"("api": 2,)", R"("api": 1,)"),
                   "разрешение \"state\" появилось в API 2, а у плагина \"api\": 1"));
    // Поле «kind» (заготовка плагинов редактора, отменена 01.12.2026) разбору не мешает.
    CHECK(error(R"("api": 2,)", R"("api": 2, "kind": "editor",)").empty());
}

TEST_CASE("Манифест плагина для API новее движка: разбирается только заголовок") {
    const std::string text = R"({ "format": "rccfrg.plugin", "version": 2, "id": "future", "name": "Будущее",
        "api": )" + std::to_string(kPluginApiLevel + 1) +
                             R"(, "pluginVersion": "1.0.0",
        "permissions": ["teleport"], "params": [ { "id": "x", "type": "vector" } ] })";
    const auto plugin = parsePlugin(bytes(text), "plugin.json");
    REQUIRE_MESSAGE(plugin.ok(), plugin.error);
    CHECK(plugin.value->tooNew());
    CHECK(plugin.value->name == "Будущее");
    CHECK(plugin.value->params.empty());
    CHECK(contains(pluginCompatibility(*plugin.value, "0.1.0"), "нужен движок новее"));
}

TEST_CASE("Значения параметров и аргументов команд") {
    const auto plugin = parsePlugin(bytes(kChatter), "plugin.json");
    REQUIRE(plugin.ok());
    const PluginDef& p = *plugin.value;
    CHECK(checkPluginValue(*p.param("chance"), 100).empty());
    CHECK_FALSE(checkPluginValue(*p.param("chance"), 101).empty());
    CHECK_FALSE(checkPluginValue(*p.param("chance"), 1.5).empty());
    // Целое без знака больше LLONG_MAX — не «-1» после приведения, а число вне пределов (M7a). У «chance»
    // min 0, и -1 не прошло бы и так; разница видна у целого без min (по умолчанию INT_MIN) и с min < 0.
    const JsonDocument huge = JsonDocument::parse("18446744073709551615");
    CHECK_FALSE(checkPluginValue(*p.param("chance"), huge).empty());
    PluginField bonus;
    bonus.id = "bonus";
    bonus.type = PluginValueType::Int;
    CHECK(checkPluginValue(bonus, -1).empty());
    CHECK(contains(checkPluginValue(bonus, huge), "а не 18446744073709551615"));
    CHECK(contains(checkPluginValue(bonus, JsonDocument::parse("9223372036854775808")), "в пределах int"));
    bonus.min = -10;
    bonus.max = 10;
    CHECK(checkPluginValue(bonus, -1).empty());
    CHECK_FALSE(checkPluginValue(bonus, huge).empty());
    CHECK(checkPluginValue(*p.param("speed"), 2.5).empty());
    CHECK_FALSE(checkPluginValue(*p.param("speed"), 0.25).empty());
    CHECK(checkPluginValue(*p.param("stepsVariable"), 9999).empty());
    CHECK_FALSE(checkPluginValue(*p.param("stepsVariable"), 0).empty());
    CHECK(checkPluginValue(*p.param("jingle"), "assets/audio/sounds/ok.ogg").empty());
    CHECK(checkPluginValue(*p.param("jingle"), "").empty());
    CHECK(contains(checkPluginValue(*p.param("jingle"), "assets/audio/music/a.ogg"), "assets/audio/sounds"));
    CHECK_FALSE(checkPluginValue(*p.param("jingle"), "../secret").empty());
    CHECK(checkPluginValue(*p.param("tint"), "#ff000080").empty());
    CHECK_FALSE(checkPluginValue(*p.param("tint"), "red").empty());

    const PluginCommandDef& phrase = *p.command("chatter.phrase");
    CHECK(checkPluginArgs(phrase, nullptr).empty());
    CHECK(checkPluginArgs(phrase, JsonDocument::parse(R"({ "topic": "pond" })")).empty());
    CHECK(contains(checkPluginArgs(phrase, JsonDocument::parse(R"({ "topic": "moon" })")), "«Тема»"));
    CHECK(contains(checkPluginArgs(phrase, JsonDocument::parse(R"({ "mood": 1 })")), "«mood»"));
    CHECK_FALSE(checkPluginArgs(phrase, JsonDocument::parse("[1]")).empty());

    std::vector<std::string> errors;
    const JsonDocument params =
        resolvePluginParams(p, JsonDocument::parse(R"({ "chance": 70, "noRepeat": "да", "extra": 1 })"), &errors);
    CHECK(params["chance"] == 70);
    CHECK(params["noRepeat"] == true); // неверное — по умолчанию
    CHECK(params["stepsVariable"] == 5);
    REQUIRE(errors.size() == 2);
    CHECK(contains(errors[0], "«noRepeat»"));
    CHECK(contains(errors[1], "«extra»"));
}

TEST_CASE("Список плагинов проекта: включение, параметры, зависимости и порядок") {
    std::string text = R"({ "format": "rccfrg.project", "version": 1, "title": "t", "tileSize": 48,
        "start": { "map": "m", "x": 0, "y": 0 }, "player": { "sheet": "hero" },
        "plugins": ["chatter", { "id": "reward", "enabled": false, "params": { "bonus": 20 } }] })";
    const auto project = parseProject(bytes(text), "game.rccfrg");
    REQUIRE_MESSAGE(project.ok(), project.error);
    REQUIRE(project.value->plugins.size() == 2);
    CHECK(project.value->plugins[0].enabled);
    CHECK(project.value->plugins[0].paramsJson == "{}");
    CHECK_FALSE(project.value->plugins[1].enabled);
    CHECK(project.value->plugins[1].paramsJson == R"({"bonus":20})");
    CHECK(project.value->enabledPlugins() == std::vector<std::string>{"chatter"});
    std::string bad = text;
    const std::string params = R"({ "bonus": 20 })";
    bad.replace(bad.find(params), params.size(), "20");
    CHECK(contains(parseProject(bytes(bad), "game.rccfrg").error, "«plugins[1].params»"));

    std::map<std::string, PluginDef, std::less<>> manifests;
    const auto add = [&](std::string_view json) {
        auto parsed = parsePlugin(bytes(json), "plugin.json");
        REQUIRE_MESSAGE(parsed.ok(), parsed.error);
        manifests[parsed.value->id] = *parsed.value;
    };
    add(R"({ "format": "rccfrg.plugin", "version": 2, "id": "chatter", "pluginVersion": "2.0.0" })");
    add(R"({ "format": "rccfrg.plugin", "version": 2, "id": "reward", "pluginVersion": "1.0.0",
             "requires": [ { "id": "chatter", "version": ">=2.0" } ] })");
    add(R"({ "format": "rccfrg.plugin", "version": 2, "id": "picky", "engine": ">=9" })");
    const PluginManifests lookup = [&](std::string_view id) -> const PluginDef* {
        const auto it = manifests.find(id);
        return it == manifests.end() ? nullptr : &it->second;
    };
    std::vector<ProjectPlugin> list{{"chatter", true, "{}"}, {"reward", true, "{}"}};
    CHECK(pluginListProblem(list, 1, lookup, "0.1.0").kind == PluginProblem::None);
    list[0].enabled = false;
    CHECK(pluginListProblem(list, 1, lookup, "0.1.0").kind == PluginProblem::DisabledDependency);
    list[0].enabled = true;
    std::swap(list[0], list[1]);
    const PluginListProblem order = pluginListProblem(list, 0, lookup, "0.1.0");
    CHECK(order.kind == PluginProblem::DependencyOrder);
    CHECK(contains(order.message, "«chatter»"));
    manifests["chatter"].version = "1.5.0";
    std::swap(list[0], list[1]);
    CHECK(pluginListProblem(list, 1, lookup, "0.1.0").kind == PluginProblem::DependencyVersion);
    list.erase(list.begin());
    CHECK(pluginListProblem(list, 0, lookup, "0.1.0").kind == PluginProblem::MissingDependency);
    list.push_back({"picky", true, "{}"});
    CHECK(pluginListProblem(list, 1, lookup, "0.1.0").kind == PluginProblem::Incompatible);
    list.push_back({"ghost", false, "{}"});
    CHECK(pluginListProblem(list, 2, lookup, "0.1.0").kind == PluginProblem::NoManifest);
}

namespace {

constexpr std::string_view kGrade = R"({
  "format": "rccfrg.plugin", "version": 3, "id": "daynight-grade", "name": "Краски суток", "api": 4,
  "permissions": ["shaders"],
  "shaders": [
    { "id": "daynight-grade.grade", "label": "Краски суток", "file": "shaders/grade.frag", "kind": "filter",
      "target": "world",
      "params": [ { "id": "strength", "type": "number", "default": 1, "min": 0, "max": 1, "label": "Сила" },
                  { "id": "night", "type": "color", "default": "#3050a0" } ],
      "textures": ["shaders/grade_lut.png"] },
    { "id": "daynight-grade.shimmer", "file": "shaders/shimmer.frag", "kind": "material" },
    { "id": "daynight-grade.vignette", "file": "shaders/vignette.glsl", "target": "screen" }
  ]
})";

} // namespace

TEST_CASE("Манифест плагина версии 3: шейдеры (M13e)") {
    const auto plugin = parsePlugin(bytes(kGrade), "plugin.json");
    REQUIRE_MESSAGE(plugin.ok(), plugin.error);
    REQUIRE(plugin.value->shaders.size() == 3);
    const PluginShaderDef* grade = plugin.value->shader("daynight-grade.grade");
    REQUIRE(grade != nullptr);
    CHECK(grade->title() == "Краски суток");
    CHECK(grade->kind == PluginShaderKind::Filter);
    CHECK(grade->target == PluginShaderTarget::World);
    CHECK(grade->spvFile() == "shaders/grade.spv");
    CHECK(grade->textures == std::vector<std::string>{"shaders/grade_lut.png"});
    REQUIRE(grade->params.size() == 2);
    CHECK(grade->paramIndex("night") == 1u);
    CHECK_FALSE(grade->paramIndex("missing"));
    // Значения параметров для шейдера: число — x, цвет — RGBA, неверное — по умолчанию.
    CHECK(shaderParamValue(grade->params[0], JsonDocument(0.25))[0] == doctest::Approx(0.25));
    CHECK(shaderParamValue(grade->params[0], JsonDocument(5.0))[0] == doctest::Approx(1.0));
    const auto night = shaderParamValue(grade->params[1], JsonDocument("#ff8000"));
    CHECK(night[0] == doctest::Approx(1.0));
    CHECK(night[1] == doctest::Approx(128.0 / 255.0));
    CHECK(night[3] == doctest::Approx(1.0));
    const PluginShaderDef* shimmer = plugin.value->shader("daynight-grade.shimmer");
    REQUIRE(shimmer != nullptr);
    CHECK(shimmer->kind == PluginShaderKind::Material);
    CHECK(shimmer->title() == "daynight-grade.shimmer");
    CHECK(plugin.value->shader("daynight-grade.vignette")->target == PluginShaderTarget::Screen);
    CHECK(plugin.value->shader("daynight-grade.vignette")->spvFile() == "shaders/vignette.spv");
    CHECK(pluginOfShader("daynight-grade.grade") == "daynight-grade");
    CHECK(findPluginPermission("shaders") != nullptr);
    CHECK_FALSE(pluginPermissionDescription("shaders").empty());
}

TEST_CASE("Манифест плагина версии 3: ошибки шейдеров с местом") {
    const auto error = [](std::string_view from, std::string_view to) {
        std::string text(kGrade);
        const std::size_t at = text.find(from);
        REQUIRE(at != std::string::npos);
        text.replace(at, from.size(), to);
        return parsePlugin(bytes(text), "plugin.json").error;
    };
    CHECK(contains(error(R"("version": 3)", R"("version": 2)"), "манифеста версии 3"));
    CHECK(contains(error(R"("permissions": ["shaders"])", R"("permissions": [])"), "разрешение \"shaders\""));
    CHECK(contains(error(R"("id": "daynight-grade.grade")", R"("id": "grade")"), "«shaders[0].id»"));
    CHECK(contains(error(R"("id": "daynight-grade.shimmer")", R"("id": "daynight-grade.grade")"), "уже есть"));
    CHECK(contains(error(R"("file": "shaders/grade.frag")", R"("file": "../grade.frag")"), "«shaders[0].file»"));
    CHECK(contains(error(R"("file": "shaders/grade.frag")", R"("file": "shaders/grade.spv")"), "не .spv"));
    CHECK(contains(error(R"("kind": "material")", R"("kind": "compute")"), "«shaders[1].kind»"));
    CHECK(contains(error(R"("kind": "material")", R"("kind": "material", "target": "world")"), "«shaders[1].target»"));
    CHECK(
        contains(error(R"("type": "color", "default": "#3050a0")", R"("type": "int")"), "«shaders[0].params[1].type»"));
    CHECK(contains(error(R"(["shaders/grade_lut.png"])", R"(["a.png", "b.png", "c.png"])"), "не больше 2"));
    CHECK(contains(error(R"(["shaders/grade_lut.png"])", R"(["shaders/grade_lut.jpg"])"), "PNG"));
}

TEST_CASE("Манифест: \"features\" — нужные возможности движка, с API 5 (M14b)") {
    const auto parse = [](std::string_view json) {
        return parsePlugin({reinterpret_cast<const std::uint8_t*>(json.data()), json.size()}, "plugin.json");
    };
    const auto plugin = parse(R"({ "format": "rccfrg.plugin", "version": 2, "id": "sky", "api": 5,
        "features": ["weather", "battle"] })");
    REQUIRE_MESSAGE(plugin.ok(), plugin.error);
    CHECK(plugin.value->features == std::vector<std::string>{"weather", "battle"});
    Features features;
    CHECK(disabledPluginFeatures(*plugin.value, features).empty());
    features.battle = false;
    CHECK(disabledPluginFeatures(*plugin.value, features) == std::vector<std::string>{"battle"});

    CHECK(parse(R"({ "format": "rccfrg.plugin", "version": 2, "id": "a", "api": 4, "features": ["weather"] })")
              .error.find("«features»") != std::string::npos);
    const std::string unknown =
        parse(R"({ "format": "rccfrg.plugin", "version": 2, "id": "a", "api": 5, "features": ["rain"] })").error;
    CHECK(unknown.find("«features[0]»") != std::string::npos);
    CHECK(unknown.find("weather") != std::string::npos); // список известных
    CHECK(parse(R"({ "format": "rccfrg.plugin", "version": 2, "id": "a", "api": 5, "features": ["dash", "dash"] })")
              .error.find("«features[1]»") != std::string::npos);
    CHECK(parse(R"({ "format": "rccfrg.plugin", "version": 2, "id": "a", "api": 5, "features": "dash" })")
              .error.find("«features»") != std::string::npos);
}

TEST_CASE("Манифест: \"actions\" — действия плагина, с API 7 (M16d)") {
    const auto parse = [](std::string_view json) {
        return parsePlugin({reinterpret_cast<const std::uint8_t*>(json.data()), json.size()}, "plugin.json");
    };
    const auto plugin = parse(R"({ "format": "rccfrg.plugin", "version": 3, "id": "camera", "api": 7,
        "actions": [ { "id": "camera.snap", "label": "Снимок", "description": "Снимок кадра", "keys": ["p"],
                       "button": "back" },
                     { "id": "camera.zoom" } ] })");
    REQUIRE_MESSAGE(plugin.ok(), plugin.error);
    REQUIRE(plugin.value->actions.size() == 2);
    const PluginActionDef& snap = plugin.value->actions[0];
    CHECK(snap.id == "camera.snap");
    CHECK(snap.title() == "Снимок");
    CHECK(snap.description == "Снимок кадра");
    CHECK(snap.keys == std::vector<std::string>{"p"});
    CHECK(snap.button == "back");
    CHECK(plugin.value->action("camera.zoom") != nullptr);
    CHECK(plugin.value->action("camera.zoom")->title() == "camera.zoom");
    CHECK(plugin.value->action("camera.none") == nullptr);

    const auto error = [&](std::string_view actions, int api = 7) {
        return parse(R"({ "format": "rccfrg.plugin", "version": 3, "id": "a", "api": )" + std::to_string(api) +
                     R"(, "actions": )" + std::string(actions) + "}")
            .error;
    };
    CHECK(contains(error(R"([{ "id": "a.x" }])", 6), "«actions»"));
    CHECK(contains(error(R"([{ "id": "b.x" }])"), "«actions[0].id»"));
    CHECK(contains(error(R"([{ "id": "a.x y" }])"), "«actions[0].id»"));
    CHECK(contains(error(R"([{ "id": "a.x" }, { "id": "a.x" }])"), "«actions[1].id»"));
    CHECK(contains(error(R"([{ "id": "a.x", "keys": ["p", "o", "i"] }])"), "«actions[0].keys»"));
    CHECK(contains(error(R"([{ "id": "a.x", "keys": "p" }])"), "«actions[0].keys»"));
    std::string many = "[";
    for (std::size_t i = 0; i <= kMaxPluginActionsPerPlugin; ++i) {
        many += (i > 0 ? ", " : "") + std::string(R"({ "id": "a.x)") + std::to_string(i) + "\" }";
    }
    CHECK(contains(error(many + "]"), "«actions»"));
}
