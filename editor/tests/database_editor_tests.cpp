// База данных в редакторе (M5c, M5d): новые записи разбираются движком, места использования записей
// (и вещей по видам: оружие, экипировка, аксессуары, вещи наборов), переименование имён переменных и
// ключей строк со ссылками — проект после правок проходит проверку.

#include <rccfrg/core/file.hpp>
#include <rccfrg/editor/database_documents.hpp>
#include <rccfrg/editor/event_documents.hpp>
#include <rccfrg/editor/map_documents.hpp>
#include <rccfrg/editor/migrations.hpp>
#include <rccfrg/editor/references.hpp>
#include <rccfrg/test/temp_folder.hpp>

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

// Копия демо-проекта во временной папке (правки не трогают samples/demo); папка удаляется вместе с объектом.
test::TempFolder copyDemo(const char* name) {
    test::TempFolder dir(name);
    std::filesystem::copy(RCCFRG_DEMO_DIR, dir, std::filesystem::copy_options::recursive);
    return dir;
}

// Открыть проект в папке dir (копия демо с правками на диске).
std::unique_ptr<EditorProject> openDir(const std::filesystem::path& dir) {
    auto opened = EditorProject::open((dir / "game.rccfrg").string());
    REQUIRE_MESSAGE(opened.ok(), opened.error);
    return std::move(*opened.value);
}

// Проект в копии демо: папка удаляется после проекта (поля разрушаются в обратном порядке).
struct DemoProject {
    test::TempFolder folder;
    std::unique_ptr<EditorProject> project;
    EditorProject* operator->() const noexcept { return project.get(); }
    EditorProject& operator*() const noexcept { return *project; }
};

DemoProject openDemo(const char* name) {
    test::TempFolder dir = copyDemo(name);
    std::unique_ptr<EditorProject> project = openDir(dir);
    return {std::move(dir), std::move(project)};
}

