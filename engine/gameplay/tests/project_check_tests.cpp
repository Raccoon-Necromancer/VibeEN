// Проверка проекта по файлам (M5c): исправное демо — без ошибок; ошибка в одном файле находится с
// путём до поля, остальное разбирается; раздел с ошибкой берётся из прошлой загрузки.

#include <rccfrg/core/message.hpp>
#include <rccfrg/data/json_writer.hpp>
#include <rccfrg/data/plugin.hpp>
#include <rccfrg/gameplay/asset_refs.hpp>
#include <rccfrg/gameplay/project_check.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <string>

using namespace rccfrg;

namespace {

const std::string kProject = std::string(RCCFRG_DEMO_DIR) + "/game.rccfrg";

std::vector<std::uint8_t> bytesOf(const std::string& text) {
    return {text.begin(), text.end()};
}

// Файлы демо с диска, кроме подменённых (nullopt — файла нет).
struct DemoFiles {
    std::map<std::string, std::optional<std::string>> overrides;

    [[nodiscard]] gameplay::ProjectFiles source() const {
        const gameplay::ProjectFiles disk = gameplay::diskFiles(data::ProjectPaths::fromProjectFile(kProject));
        return [this, disk](const std::string& path) -> std::optional<std::vector<std::uint8_t>> {
            if (const auto it = overrides.find(path); it != overrides.end()) {
                if (!it->second) {
                    return std::nullopt;
                }
                return bytesOf(*it->second);
            }
            return disk(path);
        };
    }

    // Документ файла демо, правка change и подмена.
    template <typename Change> void edit(const std::string& path, Change&& change) {
        const gameplay::ProjectFiles disk = gameplay::diskFiles(data::ProjectPaths::fromProjectFile(kProject));
        const std::optional<std::vector<std::uint8_t>> bytes = disk(path);
        REQUIRE(bytes);
        std::string error;
        std::optional<data::JsonDocument> document = data::parseJsonDocument(*bytes, error);
        REQUIRE_MESSAGE(document, error);
        change(*document);
        overrides[path] = data::writeJson(*document, data::jsonStyleForPath(path));
    }
};

std::string describe(const std::vector<gameplay::ProjectIssue>& issues) {
    std::string text;
    for (const gameplay::ProjectIssue& issue : issues) {
        text += issue.message + "\n";
    }
    return text;
}

} // namespace

TEST_CASE("проверка проекта: демо без ошибок, всё загружено") {
    const DemoFiles files;
    const gameplay::ProjectData data = gameplay::checkProject(kProject, files.source());
    INFO(describe(data.issues));
    CHECK(data.issues.empty());
    CHECK(!data.game.database.actors.empty());
    CHECK(!data.game.maps.maps.empty());
    CHECK(!data.game.commonEvents.empty());
    CHECK(data.warnings.empty()); // всё включено — предупреждений нет (M14b)
}

TEST_CASE("проверка проекта: где используются выключенные возможности — предупреждения, не ошибки (M14b)") {
    DemoFiles files;
    files.edit("game.rccfrg", [](data::JsonDocument& project) {
        project["features"] = data::JsonDocument::object({{"battle", false}, {"weather", false}, {"rain", false}});
    });
    const gameplay::ProjectData data = gameplay::checkProject(kProject, files.source());
    INFO(describe(data.warnings));
    CHECK(data.issues.empty()); // ошибок нет: игра загружается
    const auto has = [&](std::string_view file, std::string_view field, std::string_view text) {
        return std::any_of(data.warnings.begin(), data.warnings.end(), [&](const gameplay::ProjectIssue& warning) {
            return warning.file == file && warning.field == field && warning.message.find(text) != std::string::npos;
        });
    };
    // Незнакомый ключ — его выключатель не действует.
    CHECK(has("game.rccfrg", "features.rain", "неизвестная возможность «rain»"));
    // «Награде за бой» нужен бой; встречи луга — без боя их нет (называется бой).
    CHECK(has("game.rccfrg", "plugins[1]", "нужна выключенная возможность «Бой»"));
    CHECK(has("data/maps/meadow.json", "encounters", "«Бой»"));
    // Команды «Погода» и «Бой» на лугу — с местом до команды.
    const std::size_t weather =
        static_cast<std::size_t>(std::count_if(data.warnings.begin(), data.warnings.end(), [](const auto& warning) {
            return warning.message.find("команда \"weather\"") != std::string::npos;
        }));
    CHECK(weather >= 2);
    CHECK(std::any_of(data.warnings.begin(), data.warnings.end(), [](const gameplay::ProjectIssue& warning) {
        return warning.field.starts_with("events[") && warning.message.find("команда \"battle\"") != std::string::npos;
    }));
    // Частицы включены — о них предупреждений нет.
    CHECK_FALSE(std::any_of(data.warnings.begin(), data.warnings.end(), [](const gameplay::ProjectIssue& warning) {
        return warning.message.find("«Частицы»") != std::string::npos;
    }));
}

