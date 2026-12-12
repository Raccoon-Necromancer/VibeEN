#include <rccfrg/data/database.hpp>
#include <rccfrg/data/event.hpp>
#include <rccfrg/data/map.hpp>
#include <rccfrg/data/project.hpp>
#include <rccfrg/data/reflect_json.hpp>
#include <rccfrg/data/save_file.hpp>

#include <doctest/doctest.h>

#include <nlohmann/json.hpp>

#include <cmath>

#include <ostream>
#include <span>
#include <string>
#include <string_view>

using namespace rccfrg::data;

namespace {

std::span<const std::uint8_t> bytes(std::string_view text) {
    return {reinterpret_cast<const std::uint8_t*>(text.data()), text.size()};
}

bool contains(const std::string& text, std::string_view part) {
    return text.find(part) != std::string::npos;
}

// depth уровней open … close, в самой глубине — inner.
std::string nested(std::string_view open, std::string_view close, int depth, std::string_view inner = {}) {
    std::string text;
    for (int i = 0; i < depth; ++i) {
        text += open;
    }
    text += inner;
    for (int i = 0; i < depth; ++i) {
        text += close;
    }
    return text;
}

} // namespace

TEST_CASE("Файл сохранения: круг «записать → прочитать»") {
    const std::string header = R"({"map":"meadow","party":[1,2],"playFrames":3600})";
    // Ключи — по алфавиту: так их выдаёт обратно JSON.
    std::string body = R"({"gold":30,"text":")";
    body += std::string(5000, 'a') + R"(","variables":{"1":2}})"; // сжимается
    const std::vector<std::uint8_t> file = encodeSaveFile(header, body);
    REQUIRE_FALSE(file.empty());
    CHECK(file.size() < body.size()); // тело сжато

    const auto full = decodeSaveFile(file, "slot1.sav");
    REQUIRE_MESSAGE(full.ok(), full.error);
    CHECK(full.value->header == R"({"map":"meadow","party":[1,2],"playFrames":3600})");
    CHECK(full.value->body == body);

    const auto headerOnly = decodeSaveFile(file, "slot1.sav", false);
    REQUIRE(headerOnly.ok());
    CHECK(headerOnly.value->body.empty());
    CHECK(contains(headerOnly.value->header, "meadow"));

    CHECK(encodeSaveFile("{нет", "{}").empty());
}

TEST_CASE("Файл сохранения: повреждения — понятная ошибка, а не падение") {
    const std::vector<std::uint8_t> file = encodeSaveFile(R"({"a":1})", R"({"b":[1,2,3]})");
    REQUIRE_FALSE(file.empty());

    // Испорчен байт в теле.
    std::vector<std::uint8_t> broken = file;
    broken[broken.size() - 8] ^= 0x5Au;
    CHECK(contains(decodeSaveFile(broken, "s.sav").error, "s.sav: файл повреждён (не сходится контрольная сумма)"));

    // Обрезан на каждой длине.
    for (std::size_t length = 0; length < file.size(); ++length) {
        const auto result = decodeSaveFile(std::span(file).first(length), "s.sav");
        CHECK_FALSE(result.ok());
        CHECK(contains(result.error, "s.sav: "));
    }

    CHECK(contains(decodeSaveFile(bytes("{\"format\":\"json\"}"), "s.sav").error, "это не файл сохранения"));

    // Версия контейнера из будущего.
    std::vector<std::uint8_t> future = file;
    future[8] = 99;
    CHECK(contains(decodeSaveFile(future, "s.sav").error, "более новой версией"));
}

TEST_CASE("Файл сохранения: глубже kMaxSaveDepth не пишется — такой файл не загрузился бы (M7a)") {
    // Загрузка отвергает тело глубже предела, а запись его пропускала: сохранение с глубоким значением
    // хранилища плагина ложилось поверх хорошего слота, и загрузить слот было уже нельзя.
    const int limit = static_cast<int>(kMaxSaveDepth);
    const std::vector<std::uint8_t> deepest = encodeSaveFile("{}", nested("[", "]", limit));
    REQUIRE_FALSE(deepest.empty());
    const auto loaded = decodeSaveFile(deepest, "s.sav");
    CHECK_MESSAGE(loaded.ok(), loaded.error);
    CHECK(encodeSaveFile("{}", nested("[", "]", limit + 1)).empty());
    CHECK(encodeSaveFile("{}", nested(R"({"next":)", "}", limit + 1, "null")).empty());
    CHECK(encodeSaveFile(nested("[", "]", limit + 1), "{}").empty());
    // Тысячи уровней — отказ ещё до to_cbor: он рекурсивный и переполнил бы стек.
    CHECK(encodeSaveFile("{}", nested("[", "]", 5000)).empty());
}

