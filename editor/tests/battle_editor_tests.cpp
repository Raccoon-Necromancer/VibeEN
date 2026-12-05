// Группы врагов и анимации в редакторе (M6b): формы по описаниям полей, перестановка и удаление врагов
// с переписыванием ссылок страниц, кадры анимации со сдвигом событий и удара; демо после правок проходит
// разбор движком.

#include <rccfrg/editor/battle_documents.hpp>
#include <rccfrg/editor/command_table.hpp>
#include <rccfrg/editor/database_documents.hpp>

#include <rccfrg/data/json_writer.hpp>

#include <doctest/doctest.h>

#include <filesystem>
#include <fstream>
#include <iterator>

using namespace rccfrg;
using namespace rccfrg::editor;

namespace {

JsonDocument parse(std::string_view text) {
    std::string error;
    std::optional<JsonDocument> document =
        data::parseJsonDocument({reinterpret_cast<const std::uint8_t*>(text.data()), text.size()}, error);
    REQUIRE_MESSAGE(document.has_value(), error);
    return *document;
}

JsonDocument readDemo(std::string_view file) {
    std::ifstream in(std::filesystem::path(RCCFRG_DEMO_DIR) / "data" / "database" / file, std::ios::binary);
    const std::string text{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    return parse(text);
}

// Группа: слайм, слайм, жук; страница — «HP врага 1», команды с номерами врагов (одна — во вложенной ветви).
JsonDocument testTroop() {
    return parse(
        R"({ "id": 9, "name": "Трое", "members": [ { "enemy": 1, "x": 0.2 }, { "enemy": 1 }, { "enemy": 3, "x": 0.8 } ],
      "pages": [ { "conditions": { "enemyHp": { "enemy": 1, "max": 50 } }, "commands": [
        { "cmd": "change-hp", "enemy": 2, "op": "-", "amount": 5 },
        { "cmd": "if", "cond": { "switch": { "id": 1, "value": true } }, "then": [ { "cmd": "enemy-escape", "enemy": 0 } ] },
        { "cmd": "change-state", "enemy": "all", "op": "add", "state": 2 } ] } ] })");
}

std::string checkTroops(const JsonDocument& troop) {
    JsonDocument document = newSectionDocument(DbSection::Troops);
    appendRecord(document, DbSection::Troops, troop);
    return checkSection(DbSection::Troops, document, "troops.json", nullptr).message;
}

} // namespace

TEST_CASE("группы и анимации — формы по описаниям полей") {
    for (const DbSection section : {DbSection::Troops, DbSection::Animations}) {
        const DbSectionDesc& desc = sectionDesc(section);
        CAPTURE(desc.id);
        CHECK(desc.hasForm());
        for (const DbField& field : desc.fields) {
            CHECK(std::find(desc.keyOrder.begin(), desc.keyOrder.end(), field.key) != desc.keyOrder.end());
        }
    }
    // После M6b все разделы-списки — с формами.
    for (const DbSectionDesc& desc : databaseSections()) {
        if (desc.isList()) {
            CHECK_MESSAGE(desc.hasForm(), desc.id);
        }
    }
}

TEST_CASE("враги группы: перестановка и удаление переписывают ссылки страниц") {
    JsonDocument troop = testTroop();
    REQUIRE_MESSAGE(checkTroops(troop).empty(), checkTroops(troop));
    CHECK(troopEnemyRefs(troop, 1) == 1);
    CHECK(troopEnemyRefs(troop, 2) == 1);
    CHECK(troopEnemyRefs(troop, 0) == 1);

    // 0 ↔ 2: жук первым, место среднего слайма (без "x" — 0.5) закрепляется.
    REQUIRE(swapTroopMembers(troop, 0, 2));
    CHECK(troop["members"][0]["enemy"] == 3);
    CHECK(troop["members"][2]["enemy"] == 1);
    CHECK(troop["members"][1]["x"].get<double>() == doctest::Approx(0.5));
    const JsonDocument& page = troop["pages"][0];
    CHECK(page["conditions"]["enemyHp"]["enemy"] == 1);
    CHECK(page["commands"][0]["enemy"] == 0);
    CHECK(page["commands"][1]["then"][0]["enemy"] == 2);
    CHECK(page["commands"][2]["enemy"] == "all");
    CHECK(checkTroops(troop).empty());

    // Убрать врага 1: ссылка на него — ошибка с местом, на следующего — сдвигается.
    REQUIRE(removeTroopMember(troop, 1));
    CHECK(troop["members"].size() == 2);
    CHECK(troop["pages"][0]["conditions"]["enemyHp"]["enemy"] == -1);
    CHECK(troop["pages"][0]["commands"][1]["then"][0]["enemy"] == 1);
    const std::string error = checkTroops(troop);
    CHECK(error.find("enemyHp.enemy") != std::string::npos);
    // Последнего не убрать: в группе хотя бы один враг.
    JsonDocument single = parse(R"({ "id": 1, "members": [ { "enemy": 1 } ] })");
    CHECK_FALSE(removeTroopMember(single, 0));
}