// Записать файл целиком (правка вне редактора).
void writeText(const std::filesystem::path& path, const std::string& text) {
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    file << text;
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
    return std::any_of(uses.begin(), uses.end(),
                       [&](const DataSite& use) { return use.file == file && use.pointer.to_string() == pointer; });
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
        const std::string error = checkSection(desc.section, *document, path, &project->game().database).message;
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
    const JsonDocument copy = copyRecord(carrot, 9, [&](std::string_view value) { return project->text(value); });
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
    CHECK(std::count_if(uses.begin(), uses.end(),
                        [](const DataSite& use) { return use.file == "data/maps/meadow.json"; }) >= 2);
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

TEST_CASE("Погода карты (M13b): эффект частиц — место использования записи «Частиц»") {
    auto project = openDemo("rccfrg-db-weather-uses");
    History history;
    Transaction edit(*project, "погода", {"data/maps/meadow.json"});
    REQUIRE(setMapWeather(*project->edit("data/maps/meadow.json"), {data::WeatherKind::Effect, 5, 2}));
    edit.commit(history);
    CHECK(hasUse(recordUses(*project, DbSection::Particles, 2), "data/maps/meadow.json", "/weather/effect"));
}

TEST_CASE("оружие, экипировка, аксессуары и наборы (M5d): места использования и слоты новых записей") {
    auto project = openDemo("rccfrg-db-equipment-kinds");
    // Оружие 1 — в сундуке дома, в магазине белки; экипировка 2 — шляпа Енотёнка, товар и вещь набора.
    const std::vector<DataSite> sword = recordUses(*project, DbSection::Weapons, 1);
    CHECK(hasUse(sword, "data/maps/house.json", "/events/3/pages/0/commands/2/weapon"));
    CHECK(hasUse(sword, "data/maps/meadow.json", "/events/5/pages/0/commands/1/goods/2/weapon"));
    const std::vector<DataSite> hat = recordUses(*project, DbSection::Armors, 2);
    CHECK(hasUse(hat, "data/database/actors.json", "/actors/1/equipment/head"));
    CHECK(hasUse(hat, "data/database/sets.json", "/sets/0/items/0/armor"));
    CHECK(hasUse(hat, "data/maps/meadow.json", "/events/5/pages/0/commands/1/goods/3/armor"));
    // ID у видов свои: оружия 2 нет, экипировка 2 — не оружие.
    CHECK(recordUses(*project, DbSection::Weapons, 2).empty());
    const std::vector<DataSite> amulet = recordUses(*project, DbSection::Accessories, 1);
    CHECK(hasUse(amulet, "data/database/sets.json", "/sets/0/items/2/accessory"));
    CHECK(!refKindOf(DbSection::Sets));

    // Новая запись раздела получает первый слот своего вида.
    const RecordDefaults defaults = recordDefaults(project->game().database, "?");
    CHECK(stringOr(newRecord(DbSection::Weapons, 2, defaults), "slot") == "weapon");
    CHECK(stringOr(newRecord(DbSection::Armors, 4, defaults), "slot") == "shield");
    CHECK(stringOr(newRecord(DbSection::Accessories, 2, defaults), "slot") == "accessory");
    CHECK(sectionItemKind(DbSection::Armors) == data::ItemKind::Armor);
    CHECK(!sectionItemKind(DbSection::Sets));
    CHECK(itemKindSection(data::ItemKind::Accessory) == DbSection::Accessories);

    // Удалили шляпу — проверка находит набор и персонажа с путём до поля.
    History history;
    Transaction remove(*project, "удалить", {sectionPath(DbSection::Armors)});
    REQUIRE(removeRecord(*project->edit(sectionPath(DbSection::Armors)), DbSection::Armors, 2));
    remove.commit(history);
    const std::vector<gameplay::ProjectIssue> issues = check(*project);
    REQUIRE(!issues.empty());
    CHECK_MESSAGE(issues.front().message.find("экипировки 2 нет в") != std::string::npos, describe(issues));
}

namespace {

// Ключ from объекта → to (на том же месте), значение — value.
void renameKey(JsonDocument& object, const std::string& from, const std::string& to, const JsonDocument& value) {
    JsonDocument renamed = JsonDocument::object();
    for (auto it = object.begin(); it != object.end(); ++it) {
        if (it.key() == from) {
            renamed[to] = value;
        } else {
            renamed[it.key()] = *it;
        }
    }
    object = std::move(renamed);
}

// Демо в формате до M5d: снаряжение одним файлом (оберег — ID 4), ссылки "equipment", {equip:N},
// слоты без вида, наборов нет.
void makeLegacyEquipment(EditorProject& project) {
    JsonDocument records = JsonDocument::array();
    for (const DbSection section : {DbSection::Weapons, DbSection::Armors, DbSection::Accessories}) {
        const JsonDocument* document = project.document(sectionPath(section));
        REQUIRE(document != nullptr);
        for (JsonDocument record : (*document)[std::string(sectionDesc(section).listKey)]) {
            if (section == DbSection::Accessories) {
                record["id"] = intOr(record, "id", 0) + 3;
            }
            records.push_back(std::move(record));
        }
        project.setDocument(sectionPath(section), std::nullopt);
    }
    project.setDocument(sectionPath(DbSection::Sets), std::nullopt);
    project.setDocument(kLegacyEquipmentPath,
                        JsonDocument::object({{"format", "rccfrg.equipment"}, {"version", 1}, {"equipment", records}}));
    for (JsonDocument& slot : (*project.edit(sectionPath(DbSection::System)))["equipSlots"]) {
        slot.erase("kind");
    }
    JsonDocument& goods = (*project.edit("data/maps/meadow.json"))["events"][5]["pages"][0]["commands"][1]["goods"];
    renameKey(goods[2], "weapon", "equipment", 1);
    renameKey(goods[3], "armor", "equipment", 2);
    renameKey(goods[7], "accessory", "equipment", 4);
    renameKey((*project.edit("data/maps/house.json"))["events"][3]["pages"][0]["commands"][2], "weapon", "equipment",
              1);
    for (JsonDocument& text : (*project.edit(project.stringsPath()))["strings"]) {
        std::string value = text.get<std::string>();
        if (const std::size_t at = value.find("{weapon:1}"); at != std::string::npos) {
            text = value.replace(at, 10, "{equip:1}");
        }
    }
}

} // namespace

TEST_CASE("перевод старого проекта: снаряжение одним файлом → три вида, ссылки и разметка (M5d)") {
    CHECK(guessSlotKind("weapon2", "") == data::ItemKind::Weapon);
    CHECK(guessSlotKind("left", "Оружие") == data::ItemKind::Weapon);
    CHECK(guessSlotKind("ring1", "") == data::ItemKind::Accessory);
    CHECK(guessSlotKind("slot3", "Кольцо") == data::ItemKind::Accessory);
    CHECK(guessSlotKind("neck", "") == data::ItemKind::Accessory);
    CHECK(guessSlotKind("hands", "Перчатки") == data::ItemKind::Armor);

    auto project = openDemo("rccfrg-db-legacy-equipment");
    makeLegacyEquipment(*project);
    REQUIRE(hasLegacyEquipment(*project));
    const std::vector<gameplay::ProjectIssue> before = check(*project);
    CHECK(std::any_of(before.begin(), before.end(),
                      [](const auto& issue) { return issue.file == kLegacyEquipmentPath; }));

    // Виды слотов: по ID и имени (поля "kind" нет), число вещей в слоте.
    const std::vector<LegacySlot> slots = legacySlots(*project);
    REQUIRE(slots.size() == 5);
    CHECK(slots[0].id == "weapon");
    CHECK(slots[0].kind == data::ItemKind::Weapon);
    CHECK(slots[0].items == 1);
    CHECK(slots[1].kind == data::ItemKind::Armor);
    CHECK(slots[4].kind == data::ItemKind::Accessory);
    CHECK(slots[4].items == 1);

    History history;
    Transaction migrate(*project, "перевод", {});
    const EquipmentSplit split = splitLegacyEquipment(*project, migrate, slots);
    CHECK(migrate.commit(history));
    CHECK(split.weapons == 1);
    CHECK(split.armors == 2);
    CHECK(split.accessories == 1);
    CHECK(split.references == 4);
    CHECK(split.markup == 2);
    CHECK(split.plugins.empty());
    CHECK(!hasLegacyEquipment(*project));
    const std::vector<gameplay::ProjectIssue> after = check(*project);
    CHECK_MESSAGE(after.empty(), describe(after));

    // ID сохранены; ссылки — по виду вещи; у слотов — вид; разметка — по виду.
    CHECK(recordIds(*project->document(sectionPath(DbSection::Accessories)), DbSection::Accessories) ==
          std::vector<int>{4});
    CHECK(recordIds(*project->document(sectionPath(DbSection::Armors)), DbSection::Armors) == std::vector<int>{2, 3});
    const JsonDocument& goods =
        (*project->document("data/maps/meadow.json"))["events"][5]["pages"][0]["commands"][1]["goods"];
    CHECK(intOr(goods[7], "accessory", 0) == 4);
    CHECK(intOr(goods[2], "weapon", 0) == 1);
    CHECK(goods[3].begin().key() == "armor");
    CHECK(stringOr((*project->document(sectionPath(DbSection::System)))["equipSlots"][4], "kind") == "accessory");
    CHECK(project->text("str:chest.sword").find("{weapon:1}") != std::string::npos);

    // Отмена — одним шагом: снова старый формат.
    history.undo(*project);
    CHECK(hasLegacyEquipment(*project));
    CHECK(project->document(sectionPath(DbSection::Weapons)) == nullptr);
}

TEST_CASE("Звук игры (M15a): фанфары победы боя при открытии — джингл победы в блоке «Звук игры»") {
    JsonDocument system = JsonDocument::parse(
        R"({"format": "rccfrg.system", "version": 1, "battle": {"music": "assets/audio/battle.ogg",
            "victoryMusic": "assets/audio/victory.ogg", "sounds": {}}, "camera": {}, "time": {}})");
    CHECK(upgradeSystemDocument(system));
    CHECK_FALSE(system["battle"].contains("victoryMusic"));
    CHECK(system["audio"] == JsonDocument::parse(R"({"jingles": {"victory": "assets/audio/victory.ogg"}})"));
    std::vector<std::string> keys;
    for (auto it = system.begin(); it != system.end(); ++it) {
        keys.push_back(it.key());
    }
    CHECK(keys == std::vector<std::string>{"format", "version", "battle", "camera", "time", "audio"});
    CHECK_FALSE(upgradeSystemDocument(system)); // второй раз переводить нечего

    // Джингл победы уже задан — он и остаётся; пустое старое поле просто убирается.
    JsonDocument both = JsonDocument::parse(
        R"({"battle": {"victoryMusic": "a.ogg"}, "audio": {"volumes": {"music": 80},
            "jingles": {"levelUp": "b.ogg", "victory": "c.ogg"}}})");
    CHECK(upgradeSystemDocument(both));
    CHECK(both["audio"]["jingles"] == JsonDocument::parse(R"({"levelUp": "b.ogg", "victory": "c.ogg"})"));
    JsonDocument empty = JsonDocument::parse(R"({"battle": {"victoryMusic": ""}})");
    CHECK(upgradeSystemDocument(empty));
    CHECK_FALSE(empty.contains("audio"));

    // Проект со старым полем открывается без ошибок: перевод — при чтении файла.
    test::TempFolder dir = copyDemo("rccfrg-db-victory-music");
    const std::filesystem::path path = dir / "data/database/system.json";
    JsonDocument demo = JsonDocument::parse(readText(path));
    std::string victory = stringOr(demo["battle"], "victoryMusic");
    if (demo.contains("audio")) {
        victory = demo["audio"]["jingles"]["victory"].get<std::string>();
        demo["audio"]["jingles"].erase("victory");
    }
    REQUIRE_FALSE(victory.empty());
    demo["battle"]["victoryMusic"] = victory;
    writeText(path, demo.dump(2));
    auto project = openDir(dir);
    const JsonDocument& opened = *project->document(sectionPath(DbSection::System));
    CHECK_FALSE(opened["battle"].contains("victoryMusic"));
    CHECK(opened["audio"]["jingles"]["victory"].get<std::string>() == victory);
    const std::vector<gameplay::ProjectIssue> issues = check(*project);
    CHECK_MESSAGE(issues.empty(), describe(issues));
}