TEST_CASE("проверка проекта: позиционный звук выключен — источник страницы и «Звук» с позицией (M15b)") {
    DemoFiles files;
    files.edit("game.rccfrg", [](data::JsonDocument& project) {
        project["features"] = data::JsonDocument::object({{"positionalSound", false}});
    });
    files.edit("data/maps/house.json", [](data::JsonDocument& map) {
        data::JsonDocument& page = map["events"][0]["pages"][0];
        page["sound"] = data::JsonDocument::parse(R"({ "file": "assets/audio/ambience/wind.ogg", "radius": 4 })");
        page["commands"].push_back(data::JsonDocument::parse(
            R"({ "cmd": "play-sound", "file": "assets/audio/sounds/ok.ogg", "target": "this" })"));
    });
    files.edit("data/database/system.json", [](data::JsonDocument& system) {
        system["footsteps"] =
            data::JsonDocument::parse(R"([ { "tag": 0, "file": "assets/audio/sounds/missing-step.ogg" } ])");
    });
    const gameplay::ProjectData data = gameplay::checkProject(kProject, files.source());
    INFO(describe(data.warnings));
    INFO(describe(data.issues));
    const auto has = [](const std::vector<gameplay::ProjectIssue>& list, std::string_view file, std::string_view field,
                        std::string_view text) {
        return std::any_of(list.begin(), list.end(), [&](const gameplay::ProjectIssue& issue) {
            return issue.file == file && issue.field == field && issue.message.find(text) != std::string::npos;
        });
    };
    CHECK(has(data.warnings, "data/maps/house.json", "events[0].pages[0].sound", "«Позиционный звук»"));
    CHECK(std::any_of(data.warnings.begin(), data.warnings.end(), [](const gameplay::ProjectIssue& warning) {
        return warning.field.ends_with(".target") && warning.message.find("«Позиционный звук»") != std::string::npos;
    }));
    // Файл звука шага проверяется, как любая ссылка.
    REQUIRE(data.issues.size() == 1);
    CHECK(has(data.issues, "data/database/system.json", "footsteps[0].file", "missing-step.ogg"));
}

TEST_CASE("проверка проекта: путь до поля — отдельно от текста, и с таблицей сообщений на другом языке") {
    DemoFiles files;
    files.edit("data/database/items.json",
               [](data::JsonDocument& items) { items["items"][1]["effects"][0]["type"] = "fly-away"; });
    auto table = std::make_shared<core::MessageTable>();
    (*table)["data.inFileField"] = "{0}: field \"{1}\": {2}";
    (*table)["db.effectType"] = "expected one of: {0}";
    core::setMessageTable(table);
    const gameplay::ProjectData data = gameplay::checkProject(kProject, files.source());
    core::setMessageTable(nullptr);
    REQUIRE(!data.issues.empty());
    const gameplay::ProjectIssue& issue = data.issues.front();
    CHECK(issue.file == "data/database/items.json");
    CHECK(issue.field == "items[1].effects[0].type");
    CHECK(issue.message.starts_with("data/database/items.json: field \"items[1].effects[0].type\": expected one of: "));
}

TEST_CASE("проверка проекта: ошибка раздела БД — с путём, остальные разделы на месте") {
    DemoFiles files;
    files.edit("data/database/items.json",
               [](data::JsonDocument& items) { items["items"][1]["effects"][0]["type"] = "fly-away"; });
    const gameplay::ProjectData data = gameplay::checkProject(kProject, files.source());
    INFO(describe(data.issues));
    REQUIRE(data.issues.size() >= 1);
    const gameplay::ProjectIssue& issue = data.issues.front();
    CHECK(issue.file == "data/database/items.json");
    CHECK(issue.field == "items[1].effects[0].type");
    CHECK(issue.message.starts_with("data/database/items.json: поле «items[1].effects[0].type»"));
    // Раздел с ошибкой пуст, остальные загружены.
    CHECK(data.game.database.items.empty());
    CHECK(!data.game.database.actors.empty());
    CHECK(!data.game.database.skills.empty());

    SUBCASE("раздел с ошибкой — из прошлой загрузки") {
        const gameplay::ProjectData clean = gameplay::checkProject(kProject, DemoFiles{}.source());
        const gameplay::ProjectData again = gameplay::checkProject(kProject, files.source(), {}, &clean.game);
        CHECK(again.game.database.items.size() == clean.game.database.items.size());
        CHECK(!again.issues.empty());
    }
}

TEST_CASE("проверка проекта: ошибка команды события карты — путь до команды") {
    DemoFiles files;
    files.edit("data/maps/meadow.json", [](data::JsonDocument& map) {
        map["events"][0]["pages"][0]["commands"].push_back(
            data::JsonDocument::parse(R"({ "cmd": "change-items", "item": 999 })"));
    });
    const gameplay::ProjectData data = gameplay::checkProject(kProject, files.source());
    INFO(describe(data.issues));
    REQUIRE(data.issues.size() == 1);
    const gameplay::ProjectIssue& issue = data.issues.front();
    CHECK(issue.file == "data/maps/meadow.json");
    CHECK(issue.field.starts_with("events[0].pages[0].commands["));
    // Карта не мешает остальному: база данных и другие карты в порядке.
    CHECK(!data.game.database.items.empty());
}

TEST_CASE("проверка проекта: ссылки на общие события — у навыков и в командах call-common (M7a)") {
    DemoFiles files;
    files.edit("data/maps/meadow.json", [](data::JsonDocument& map) {
        map["events"][0]["pages"][0]["commands"].push_back(
            data::JsonDocument::parse(R"({ "cmd": "if", "cond": { "switch": 1 },
                "then": [ { "cmd": "call-common", "id": 77 } ] })"));
    });
    files.edit("data/database/skills.json", [](data::JsonDocument& skills) {
        skills["skills"][0]["effects"] = data::JsonDocument::parse(R"([ { "type": "common-event", "id": 78 } ])");
    });
    const gameplay::ProjectData data = gameplay::checkProject(kProject, files.source());
    const std::string text = describe(data.issues);
    INFO(text);
    CHECK(text.find("call-common — общего события 77 нет") != std::string::npos);
    CHECK(text.find("skills[0].effects[0].id»: общего события 78 нет") != std::string::npos);
}