TEST_CASE("CRC-32 — как в zip") {
    CHECK(crc32(bytes("123456789")) == 0xCBF43926u);
    CHECK(crc32({}) == 0u);
}

TEST_CASE("Настройки: экранный геймпад — размер, прозрачность, место и размер элементов") {
    const auto parsed = parseSettings(bytes(R"({ "format": "rccfrg.settings", "version": 1,
      "virtualGamepad": { "size": 1.2, "transparency": 30,
        "elements": { "ok": { "x": 0.9, "y": 0.8, "scale": 1.5 }, "menu": { "scale": 0.7 } } } })"),
                                      "settings.json");
    REQUIRE_MESSAGE(parsed.ok(), parsed.error);
    const VirtualGamepadSettings& pad = parsed.value->virtualGamepad;
    CHECK(pad.size == doctest::Approx(1.2));
    CHECK(pad.transparency == 30);
    const PadPlacement& ok = pad.elements[1];
    CHECK(ok.placed());
    CHECK(ok.x == doctest::Approx(0.9));
    CHECK(ok.y == doctest::Approx(0.8));
    CHECK(ok.scale == doctest::Approx(1.5));
    CHECK_FALSE(pad.elements[4].placed()); // «≡» — на своём месте, только меньше
    CHECK(pad.elements[4].scale == doctest::Approx(0.7));
    CHECK(pad.elements[0] == PadPlacement{});

    const auto again = parseSettings(bytes(serializeSettings(*parsed.value)), "settings.json");
    REQUIRE_MESSAGE(again.ok(), again.error);
    CHECK(again.value->virtualGamepad == pad);

    // Без поля — всё по умолчанию.
    const auto plain = parseSettings(bytes(R"({ "format": "rccfrg.settings", "version": 1 })"), "s.json");
    REQUIRE(plain.ok());
    CHECK(plain.value->virtualGamepad == VirtualGamepadSettings{});

    const auto error = [](const char* json) { return parseSettings(bytes(json), "s.json").error; };
    CHECK(contains(error(R"({ "format": "rccfrg.settings", "version": 1, "virtualGamepad": { "size": 2 } })"),
                   "«virtualGamepad.size»"));
    CHECK(contains(error(R"({ "format": "rccfrg.settings", "version": 1, "virtualGamepad": { "transparency": 95 } })"),
                   "«virtualGamepad.transparency»"));
    CHECK(contains(error(R"({ "format": "rccfrg.settings", "version": 1,
      "virtualGamepad": { "elements": { "dpad": { "x": 0.5 } } } })"),
                   "«virtualGamepad.elements.dpad»"));
    CHECK(contains(error(R"({ "format": "rccfrg.settings", "version": 1,
      "virtualGamepad": { "elements": { "dash": { "x": 0.5, "y": 1.5 } } } })"),
                   "«virtualGamepad.elements.dash.y»"));
    CHECK(contains(error(R"({ "format": "rccfrg.settings", "version": 1,
      "virtualGamepad": { "elements": { "cancel": { "scale": 3 } } } })"),
                   "«virtualGamepad.elements.cancel.scale»"));
}

TEST_CASE("Настройки: разбор, запись, ошибки") {
    const auto parsed = parseSettings(bytes(R"({ "format": "rccfrg.settings", "version": 1,
      "volume": { "master": 80, "music": 50 }, "alwaysDash": true, "uiScale": 1.3, "showDebug": true,
      "battleSpeed": 3, "autoBattle": true })"),
                                      "settings.json");
    REQUIRE_MESSAGE(parsed.ok(), parsed.error);
    CHECK(parsed.value->masterVolume == 80);
    CHECK(parsed.value->musicVolume == 50);
    CHECK(parsed.value->soundVolume == 100);
    CHECK(parsed.value->alwaysDash);
    CHECK(parsed.value->uiScale == doctest::Approx(1.3));
    CHECK(parsed.value->battleSpeed == 3);
    CHECK(parsed.value->autoBattle);
    CHECK(parsed.value->showDebug);

    // Записанное читается обратно тем же.
    const std::string text = serializeSettings(*parsed.value);
    const auto again = parseSettings(bytes(text), "settings.json");
    REQUIRE_MESSAGE(again.ok(), again.error);
    CHECK(*again.value == *parsed.value);
    Settings automatic;
    const auto autoBack = parseSettings(bytes(serializeSettings(automatic)), "settings.json");
    REQUIRE(autoBack.ok());
    CHECK(autoBack.value->uiScale == doctest::Approx(0.0));

    CHECK(
        contains(parseSettings(bytes(R"({ "format": "rccfrg.settings", "version": 1, "uiScale": 3 })"), "s.json").error,
                 "«uiScale»"));
    CHECK(contains(parseSettings(bytes(R"({ "format": "rccfrg.settings", "version": 1,
      "volume": { "music": 150 } })"),
                                 "s.json")
                       .error,
                   "«volume.music»"));
}