TEST_CASE("перевод старого проекта (M7a): плагин-ссылка (symlink) на equipment() — под своим путём") {
    auto project = openDemo("rccfrg-db-legacy-plugin-link-m7a");
    const std::filesystem::path dir = core::fsPath(project->paths().root());
    const test::TempFolder shared("rccfrg-legacy-plugin-shared-m7a");
    std::filesystem::create_directories(shared);
    std::ofstream(shared / "shop.js", std::ios::binary) << "const items = rccfrg.equipment();\n";
    std::filesystem::create_directories(dir / "plugins" / "old-shop");
    std::error_code ec;
    std::filesystem::create_symlink(shared / "shop.js", dir / "plugins" / "old-shop" / "main.js", ec);
    if (ec) {
        MESSAGE("ссылки не создаются (Windows без прав): " << ec.message());
    } else {
        makeLegacyEquipment(*project);
        History history;
        Transaction migrate(*project, "перевод", {});
        const std::vector<LegacySlot> slots = legacySlots(*project);
        const EquipmentSplit split = splitLegacyEquipment(*project, migrate, slots);
        // Раньше путь брался с раскрытием ссылки: "../…/shop.js" вместо файла плагина.
        CHECK(split.plugins == std::vector<std::string>{"plugins/old-shop/main.js"});
    }
}

