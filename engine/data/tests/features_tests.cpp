#include <rccfrg/data/event.hpp>
#include <rccfrg/data/features.hpp>
#include <rccfrg/data/project.hpp>
#include <rccfrg/data/reflect_json.hpp>

#include <doctest/doctest.h>

#include <set>
#include <span>
#include <string>
#include <string_view>

using namespace rccfrg;
using namespace rccfrg::data;

namespace {

std::span<const std::uint8_t> bytes(std::string_view text) {
    return {reinterpret_cast<const std::uint8_t*>(text.data()), text.size()};
}

std::string project(std::string_view tail) {
    return std::string(R"({ "format": "rccfrg.project", "version": 1, "title": "Т", "tileSize": 48,
                             "start": { "map": "m", "x": 0, "y": 0 }, "player": { "sheet": "hero" })") +
           std::string(tail) + "}";
}

} // namespace

TEST_CASE("Возможности: таблица и описание типа совпадают") {
    const core::TypeInfo& type = core::typeInfo<Features>();
    REQUIRE(type.fields.size() == featureTable().size());
    std::set<std::string_view> ids;
    for (std::size_t i = 0; i < featureTable().size(); ++i) {
        const FeatureInfo& info = featureTable()[i];
        CAPTURE(info.id);
        // Поле описания с тем же именем и по тому же порядку: JSON пишется в порядке разделов «Возможности».
        CHECK(type.fields[i].name == info.id);
        CHECK(type.fields[i].attributes.omitDefault);
        CHECK(ids.insert(info.id).second);
        CHECK(findFeature(info.id) == &info);
        CHECK(info.since >= kFeaturesApiLevel);
        if (!info.needs.empty()) {
            REQUIRE(findFeature(info.needs) != nullptr);
            CHECK(findFeature(info.needs)->needs.empty()); // цепочка — в одно звено
        }
        // Флажок — тот самый член структуры (по умолчанию включено всё, кроме записи ввода — M16c).
        Features features;
        const bool byDefault = features.*(info.flag);
        CHECK(byDefault == (info.id != "inputRecording"));
        features.*(info.flag) = !byDefault;
        CHECK_FALSE(features.allEnabled());
        CHECK(std::get<bool>(type.fields[i].get(&features)) == !byDefault);
        for (const std::string_view cmd : info.commands) {
            CHECK(commandFeature(cmd) == &info);
        }
    }
    // Окна — по порядку: «Геймплей», «Технологии», «Графика».
    for (std::size_t i = 1; i < featureTable().size(); ++i) {
        CHECK(featureTable()[i - 1].area <= featureTable()[i].area);
    }
    CHECK(featureAreaId(FeatureArea::Graphics) == "graphics");
    CHECK(commandFeature("text") == nullptr);
    CHECK(commandFeature("weather")->id == "weather");
    CHECK(commandFeature("screen-flash")->id == "screenEffects");
}

TEST_CASE("Возможности: в JSON — только выключенное") {
    Features features;
    CHECK(features.allEnabled());
    CHECK(toJson(features).empty());
    features.weather = false;
    features.battle = false;
    features.inputRecording = true; // единственная выключенная по умолчанию (M16c) — пишется true
    const nlohmann::json json = toJson(features);
    CHECK(json.dump() == R"({"battle":false,"inputRecording":true,"weather":false})");

    const LoadResult<Features> back = fromJson<Features>(json, "game.rccfrg");
    REQUIRE(back.ok());
    CHECK(*back.value == features);
    // true пишется — не ошибка, но и не пишется обратно.
    const LoadResult<Features> explicitOn = fromJson<Features>(nlohmann::json::parse(R"({"dash":true})"), "g");
    REQUIRE(explicitOn.ok());
    CHECK(explicitOn.value->allEnabled());
}

TEST_CASE("Возможности: поле файла проекта") {
    // Старый проект без объекта — всё включено.
    const LoadResult<ProjectDef> old = parseProject(bytes(project("")), "game.rccfrg");
    REQUIRE_MESSAGE(old.ok(), old.error);
    CHECK(old.value->features.allEnabled());

    const LoadResult<ProjectDef> parsed = parseProject(
        bytes(project(R"(, "features": { "battle": false, "plugins": false, "laterFeature": false })")), "game.rccfrg");
    REQUIRE_MESSAGE(parsed.ok(), parsed.error);
    CHECK_FALSE(parsed.value->features.battle);
    CHECK(parsed.value->features.weather);
    // Незнакомый ключ (возможность движка новее) не мешает: о нём предупреждает «Проверка».
    CHECK(parsed.value->enabledPlugins().empty());

    const LoadResult<ProjectDef> wrong = parseProject(bytes(project(R"(, "features": { "weather": 0 })")), "g.rccfrg");
    CHECK(wrong.error.find("«features.weather»") != std::string::npos);
    const LoadResult<ProjectDef> notObject = parseProject(bytes(project(R"(, "features": [])")), "g.rccfrg");
    CHECK(notObject.error.find("«features»") != std::string::npos);
}

TEST_CASE("Возможности: без той, от которой зависят, — выключены") {
    Features features;
    CHECK(featureEnabled(features, "encounters"));
    features.battle = false;
    CHECK_FALSE(featureEnabled(features, "encounters"));
    CHECK(featureFlag(features, *findFeature("encounters"))); // свой флажок остался
    features.saves = false;
    CHECK_FALSE(featureEnabled(features, "autosave"));
    CHECK_FALSE(featureEnabled(features, "saveThumbnails"));
    features.plugins = false;
    CHECK_FALSE(featureEnabled(features, "pluginShaders"));
    CHECK_FALSE(featureEnabled(features, "unknown"));
    CHECK(setFeature(features, "battle", true));
    CHECK(featureEnabled(features, "encounters"));
    CHECK_FALSE(setFeature(features, "unknown", false));
}

TEST_CASE("Имя команды по виду — как \"cmd\" в данных") {
    const std::string_view commands[] = {
        R"({ "cmd": "text", "text": "a" })",
        R"({ "cmd": "weather", "kind": "rain", "power": 5 })",
        R"({ "cmd": "screen-tone", "red": 0, "green": 0, "blue": 0, "gray": 0, "frames": 0 })",
        R"({ "cmd": "battle", "troop": 1 })",
        R"({ "cmd": "time", "mode": "run" })",
        R"({ "cmd": "screen-filter", "shader": "a.b" })",
        R"({ "cmd": "save-menu" })",
    };
    for (const std::string_view text : commands) {
        CAPTURE(text);
        const std::string common =
            R"({ "format": "rccfrg.common-event", "version": 1, "id": 1, "trigger": "none", "commands": [ )" +
            std::string(text) + " ] }";
        const LoadResult<CommonEventDef> parsed = parseCommonEvent(bytes(common), "1.json");
        REQUIRE_MESSAGE(parsed.ok(), parsed.error);
        const EventCommand& command = parsed.value->commands[0];
        const nlohmann::json json = nlohmann::json::parse(text);
        CHECK(commandName(command) == json["cmd"].get<std::string>());
    }
}