TEST_CASE("проверка проекта: плагины — манифест, зависимости, параметры, аргументы команд (M6c)") {
    DemoFiles files;
    files.overrides["plugins/chatter/plugin.json"] = R"({ "format": "rccfrg.plugin", "version": 2, "id": "chatter",
        "name": "Болтовня", "pluginVersion": "2.0.0", "api": 2,
        "params": [ { "id": "stepsVariable", "type": "variable", "default": 5 },
                    { "id": "hero", "type": "record", "record": "actor" } ],
        "commands": [ { "id": "chatter.phrase", "label": "Фраза",
                        "args": [ { "id": "topic", "type": "choice", "values": ["any", "pond"] } ] } ] })";
    files.overrides["plugins/reward/plugin.json"] = R"({ "format": "rccfrg.plugin", "version": 2, "id": "reward",
        "name": "Награда", "pluginVersion": "1.0.0", "requires": [ { "id": "chatter", "version": ">=2" } ] })";
    files.overrides["plugins/reward/main.js"] = "";
    // «Краски суток» (M13e) — всегда в конце списка: на её шейдер ссылается материал сундука в доме.
    const auto setPlugins = [&](const char* json) {
        files.edit("game.rccfrg", [json](data::JsonDocument& project) {
            project["plugins"] = data::JsonDocument::parse(json);
            project["plugins"].push_back("daynight-grade");
        });
    };

    SUBCASE("всё в порядке") {
        setPlugins(R"(["chatter", { "id": "reward", "enabled": true }])");
        const gameplay::ProjectData data = gameplay::checkProject(kProject, files.source());
        INFO(describe(data.issues));
        CHECK(data.issues.empty());
        REQUIRE(data.game.plugin("chatter") != nullptr);
        CHECK(data.game.plugin("chatter")->version == "2.0.0");
    }
    SUBCASE("зависимость выключена и загружается позже") {
        setPlugins(R"([{ "id": "reward" }, { "id": "chatter", "enabled": false }])");
        gameplay::ProjectData data = gameplay::checkProject(kProject, files.source());
        INFO(describe(data.issues));
        REQUIRE(!data.issues.empty());
        CHECK(data.issues.front().field == "plugins[0]");
        CHECK(data.issues.front().message.find("выключен") != std::string::npos);
        setPlugins(R"([{ "id": "reward" }, "chatter"])");
        data = gameplay::checkProject(kProject, files.source());
        REQUIRE(!data.issues.empty());
        CHECK(data.issues.front().message.find("загружается позже") != std::string::npos);
    }
    SUBCASE("параметры: неверное значение и записи БД нет") {
        setPlugins(R"([{ "id": "chatter", "params": { "stepsVariable": 0 } }])");
        gameplay::ProjectData data = gameplay::checkProject(kProject, files.source());
        REQUIRE(data.issues.size() == 1);
        CHECK(data.issues.front().field == "plugins[0].params");
        setPlugins(R"([{ "id": "chatter", "params": { "hero": 99 } }])");
        data = gameplay::checkProject(kProject, files.source());
        REQUIRE(data.issues.size() == 1);
        CHECK(data.issues.front().message.find("записи 99 нет") != std::string::npos);
    }
    SUBCASE("команда плагина: аргумент и выключенный плагин — с местом команды") {
        setPlugins(R"(["chatter"])");
        files.edit("data/maps/meadow.json", [](data::JsonDocument& map) {
            map["events"][0]["pages"][0]["commands"].push_back(data::JsonDocument::parse(
                R"({ "cmd": "plugin", "id": "chatter.phrase", "args": { "topic": "moon" } })"));
        });
        gameplay::ProjectData data = gameplay::checkProject(kProject, files.source());
        INFO(describe(data.issues));
        REQUIRE(data.issues.size() == 1);
        CHECK(data.issues.front().file == "data/maps/meadow.json");
        CHECK(data.issues.front().field.starts_with("events[0].pages[0].commands["));
        CHECK(data.issues.front().message.find("moon") == std::string::npos);
        CHECK(data.issues.front().message.find("одно из значений: any, pond") != std::string::npos);
        setPlugins(R"([{ "id": "chatter", "enabled": false }])");
        data = gameplay::checkProject(kProject, files.source());
        REQUIRE(!data.issues.empty());
        CHECK(data.issues.front().message.find("выключен") != std::string::npos);
    }
    SUBCASE("плагина нет в папке plugins") {
        setPlugins(R"(["chatter", "ghost"])");
        const gameplay::ProjectData data = gameplay::checkProject(kProject, files.source());
        REQUIRE(data.issues.size() == 1);
        CHECK(data.issues.front().field == "plugins[1]");
    }
}