TEST_CASE("пример формулы: расшифровка по таблице имён (M5d, решение 1б)") {
    const FormulaWord words[] = {{"atk", "Атака"}, {"def", "Защита"}, {"level", ""}};
    CHECK(explainFormula("user.atk * 4 - target.def * 2", words, "{0} бьющего", "{0} цели", "«{0}» — нет") ==
          "Атака бьющего × 4 − Защита цели × 2");
    CHECK(explainFormula("Math.max(user.level, 1) / 2", words, "{0} у", "{0} ц", "?") == "Math.max(level у, 1) ÷ 2");
    CHECK(explainFormula("user.str + vars[3]", words, "{0} у", "{0} ц", "«{0}» — нет") == "«str» — нет у + vars[3]");
}

TEST_CASE("имена (M7b): число мест у всех имён одним обходом — как nameUses у каждого") {
    auto project = openDemo("rccfrg-db-name-counts");
    // Строка, где одно имя размечено дважды и рядом другое: у nameUses это одно место на имя.
    JsonDocument* strings = project->edit("data/strings/ru.json");
    REQUIRE(strings != nullptr);
    (*strings)["test.twice"] = "{var:neighbor_talks} и {var:neighbor_talks}, {var:hero_steps}, {var:}, {var:";

    const JsonDocument* names = project->document(kNamesPath);
    REQUIRE(names != nullptr);
    for (const NameKind kind : {NameKind::Variable, NameKind::Switch}) {
        const NameUseCounts counts = nameUseCounts(*project, kind);
        const JsonDocument& table = (*names)[kind == NameKind::Variable ? "variables" : "switches"];
        REQUIRE(table.is_object());
        CHECK(!table.empty());
        for (auto it = table.begin(); it != table.end(); ++it) {
            const std::string name = it->get<std::string>();
            const auto found = counts.find(name);
            const std::size_t count = found == counts.end() ? 0 : found->second;
            CHECK_MESSAGE(count == nameUses(*project, kind, name).size(), name);
        }
    }
    CHECK(nameUseCounts(*project, NameKind::Variable).at("garden_answer") >= 8);
    CHECK(nameUseCounts(*project, NameKind::Variable).count("") == 0);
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
    const std::string strings = readText(core::fsPath(project->paths().resolve("data/strings/ru.json")));
    CHECK(strings.find("\"npc.garden_lady\": \"Огородница\"") != std::string::npos);
    CHECK(strings.find("npc.gardener") == std::string::npos);
}

TEST_CASE("строки: термины движка и ключи плагинов используются кодом") {
    auto project = openDemo("rccfrg-db-string-code");
    CHECK(engineTermKey("battle.attack"));
    CHECK(engineTermKey("menu.items"));
    CHECK(!engineTermKey("npc.gardener"));
    const auto plugin = pluginStringKeys(*project);
    CHECK(plugin.contains("chatter.weather"));
    CHECK(!plugin.contains("npc.gardener"));
}

TEST_CASE("проект с ошибками открывается: ошибки по файлам, правка их убирает") {
    const test::TempFolder dir = copyDemo("rccfrg-db-broken");
    {
        std::ofstream broken(dir / "data/database/classes.json", std::ios::binary | std::ios::trunc);
        broken << "{ \"format\": \"rccfrg.classes\", ";
    }
    auto opened = EditorProject::open((dir / "game.rccfrg").string());
    REQUIRE_MESSAGE(opened.ok(), opened.error);
    EditorProject& project = **opened.value;
    REQUIRE(!project.issues().empty());
    CHECK(project.issues().front().file == "data/database/classes.json");
    // Остальное загружено: персонажи, карты, общие события.
    CHECK(!project.game().database.actors.empty());
    CHECK(!project.game().maps.maps.empty());
    // Документа нет (не JSON) — заменить содержимое: ошибки уходят после проверки.
    CHECK(project.document("data/database/classes.json") == nullptr);
    const std::filesystem::path demoClasses = std::filesystem::path(RCCFRG_DEMO_DIR) / "data/database/classes.json";
    std::string error;
    const std::string text = readText(demoClasses);
    project.setDocument(
        "data/database/classes.json",
        data::parseJsonDocument({reinterpret_cast<const std::uint8_t*>(text.data()), text.size()}, error));
    CHECK(project.editCount() != project.checkedEdit());
    project.refresh();
    CHECK(project.issues().empty());
    CHECK(!project.game().database.classes.empty());

    // Файла проекта нет — не открывается.
    CHECK(!EditorProject::open((dir / "nothing.rccfrg").string()).ok());
}