namespace {

// Запись настроек до M12e (кодом на каждое поле) — образец формата: запись по описанию типов даёт те же байты.
nlohmann::json legacyPad(const VirtualGamepadSettings& pad) {
    const auto round = [](double value, double perUnit) { return std::round(value * perUnit) / perUnit; };
    nlohmann::json elements = nlohmann::json::object();
    for (std::size_t i = 0; i < kPadElementCount; ++i) {
        const PadPlacement& placement = pad.elements[i];
        if (placement == PadPlacement{}) {
            continue;
        }
        nlohmann::json element = nlohmann::json::object();
        if (placement.placed()) {
            element["x"] = round(placement.x, 10000.0);
            element["y"] = round(placement.y, 10000.0);
        }
        element["scale"] = round(placement.scale, 100.0);
        elements[std::string(kPadElementKeys[i])] = std::move(element);
    }
    return {{"size", round(pad.size, 100.0)}, {"transparency", pad.transparency}, {"elements", std::move(elements)}};
}

std::string legacySerializeSettings(const Settings& settings) {
    nlohmann::json document = {{"format", "rccfrg.settings"},
                               {"version", 1},
                               // Громкость фона и джинглов (M15a) — в том же блоке.
                               {"volume",
                                {{"master", settings.masterVolume},
                                 {"music", settings.musicVolume},
                                 {"sound", settings.soundVolume},
                                 {"ambience", settings.ambienceVolume},
                                 {"jingle", settings.jingleVolume}}},
                               {"alwaysDash", settings.alwaysDash},
                               {"showDebug", settings.showDebug},
                               {"battleSpeed", settings.battleSpeed},
                               {"autoBattle", settings.autoBattle},
                               {"virtualGamepad", legacyPad(settings.virtualGamepad)}};
    if (settings.uiScale > 0.0) {
        document["uiScale"] = std::round(settings.uiScale * 100.0) / 100.0;
    } else {
        document["uiScale"] = "auto";
    }
    return document.dump(2) + "\n";
}

} // namespace

TEST_CASE("Настройки по описанию типов: запись — как у прежнего кода, файл прежней версии читается (M12e)") {
    Settings plain;
    CHECK(serializeSettings(plain) == legacySerializeSettings(plain));

    Settings custom;
    custom.masterVolume = 35;
    custom.musicVolume = 0;
    custom.soundVolume = 99;
    custom.ambienceVolume = 40;
    custom.jingleVolume = 70;
    custom.alwaysDash = true;
    custom.uiScale = 1.2345;
    custom.showDebug = true;
    custom.battleSpeed = 3;
    custom.autoBattle = true;
    custom.virtualGamepad.size = 1.17;
    custom.virtualGamepad.transparency = 15;
    custom.virtualGamepad.elements[1] = {0.91234567, 0.8, 1.234};
    custom.virtualGamepad.elements[3] = {-1.0, -1.0, 0.7};
    const std::string text = serializeSettings(custom);
    CHECK(text == legacySerializeSettings(custom));

    // Записанное читается обратно (с округлением при записи).
    const auto back = parseSettings(bytes(text), "settings.json");
    REQUIRE_MESSAGE(back.ok(), back.error);
    CHECK(back.value->masterVolume == 35);
    CHECK(back.value->ambienceVolume == 40);
    CHECK(back.value->jingleVolume == 70);
    CHECK(back.value->uiScale == doctest::Approx(1.23));
    CHECK(back.value->virtualGamepad.elements[1].x == doctest::Approx(0.9123));
    CHECK(back.value->virtualGamepad.elements[3].scale == doctest::Approx(0.7));
    CHECK_FALSE(back.value->virtualGamepad.elements[3].placed());
    CHECK(serializeSettings(*back.value) == text);

    // Файл M8 — тот, что пишет прежняя версия, — читается тем же.
    const auto old = parseSettings(bytes(legacySerializeSettings(custom)), "settings.json");
    REQUIRE(old.ok());
    CHECK(*old.value == *back.value);

    // Ошибки — с путём до поля, как раньше.
    const auto error = [](const char* json) { return parseSettings(bytes(json), "s.json").error; };
    CHECK(contains(error(R"({ "format": "rccfrg.settings", "version": 1, "volume": 5 })"), "«volume»"));
    CHECK(contains(error(R"({ "format": "rccfrg.settings", "version": 1, "uiScale": "big" })"), "«uiScale»"));
    CHECK(contains(error(R"({ "format": "rccfrg.settings", "version": 1, "battleSpeed": 4 })"), "«battleSpeed»"));
    CHECK(contains(error(R"({ "format": "rccfrg.settings", "version": 1, "alwaysDash": 1 })"), "«alwaysDash»"));
    CHECK(contains(error(R"({ "format": "rccfrg.settings", "version": 1, "uiScale": 1.6 })"), "auto"));

    // Общий путь: toJson и fromJson без конверта файла.
    const auto direct = fromJson<Settings>(toJson(custom), "mem");
    REQUIRE(direct.ok());
    CHECK(direct.value->battleSpeed == 3);
    CHECK(contains(fromJson<Settings>(nlohmann::json{{"volume", {{"sound", -1}}}}, "mem").error, "«volume.sound»"));
}