TEST_CASE("проверка проекта: шейдеры плагинов — фильтр экрана и материал страницы (M13e)") {
    DemoFiles files;
    // Команда «Фильтр экрана» на лугу.
    const auto addFilter = [&](const char* command) {
        files.edit("data/maps/meadow.json", [command](data::JsonDocument& map) {
            map["events"][0]["pages"][0]["commands"].push_back(data::JsonDocument::parse(command));
        });
    };
    // Материал сундука в доме (событие 5, страница «закрыт»).
    const auto setMaterial = [&](const char* material) {
        files.edit("data/maps/house.json", [material](data::JsonDocument& map) {
            for (data::JsonDocument& event : map["events"]) {
                if (event["id"] == 5) {
                    event["pages"][0]["material"] = data::JsonDocument::parse(material);
                }
            }
        });
    };
    const auto issuesOf = [&]() {
        const gameplay::ProjectData data = gameplay::checkProject(kProject, files.source());
        return data.issues;
    };

    SUBCASE("всё в порядке") {
        addFilter(R"({ "cmd": "screen-filter", "shader": "daynight-grade.grade", "params": { "strength": 0.5 } })");
        const auto issues = issuesOf();
        INFO(describe(issues));
        CHECK(issues.empty());
    }
    SUBCASE("фильтр экрана: шейдера нет, не тот вид, нет параметра, неверное значение") {
        const std::pair<const char*, const char*> cases[] = {
            {R"({ "cmd": "screen-filter", "shader": "daynight-grade.sepia" })", "нет в манифесте плагина"},
            {R"({ "cmd": "screen-filter", "shader": "daynight-grade.shimmer" })", "— не фильтр"},
            {R"({ "cmd": "screen-filter", "shader": "daynight-grade.grade", "params": { "gamma": 2 } })",
             "параметра «gamma» нет"},
            {R"({ "cmd": "screen-filter", "shader": "daynight-grade.grade", "params": { "strength": 7 } })",
             "«strength»"},
            {R"({ "cmd": "screen-filter", "shader": "ghost.tint" })", "нет в списке плагинов"},
            {R"({ "cmd": "screen-filter", "shader": "tint" })", "не объявляет ни один плагин"},
        };
        for (const auto& [command, expected] : cases) {
            files.overrides.clear();
            addFilter(command);
            const auto issues = issuesOf();
            INFO(command);
            INFO(describe(issues));
            REQUIRE(issues.size() == 1);
            CHECK(issues.front().file == "data/maps/meadow.json");
            CHECK(issues.front().field.starts_with("events[0].pages[0].commands["));
            CHECK(issues.front().message.find("фильтр экрана: ") != std::string::npos);
            CHECK(issues.front().message.find(expected) != std::string::npos);
        }
    }
    SUBCASE("материал страницы: фильтр вместо материала, плагин выключен") {
        setMaterial(R"({ "shader": "daynight-grade.grade" })");
        auto issues = issuesOf();
        INFO(describe(issues));
        REQUIRE(issues.size() == 1);
        CHECK(issues.front().file == "data/maps/house.json");
        CHECK(issues.front().field.ends_with("pages[0].material"));
        CHECK(issues.front().message.find("материал: шейдер \"daynight-grade.grade\" — не материал") !=
              std::string::npos);

        files.overrides.clear();
        files.edit("game.rccfrg", [](data::JsonDocument& project) {
            for (data::JsonDocument& plugin : project["plugins"]) {
                if (plugin == "daynight-grade") {
                    plugin = data::JsonDocument::parse(R"({ "id": "daynight-grade", "enabled": false })");
                }
            }
        });
        issues = issuesOf();
        INFO(describe(issues));
        REQUIRE(!issues.empty());
        CHECK(std::any_of(issues.begin(), issues.end(), [](const gameplay::ProjectIssue& issue) {
            return issue.file == "data/maps/house.json" && issue.message.find("выключен") != std::string::npos;
        }));
    }
}

TEST_CASE("проверка проекта: ссылки между разделами (validateDatabase) и ошибка JSON") {
    DemoFiles files;
    files.edit("data/database/actors.json", [](data::JsonDocument& actors) { actors["actors"][0]["class"] = 77; });
    files.overrides["data/database/troops.json"] = std::string("{ \"format\": ");
    gameplay::ProjectData data = gameplay::checkProject(kProject, files.source());
    INFO(describe(data.issues));
    // Пока группы не разбираются, ссылки между разделами не проверяются (иначе посыпались бы
    // ошибки ссылок на пустой раздел); карта со встречами ссылается на пустой раздел — тоже ошибка.
    REQUIRE(data.issues.size() == 2);
    CHECK(data.issues[0].file == "data/database/troops.json");
    CHECK(data.issues[0].field.empty());
    CHECK(data.issues[1].file == "data/maps/meadow.json");

    SUBCASE("с прошлой загрузкой раздел групп — последний исправный, карта в порядке") {
        const gameplay::ProjectData clean = gameplay::checkProject(kProject, DemoFiles{}.source());
        DemoFiles broken;
        broken.overrides["data/database/troops.json"] = std::string("{ \"format\": ");
        const gameplay::ProjectData again = gameplay::checkProject(kProject, broken.source(), {}, &clean.game);
        REQUIRE(again.issues.size() == 1);
        CHECK(again.issues[0].file == "data/database/troops.json");
    }

    files.overrides.erase("data/database/troops.json");
    data = gameplay::checkProject(kProject, files.source());
    REQUIRE(data.issues.size() == 1);
    CHECK(data.issues[0].file == "data/database/actors.json");
    CHECK(data.issues[0].field == "actors[0].class");
    CHECK(data.game.database.actors.front().classId == 77); // данные раздела есть — их правит редактор
}

TEST_CASE("проверка проекта: нет обязательного файла, стартовой карты, файла карты") {
    DemoFiles files;
    files.overrides["data/strings/ru.json"] = std::nullopt;
    files.edit("game.rccfrg", [](data::JsonDocument& project) { project["start"]["map"] = "nowhere"; });
    files.edit("data/maps/index.json", [](data::JsonDocument& index) {
        index["maps"].push_back(data::JsonDocument::parse(R"({ "id": "ghost", "file": "ghost.json" })"));
    });
    const gameplay::ProjectData data = gameplay::checkProject(kProject, files.source());
    INFO(describe(data.issues));
    REQUIRE(data.issues.size() == 3);
    CHECK(data.issues[0].file == "data/strings/ru.json");
    CHECK(data.issues[1].file == "game.rccfrg");
    CHECK(data.issues[1].field == "start.map");
    CHECK(data.issues[2].file == "data/maps/ghost.json");
}

