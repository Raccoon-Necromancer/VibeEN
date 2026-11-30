// Проверка проекта по файлам (M5c): исправное демо — без ошибок; ошибка в одном файле находится с
// путём до поля, остальное разбирается; раздел с ошибкой берётся из прошлой загрузки.

#include <rccfrg/data/json_writer.hpp>
#include <rccfrg/gameplay/project_check.hpp>

#include <doctest/doctest.h>

#include <map>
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
    template <typename Change>
    void edit(const std::string& path, Change&& change) {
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
}

TEST_CASE("проверка проекта: путь до поля из сообщения разборщика") {
    CHECK(gameplay::issueField("data/maps/a.json: поле «events[2].pages[0].commands[3].item»: нет") ==
          "events[2].pages[0].commands[3].item");
    CHECK(gameplay::issueField("data/maps/a.json: файла нет").empty());
}

TEST_CASE("проверка проекта: ошибка раздела БД — с путём, остальные разделы на месте") {
    DemoFiles files;
    files.edit("data/database/items.json", [](data::JsonDocument& items) {
        items["items"][1]["effects"][0]["type"] = "fly-away";
    });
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
            return std::string("data/database/skills.json: поле «skills[0].damage.formula»: ошибка");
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
