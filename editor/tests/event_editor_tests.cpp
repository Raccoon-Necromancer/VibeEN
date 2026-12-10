// Редактор событий (M5b): таблица команд против разборщика движка, список строк с отступами,
// правки дерева команд, события, страницы, буфер обмена.

#include <rccfrg/editor/command_list.hpp>
#include <rccfrg/editor/command_table.hpp>
#include <rccfrg/editor/event_documents.hpp>

#include <rccfrg/data/map.hpp>
#include <rccfrg/gameplay/game_data.hpp>

#include <doctest/doctest.h>

#include <set>
#include <string>

using namespace rccfrg;
using namespace rccfrg::editor;

namespace {

const gameplay::GameData& demo() {
    static const gameplay::GameData game = [] {
        auto loaded = gameplay::loadGameData(std::string(RCCFRG_DEMO_DIR) + "/game.rccfrg");
        REQUIRE_MESSAGE(loaded.ok(), loaded.error);
        return std::move(*loaded.value);
    }();
    return game;
}

// Карта 4×4 демо-тайлсета с одним событием, у страницы которого команды commands.
JsonDocument mapWith(const JsonDocument& commands) {
    JsonDocument map = JsonDocument::parse(R"({ "format": "rccfrg.map", "version": 3, "id": "m", "width": 4,
        "height": 4, "tilemaps": ["field"],
        "layers": [ { "name": "ground", "tilesets": [ { "tilemap": "field", "tileset": 1 } ],
                      "tiles": [0,0,0,0, 0,0,0,0, 0,0,0,0, 0,0,0,0] } ],
        "events": [ { "id": 1, "x": 0, "y": 0, "pages": [ { "commands": [] } ] } ] })");
    map["events"][0]["pages"][0]["commands"] = commands;
    return map;
}

data::LoadResult<data::MapDef> parse(const JsonDocument& map, const data::Database* database) {
    const std::string text = data::writeJson(map, data::JsonStyle::Map);
    return data::parseMap({reinterpret_cast<const std::uint8_t*>(text.data()), text.size()}, "m.json", database);
}

const JsonPointer kList("/events/0/pages/0/commands");

// Ветки с разными видами вложенных списков.
JsonDocument sampleCommands() {
    return JsonDocument::parse(R"([
      { "cmd": "text", "text": "a" },
      { "cmd": "choice", "options": ["Да", "Нет"], "cancel": 1,
        "branches": [ [ { "cmd": "set-var", "id": 1, "op": "=", "value": 1 } ], [] ] },
      { "cmd": "if", "cond": { "switch": 1 }, "then": [ { "cmd": "wait", "frames": 5 } ],
        "else": [ { "cmd": "loop", "commands": [ { "cmd": "break" } ] } ] },
      { "cmd": "battle", "troop": 1, "canLose": true, "win": [ { "cmd": "wait", "frames": 1 } ] } ])");
}

std::string kinds(const std::vector<CommandRow>& rows) {
    std::string result;
    for (const CommandRow& row : rows) {
        const char kind = row.kind == CommandRow::Kind::Command  ? 'C'
                          : row.kind == CommandRow::Kind::Branch ? 'B'
                          : row.kind == CommandRow::Kind::End    ? 'E'
                                                                 : '_';
        result += std::to_string(row.indent) + kind + " ";
    }
    return result;
}

} // namespace