TEST_CASE("База данных (M7a): ID после 9999 — первый свободный; имена в names.json с ошибкой не затираются") {
    const JsonDocument items = JsonDocument::parse(R"({ "format": "rccfrg.items", "version": 1,
        "items": [ { "id": 1 }, { "id": 9999 } ] })");
    CHECK(nextRecordId(items, DbSection::Items) == 2);

    const test::TempFolder dir = copyDemo("rccfrg-db-names-m7a");
    writeText(dir / "data/database/names.json", "{ \"format\": \"rccfrg.names\", ");
    const std::unique_ptr<EditorProject> opened = openDir(dir);
    EditorProject& project = *opened;
    CHECK(project.broken("data/database/names.json"));
    History history;
    Transaction edit(project, "Имя", {});
    std::string error;
    CHECK_FALSE(setName(project, edit, NameKind::Variable, 3, "apples", error));
    CHECK(error.find("names.json") != std::string::npos);
    edit.cancel();
}

TEST_CASE("История (M7a): файл с ошибкой JSON — отмена возвращает его байты, а не удаляет файл") {
    const test::TempFolder dir = copyDemo("rccfrg-history-broken-m7a");
    const std::string mapText = "{ \"format\": \"rccfrg.map\", ";
    const std::string eventText = "{ \"id\": 2, ";
    const std::string stringsText = "{ \"strings\": ";
    writeText(dir / "data/maps/house.json", mapText);
    writeText(dir / "data/common-events/2.json", eventText);
    writeText(dir / "data/strings/ru.json", stringsText);
    const std::unique_ptr<EditorProject> opened = openDir(dir);
    EditorProject& project = *opened;
    History history;
    std::string error;

    // Как EditorApp::deleteMap: запись дерева карт и файл карты — одним шагом.
    const std::string mapPath = project.mapPath("house");
    REQUIRE(mapPath == "data/maps/house.json");
    REQUIRE(project.broken(mapPath));
    const auto deleteMap = [&] {
        Transaction remove(project, "Удалить карту", {std::string(kMapIndexPath), mapPath});
        removeMapEntry(*project.edit(kMapIndexPath), "house");
        project.setDocument(mapPath, std::nullopt);
        return remove.commit(history);
    };
    // Удалить, отменить, сохранить: файл на месте с теми же байтами (раньше «до» шага было «файла нет»,
    // и сохранение после отмены удаляло файл, а дерево карт ссылалось на него).
    REQUIRE(deleteMap());
    history.undo(project);
    REQUIRE(project.save(error));
    CHECK(readText(dir / mapPath) == mapText);
    CHECK(project.mapPath("house") == mapPath);
    // Удалить и сохранить — файла нет; отмена и сохранение возвращают его, повтор удаляет снова.
    REQUIRE(deleteMap());
    REQUIRE(project.save(error));
    CHECK_FALSE(std::filesystem::exists(dir / mapPath));
    history.undo(project);
    CHECK(project.broken(mapPath));
    CHECK(project.document(mapPath, &error) == nullptr);
    CHECK(error.find(mapPath) != std::string::npos);
    CHECK(error.find("файла нет") == std::string::npos);
    // До сохранения файл с ошибкой — в памяти: проверка видит ошибку JSON, а не «файла нет».
    const std::vector<std::string> jsonFiles = project.jsonFiles();
    CHECK(std::find(jsonFiles.begin(), jsonFiles.end(), mapPath) != jsonFiles.end());
    project.refresh();
    bool mapIssue = false;
    for (const gameplay::ProjectIssue& issue : project.issues()) {
        if (issue.file == mapPath) {
            mapIssue = true;
            CHECK(issue.message.find("файла нет") == std::string::npos);
        }
    }
    CHECK(mapIssue);
    REQUIRE(project.save(error));
    CHECK(readText(dir / mapPath) == mapText);
    history.redo(project);
    REQUIRE(project.save(error));
    CHECK_FALSE(std::filesystem::exists(dir / mapPath));
    history.undo(project);
    REQUIRE(project.save(error));
    CHECK(readText(dir / mapPath) == mapText);

    // Как EditorApp::deleteCommonEvent.
    const std::string eventPath = commonEventPath(2);
    REQUIRE(project.broken(eventPath));
    Transaction remove(project, "Удалить общее событие", {std::string(kCommonIndexPath), eventPath});
    REQUIRE(removeCommonEventId(*project.edit(kCommonIndexPath), 2));
    project.setDocument(eventPath, std::nullopt);
    REQUIRE(remove.commit(history));
    REQUIRE(project.save(error));
    CHECK_FALSE(std::filesystem::exists(dir / eventPath));
    history.undo(project);
    REQUIRE(project.save(error));
    CHECK(readText(dir / eventPath) == eventText);

    // Файл с ошибкой заменён документом (окно «JSON файла» → «Применить»): отмена возвращает байты.
    Transaction fix(project, "Исправить", {eventPath});
    project.setDocument(eventPath, JsonDocument::object());
    REQUIRE(fix.commit(history));
    REQUIRE(project.save(error));
    CHECK(readText(dir / eventPath) != eventText);
    history.undo(project);
    REQUIRE(project.save(error));
    CHECK(readText(dir / eventPath) == eventText);
    // Отменённая транзакция — тоже.
    Transaction replace(project, "Заменить", {eventPath});
    project.setDocument(eventPath, JsonDocument::object());
    replace.cancel();
    REQUIRE(project.save(error));
    CHECK(readText(dir / eventPath) == eventText);

    // Правка, которая только затронула файл с ошибкой (имя карты и таблица строк — как в свойствах
    // карты и формах): её отмена файл не удаляет.
    REQUIRE(project.broken(project.stringsPath()));
    const std::string meadow = project.mapPath("meadow");
    Transaction rename(project, "Имя карты", {meadow, project.stringsPath()});
    (*project.edit(meadow))["name"] = "Луг";
    REQUIRE(rename.commit(history));
    history.undo(project);
    REQUIRE(project.save(error));
    CHECK(readText(dir / "data/strings/ru.json") == stringsText);
    history.redo(project);
    REQUIRE(project.save(error));
    CHECK(readText(dir / "data/strings/ru.json") == stringsText);
    // Неизменённый файл с ошибкой в шаг не входит: исправленный вне редактора, он не получает назад
    // старые байты от отмены.
    Transaction again(project, "Имя карты", {meadow, project.stringsPath()});
    (*project.edit(meadow))["name"] = "Поляна";
    REQUIRE(again.commit(history));
    const std::string fixedStrings = readText(std::filesystem::path(RCCFRG_DEMO_DIR) / "data/strings/ru.json");
    writeText(dir / "data/strings/ru.json", fixedStrings);
    history.undo(project);
    REQUIRE(project.save(error));
    CHECK(readText(dir / "data/strings/ru.json") == fixedStrings);

    // Отмена вернула байты, которые и так на диске: в памяти от файла ничего не остаётся. Исправленный
    // вне редактора до сохранения, он читается с диска, и сохранение не пишет поверх него старые байты.
    REQUIRE(project.broken(mapPath));
    REQUIRE(deleteMap());
    history.undo(project);
    const std::string fixedMap = readText(std::filesystem::path(RCCFRG_DEMO_DIR) / mapPath);
    writeText(dir / "data/maps/house.json", fixedMap);
    CHECK_FALSE(project.broken(mapPath));
    CHECK(project.document(mapPath) != nullptr);
    REQUIRE(project.save(error));
    CHECK(readText(dir / mapPath) == fixedMap);
}