TEST_CASE("Проект: id и титул; система: слоты сохранений") {
    const auto project = parseProject(bytes(R"({ "format": "rccfrg.project", "version": 1, "id": "meadow-demo",
      "title": "t", "tileSize": 48, "start": { "map": "m", "x": 0, "y": 0 }, "player": { "sheet": "hero" },
      "titleScreen": { "image": "assets/system/title.png", "music": "assets/audio/music/title.ogg" } })"),
                                      "game.rccfrg");
    REQUIRE_MESSAGE(project.ok(), project.error);
    CHECK(project.value->id == "meadow-demo");
    CHECK(project.value->titleScreen.image == "assets/system/title.png");
    CHECK(project.value->titleScreen.music == "assets/audio/music/title.ogg");
    CHECK(contains(parseProject(bytes(R"({ "format": "rccfrg.project", "version": 1, "id": "луг",
      "title": "t", "tileSize": 48, "start": { "map": "m", "x": 0, "y": 0 }, "player": { "sheet": "hero" } })"),
                                "game.rccfrg")
                       .error,
                   "«id»"));

    const auto system = parseSystem(bytes(R"({ "format": "rccfrg.system", "version": 1,
      "saveSlots": 3, "saveInMenu": false })"),
                                    "system.json");
    REQUIRE_MESSAGE(system.ok(), system.error);
    CHECK(system.value->saveSlots == 3);
    CHECK_FALSE(system.value->saveInMenu);
    const auto defaults = parseSystem(bytes(R"({ "format": "rccfrg.system", "version": 1 })"), "system.json");
    REQUIRE(defaults.ok());
    CHECK(defaults.value->saveSlots == 8);
    CHECK(defaults.value->saveInMenu);
}

TEST_CASE("Команды save-menu и save-access") {
    const auto map = parseMap(bytes(R"({ "format": "rccfrg.map", "version": 3, "id": "m", "width": 1, "height": 1,
      "tilemaps": [], "layers": [ { "name": "g", "tiles": [-1] } ],
      "events": [ { "id": 1, "x": 0, "y": 0, "pages": [ { "commands": [
        { "cmd": "save-menu" }, { "cmd": "save-access", "enabled": false } ] } ] } ] })"),
                              "m.json");
    REQUIRE_MESSAGE(map.ok(), map.error);
    const CommandList& c = map.value->events.at(0).pages.at(0).commands;
    CHECK(std::holds_alternative<SaveMenuCommand>(c.at(0).body));
    CHECK_FALSE(std::get<SaveAccessCommand>(c.at(1).body).enabled);
}