TEST_CASE("каждая команда таблицы по умолчанию разбирается движком (с БД демо)") {
    const gameplay::GameData& game = demo();
    const CommandDefaults defaults = commandDefaults(game, "meadow", {});
    std::set<std::string> ids;
    for (const CommandDesc& desc : commandTable()) {
        ids.insert(std::string(desc.id));
        JsonDocument command = defaultCommand(desc.id, defaults);
        CHECK(stringOr(command, "cmd") == desc.id);
        JsonDocument list = JsonDocument::array({command});
        if (desc.loopOnly) {
            list = JsonDocument::array({JsonDocument::object({{"cmd", "loop"}, {"commands", list}})});
        }
        const auto parsed = parse(mapWith(list), &game.database);
        const std::string message = std::string(desc.id) + ": " + parsed.error;
        CHECK_MESSAGE(parsed.ok(), message);
        // Строка-сводка строится без исключений и начинается с названия команды.
        SummaryContext context;
        context.game = &game;
        CHECK(commandSummary(command, context).starts_with("cmd." + std::string(desc.id)));
        // Возможность команды (M14b) — одна у редактора и движка: по имени и по виду разобранной команды.
        if (parsed.ok() && !desc.loopOnly) {
            const data::EventCommand& engineCommand = parsed.value->events[0].pages[0].commands[0];
            CHECK(data::commandName(engineCommand) == desc.id);
            CHECK(data::commandFeature(engineCommand) == data::commandFeature(desc.id));
        }
    }
    // Каждая команда таблицы возможностей есть в таблице команд.
    for (const data::FeatureInfo& feature : data::featureTable()) {
        for (const std::string_view cmd : feature.commands) {
            CHECK_MESSAGE(findCommand(cmd) != nullptr, cmd);
        }
    }
    CHECK(ids.size() == commandTable().size()); // ID не повторяются

    // Все команды движка описаны в таблице: список берём из сообщения о неизвестной команде.
    const auto unknown = parse(mapWith(JsonDocument::parse(R"([{ "cmd": "no-such-command" }])")), nullptr);
    REQUIRE_FALSE(unknown.ok());
    const std::string marker = "(есть: ";
    const std::size_t start = unknown.error.find(marker);
    REQUIRE(start != std::string::npos);
    std::string known = unknown.error.substr(start + marker.size());
    known = known.substr(0, known.find(')'));
    std::set<std::string> engine;
    std::size_t pos = 0;
    while (pos < known.size()) {
        const std::size_t comma = known.find(", ", pos);
        engine.insert(known.substr(pos, comma == std::string::npos ? std::string::npos : comma - pos));
        pos = comma == std::string::npos ? known.size() : comma + 2;
    }
    CHECK(engine == ids);
}

TEST_CASE("список строк: ветви, концы блоков и строки вставки") {
    const JsonDocument map = mapWith(sampleCommands());
    const std::vector<CommandRow> rows = commandRows(map, kList);
    // text; choice: «Да» (set-var, ◆), «Нет» (◆), конец; if (wait, ◆), «Иначе» (loop (break, ◆), конец, ◆), конец;
    // battle: «Победа» (wait, ◆), «Побег» (◆), «Поражение» (◆), конец; ◆.
    CHECK(kinds(rows) == "0C 0C 0B 1C 1_ 0B 1_ 0E 0C 1C 1_ 0B 1C 2C 2_ 1E 1_ 0E "
                         "0C 0B 1C 1_ 0B 1_ 0B 1_ 0E 0_ ");
    CHECK(rows[2].branch == "branches/0");
    CHECK(rows[2].label == "Да");
    CHECK(rows[3].command == JsonPointer("/events/0/pages/0/commands/1/branches/0/0"));
    CHECK(rows[11].term == "branch.else");
    CHECK(rows[13].command == JsonPointer("/events/0/pages/0/commands/2/else/0/commands/0"));
    CHECK(rows.back().index == 4);
    // Каждая строка команды указывает на объект с "cmd".
    for (const CommandRow& row : rows) {
        if (row.kind == CommandRow::Kind::Command) {
            const JsonDocument* command = resolve(map, row.command);
            REQUIRE(command != nullptr);
            CHECK(command->contains("cmd"));
        }
    }
    // Без "else" строки «Иначе» нет; у боя без побега — нет ветви побега.
    JsonDocument small = mapWith(JsonDocument::parse(
        R"([{ "cmd": "if", "cond": { "switch": 1 } }, { "cmd": "battle", "troop": 1, "canEscape": false }])"));
    CHECK(kinds(commandRows(small, kList)) == "0C 1_ 0E 0C 0B 1_ 0E 0_ ");
    // Списка нет — одна строка вставки.
    CHECK(kinds(commandRows(small, JsonPointer("/events/0/pages/5/commands"))) == "0_ ");
}