TEST_CASE("История (M7a): байты с ошибкой JSON, которые вернула отмена, пишет saveFiles, место под ними занято") {
    const test::TempFolder dir = copyDemo("rccfrg-history-bytes-m7a");
    const std::string mapPath = std::string(kMapsDir) + "house.json";
    const std::string mapText = R"({ "format": "rccfrg.map", )";
    writeText(dir / mapPath, mapText);
    const std::unique_ptr<EditorProject> project = openDir(dir);
    History history;
    std::string error;
    // Удалить карту, сохранить и отменить: байты файла — только в памяти, на диске файла нет.
    Transaction remove(*project, "Удалить карту", {std::string(kMapIndexPath), mapPath});
    removeMapEntry(*project->edit(kMapIndexPath), "house");
    project->setDocument(mapPath, std::nullopt);
    REQUIRE(remove.commit(history));
    REQUIRE(project->save(error));
    REQUIRE_FALSE(std::filesystem::exists(dir / mapPath));
    history.undo(*project);
    REQUIRE(project->broken(mapPath));

    // Место занято несохранёнными байтами: перенос другого файла на него не удаётся, байты остаются.
    const std::string sparePath = std::string(kMapsDir) + "spare.json";
    writeText(dir / sparePath, R"({ "format": "spare" })");
    CHECK_FALSE(moveProjectFile(*project, {sparePath, mapPath, false}, error));
    CHECK(error.find(mapPath) != std::string::npos);
    CHECK(std::filesystem::exists(dir / sparePath));
    CHECK(project->brokenBytes(mapPath) == mapText);

    // Запись только этого файла (как у шага с файловыми операциями) пишет байты как есть.
    REQUIRE(project->saveFiles({mapPath}, error));
    CHECK(readText(dir / mapPath) == mapText);
    const std::vector<std::string> dirty = project->dirtyFiles();
    CHECK(std::find(dirty.begin(), dirty.end(), mapPath) == dirty.end());

    // Файл события с ошибкой JSON без записи в списке — тоже есть: номер нового события его обходит.
    writeText(dir / commonEventPath(3), "{ \"id\": 3, ");
    REQUIRE(project->broken(commonEventPath(3)));
    CHECK(newCommonEventId(*project, error) == 4);
}