TEST_CASE("проверка проекта: формулы — через проверку модуля script") {
    const DemoFiles files;
    const gameplay::ProjectData data =
        gameplay::checkProject(kProject, files.source(), [](const data::Database& database) {
            CHECK(!database.skills.empty());
            return data::fieldIssue("data/database/skills.json", "skills[0].damage.formula", "ошибка");
        });
    REQUIRE(data.issues.size() == 1);
    CHECK(data.issues[0].file == "data/database/skills.json");
    CHECK(data.issues[0].field == "skills[0].damage.formula");
}

TEST_CASE("loadGameData: демо загружается через проверку по файлам") {
    const data::LoadResult<gameplay::GameData> game = gameplay::loadGameData(kProject);
    INFO(game.error);
    CHECK(game.ok());
}

TEST_CASE("ссылки на файлы (M6d): все поля демо с местом, проверка без ошибок") {
    const DemoFiles files;
    const gameplay::ProjectData data = gameplay::loadProjectData(kProject, files.source());
    REQUIRE(data.issues.empty());
    const std::vector<gameplay::AssetRef> refs = gameplay::collectAssetRefs(data.game, files.source());
    const auto has = [&](const std::string& path, const std::string& file, const std::string& field) {
        return std::any_of(refs.begin(), refs.end(), [&](const gameplay::AssetRef& ref) {
            return ref.path == path && ref.file == file && ref.field == field;
        });
    };
    CHECK(has("assets/fonts/Inter-Regular.ttf", "game.rccfrg", "font"));
    CHECK(has("assets/characters/hero.png", "game.rccfrg", "player.sheet"));
    CHECK(has("assets/characters/hero.meta.json", "game.rccfrg", "player.sheet"));
    CHECK(has("assets/system/window.png", "assets/system/window.meta.json", "image"));
    CHECK(has("assets/audio/music/house.ogg", "data/maps/house.json", "music"));
    CHECK(has("assets/system/icons.png", "data/database/system.json", "icons.image"));
    CHECK(has("assets/tilesets/field.png", "data/tilemaps/field.json", "images[0].path"));
    // Звук события анимации и графика страницы события карты — с путём до поля.
    CHECK(std::any_of(refs.begin(), refs.end(), [](const gameplay::AssetRef& ref) {
        return ref.file == "data/database/animations.json" && ref.field.find(".events[") != std::string::npos &&
               ref.kind == gameplay::AssetKind::Audio;
    }));
    CHECK(std::any_of(refs.begin(), refs.end(), [](const gameplay::AssetRef& ref) {
        return ref.file == "data/maps/meadow.json" && ref.field.ends_with(".graphic.sheet");
    }));
    std::vector<gameplay::ProjectIssue> issues;
    gameplay::checkAssetRefs(data.game, refs, issues);
    CHECK_MESSAGE(issues.empty(), describe(issues));

    CHECK(gameplay::validAssetPath("assets/system/icon.png"));
    CHECK_FALSE(gameplay::validAssetPath("/assets/icon.png"));
    CHECK_FALSE(gameplay::validAssetPath("assets\\icon.png"));
    CHECK_FALSE(gameplay::validAssetPath("assets/../icon.png"));
    CHECK_FALSE(gameplay::validAssetPath("./assets/icon.png"));
    CHECK_FALSE(gameplay::validAssetPath("C:/icon.png"));
    CHECK_FALSE(gameplay::validAssetPath("assets/"));
}

TEST_CASE("ссылки на файлы (M6d): нет файла, другой регистр, не тот вид, команда события") {
    DemoFiles files;
    files.edit("data/database/enemies.json", [](data::JsonDocument& db) {
        db["enemies"][0]["image"] = "assets/enemies/nope.png";
        db["enemies"][1]["image"] = "assets/Enemies/" + db["enemies"][1]["image"].get<std::string>().substr(15);
        db["enemies"][2]["image"] = "assets/audio/sounds/ok.ogg";
    });
    files.edit("data/maps/house.json", [](data::JsonDocument& map) {
        map["events"][0]["pages"][0]["commands"].push_back(
            data::JsonDocument::parse(R"({ "cmd": "play-sound", "file": "assets/audio/sounds/missing.ogg" })"));
    });
    files.edit("game.rccfrg", [](data::JsonDocument& project) { project["icon"] = "assets\\system\\title.png"; });
    const gameplay::ProjectData data = gameplay::checkProject(kProject, files.source());
    INFO(describe(data.issues));
    REQUIRE(data.issues.size() == 5);
    const auto find = [&](const std::string& field) -> const gameplay::ProjectIssue* {
        for (const gameplay::ProjectIssue& issue : data.issues) {
            if (issue.field == field) {
                return &issue;
            }
        }
        return nullptr;
    };
    const gameplay::ProjectIssue* missing = find("enemies[0].image");
    REQUIRE(missing != nullptr);
    CHECK(missing->file == "data/database/enemies.json");
    CHECK(missing->message.find("файла assets/enemies/nope.png нет") != std::string::npos);
    const gameplay::ProjectIssue* wrongCase = find("enemies[1].image");
    REQUIRE(wrongCase != nullptr);
    CHECK(wrongCase->message.find("есть assets/enemies/") != std::string::npos);
    CHECK(wrongCase->message.find("регистр букв") != std::string::npos);
    const gameplay::ProjectIssue* wrongKind = find("enemies[2].image");
    REQUIRE(wrongKind != nullptr);
    CHECK(wrongKind->message.find("не картинка PNG") != std::string::npos);
    const gameplay::ProjectIssue* icon = find("icon");
    REQUIRE(icon != nullptr);
    CHECK(icon->file == "game.rccfrg");
    CHECK(icon->message.find("не от корня проекта") != std::string::npos);
    bool command = false;
    for (const gameplay::ProjectIssue& issue : data.issues) {
        if (issue.file == "data/maps/house.json") {
            command = issue.field.starts_with("events[0].pages[0].commands[") && issue.field.ends_with("].file");
        }
    }
    CHECK(command);
}