TEST_CASE("копия всего списка и вставка в пустой — то же дерево") {
    const JsonDocument map = mapWith(sampleCommands());
    JsonDocument copy = mapWith(JsonDocument::array());
    insertCommands(copy, kList, 0, copyCommands(map, kList, 0, 100));
    CHECK(copy == map);
}

TEST_CASE("вставка и удаление в каждом виде ветвей") {
    JsonDocument map = mapWith(sampleCommands());
    const JsonDocument wait = JsonDocument::array({JsonDocument::parse(R"({ "cmd": "wait", "frames": 2 })")});
    const JsonPointer command = kList / std::size_t{2};
    // then, else, тело цикла, вариант выбора, ветвь боя, ветвь «Иначе», которой ещё нет.
    insertCommands(map, command / "then", 1, wait);
    insertCommands(map, command / "else" / std::size_t{0} / "commands", 0, wait);
    insertCommands(map, kList / std::size_t{1} / "branches" / std::size_t{1}, 0, wait);
    insertCommands(map, kList / std::size_t{3} / "lose", 0, wait);
    CHECK(parse(map, &demo().database).ok());
    const JsonDocument& commands = map["events"][0]["pages"][0]["commands"];
    CHECK(commands[2]["then"].size() == 2);
    CHECK(commands[2]["else"][0]["commands"][0]["cmd"] == "wait");
    CHECK(commands[1]["branches"][1].size() == 1);
    CHECK(commands[3]["lose"].size() == 1);

    JsonDocument noElse = mapWith(JsonDocument::parse(R"([{ "cmd": "if", "cond": { "switch": 1 } }])"));
    insertCommands(noElse, kList / std::size_t{0} / "else", 0, wait);
    CHECK(noElse["events"][0]["pages"][0]["commands"][0]["else"].size() == 1);

    CHECK(removeCommands(map, command / "then", 0, 5) == 2);
    CHECK(map["events"][0]["pages"][0]["commands"][2]["then"].empty());
    CHECK(removeCommands(map, kList, 1, 2) == 2);
    CHECK(map["events"][0]["pages"][0]["commands"].size() == 2);
    CHECK(removeCommands(map, kList, 7, 1) == 0);
}

TEST_CASE("перенос команд: в другой список, вниз по тому же, внутрь себя — нельзя") {
    JsonDocument map = mapWith(sampleCommands());
    // Сообщение (0) — внутрь ветви «Да» выбора (1): после удаления выбор становится 0-м.
    JsonPointer list;
    std::size_t index = 0;
    REQUIRE(moveCommands(map, kList, 0, 1, kList / std::size_t{1} / "branches" / std::size_t{0}, 1, &list, &index));
    CHECK(list == JsonPointer("/events/0/pages/0/commands/0/branches/0"));
    CHECK(index == 1);
    const JsonDocument& commands = map["events"][0]["pages"][0]["commands"];
    CHECK(commands[0]["cmd"] == "choice");
    CHECK(commands[0]["branches"][0][1]["cmd"] == "text");

    // Выбор (0) — в конец того же списка.
    REQUIRE(moveCommands(map, kList, 0, 1, kList, 3, &list, &index));
    CHECK(index == 2);
    CHECK(map["events"][0]["pages"][0]["commands"][2]["cmd"] == "choice");

    // Условие — внутрь своей же ветви.
    const JsonDocument before = map;
    CHECK_FALSE(moveCommands(map, kList, 0, 1, kList / std::size_t{0} / "then", 0));
    CHECK(map == before);
    CHECK(parse(map, &demo().database).ok());
}

