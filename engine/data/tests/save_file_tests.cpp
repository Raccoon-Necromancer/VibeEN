#include <rccfrg/data/database.hpp>
#include <rccfrg/data/event.hpp>
#include <rccfrg/data/map.hpp>
#include <rccfrg/data/project.hpp>
#include <rccfrg/data/save_file.hpp>

#include <doctest/doctest.h>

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