TEST_CASE("ссылки на файлы (M15a, M15d): звук узнаётся по содержимому — Ogg, WAV, MP3, FLAC, MIDI") {
    const auto bytes = [](std::initializer_list<int> list) {
        std::vector<std::uint8_t> out;
        for (const int b : list) {
            out.push_back(static_cast<std::uint8_t>(b));
        }
        return out;
    };
    CHECK(gameplay::looksLikeAudio(bytes({'O', 'g', 'g', 'S', 0})));
    CHECK(gameplay::looksLikeAudio(bytes({'R', 'I', 'F', 'F', 0, 0, 0, 0, 'W', 'A', 'V', 'E'})));
    CHECK(gameplay::looksLikeAudio(bytes({'f', 'L', 'a', 'C', 0, 0, 0, 34})));
    CHECK(gameplay::looksLikeAudio(bytes({'I', 'D', '3', 3, 0})));
    CHECK(gameplay::looksLikeAudio(bytes({0xff, 0xfb, 0x90, 0x64}))); // MPEG-1, слой III
    CHECK(gameplay::looksLikeAudio(bytes({0xff, 0xf3, 0x40, 0xc4}))); // MPEG-2, слой III
    CHECK(gameplay::looksLikeAudio(bytes({'M', 'T', 'h', 'd', 0, 0, 0, 6})));
    CHECK_FALSE(gameplay::looksLikeAudio(bytes({0xff, 0xe1, 0x00, 0x00}))); // слой «00» — не кадр
    CHECK_FALSE(gameplay::looksLikeAudio(bytes({'R', 'I', 'F', 'F', 0, 0, 0, 0, 'A', 'V', 'I', ' '})));
    CHECK_FALSE(gameplay::looksLikeAudio(bytes({0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n'})));
    CHECK_FALSE(gameplay::looksLikeAudio(bytes({})));
    // PNG вместо музыки карты — ошибка «не звук».
    DemoFiles files;
    files.edit("data/maps/house.json", [](data::JsonDocument& map) { map["music"] = "assets/system/window.png"; });
    const gameplay::ProjectData data = gameplay::checkProject(kProject, files.source());
    INFO(describe(data.issues));
    REQUIRE(data.issues.size() == 1);
    CHECK(data.issues.front().message.find("не звук Ogg Vorbis, WAV, MP3, FLAC или MIDI") != std::string::npos);
}

TEST_CASE("ссылки на файлы (M15b): метаданные звука — вторая ссылка, разбор и петля внутри звука") {
    // Папка-проект во временном каталоге: звук (тон из тестов модуля audio) и его метаданные.
    const std::filesystem::path root = std::filesystem::temp_directory_path() / "rccfrg-sound-meta-check";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root / "assets/audio/music");
    std::filesystem::copy_file(std::filesystem::path(RCCFRG_TEST_AUDIO_DATA_DIR) / "tone.flac",
                               root / "assets/audio/music/song.flac");
    const auto write = [&](const std::string& path, std::string_view text) {
        std::ofstream(root / path, std::ios::binary) << text;
    };
    const gameplay::ProjectFiles files = gameplay::diskFiles(data::ProjectPaths(root.string() + "/"));
    gameplay::GameData game;
    game.paths = data::ProjectPaths(root.string() + "/");
    game.project.titleScreen.music = "assets/audio/music/song.flac";
    const auto check = [&] {
        std::vector<gameplay::ProjectIssue> issues;
        gameplay::checkAssetRefs(game, gameplay::collectAssetRefs(game, files), issues);
        return issues;
    };
    // Без метаданных — одна ссылка, ошибок нет.
    std::vector<gameplay::AssetRef> refs = gameplay::collectAssetRefs(game, files);
    REQUIRE(refs.size() == 1);
    CHECK(check().empty());
    // С метаданными — вторая ссылка с тем же местом; петля внутри файла — в порядке.
    write("assets/audio/music/song.meta.json",
          R"({ "format": "rccfrg.sound", "version": 1, "loop": { "start": 100, "length": 1000 } })");
    refs = gameplay::collectAssetRefs(game, files);
    REQUIRE(refs.size() == 2);
    CHECK(refs[1].path == "assets/audio/music/song.meta.json");
    CHECK(refs[1].kind == gameplay::AssetKind::SoundMeta);
    CHECK(refs[1].field == "titleScreen.music");
    CHECK(refs[1].sound == "assets/audio/music/song.flac");
    CHECK(check().empty());
    // Петля за концом звука — ошибка у файла метаданных, поле loop.
    write("assets/audio/music/song.meta.json",
          R"({ "format": "rccfrg.sound", "version": 1, "loop": { "start": 100, "length": 100000000 } })");
    std::vector<gameplay::ProjectIssue> issues = check();
    REQUIRE(issues.size() == 1);
    CHECK(issues[0].file == "assets/audio/music/song.meta.json");
    CHECK(issues[0].field == "loop");
    CHECK(issues[0].message.find("выходит за конец звука") != std::string::npos);
    // Ошибка разбора — тоже у файла метаданных.
    write("assets/audio/music/song.meta.json", R"({ "format": "rccfrg.sound", "version": 1, "volume": -5 })");
    issues = check();
    REQUIRE(issues.size() == 1);
    CHECK(issues[0].file == "assets/audio/music/song.meta.json");
    CHECK(issues[0].field == "volume");
    std::filesystem::remove_all(root);
}

TEST_CASE("ссылки на файлы (M15d): MIDI — SoundFont проекта, инструменты мелодии, выключенная возможность") {
    const std::filesystem::path demo = std::filesystem::path(RCCFRG_DEMO_DIR);
    const std::filesystem::path root = std::filesystem::temp_directory_path() / "rccfrg-midi-check";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root / "assets/audio/music");
    std::filesystem::create_directories(root / "assets/audio/soundfonts");
    std::filesystem::copy_file(demo / "assets/audio/music/musicbox.mid", root / "assets/audio/music/song.mid");
    std::filesystem::copy_file(demo / "assets/audio/soundfonts/default.sf2",
                               root / "assets/audio/soundfonts/default.sf2");
    const auto write = [&](const std::string& path, const std::vector<std::uint8_t>& bytes) {
        std::ofstream(root / path, std::ios::binary)
            .write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    };
    // Мелодия формата 0: банк 5 (CC0), программа 10, одна нота.
    write("assets/audio/music/bank5.mid",
          {'M', 'T', 'h',  'd', 0, 0, 0,    6,  0, 0,    0,  1,   0x01, 0xe0, 'M',  'T', 'r', 'k', 0,    0,    0,
           18,  0,   0xb0, 0,   5, 0, 0xc0, 10, 0, 0x90, 60, 100, 0x83, 0x60, 0x80, 60,  0,   0,   0xff, 0x2f, 0});
    write("assets/audio/music/broken.mid", {'M', 'T', 'h', 'd', 0, 0, 0, 6, 0, 0, 0, 1, 0x01, 0xe0, 'M', 'T', 'r'});
    const gameplay::ProjectFiles files = gameplay::diskFiles(data::ProjectPaths(root.string() + "/"));
    gameplay::GameData game;
    game.paths = data::ProjectPaths(root.string() + "/");
    game.project.titleScreen.music = "assets/audio/music/song.mid";
    struct Result {
        std::vector<gameplay::ProjectIssue> issues;
        std::vector<gameplay::ProjectIssue> warnings;
    };
    const auto check = [&] {
        Result result;
        const std::vector<gameplay::AssetRef> refs = gameplay::collectAssetRefs(game, files);
        gameplay::checkAssetRefs(game, refs, result.issues);
        gameplay::checkMidi(game, refs, result.issues, result.warnings);
        return result;
    };
    // Без SoundFont мелодия не звучит — ошибка у поля мелодии.
    Result result = check();
    INFO(describe(result.issues));
    REQUIRE(result.issues.size() == 1);
    CHECK(result.issues[0].field == "titleScreen.music");
    CHECK(result.issues[0].message.find("MIDI без SoundFont не звучит") != std::string::npos);
    CHECK(result.warnings.empty());
    // SoundFont демо — в нём все 128 программ и ударные: ни ошибок, ни предупреждений.
    game.database.system.audio.soundFont = "assets/audio/soundfonts/default.sf2";
    result = check();
    CHECK_MESSAGE(result.issues.empty(), describe(result.issues));
    CHECK_MESSAGE(result.warnings.empty(), describe(result.warnings));
    // Программы 10 в банке 5 нет — предупреждение, звучит ближайший.
    game.project.titleScreen.music = "assets/audio/music/bank5.mid";
    result = check();
    CHECK(result.issues.empty());
    REQUIRE(result.warnings.size() == 1);
    CHECK(result.warnings[0].message.find("нет инструментов 10 (банк 5)") != std::string::npos);
    // Испорченная мелодия — ошибка разбора.
    game.project.titleScreen.music = "assets/audio/music/broken.mid";
    result = check();
    REQUIRE(result.issues.size() == 1);
    CHECK(result.issues[0].message.find("файл MIDI не разбирается") != std::string::npos);
    // Возможность «MIDI» выключена — предупреждение вместо проверки SoundFont.
    game.project.titleScreen.music = "assets/audio/music/song.mid";
    game.project.features.midi = false;
    game.database.system.audio.soundFont.clear();
    result = check();
    CHECK(result.issues.empty());
    REQUIRE(result.warnings.size() == 1);
    CHECK(result.warnings[0].message.find("«MIDI»") != std::string::npos);
    // Заголовок SoundFont верный, а содержимое испорчено — ошибка у поля SoundFont.
    game.project.features.midi = true;
    game.database.system.audio.soundFont = "assets/audio/soundfonts/broken.sf2";
    write("assets/audio/soundfonts/broken.sf2", {'R', 'I', 'F', 'F', 4, 0, 0, 0, 's', 'f', 'b', 'k'});
    result = check();
    REQUIRE(result.issues.size() == 1);
    CHECK(result.issues[0].file == "data/database/system.json");
    CHECK(result.issues[0].field == "audio.soundFont");
    // Не SoundFont вовсе — «не SoundFont 2».
    game.database.system.audio.soundFont = "assets/audio/music/song.mid";
    result = check();
    REQUIRE(!result.issues.empty());
    CHECK(result.issues[0].message.find("не SoundFont 2") != std::string::npos);
    std::filesystem::remove_all(root);
}

TEST_CASE("ссылки на файлы (M15e): WAV — кодек, который игра не играет, большая музыка; AAC — через «Ресурсы»") {
    const std::filesystem::path root = std::filesystem::temp_directory_path() / "rccfrg-wav-check";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root / "assets/audio/music");
    const auto write = [&](const std::string& path, const std::vector<std::uint8_t>& bytes) {
        std::ofstream(root / path, std::ios::binary)
            .write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    };
    // WAV моно 8 кГц: кодек tag, бит bits, данных dataBytes (нулями).
    const auto wav = [](std::uint16_t tag, std::uint16_t bits, std::uint32_t dataBytes) {
        std::vector<std::uint8_t> out;
        const auto put = [&](std::uint32_t value, int bytes) {
            for (int i = 0; i < bytes; ++i) {
                out.push_back(static_cast<std::uint8_t>((value >> (8 * i)) & 0xff));
            }
        };
        const auto text = [&](const char* chars) { out.insert(out.end(), chars, chars + 4); };
        text("RIFF");
        put(36 + dataBytes, 4);
        text("WAVE");
        text("fmt ");
        put(16, 4);
        put(tag, 2);
        put(1, 2);
        put(8000, 4);
        put(8000 * bits / 8, 4);
        put(bits / 8 == 0 ? 1 : bits / 8, 2);
        put(bits, 2);
        text("data");
        put(dataBytes, 4);
        out.resize(out.size() + dataBytes, 0);
        return out;
    };
    for (const char* name : {"tone-u8.wav", "tone-s24.wav", "tone-f64.wav", "tone-ima.wav", "tone-msadpcm.wav"}) {
        std::filesystem::copy_file(std::filesystem::path(RCCFRG_TEST_AUDIO_DATA_DIR) / name,
                                   root / "assets/audio/music" / name);
    }
    write("assets/audio/music/mp3.wav", wav(0x55, 0, 400)); // MP3 внутри WAV
    write("assets/audio/music/pcm12.wav", wav(1, 12, 400));
    const gameplay::ProjectFiles files = gameplay::diskFiles(data::ProjectPaths(root.string() + "/"));
    gameplay::GameData game;
    game.paths = data::ProjectPaths(root.string() + "/");
    struct Result {
        std::vector<gameplay::ProjectIssue> issues;
        std::vector<gameplay::ProjectIssue> warnings;
    };
    const auto check = [&](const std::string& music) {
        game.project.titleScreen.music = music;
        Result result;
        const std::vector<gameplay::AssetRef> refs = gameplay::collectAssetRefs(game, files);
        gameplay::checkAssetRefs(game, refs, result.issues);
        gameplay::checkWav(game, refs, result.issues, result.warnings);
        return result;
    };
    // Все виды, которые декодирует miniaudio, — без ошибок и предупреждений.
    for (const char* name : {"tone-u8.wav", "tone-s24.wav", "tone-f64.wav", "tone-ima.wav", "tone-msadpcm.wav"}) {
        CAPTURE(std::string(name));
        const Result result = check(std::string("assets/audio/music/") + name);
        CHECK_MESSAGE(result.issues.empty(), describe(result.issues));
        CHECK_MESSAGE(result.warnings.empty(), describe(result.warnings));
    }
    // Чужой кодек и PCM 12 бит — ошибка у поля с предложением перевести в Ogg.
    Result result = check("assets/audio/music/mp3.wav");
    REQUIRE(result.issues.size() == 1);
    CHECK(result.issues[0].field == "titleScreen.music");
    CHECK(result.issues[0].message.find("WAV (MPEG Layer 3) игра не играет") != std::string::npos);
    CHECK(result.issues[0].message.find("«Перевести в Ogg»") != std::string::npos);
    result = check("assets/audio/music/pcm12.wav");
    REQUIRE(result.issues.size() == 1);
    CHECK(result.issues[0].message.find("WAV (PCM, 12 бит)") != std::string::npos);
    // Больше 20 МБ — предупреждение (файл разреженный: читается только начало).
    write("assets/audio/music/big.wav", wav(1, 16, 400));
    std::filesystem::resize_file(root / "assets/audio/music/big.wav",
                                 gameplay::kLargeWavBytes + std::uint64_t{4} * 1024 * 1024);
    result = check("assets/audio/music/big.wav");
    CHECK(result.issues.empty());
    REQUIRE(result.warnings.size() == 1);
    CHECK(result.warnings[0].message.find("WAV 24 МБ: большой файл") != std::string::npos);
    // AAC в проекте — «не звук» с подсказкой: добавить через «Ресурсы».
    write("assets/audio/music/song.m4a", {0, 0, 0, 0x20, 'f', 't', 'y', 'p', 'M', '4', 'A', ' '});
    write("assets/audio/music/song.aac", {0xff, 0xf1, 0x50, 0x80});
    for (const char* name : {"assets/audio/music/song.m4a", "assets/audio/music/song.aac"}) {
        CAPTURE(std::string(name));
        result = check(name);
        REQUIRE(result.issues.size() == 1);
        CHECK(result.issues[0].message.find("звук AAC игра не играет") != std::string::npos);
    }
    CHECK(gameplay::looksLikeAac(std::vector<std::uint8_t>{0, 0, 0, 0x1c, 'f', 't', 'y', 'p'}));
    CHECK(gameplay::looksLikeAac(std::vector<std::uint8_t>{0xff, 0xf9}));
    CHECK_FALSE(gameplay::looksLikeAac(std::vector<std::uint8_t>{0xff, 0xfb})); // MP3
    CHECK_FALSE(gameplay::looksLikeAudio(std::vector<std::uint8_t>{0xff, 0xf1, 0x50, 0x80}));
    std::filesystem::remove_all(root);
}

TEST_CASE("ссылки на файлы (M6d): нет листа персонажа — одна ошибка на поле") {
    DemoFiles files;
    files.edit("data/database/actors.json", [](data::JsonDocument& db) { db["actors"][0]["sheet"] = "ghost"; });
    const gameplay::ProjectData data = gameplay::checkProject(kProject, files.source());
    INFO(describe(data.issues));
    REQUIRE(data.issues.size() == 1); // нет ни .png, ни .meta.json — ошибка одна
    CHECK(data.issues.front().field == "actors[0].sheet");
    CHECK(data.issues.front().message.find("assets/characters/ghost.png") != std::string::npos);
}