TEST_CASE("строка по пути ошибки движка") {
    JsonDocument map = mapWith(sampleCommands());
    map["events"][0]["pages"][0]["commands"][2]["else"][0]["commands"][0]["cmd"] = "brake";
    const auto parsed = parse(map, nullptr);
    REQUIRE_FALSE(parsed.ok());
    const std::string path = parsed.field;
    CHECK(path == "events[0].pages[0].commands[2].else[0].commands[0].cmd");
    const std::vector<CommandRow> rows = commandRows(map, kList);
    const int row = rowForEnginePath(rows, path);
    REQUIRE(row >= 0);
    CHECK(rows[static_cast<std::size_t>(row)].command == JsonPointer("/events/0/pages/0/commands/2/else/0/commands/0"));
    CHECK(rowForEnginePath(rows, "events[0].name") == -1);
    CHECK(enginePath(JsonPointer("/events/2/pages/0")) == "events[2].pages[0]");
}

TEST_CASE("варианты выбора: ветви по числу вариантов, отмена в пределах") {
    JsonDocument choice = sampleCommands()[1];
    setChoiceOptions(choice, {"Один"});
    CHECK(choice["branches"].size() == 1);
    CHECK(choice["branches"][0].size() == 1); // ветвь первого варианта сохранилась
    CHECK_FALSE(choice.contains("cancel"));
    setChoiceOptions(choice, {"Один", "Два", "Три"});
    CHECK(choice["branches"].size() == 3);
    CHECK(choice["branches"][2].empty());
    CHECK(parse(mapWith(JsonDocument::array({choice})), nullptr).ok());
}

TEST_CASE("события: новый ID, копия получает новый ID и клетку, перенос, удаление") {
    JsonDocument map = mapWith(JsonDocument::array());
    CHECK(nextEventId(map) == 2);
    CHECK(eventAt(map, 0, 0) == 1);
    CHECK(eventAt(map, 1, 0) == 0);
    const int id = addEvent(map, newEvent(0, "Житель", 0, 0), 2, 3);
    CHECK(id == 2);
    CHECK(eventAt(map, 2, 3) == 2);
    CHECK(map["events"][1]["name"] == "Житель");

    // Копия: тот же вид, новый ID, другая клетка; ключи — в привычном порядке.
    JsonDocument copy = map["events"][1];
    const int copied = addEvent(map, copy, 3, 3);
    CHECK(copied == 3);
    const JsonDocument& event = map["events"][2];
    CHECK(event["name"] == "Житель");
    std::vector<std::string> keys;
    for (auto it = event.begin(); it != event.end(); ++it) {
        keys.push_back(it.key());
    }
    CHECK(keys == std::vector<std::string>{"id", "name", "x", "y", "pages"});

    CHECK(moveEvent(map, 3, 1, 1));
    CHECK_FALSE(moveEvent(map, 3, 1, 1)); // уже там
    CHECK(eventAt(map, 1, 1) == 3);
    CHECK(removeEvent(map, 2));
    CHECK_FALSE(removeEvent(map, 2));
    CHECK(eventIndex(map, 3) == 1);
    CHECK(parse(map, nullptr).ok());
}

TEST_CASE("вставка событий (M7a, M11a): тайла графики нет в тайлмапах карты — графика снимается, карта разбирается") {
    // Событие скопировано с другой карты: ячейка за краем палитры тайлсета, анитайл чужого тайлмапа и ячейка
    // тайлсета "field", которая есть.
    const JsonDocument items = JsonDocument::parse(R"([
      { "id": 7, "name": "Сундук", "x": 5, "y": 5, "pages": [
          { "graphic": { "tile": { "tilemap": "field", "tileset": 1, "at": [40, 40] } } },
          { "graphic": { "tile": { "tilemap": "field", "tileset": 1, "at": [5, 2] } } },
          { "graphic": { "tile": { "tilemap": "forest", "anitile": 1 } } } ] },
      { "id": 8, "name": "Куст", "x": 6, "y": 5, "pages": [ { "graphic": { "sheet": "squirrel", "direction": "left" } } ] } ])");
    JsonDocument map = mapWith(JsonDocument::array());
    const data::TilemapDatabase& tilemaps = demo().tilemaps;
    const PastedEvents pasted = pasteEvents(map, items, 3, 1, 4, 4, tilemaps);
    CHECK(pasted.first == 2);
    CHECK(pasted.droppedTiles == 2);
    CHECK(map["events"][1]["x"] == 3);
    CHECK(map["events"][1]["y"] == 1);
    CHECK(map["events"][2]["x"] == 3); // правее края карты — у края
    CHECK(eventAt(map, 3, 1) == 3);
    const data::LoadResult<data::MapDef> parsed = parse(map, nullptr);
    REQUIRE_MESSAGE(parsed.ok(), parsed.error);
    // Раньше чужой тайл вставлялся как есть, и карта переставала разбираться до отмены.
    CHECK_MESSAGE(data::validateMapTiles(*parsed.value, tilemaps).empty(),
                  data::validateMapTiles(*parsed.value, tilemaps));
    const JsonDocument& pages = map["events"][1]["pages"];
    CHECK_FALSE(pages[0]["graphic"].contains("tile"));
    CHECK(pages[1]["graphic"]["tile"]["at"] == JsonDocument::array({5, 2})); // тайл из тайлмапа остаётся
    CHECK_FALSE(pages[2]["graphic"].contains("tile"));
    CHECK(map["events"][2]["pages"][0]["graphic"]["sheet"] == "squirrel");
    CHECK(pasteEvents(map, JsonDocument::array(), 0, 0, 4, 4, tilemaps).first == 0);
}

