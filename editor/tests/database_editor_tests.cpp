// База данных в редакторе (M5c): новые записи разбираются движком, места использования записей,
// переименование имён переменных и ключей строк со ссылками — проект после правок проходит проверку.

#include <rccfrg/editor/database_documents.hpp>
#include <rccfrg/editor/references.hpp>

#include <rccfrg/gameplay/project_check.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

using namespace rccfrg;
using namespace rccfrg::editor;

namespace {

// Копия демо-проекта во временной папке (правки не трогают samples/demo).
std::filesystem::path copyDemo(const char* name) {
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / name;
    std::filesystem::remove_all(dir);
    std::filesystem::copy(RCCFRG_DEMO_DIR, dir, std::filesystem::copy_options::recursive);
    return dir;
}

std::unique_ptr<EditorProject> openDemo(const char* name) {
    const std::filesystem::path dir = copyDemo(name);
    auto opened = EditorProject::open((dir / "game.rccfrg").string());
    REQUIRE_MESSAGE(opened.ok(), opened.error);
    return std::move(*opened.value);
}

// Проверка проекта по документам редактора (с несохранёнными правками).
std::vector<gameplay::ProjectIssue> check(EditorProject& project) {
    return gameplay::checkProject(project.projectFile(), project.files()).issues;
}

std::string describe(const std::vector<gameplay::ProjectIssue>& issues) {
    std::string text;
    for (const gameplay::ProjectIssue& issue : issues) {
        text += issue.message + "\n";
    }
    return text;
}

bool hasUse(const std::vector<DataSite>& uses, std::string_view file, std::string_view pointer) {
    return std::any_of(uses.begin(), uses.end(), [&](const DataSite& use) {
        return use.file == file && use.pointer.to_string() == pointer;
    });
}

std::string readText(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

} // namespace

TEST_CASE("разделы БД: таблица, пути файлов, раздел по пути") {
    for (const DbSectionDesc& desc : databaseSections()) {
        CHECK(sectionByPath(sectionPath(desc.section)) == desc.section);
        CHECK(&sectionDesc(desc.section) == &desc);
        if (desc.hasForm() && desc.isList()) {
            CHECK(desc.fields.front().kind == DbFieldKind::Id);
        }
    }
    CHECK(!sectionByPath("data/database/tilesets.json"));
    CHECK(sectionPath(DbSection::Items) == "data/database/items.json");
}

TEST_CASE("новая запись каждого раздела разбирается движком и проходит проверку проекта") {
    auto project = openDemo("rccfrg-db-new-records");
    for (const DbSectionDesc& desc : databaseSections()) {
        if (!desc.isList()) {
            continue;
        }
        CAPTURE(desc.id);
        const std::string path = sectionPath(desc.section);
        JsonDocument* document = project->edit(path);
        REQUIRE(document != nullptr);
        const int id = nextRecordId(*document, desc.section);
        CHECK(id > 1);
        const RecordDefaults defaults = recordDefaults(project->game().database, "Новая запись");
        const std::size_t index = appendRecord(*document, desc.section, newRecord(desc.section, id, defaults));
        CHECK(recordIndex(*document, desc.section, id) == static_cast<int>(index));
        const std::string error = checkSection(desc.section, *document, path, &project->game().database);
        CHECK_MESSAGE(error.empty(), error);
    }
    const std::vector<gameplay::ProjectIssue> issues = check(*project);
    CHECK_MESSAGE(issues.empty(), describe(issues));
}

TEST_CASE("новый файл раздела: первая запись в проекте без раздела") {
    auto project = openDemo("rccfrg-db-new-section");
    const std::string path = sectionPath(DbSection::States);
    JsonDocument document = newSectionDocument(DbSection::States);
    CHECK(nextRecordId(document, DbSection::States) == 1);
    appendRecord(document, DbSection::States, newRecord(DbSection::States, 1, RecordDefaults{}));
    CHECK(checkSection(DbSection::States, document, path, nullptr).empty());
    CHECK(recordIds(document, DbSection::States) == std::vector<int>{1});
}

TEST_CASE("копия записи: новый ID, тексты ключей — текстом в данных") {
    auto project = openDemo("rccfrg-db-copy");
    const JsonDocument* items = project->document(sectionPath(DbSection::Items));
    REQUIRE(items != nullptr);
    const JsonDocument& carrot = (*items)["items"][0];
    REQUIRE(stringOr(carrot, "name").starts_with("str:"));
    const JsonDocument copy =
        copyRecord(carrot, 9, [&](std::string_view value) { return project->text(value); });
    CHECK(intOr(copy, "id", 0) == 9);
    CHECK(stringOr(copy, "name") == project->text(stringOr(carrot, "name")));
    CHECK(!stringOr(copy, "description").starts_with("str:"));
    CHECK(recordLabel(copy, {}) == "#9 " + stringOr(copy, "name"));
}

TEST_CASE("места использования предмета демо; удаление оставляет ссылки — их находит проверка") {
    auto project = openDemo("rccfrg-db-uses");
    const std::vector<DataSite> uses = recordUses(*project, DbSection::Items, 1);
    INFO(uses.size());
    CHECK(hasUse(uses, "data/database/enemies.json", "/enemies/0/drops/0/item"));
    CHECK(std::count_if(uses.begin(), uses.end(), [](const DataSite& use) { return use.file == "data/maps/meadow.json"; }) >= 2);
    // Предмета 99 нет — мест нет.
    CHECK(recordUses(*project, DbSection::Items, 99).empty());
    // Класс 1 — у персонажа и снаряжения.
    const std::vector<DataSite> classUses = recordUses(*project, DbSection::Classes, 1);
    CHECK(hasUse(classUses, "data/database/actors.json", "/actors/0/class"));

    History history;
    Transaction remove(*project, "удалить", {sectionPath(DbSection::Items)});
    REQUIRE(removeRecord(*project->edit(sectionPath(DbSection::Items)), DbSection::Items, 1));
    remove.commit(history);
    const std::vector<gameplay::ProjectIssue> issues = check(*project);
    REQUIRE(!issues.empty());
    // Первая — в карте (предмет в команде) или во врагах (добыча): обе с путём до поля.
    CHECK(!issues.front().field.empty());
}

TEST_CASE("имена переменных: переименование меняет ссылки по имени, демо проходит проверку") {
    auto project = openDemo("rccfrg-db-names");
    const std::vector<DataSite> before = nameUses(*project, NameKind::Variable, "garden_answer");
    CHECK(before.size() >= 8);

    History history;
    Transaction rename(*project, "имя", {});
    std::string error;
    REQUIRE(setName(*project, rename, NameKind::Variable, 1, "garden_reply", error));
    CHECK(rename.commit(history));
    CHECK(nameUses(*project, NameKind::Variable, "garden_answer").empty());
    CHECK(nameUses(*project, NameKind::Variable, "garden_reply").size() == before.size());
    CHECK_MESSAGE(check(*project).empty(), describe(check(*project)));

    // Занятое имя и неподходящее имя — отказ.
    Transaction busy(*project, "имя", {});
    CHECK(!setName(*project, busy, NameKind::Variable, 1, "neighbor_talks", error));
    CHECK(!setName(*project, busy, NameKind::Variable, 1, "2bad", error));
    busy.cancel();

    // Убрать имя: ссылки становятся номером.
    Transaction clear(*project, "имя", {});
    REQUIRE(setName(*project, clear, NameKind::Variable, 1, "", error));
    clear.commit(history);
    CHECK(nameUses(*project, NameKind::Variable, "garden_reply").empty());
    CHECK_MESSAGE(check(*project).empty(), describe(check(*project)));

    // Отмена возвращает имя и ссылки.
    history.undo(*project);
    CHECK(nameUses(*project, NameKind::Variable, "garden_reply").size() == before.size());
    history.undo(*project);
    CHECK(nameUses(*project, NameKind::Variable, "garden_answer").size() == before.size());

    // Новое имя у номера без имени — по порядку номеров.
    Transaction add(*project, "имя", {});
    REQUIRE(setName(*project, add, NameKind::Switch, 7, "lamp", error));
    add.commit(history);
    const JsonDocument* names = project->document(kNamesPath);
    REQUIRE(names != nullptr);
    CHECK((*names)["switches"]["7"] == "lamp");
    CHECK(check(*project).empty());
}

TEST_CASE("ключ строки: места использования и переименование во всех местах") {
    auto project = openDemo("rccfrg-db-strings");
    const std::vector<DataSite> uses = stringKeyUses(*project, "npc.gardener");
    CHECK(uses.size() >= 5);
    CHECK(validStringKey("npc.gardener-2_x"));
    CHECK(!validStringKey("ключ"));

    History history;
    Transaction rename(*project, "ключ", {});
    std::string error;
    REQUIRE(renameStringKey(*project, rename, "npc.gardener", "npc.garden_lady", error));
    rename.commit(history);
    CHECK(stringKeyUses(*project, "npc.gardener").empty());
    CHECK(stringKeyUses(*project, "npc.garden_lady").size() == uses.size());
    CHECK(project->text("str:npc.garden_lady") == "Огородница");
    CHECK_MESSAGE(check(*project).empty(), describe(check(*project)));

    // Занятый ключ — отказ.
    Transaction busy(*project, "ключ", {});
    CHECK(!renameStringKey(*project, busy, "npc.garden_lady", "npc.traveler", error));
    busy.cancel();

    // Сохранение: в таблице ключ на прежнем месте (вторая строка таблицы после названия игры…).
    std::string saveError;
    REQUIRE(project->save(saveError));
    const std::string strings = readText(std::filesystem::path(project->paths().root()) / "data/strings/ru.json");
    CHECK(strings.find("\"npc.garden_lady\": \"Огородница\"") != std::string::npos);
    CHECK(strings.find("npc.gardener") == std::string::npos);
}