TEST_CASE("Команда name-input (M16a): персонаж и предел длины 1–16, по умолчанию 8") {
    const auto parse = [](const char* command) {
        return parseMap(bytes(std::string(R"({ "format": "rccfrg.map", "version": 3, "id": "m", "width": 1,
          "height": 1, "tilemaps": [], "layers": [ { "name": "g", "tiles": [-1] } ],
          "events": [ { "id": 1, "x": 0, "y": 0, "pages": [ { "commands": [ )") +
                              command + " ] } ] } ] }"),
                        "m.json");
    };
    const auto map =
        parse(R"({ "cmd": "name-input", "actor": 2, "maxLength": 12 }, { "cmd": "name-input", "actor": 1 })");
    REQUIRE_MESSAGE(map.ok(), map.error);
    const CommandList& c = map.value->events.at(0).pages.at(0).commands;
    CHECK(std::get<NameInputCommand>(c.at(0).body).actor == 2);
    CHECK(std::get<NameInputCommand>(c.at(0).body).maxLength == 12);
    CHECK(std::get<NameInputCommand>(c.at(1).body).maxLength == kDefaultNameLength);
    CHECK(commandName(c.at(0)) == "name-input");
    CHECK_FALSE(parse(R"({ "cmd": "name-input", "actor": 1, "maxLength": 17 })").ok());
    CHECK_FALSE(parse(R"({ "cmd": "name-input", "actor": 1, "maxLength": 0 })").ok());
    CHECK_FALSE(parse(R"({ "cmd": "name-input" })").ok());
}

TEST_CASE("Настройки: раскладка игрока (M16d) — только изменённые действия, без неё поля нет") {
    Settings settings;
    CHECK(serializeSettings(settings).find("controls") == std::string::npos);
    settings.controls = {{"ok", std::vector<std::string>{"f", "z"}, std::nullopt},
                         {"cancel", std::nullopt, std::string("south")},
                         {"camera.snap", std::vector<std::string>{}, std::string()}};
    const std::string text = serializeSettings(settings);
    CHECK(text.find("\"controls\"") != std::string::npos);
    const auto back = parseSettings(bytes(text), "settings.json");
    REQUIRE_MESSAGE(back.ok(), back.error);
    CHECK(back.value->controls == settings.controls);
    // Имена здесь не проверяются: неизвестное пропустит игра, а не разбор настроек.
    const auto odd = parseSettings(bytes(R"({ "format": "rccfrg.settings", "version": 1,
        "controls": [ { "action": "нет", "keys": ["???"] } ] })"),
                                   "settings.json");
    REQUIRE_MESSAGE(odd.ok(), odd.error);
    CHECK(odd.value->controls.size() == 1);
}

TEST_CASE("Команда rumble (M16e): сила 1–100 % и время 1–600 шагов") {
    const auto parse = [](const char* command) {
        return parseMap(bytes(std::string(R"({ "format": "rccfrg.map", "version": 3, "id": "m", "width": 1,
          "height": 1, "tilemaps": [], "layers": [ { "name": "g", "tiles": [-1] } ],
          "events": [ { "id": 1, "x": 0, "y": 0, "pages": [ { "commands": [ )") +
                              command + " ] } ] } ] }"),
                        "m.json");
    };
    const auto map = parse(R"({ "cmd": "rumble", "power": 90, "frames": 30 }, { "cmd": "rumble" })");
    REQUIRE_MESSAGE(map.ok(), map.error);
    const CommandList& c = map.value->events.at(0).pages.at(0).commands;
    CHECK(std::get<RumbleCommand>(c.at(0).body).power == 90);
    CHECK(std::get<RumbleCommand>(c.at(0).body).frames == 30);
    CHECK(std::get<RumbleCommand>(c.at(1).body).power == 60);
    CHECK(std::get<RumbleCommand>(c.at(1).body).frames == 20);
    CHECK(commandName(c.at(0)) == "rumble");
    CHECK_FALSE(parse(R"({ "cmd": "rumble", "power": 0 })").ok());
    CHECK_FALSE(parse(R"({ "cmd": "rumble", "power": 101 })").ok());
    CHECK_FALSE(parse(R"({ "cmd": "rumble", "frames": 601 })").ok());
}

TEST_CASE("Настройки (M16e): подсказки кнопок и вибрация") {
    const auto parsed = parseSettings(bytes(R"({ "format": "rccfrg.settings", "version": 1,
      "buttonHints": "playstation", "vibration": false })"),
                                      "settings.json");
    REQUIRE_MESSAGE(parsed.ok(), parsed.error);
    CHECK(parsed.value->buttonHints == ButtonHints::PlayStation);
    CHECK_FALSE(parsed.value->vibration);
    const auto again = parseSettings(bytes(serializeSettings(*parsed.value)), "settings.json");
    REQUIRE_MESSAGE(again.ok(), again.error);
    CHECK(*again.value == *parsed.value);

    // По умолчанию — «авто» и с вибрацией; в файл они не пишутся.
    const Settings defaults;
    CHECK(defaults.buttonHints == ButtonHints::Auto);
    CHECK(defaults.vibration);
    const std::string text = serializeSettings(defaults);
    CHECK_FALSE(contains(text, "buttonHints"));
    CHECK_FALSE(contains(text, "vibration"));
    CHECK(contains(
        parseSettings(bytes(R"({ "format": "rccfrg.settings", "version": 1, "buttonHints": "sega" })"), "s.json").error,
        "«buttonHints»"));
}