TEST_CASE("страницы: вставка, перестановка, последняя не удаляется") {
    JsonDocument event = newEvent(1, "", 0, 0);
    JsonDocument second = newEventPage();
    second["trigger"] = "touch";
    insertPage(event, 5, second);
    CHECK(pageCount(event) == 2);
    CHECK(movePage(event, 1, -1));
    CHECK(event["pages"][0]["trigger"] == "touch");
    CHECK_FALSE(movePage(event, 0, -1));
    CHECK(removePage(event, 0));
    CHECK_FALSE(removePage(event, 0));
    CHECK(pageCount(event) == 1);
}

TEST_CASE("ключи по порядку формата") {
    JsonDocument page = JsonDocument::parse(R"({ "graphic": { "sheet": "a" }, "commands": [] })");
    setOrdered(page, "trigger", "touch", kPageKeyOrder);
    setOrdered(page, "conditions", JsonDocument::object(), kPageKeyOrder);
    setOrdered(page, "custom", 1, kPageKeyOrder); // незнакомый ключ — в конец
    std::vector<std::string> keys;
    for (auto it = page.begin(); it != page.end(); ++it) {
        keys.push_back(it.key());
    }
    CHECK(keys == std::vector<std::string>{"conditions", "graphic", "trigger", "commands", "custom"});
}

TEST_CASE("буфер обмена: текст JSON туда и обратно") {
    const JsonDocument items = sampleCommands();
    const std::string text = clipboardText(ClipboardKind::Commands, items);
    CHECK(text.find("\"format\": \"rccfrg.clipboard\"") != std::string::npos);
    const std::optional<ClipboardContent> content = parseClipboard(text);
    REQUIRE(content.has_value());
    CHECK(content->kind == ClipboardKind::Commands);
    CHECK(content->items == items);
    CHECK_FALSE(parseClipboard("просто текст").has_value());
    CHECK_FALSE(parseClipboard(R"({ "format": "rccfrg.clipboard", "kind": "maps", "items": [] })").has_value());
}

TEST_CASE("общие события: ID и список") {
    JsonDocument index = newCommonEventIndex();
    CHECK(nextCommonEventId(index) == 1);
    addCommonEventId(index, 1);
    addCommonEventId(index, 4);
    CHECK(nextCommonEventId(index) == 5);
    CHECK(commonEventIds(index) == std::vector<int>{1, 4});
    CHECK(removeCommonEventId(index, 1));
    CHECK(commonEventIds(index) == std::vector<int>{4});
    CHECK(commonEventPath(4) == "data/common-events/4.json");
    const JsonDocument event = newCommonEvent(4, "Часы");
    const std::string text = data::writeJson(event, data::JsonStyle::Expanded);
    CHECK(data::parseCommonEvent({reinterpret_cast<const std::uint8_t*>(text.data()), text.size()}, "4.json").ok());
}