TEST_CASE("Общие события (M7a): «Новое» не затирает index.json с ошибкой и файлы событий без записи в нём") {
    const test::TempFolder dir = copyDemo("rccfrg-common-broken-m7a");
    const std::string indexPath(kCommonIndexPath);
    const std::string indexText = R"({ "format": "rccfrg.common-events", "version": 1, "events": [1, 2,] })";
    const std::string event1 = readText(dir / commonEventPath(1));
    writeText(dir / indexPath, indexText);
    std::string error;
    {
        auto project = openDir(dir);
        REQUIRE(project->broken(indexPath));
        // Раньше список «не находился», номер был 1, а «Новое» заменяло и список, и событие 1.
        CHECK(newCommonEventId(*project, error) == 0);
        CHECK(error.find(indexPath) != std::string::npos);
        History history;
        Transaction create(*project, "Новое общее событие", {indexPath, commonEventPath(1)});
        error.clear();
        CHECK_FALSE(addCommonEvent(*project, 1, "Новое", error));
        CHECK(error.find(indexPath) != std::string::npos);
        CHECK_FALSE(create.commit(history));
        CHECK_FALSE(project->dirty());
        REQUIRE(project->save(error));
        CHECK(readText(dir / indexPath) == indexText);
        CHECK(readText(dir / commonEventPath(1)) == event1);
    }
    // Списка нет, файлы событий 1 и 2 есть: новое — 3; файл, который уже есть, не создаётся.
    std::filesystem::remove(dir / indexPath);
    {
        auto project = openDir(dir);
        CHECK_FALSE(project->exists(indexPath));
        CHECK(newCommonEventId(*project, error) == 3);
        CHECK_FALSE(addCommonEvent(*project, 2, "Новое", error));
        CHECK(error.find(commonEventPath(2)) != std::string::npos);
        CHECK_FALSE(project->dirty());
        History history;
        Transaction create(*project, "Новое общее событие", {indexPath, commonEventPath(3)});
        REQUIRE(addCommonEvent(*project, 3, "Часы", error));
        REQUIRE(create.commit(history));
        REQUIRE(project->save(error));
        REQUIRE(project->document(indexPath) != nullptr);
        CHECK(commonEventIds(*project->document(indexPath)) == std::vector<int>{3});
        CHECK(stringOr(*project->document(commonEventPath(3)), "name") == "Часы");
        CHECK(readText(dir / commonEventPath(1)) == event1);
    }
}

TEST_CASE("Общие события (M7a): «Удалить» не трогает событие, если index.json не разбирается или его нет в списке") {
    const test::TempFolder dir = copyDemo("rccfrg-common-delete-m7a");
    const std::string indexPath(kCommonIndexPath);
    const std::string indexText = R"({ "format": "rccfrg.common-events", "version": 1, "events": [1, 2,] })";
    const std::string indexGood = readText(dir / indexPath);
    const std::string event1 = readText(dir / commonEventPath(1));
    writeText(dir / indexPath, indexText);
    std::string error;
    {
        auto project = openDir(dir);
        REQUIRE(project->broken(indexPath));
        // Выбор в панели остался от списка, который потом сломался (правка вне редактора, отмена): раньше
        // «Удалить» удаляло файл события, а запись о нём оставалась в списке с ошибкой.
        History history;
        Transaction remove(*project, "Удалить общее событие", {indexPath, commonEventPath(1)});
        CHECK_FALSE(removeCommonEvent(*project, 1, error));
        CHECK(error.find(indexPath + " не разбирается") != std::string::npos);
        CHECK_FALSE(remove.commit(history));
        CHECK_FALSE(project->dirty());
        REQUIRE(project->save(error));
        CHECK(readText(dir / indexPath) == indexText);
        CHECK(readText(dir / commonEventPath(1)) == event1);
    }
    // Список исправен: файл события без записи в списке (панель его не показывает) не удаляется; событие
    // из списка удаляется вместе с записью, отмена возвращает оба.
    writeText(dir / indexPath, indexGood);
    const std::string orphanText = data::writeJson(newCommonEvent(3, "Сирота"), data::JsonStyle::Expanded);
    writeText(dir / commonEventPath(3), orphanText);
    {
        auto project = openDir(dir);
        History history;
        error.clear();
        CHECK_FALSE(removeCommonEvent(*project, 3, error));
        CHECK(error.find("#3 нет в " + indexPath) != std::string::npos);
        CHECK_FALSE(project->dirty());
        Transaction remove(*project, "Удалить общее событие", {indexPath, commonEventPath(1)});
        REQUIRE(removeCommonEvent(*project, 1, error));
        REQUIRE(remove.commit(history));
        REQUIRE(project->save(error));
        CHECK_FALSE(std::filesystem::exists(dir / commonEventPath(1)));
        CHECK(commonEventIds(*project->document(indexPath)) == std::vector<int>{2});
        CHECK(readText(dir / commonEventPath(3)) == orphanText);
        history.undo(*project);
        REQUIRE(project->save(error));
        CHECK(readText(dir / commonEventPath(1)) == event1);
        CHECK(readText(dir / indexPath) == indexGood);
    }
}