TEST_CASE("враги группы: новый — в свободное место, «поровну», не больше восьми") {
    JsonDocument troop = parse(R"({ "id": 1, "members": [ { "enemy": 1 }, { "enemy": 2 } ] })");
    // Двое без "x" стоят на 0.25 и 0.75 — новый встаёт посередине, места старых закреплены.
    CHECK(addTroopMember(troop, 3) == 2);
    CHECK(troop["members"][0]["x"].get<double>() == doctest::Approx(0.25));
    CHECK(troop["members"][1]["x"].get<double>() == doctest::Approx(0.75));
    CHECK(troop["members"][2]["x"].get<double>() == doctest::Approx(0.5));
    CHECK(checkTroops(troop).empty());
    while (troop["members"].size() < kMaxTroopMembers) {
        CHECK(addTroopMember(troop, 1) >= 0);
    }
    CHECK(addTroopMember(troop, 1) == -1);
    CHECK(checkTroops(troop).empty());
    spreadTroopMembers(troop);
    CHECK_FALSE(troop["members"][0].contains("x"));
    CHECK(roundFraction(0.3649) == doctest::Approx(0.36));
    CHECK(roundFraction(1.2) == doctest::Approx(1.0));
    // Новая страница разбирается и выполняется (ход 1).
    troop["pages"] = JsonDocument::array({newTroopPage()});
    CHECK(checkTroops(troop).empty());
}

TEST_CASE("кадры анимации: ячейки, запись числом, вставка, удаление и перестановка со сдвигом событий") {
    CHECK(frameCells(-1).empty());
    const JsonDocument one = frameCells(3);
    REQUIRE(one.size() == 1);
    CHECK(one[0]["cell"] == 3);
    CHECK(one[0]["opacity"] == 255);
    CHECK(compactFrame(one) == 3);
    CHECK(compactFrame(JsonDocument::array()) == -1);
    JsonDocument cells = frameCells(parse(R"([ { "cell": 2, "x": 4 }, 5 ])"));
    REQUIRE(cells.size() == 2);
    CHECK(compactFrame(cells) == parse(R"([ { "cell": 2, "x": 4 }, { "cell": 5 } ])"));

    JsonDocument animation = parse(R"({ "id": 1, "name": "Удар", "cellWidth": 192, "hit": 2, "frames": [0, 1, 2, 3],
      "events": [ { "frame": 0, "type": "sound", "file": "a.ogg" }, { "frame": 2, "type": "shake" },
                  { "type": "flash-screen" } ] })");
    insertAnimationFrame(animation, 1, 9);
    CHECK(animation["frames"] == parse("[0, 9, 1, 2, 3]"));
    CHECK(animation["hit"] == 3);
    CHECK(animation["events"][0]["frame"] == 0);
    CHECK(animation["events"][1]["frame"] == 3);
    CHECK_FALSE(animation["events"][2].contains("frame")); // кадр 0 без поля — без поля
    // Перенести кадр удара (3) в начало — удар и тряска идут за ним, остальные сдвигаются.
    REQUIRE(moveAnimationFrame(animation, 3, 0));
    CHECK(animation["frames"] == parse("[2, 0, 9, 1, 3]"));
    CHECK(animation["hit"] == 0);
    CHECK(animation["events"][1]["frame"] == 0);
    CHECK(animation["events"][0]["frame"] == 1);
    CHECK(animation["events"][2]["frame"] == 1);
    // Убрать последний кадр: его события — на предыдущий.
    animation["events"][1]["frame"] = 4;
    REQUIRE(removeAnimationFrame(animation, 4));
    CHECK(animation["events"][1]["frame"] == 3);
    JsonDocument document = newSectionDocument(DbSection::Animations);
    appendRecord(document, DbSection::Animations, animation);
    CHECK(checkSection(DbSection::Animations, document, "animations.json", nullptr).empty());
    JsonDocument last = parse(R"({ "id": 2, "name": "x", "frames": [0] })");
    CHECK_FALSE(removeAnimationFrame(last, 0));
}

TEST_CASE("кадры демо: ячейки и запись обратно — те же кадры") {
    const JsonDocument animations = readDemo("animations.json");
    for (const JsonDocument& animation : animations["animations"]) {
        for (const JsonDocument& frame : animation["frames"]) {
            CHECK(compactFrame(frameCells(frame)) == frame);
        }
    }
}

TEST_CASE("команды, которые в бою пропускаются") {
    CHECK(skippedInBattle("transfer"));
    CHECK(skippedInBattle("shop"));
    CHECK(skippedInBattle("plugin"));
    CHECK_FALSE(skippedInBattle("text"));
    CHECK_FALSE(skippedInBattle("change-hp"));
    CHECK_FALSE(skippedInBattle("enemy-escape"));
    for (const char* id : {"transfer", "move-route", "shop", "open-menu", "save-menu", "battle", "plugin", "script"}) {
        CHECK_MESSAGE(findCommand(id) != nullptr, id);
    }
}