TEST_CASE("сводка: имена переменных и записей БД, условие") {
    const gameplay::GameData& game = demo();
    SummaryContext context;
    context.game = &game;
    context.text = [&game](std::string_view value) { return game.text(value); };
    context.term = [](std::string_view key) {
        if (key == "cond.switch") {
            return std::string("переключатель {0} {1}");
        }
        return std::string(key);
    };
    CHECK(commandSummary(JsonDocument::parse(R"({ "cmd": "set-var", "id": "garden_answer", "op": "+=", "value": 2 })"),
                         context) == "cmd.set-var: #1 garden_answer += 2");
    CHECK(conditionSummary(JsonDocument::parse(R"({ "switch": 1 })"), context) == "переключатель #1 clock value.on");
    const std::string battle = commandSummary(JsonDocument::parse(R"({ "cmd": "battle", "troop": 1 })"), context);
    CHECK(battle.starts_with("cmd.battle: #1 "));
    CHECK(battle.size() > std::string("cmd.battle: #1 ").size()); // имя группы из БД
    std::map<std::string, int, std::less<>> uses;
    countStringKeys(JsonDocument::parse(R"({ "a": "str:x", "b": ["str:x", "str:y", "z"] })"), uses);
    CHECK(uses["str:x"] == 2);
    CHECK(uses["str:y"] == 1);
    CHECK(uses.size() == 2);
}

TEST_CASE("сводка «Звук» с позицией (M15b): место и радиус; без позиции — только файл") {
    SummaryContext context;
    context.term = [](std::string_view key) {
        if (key == "summary.soundAt") {
            return std::string("{0}, радиус {1}");
        }
        if (key == "value.target.cell") {
            return std::string("клетка ({0}, {1})");
        }
        return std::string(key);
    };
    CHECK(commandSummary(JsonDocument::parse(R"({ "cmd": "play-sound", "file": "assets/audio/sounds/ok.ogg" })"),
                         context) == "cmd.play-sound: assets/audio/sounds/ok.ogg");
    CHECK(commandSummary(JsonDocument::parse(R"({ "cmd": "play-sound", "file": "a.ogg", "target": "cell", "x": 3,
                                                  "y": 4, "radius": 5 })"),
                         context) == "cmd.play-sound: a.ogg — клетка (3, 4), радиус 5");
    CHECK(commandSummary(JsonDocument::parse(R"({ "cmd": "play-sound", "file": "a.ogg", "target": 7 })"), context) ==
          "cmd.play-sound: a.ogg — value.target.event, радиус 8");
}

TEST_CASE("сводка «Эффект звука» (M15c): пресет по названию, доля, шины, время; без пресета — снять") {
    const gameplay::GameData& game = demo();
    SummaryContext context;
    context.game = &game;
    context.term = [](std::string_view key) {
        if (key == "summary.frames") {
            return std::string("{0} шагов");
        }
        if (key == "fxPreset.cave") {
            return std::string("Пещера");
        }
        return std::string(key);
    };
    CHECK(commandSummary(JsonDocument::parse(R"({ "cmd": "audio-effect", "bus": "all", "preset": "cave", "share": 80,
                                                  "frames": 30, "wait": true })"),
                         context) == "cmd.audio-effect: Пещера 80 % — value.effectBus.all, 30 шагов, summary.wait");
    CHECK(commandSummary(JsonDocument::parse(R"({ "cmd": "audio-effect", "bus": "music", "preset": "" })"), context) ==
          "cmd.audio-effect: summary.audioEffectOff — value.effectBus.music, 60 шагов");
    // Свой пресет — по своему названию; без названия — по ID.
    data::EffectPresetDef cellar;
    cellar.id = "cellar";
    cellar.name = "Погреб";
    CHECK(effectPresetName(cellar, context.term) == "Погреб");
    cellar.name.clear();
    CHECK(effectPresetName(cellar, context.term) == "cellar");
    CHECK(effectPresetName(*data::defaultEffectPreset("cave"), context.term) == "Пещера");
}