TEST_CASE("Создание файла (M7a): раздел «Система» и перевод снаряжения не затирают файл с ошибкой JSON") {
    const test::TempFolder dir = copyDemo("rccfrg-create-broken-m7a");
    const std::string systemPath = sectionPath(DbSection::System);
    const std::string systemText = readText(dir / systemPath) + "{ broken";
    writeText(dir / systemPath, systemText);
    std::string error;
    {
        auto project = openDir(dir);
        REQUIRE(project->broken(systemPath));
        CHECK(project->exists(systemPath));
        // Как кнопка «Создать файл раздела»: раньше раздел по умолчанию заменял файл при сохранении.
        History history;
        Transaction create(*project, "Система", {systemPath});
        CHECK_FALSE(project->createDocument(systemPath, newSectionDocument(DbSection::System), error));
        CHECK(error.find(systemPath) != std::string::npos);
        CHECK_FALSE(create.commit(history));
        REQUIRE(project->save(error));
        CHECK(readText(dir / systemPath) == systemText);
        // Документ есть — тоже не создаётся; удалённый в редакторе — создаётся.
        const std::string itemsPath = sectionPath(DbSection::Items);
        CHECK(project->exists(itemsPath));
        CHECK_FALSE(project->createDocument(itemsPath, newSectionDocument(DbSection::Items), error));
        CHECK_FALSE(project->dirty());
        project->setDocument(itemsPath, std::nullopt);
        CHECK_FALSE(project->exists(itemsPath));
        CHECK(project->createDocument(itemsPath, newSectionDocument(DbSection::Items), error));
        CHECK(project->exists(itemsPath));
    }

    // Перевод снаряжения: weapons.json с ошибкой — не переводится (раньше вещи уходили в новый раздел,
    // который затирал файл), ничего не изменено.
    const test::TempFolder legacyDir = copyDemo("rccfrg-migrate-broken-m7a");
    {
        auto project = openDir(legacyDir);
        makeLegacyEquipment(*project);
        REQUIRE(project->save(error));
    }
    const std::string weaponsPath = sectionPath(DbSection::Weapons);
    const std::string weaponsText = R"({ "format": "rccfrg.weapons", )";
    writeText(legacyDir / weaponsPath, weaponsText);
    {
        auto project = openDir(legacyDir);
        REQUIRE(hasLegacyEquipment(*project));
        REQUIRE(project->broken(weaponsPath));
        History history;
        Transaction migrate(*project, "перевод", {});
        const EquipmentSplit split = splitLegacyEquipment(*project, migrate, legacySlots(*project));
        CHECK(split.error.find(weaponsPath) != std::string::npos);
        CHECK(split.files.empty());
        CHECK_FALSE(migrate.commit(history));
        CHECK(hasLegacyEquipment(*project));
        REQUIRE(project->save(error));
        CHECK(readText(legacyDir / weaponsPath) == weaponsText);
        CHECK(std::filesystem::exists(legacyDir / kLegacyEquipmentPath));
    }
}

TEST_CASE("Дерево карт (M7a): новая карта не затирает файл карты без записи в дереве") {
    const test::TempFolder dir = copyDemo("rccfrg-map-orphan-m7a");
    const std::string orphanPath = std::string(kMapsDir) + "map001.json";
    const std::string orphanText = R"({ "format": "rccfrg.map", )";
    writeText(dir / orphanPath, orphanText);
    auto project = openDir(dir);
    const JsonDocument* index = project->document(kMapIndexPath);
    REQUIRE(index != nullptr);
    CHECK(uniqueMapId(*index) == "map001");
    CHECK(uniqueMapId(*index, *project) == "map002");
    std::string error;
    CHECK_FALSE(project->createDocument(
        orphanPath, newMapDocument("map001", "Карта", 20, 15, {"field"}, SlotLists{{{"field", 1}}, {}, {}, {}}, 0),
        error));
    REQUIRE(project->save(error));
    CHECK(readText(dir / orphanPath) == orphanText);
}
