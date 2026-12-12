#include <rccfrg/core/file.hpp>
#include <rccfrg/data/save_file.hpp>
#include <rccfrg/gameplay/save_game.hpp>
#include <rccfrg/test/temp_folder.hpp>

#include <doctest/doctest.h>
#include <nlohmann/json.hpp>

#include <cstdint>
#include <filesystem>
#include <ostream>
#include <random>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

using namespace rccfrg;
using namespace rccfrg::gameplay;

namespace {

using rccfrg::test::TempFolder;

GameSnapshot sampleSnapshot() {
    GameSnapshot snapshot;
    GameState& state = snapshot.state;
    state.setSwitch(1, true);
    state.setSwitch(7, true);
    state.setVariable(2, -15);
    state.setVariable(40, 123456);
    state.setSelfSwitch("meadow", 3, 'A', true);
    state.setSelfSwitch("house", 1, 'D', true);
    state.setGold(321);
    state.setItemCount(data::ItemKind::Item, 1, 2);
    state.setItemCount(data::ItemKind::Weapon, 1, 1);
    state.setItemCount(data::ItemKind::Armor, 4, 2);
    state.setItemCount(data::ItemKind::Accessory, 1, 1);
    ActorState hero;
    hero.id = 1;
    hero.level = 3;
    hero.exp = 80;
    hero.hp = 77;
    hero.mp = 5;
    hero.equipment = {{"body", {data::ItemKind::Armor, 3}}, {"weapon", {data::ItemKind::Weapon, 1}}};
    hero.states = {{2, 3, 17}, {5, 0, 0}};
    hero.skills = {2, 4};
    hero.growth[static_cast<std::size_t>(data::Param::MaxHp)] = 10;
    state.setActor(hero);
    state.setBattleCount(6);
    ActorState kit;
    kit.id = 2;
    kit.hp = 80;
    state.setActor(kit);
    state.setParty({2, 1});
    state.setMenuEnabled(false);
    state.setSaveEnabled(false);
    state.setPlayFrames(std::uint64_t{60} * 3725);
    state.setSteps(4242);

    snapshot.mapId = "house";
    snapshot.x = 5;
    snapshot.y = 7;
    snapshot.direction = Direction::Up;
    snapshot.events = {{1, 4, 3, Direction::Left, true, 0, 0, 0},
                       {2, 8, 6, Direction::Down, false, 3, 25, 1, 64, true, 0xF00DCAFEU},
                       {3, 2, 2, Direction::Right, false, 1, 0, 0, std::nullopt, std::nullopt, 7, false}};
    snapshot.audio.music = {"assets/audio/music/house.ogg", 80, 120, -30};
    snapshot.audio.ambience[1] = {"assets/audio/music/meadow.ogg", 40, 100, 0};
    snapshot.audio.savedMusic = gameplay::SavedMusic{{"assets/audio/music/title.ogg", 100, 100, 0}, 12.5};
    snapshot.audio.effects = gameplay::EffectSettings{data::AcousticsSetting{"cave", 100}, data::AcousticsSetting{},
                                                      data::AcousticsSetting{"room", 30}};
    snapshot.pluginData = R"({"chatter":{"phrases":3}})";
    return snapshot;
}

// Значение хранилища плагина chatter («log») из levels вложенных объектов {"next": …}.
std::string deepPluginData(int levels) {
    std::string value;
    for (int i = 0; i < levels; ++i) {
        value += R"({"next":)";
    }
    value += "null";
    value.append(static_cast<std::size_t>(levels), '}');
    return R"({"chatter":{"log":)" + value + "}}";
}

} // namespace

TEST_CASE("Заголовок слота: «savedAt» — целые секунды в пределах SDL_Time, иначе ошибка (M7a)") {
    // Список слотов показывает «savedAt» датой: секунды × 10^9 → SDL_Time (наносекунды в int64). За пределами
    // ±9223372036 с (1677–2262 годы) это умножение — переполнение int64, неопределённое поведение, так что такой
    // заголовок — ошибка. Целое длиннее 64 бит JSON читает как число с точкой, и get<std::int64_t>() вне пределов
    // int64 тоже было неопределённым поведением (нашёл фаззер rccfrg_fuzz_save под UBSan). Заголовок слота читают
    // и список слотов (decodeSaveHeader), и загрузка (decodeSave).
    const GameSnapshot snapshot = sampleSnapshot();
    const auto container = data::decodeSaveFile(encodeSave(makeSaveHeader(snapshot, "Дом", 1), snapshot), "x");
    REQUIRE_MESSAGE(container, container.error);
    const auto file = [&](const std::string& savedAt) {
        return data::encodeSaveFile(R"({"version":2,"mapName":"Дом","playFrames":0,"party":[],"levels":[],"savedAt":)" +
                                        savedAt + "}",
                                    container.value->body);
    };
    const std::string error = "поле «savedAt» — не целое число секунд от -9223372036 до 9223372036";
    for (const char* bad : {"9223372037", "-9223372037", "10000000000", "-10000000000", "9223372036854775807",
                            "-9223372036854775808", "17000000000000000000000", "1.79617e+119", "-1e300", "1.5",
                            "9223372036854775808", "18446744073709551615", R"("1700000000")", "null"}) {
        INFO("savedAt: " << std::string(bad));
        const auto header = decodeSaveHeader(file(bad), "slot01.rccsave");
        REQUIRE_FALSE(header);
        CHECK(header.error == "slot01.rccsave: заголовок повреждён: " + error);
        const auto loaded = decodeSave(file(bad), "slot01.rccsave");
        REQUIRE_FALSE(loaded);
        CHECK(loaded.error == "slot01.rccsave: снимок повреждён: " + error);
    }
    struct Good {
        const char* text;
        long long value;
    };
    for (const Good& good : {Good{"9223372036", 9223372036LL}, Good{"-9223372036", -9223372036LL},
                             Good{"1700000000", 1700000000LL}, Good{"-5", -5}, Good{"0", 0}}) {
        INFO("savedAt: " << std::string(good.text));
        const auto header = decodeSaveHeader(file(good.text), "slot01.rccsave");
        REQUIRE_MESSAGE(header, header.error);
        CHECK(header.value->savedAt == good.value);
        const auto loaded = decodeSave(file(good.text), "slot01.rccsave");
        REQUIRE_MESSAGE(loaded, loaded.error);
        CHECK(loaded.value->header.savedAt == good.value);
    }
}

TEST_CASE("Снимок: круг «сохранить → загрузить → то же состояние»") {
    const GameSnapshot snapshot = sampleSnapshot();
    const SaveHeader header = makeSaveHeader(snapshot, "Дом Соседа", 1795000000);
    CHECK(header.party == std::vector<int>{2, 1});
    CHECK(header.levels == std::vector<int>{1, 3});

    const auto bytes = encodeSave(header, snapshot);
    REQUIRE_FALSE(bytes.empty());
    const auto loaded = decodeSave(bytes, "slot01.rccsave");
    REQUIRE_MESSAGE(loaded.ok(), loaded.error);
    const GameSnapshot& back = loaded.value->snapshot;
    const GameState& state = back.state;

    CHECK(state.switches() == snapshot.state.switches());
    CHECK(state.variables() == snapshot.state.variables());
    CHECK(state.selfSwitches() == snapshot.state.selfSwitches());
    CHECK(state.gold() == 321);
    CHECK(state.items() == snapshot.state.items());
    for (const data::ItemKind kind : data::kEquipmentKinds) {
        CHECK(state.items(kind) == snapshot.state.items(kind));
    }
    CHECK(state.items(data::ItemKind::Armor).at(4) == 2);
    CHECK(state.party() == std::vector<int>{2, 1});
    CHECK(state.actors() == snapshot.state.actors());
    CHECK_FALSE(state.menuEnabled());
    CHECK_FALSE(state.saveEnabled());
    CHECK(state.playFrames() == 60u * 3725u);
    CHECK(state.steps() == 4242u);
    CHECK(state.battleCount() == 6);
    CHECK(state.actor(1)->states == std::vector<StateInstance>{{2, 3, 17}, {5, 0, 0}});
    CHECK(state.actor(1)->skills == std::vector<int>{2, 4});
    CHECK(state.actor(1)->growth[0] == 10);
    CHECK(back.mapId == "house");
    CHECK(back.x == 5);
    CHECK(back.y == 7);
    CHECK(back.direction == Direction::Up);
    CHECK(back.events == snapshot.events);
    CHECK(back.audio == snapshot.audio); // музыка с параметрами, фон, запомненная музыка (M15a)
    CHECK(back.pluginData == R"({"chatter":{"phrases":3}})");

    const SaveHeader& headerBack = loaded.value->header;
    CHECK(headerBack.mapName == "Дом Соседа");
    CHECK(headerBack.playFrames == 60u * 3725u);
    CHECK(headerBack.savedAt == 1795000000);
    CHECK(formatPlayTime(headerBack.playFrames) == "1:02:05");

    const auto onlyHeader = decodeSaveHeader(bytes, "slot01.rccsave");
    REQUIRE(onlyHeader.ok());
    CHECK(onlyHeader.value->levels == std::vector<int>{1, 3});
}

TEST_CASE("Снимок версии 2 без «routeDone», «routeStep», «routeWait», «page», «routeStepTicks», «through», "
          "«routeHash» и «routeThrough» у событий загружается: маршрут страницы идёт сначала (M7a)") {
    using Json = nlohmann::json;
    const GameSnapshot snapshot = sampleSnapshot();
    const auto file = encodeSave(makeSaveHeader(snapshot, "Дом", 1), snapshot);
    const auto container = data::decodeSaveFile(file, "slot01.rccsave");
    REQUIRE_MESSAGE(container.ok(), container.error);
    Json header = Json::parse(container.value->header);
    Json body = Json::parse(container.value->body);
    CHECK(header["version"] == kSnapshotVersion);
    CHECK(body["events"][0]["routeDone"] == true);
    CHECK(body["events"][0]["routeStep"] == 0);
    CHECK(body["events"][1]["routeDone"] == false);
    CHECK(body["events"][1]["routeStep"] == 3);
    CHECK(body["events"][0]["routeWait"] == 0);
    CHECK(body["events"][1]["routeWait"] == 25);
    CHECK(body["events"][0]["page"] == 0);
    CHECK(body["events"][1]["page"] == 1);
    // Скорость и «сквозь» — только если они не как у страницы; «сквозь» из маршрута команды и страницы — разные поля.
    CHECK_FALSE(body["events"][0].contains("routeStepTicks"));
    CHECK_FALSE(body["events"][0].contains("through"));
    CHECK_FALSE(body["events"][0].contains("routeThrough"));
    CHECK(body["events"][1]["routeStepTicks"] == 64);
    CHECK(body["events"][1]["through"] == true);
    CHECK_FALSE(body["events"][1].contains("routeThrough"));
    CHECK_FALSE(body["events"][2].contains("through"));
    CHECK(body["events"][2]["routeThrough"] == false);
    // Отпечаток маршрута — только у страницы с маршрутом.
    CHECK_FALSE(body["events"][0].contains("routeHash"));
    CHECK(body["events"][1]["routeHash"] == 0xF00DCAFEU);
    CHECK(body["events"][2]["routeHash"] == 7);

    header["version"] = 2;
    body["version"] = 2;
    for (Json& event : body["events"]) {
        event.erase("routeDone");
        event.erase("routeStep");
        event.erase("routeWait");
        event.erase("page");
        event.erase("routeStepTicks");
        event.erase("through");
        event.erase("routeHash");
        event.erase("routeThrough");
    }
    const auto old = decodeSave(data::encodeSaveFile(header.dump(), body.dump()), "slot01.rccsave");
    REQUIRE_MESSAGE(old.ok(), old.error);
    const std::vector<SavedEvent> expected = {{1, 4, 3, Direction::Left, false, 0, 0},
                                              {2, 8, 6, Direction::Down, false, 0, 0},
                                              {3, 2, 2, Direction::Right, false, 0, 0}};
    CHECK(old.value->snapshot.events == expected);

    // Не true и не false (отметка и оба «сквозь»), отрицательные шаг и ожидание, страница меньше -1, скорость не больше
    // нуля, отпечаток отрицательный, дробный или больше 32 бит — снимок повреждён.
    header["version"] = kSnapshotVersion;
    body["version"] = kSnapshotVersion;
    Json wrongDone = body;
    wrongDone["events"][0]["routeDone"] = 1;
    const auto brokenDone = decodeSave(data::encodeSaveFile(header.dump(), wrongDone.dump()), "slot01.rccsave");
    CHECK_FALSE(brokenDone.ok());
    CHECK(brokenDone.error.find("events.routeDone") != std::string::npos);
    Json wrongStep = body;
    wrongStep["events"][1]["routeStep"] = -1;
    const auto brokenStep = decodeSave(data::encodeSaveFile(header.dump(), wrongStep.dump()), "slot01.rccsave");
    CHECK_FALSE(brokenStep.ok());
    CHECK(brokenStep.error.find("events.routeStep") != std::string::npos);
    Json wrongWait = body;
    wrongWait["events"][1]["routeWait"] = -1;
    const auto brokenWait = decodeSave(data::encodeSaveFile(header.dump(), wrongWait.dump()), "slot01.rccsave");
    CHECK_FALSE(brokenWait.ok());
    CHECK(brokenWait.error.find("events.routeWait") != std::string::npos);
    const std::pair<const char*, Json> kBroken[] = {
        {"through", 1},    {"page", -2},       {"routeStepTicks", 0},      {"routeStepTicks", -64},
        {"routeHash", -1}, {"routeHash", 1.5}, {"routeHash", 1ULL << 32U}, {"routeThrough", 0}};
    for (const auto& [field, value] : kBroken) {
        CAPTURE(field);
        Json wrong = body;
        wrong["events"][1][field] = value;
        const auto broken = decodeSave(data::encodeSaveFile(header.dump(), wrong.dump()), "slot01.rccsave");
        CHECK_FALSE(broken.ok());
        CHECK(broken.error.find(std::string("events.") + field) != std::string::npos);
    }
}

TEST_CASE("Снимок версии 4: тон и эффекты экрана, миниатюра; версия 3 без них — тон нейтральный (M13a)") {
    using Json = nlohmann::json;
    GameSnapshot snapshot = sampleSnapshot();
    snapshot.screen.tone = {-68.0f, -68.0f, 0.0f, 68.0f};
    snapshot.screen.blur = 2.5f;
    snapshot.screen.wave = 4.0f;
    SaveHeader header = makeSaveHeader(snapshot, "Дом", 1);
    header.thumbnail = {0x89, 'P', 'N', 'G', 0, 1, 2, 255};
    const auto file = encodeSave(header, snapshot);
    const auto loaded = decodeSave(file, "slot01.rccsave");
    REQUIRE_MESSAGE(loaded.ok(), loaded.error);
    CHECK(loaded.value->snapshot.screen == snapshot.screen);
    CHECK(loaded.value->header.thumbnail == header.thumbnail);
    const auto onlyHeader = decodeSaveHeader(file, "slot01.rccsave");
    REQUIRE(onlyHeader.ok());
    CHECK(onlyHeader.value->thumbnail == header.thumbnail);

    const auto container = data::decodeSaveFile(file, "slot01.rccsave");
    REQUIRE_MESSAGE(container.ok(), container.error);
    Json headerJson = Json::parse(container.value->header);
    Json body = Json::parse(container.value->body);
    CHECK(body["screen"]["tone"] == Json::array({-68.0, -68.0, 0.0, 68.0}));

    // Версия 3 (до M13a): ни «screen», ни миниатюры — тон нейтральный, слот без картинки.
    Json oldHeader = headerJson;
    Json oldBody = body;
    oldHeader["version"] = 3;
    oldBody["version"] = 3;
    oldHeader.erase("thumbnail");
    oldBody.erase("screen");
    const auto old = decodeSave(data::encodeSaveFile(oldHeader.dump(), oldBody.dump()), "slot01.rccsave");
    REQUIRE_MESSAGE(old.ok(), old.error);
    CHECK(old.value->snapshot.screen.neutral());
    CHECK(old.value->header.thumbnail.empty());
    CHECK(old.value->snapshot.mapId == snapshot.mapId);

    // Испорченная миниатюра (не base64) не мешает загрузке — слот без картинки.
    Json badThumbnail = headerJson;
    badThumbnail["thumbnail"] = "не base64!";
    const auto withBad = decodeSave(data::encodeSaveFile(badThumbnail.dump(), body.dump()), "slot01.rccsave");
    REQUIRE_MESSAGE(withBad.ok(), withBad.error);
    CHECK(withBad.value->header.thumbnail.empty());

    // Тон за пределами −255…255 (серость 0…255) прижимается; не массив из четырёх чисел — снимок повреждён.
    Json loud = body;
    loud["screen"]["tone"] = Json::array({-999, 300, 0, -5});
    const auto clamped = decodeSave(data::encodeSaveFile(headerJson.dump(), loud.dump()), "slot01.rccsave");
    REQUIRE_MESSAGE(clamped.ok(), clamped.error);
    CHECK(clamped.value->snapshot.screen.tone == render::Tone{-255.0f, 255.0f, 0.0f, 0.0f});
    for (const Json& tone : {Json::array({1, 2, 3}), Json("ночь"), Json::array({1, 2, 3, "4"})}) {
        CAPTURE(tone.dump());
        Json wrong = body;
        wrong["screen"]["tone"] = tone;
        const auto broken = decodeSave(data::encodeSaveFile(headerJson.dump(), wrong.dump()), "slot01.rccsave");
        CHECK_FALSE(broken.ok());
        CHECK(broken.error.find("screen.tone") != std::string::npos);
    }
}

TEST_CASE("Отпечаток маршрута — одно и то же число везде, у другого маршрута — другое (M7a)") {
    using data::RouteDirection;
    using data::RouteStepKind;
    data::MoveRoute route;
    route.steps = {{RouteStepKind::Move, RouteDirection::Right, 0}, {RouteStepKind::Wait, RouteDirection::Down, 60}};
    route.repeat = false;
    // Отпечаток пишется в сохранения: на другой платформе, в другом запуске или после правки функции другое число —
    // маршруты из сохранений после загрузки шли бы с первого шага. Числа посчитаны отдельно (FNV-1a).
    CHECK(routeFingerprint(route) == 0x9364663BU);
    data::MoveRoute repeating = route;
    repeating.repeat = true;
    CHECK(routeFingerprint(repeating) == 0xEC295EFAU);

    // "skip" и неиспользуемое поле шага (направление у ожидания) не входят.
    data::MoveRoute same = route;
    same.skip = !route.skip;
    same.steps[1].direction = RouteDirection::Up;
    CHECK(routeFingerprint(same) == routeFingerprint(route));

    // Другой вид шага, направление, число, лишний шаг — другой отпечаток.
    std::vector<data::MoveRoute> others(4, route);
    others[0].steps[0].kind = RouteStepKind::Turn;
    others[1].steps[0].direction = RouteDirection::Left;
    others[2].steps[1].value = 61;
    others[3].steps.push_back({RouteStepKind::Through, RouteDirection::Down, 1});
    for (std::size_t i = 0; i < others.size(); ++i) {
        CAPTURE(i);
        CHECK(routeFingerprint(others[i]) != routeFingerprint(route));
    }
}

TEST_CASE("Слоты: запись, резервная копия при порче, самое новое") {
    const TempFolder folder("rccfrg_save_tests");
    SaveStore store(folder.path().string(), 8);
    CHECK(store.path(SaveStore::kAutosave).ends_with("/auto.rccsave"));
    CHECK(store.path(3).ends_with("/slot03.rccsave"));
    CHECK_FALSE(store.exists(1));
    CHECK_FALSE(store.latest().has_value());
    CHECK_FALSE(store.read(1).ok());
    CHECK_FALSE(store.header(1).has_value());

    GameSnapshot first = sampleSnapshot();
    first.state.setGold(10);
    REQUIRE(store.write(1, makeSaveHeader(first, "Поляна", 1), first));
    GameSnapshot second = sampleSnapshot();
    second.state.setGold(20);
    REQUIRE(store.write(1, makeSaveHeader(second, "Поляна", 2), second));
    REQUIRE(store.exists(1));
    CHECK(store.read(1).value->snapshot.state.gold() == 20);
    CHECK(store.header(1)->mapName == "Поляна");
    CHECK_FALSE(store.write(9, makeSaveHeader(first, "x", 0), first)); // такого слота нет

    // Основной файл испорчен — читается резервная копия (предыдущее сохранение).
    auto bytes = core::readFile(store.path(1));
    REQUIRE(bytes.has_value());
    (*bytes)[bytes->size() / 2] ^= 0xFFu;
    REQUIRE(core::writeFile(store.path(1), *bytes));
    const auto fallback = store.read(1);
    REQUIRE_MESSAGE(fallback.ok(), fallback.error);
    CHECK(fallback.value->snapshot.state.gold() == 10);

    // Оба файла испорчены — понятная ошибка.
    REQUIRE(core::writeFile(store.path(1) + ".bak", *bytes));
    const auto broken = store.read(1);
    CHECK_FALSE(broken.ok());
    CHECK(broken.error.find("контрольная сумма") != std::string::npos);

    REQUIRE(store.write(SaveStore::kAutosave, makeSaveHeader(first, "Поляна", 3), first));
    CHECK(store.latest() == SaveStore::kAutosave);
}

TEST_CASE("Данные плагинов глубже предела: сохранение не пишется, прежний слот цел (M7a)") {
    // Значение лежит в теле на уровне 4 (тело → plugins → chatter → значение). Загрузка отвергает тело
    // глубже data::kMaxSaveDepth, а запись его пропускала: слот перезаписывался сохранением, которое уже
    // не загрузить, а за ним и автосохранение.
    const int fits = static_cast<int>(data::kMaxSaveDepth) - 3;
    GameSnapshot deepest = sampleSnapshot();
    deepest.pluginData = deepPluginData(fits);
    const std::vector<std::uint8_t> file = encodeSave(makeSaveHeader(deepest, "Дом", 1), deepest);
    REQUIRE_FALSE(file.empty());
    const auto loaded = decodeSave(file, "slot01.rccsave");
    REQUIRE_MESSAGE(loaded.ok(), loaded.error);
    CHECK(loaded.value->snapshot.pluginData == deepest.pluginData);

    GameSnapshot tooDeep = sampleSnapshot();
    tooDeep.pluginData = deepPluginData(fits + 1);
    CHECK(encodeSave(makeSaveHeader(tooDeep, "Дом", 2), tooDeep).empty());

    const TempFolder folder("rccfrg_save_depth_tests");
    SaveStore store(folder.path().string(), 8);
    GameSnapshot good = sampleSnapshot();
    good.state.setGold(10);
    REQUIRE(store.write(1, makeSaveHeader(good, "Поляна", 1), good));
    const auto before = core::readFile(store.path(1));
    REQUIRE(before.has_value());
    CHECK_FALSE(store.write(1, makeSaveHeader(tooDeep, "Дом", 2), tooDeep));
    CHECK_FALSE(store.write(SaveStore::kAutosave, makeSaveHeader(tooDeep, "Дом", 2), tooDeep));
    CHECK(core::readFile(store.path(1)) == before); // основной файл не тронут
    const auto slot = store.read(1);
    REQUIRE_MESSAGE(slot.ok(), slot.error);
    CHECK(slot.value->snapshot.state.gold() == 10);
    CHECK_FALSE(store.exists(SaveStore::kAutosave));
}

TEST_CASE("Снимок: погода (M13b) — сохраняется, без неё поля нет, неизвестный вид — снимок повреждён") {
    using Json = nlohmann::json;
    GameSnapshot snapshot = sampleSnapshot();
    snapshot.weather = {data::WeatherKind::Storm, 7, 0};
    const SaveHeader header = makeSaveHeader(snapshot, "Луг", 1);
    const auto file = encodeSave(header, snapshot);
    const auto loaded = decodeSave(file, "slot01.rccsave");
    REQUIRE_MESSAGE(loaded.ok(), loaded.error);
    CHECK(loaded.value->snapshot.weather == snapshot.weather);

    const auto container = data::decodeSaveFile(file, "slot01.rccsave");
    REQUIRE_MESSAGE(container.ok(), container.error);
    const Json headerJson = Json::parse(container.value->header);
    Json body = Json::parse(container.value->body);
    CHECK(body["weather"] == Json{{"kind", "storm"}, {"power", 7}});

    // Без погоды поля нет; сохранение без поля — без погоды.
    GameSnapshot clear = sampleSnapshot();
    const auto clearContainer = data::decodeSaveFile(encodeSave(header, clear), "slot01.rccsave");
    REQUIRE(clearContainer.ok());
    CHECK_FALSE(Json::parse(clearContainer.value->body).contains("weather"));
    Json noWeather = body;
    noWeather.erase("weather");
    const auto none = decodeSave(data::encodeSaveFile(headerJson.dump(), noWeather.dump()), "slot01.rccsave");
    REQUIRE_MESSAGE(none.ok(), none.error);
    CHECK(none.value->snapshot.weather.none());

    Json fog = body;
    fog["weather"]["kind"] = "fog";
    const auto broken = decodeSave(data::encodeSaveFile(headerJson.dump(), fog.dump()), "slot01.rccsave");
    CHECK_FALSE(broken.ok());
    CHECK(broken.error.find("weather.kind") != std::string::npos);
}

TEST_CASE("Снимок: камера и параллакс (M13c) — сохраняются, по умолчанию полей нет, неверные — снимок повреждён") {
    using Json = nlohmann::json;
    GameSnapshot snapshot = sampleSnapshot();
    snapshot.camera = {data::kCameraStay, 480.0f, 240.0f, 0.0f, -96.0f, 2.0f};
    SavedParallax layers{};
    layers[1].image = "assets/parallax/clouds.png";
    layers[1].place = data::ParallaxPlace::Above;
    layers[1].autoX = -12.0;
    snapshot.parallax = layers;
    const SaveHeader header = makeSaveHeader(snapshot, "Луг", 1);
    const auto file = encodeSave(header, snapshot);
    const auto loaded = decodeSave(file, "slot01.rccsave");
    REQUIRE_MESSAGE(loaded.ok(), loaded.error);
    CHECK(loaded.value->snapshot.camera == snapshot.camera);
    REQUIRE(loaded.value->snapshot.parallax.has_value());
    CHECK(*loaded.value->snapshot.parallax == layers);

    const auto container = data::decodeSaveFile(file, "slot01.rccsave");
    REQUIRE_MESSAGE(container.ok(), container.error);
    const Json headerJson = Json::parse(container.value->header);
    const Json body = Json::parse(container.value->body);
    CHECK(body["camera"]["target"] == "stay");
    CHECK(body["parallax"].size() == data::kMaxParallaxLayers);
    CHECK(body["parallax"][0].is_null());
    CHECK(body["parallax"][1]["place"] == "above");

    // Камера по умолчанию и слои карты — полей нет.
    const auto plain = data::decodeSaveFile(encodeSave(header, sampleSnapshot()), "slot01.rccsave");
    REQUIRE(plain.ok());
    const Json plainBody = Json::parse(plain.value->body);
    CHECK_FALSE(plainBody.contains("camera"));
    CHECK_FALSE(plainBody.contains("parallax"));

    // Событие по ID; масштаб вне пределов — к пределу.
    Json event = body;
    event["camera"] = Json{{"target", 3}, {"zoom", 9}};
    const auto follow = decodeSave(data::encodeSaveFile(headerJson.dump(), event.dump()), "slot01.rccsave");
    REQUIRE_MESSAGE(follow.ok(), follow.error);
    CHECK(follow.value->snapshot.camera.target == 3);
    CHECK(follow.value->snapshot.camera.zoom == doctest::Approx(4.0f));

    const auto broken = [&](const char* key, Json value) {
        Json bad = body;
        bad[key] = std::move(value);
        return decodeSave(data::encodeSaveFile(headerJson.dump(), bad.dump()), "slot01.rccsave");
    };
    CHECK_FALSE(broken("camera", Json{{"target", "hero"}}).ok());
    CHECK_FALSE(broken("camera", Json::array()).ok());
    CHECK_FALSE(broken("parallax", Json::array({Json{{"scrollX", 0.5}}})).ok()); // без картинки
    CHECK_FALSE(broken("parallax", Json::array({nullptr, nullptr, nullptr, nullptr, nullptr})).ok());
}

TEST_CASE("Снимок: имена персонажей, заданные игроком (M16a), — сохраняются, без них поля нет, неверные — повреждён") {
    using Json = nlohmann::json;
    GameSnapshot snapshot = sampleSnapshot();
    snapshot.state.setActorName(1, "Аня");
    snapshot.state.setActorName(2, "\xF0\x9F\x91\x8D\xF0\x9F\x8F\xBD Кит");
    const SaveHeader header = makeSaveHeader(snapshot, "Луг", 1);
    const auto file = encodeSave(header, snapshot);
    const auto loaded = decodeSave(file, "slot01.rccsave");
    REQUIRE_MESSAGE(loaded.ok(), loaded.error);
    CHECK(loaded.value->snapshot.state.actorNames() == snapshot.state.actorNames());

    const auto container = data::decodeSaveFile(file, "slot01.rccsave");
    REQUIRE_MESSAGE(container.ok(), container.error);
    const Json headerJson = Json::parse(container.value->header);
    const Json body = Json::parse(container.value->body);
    CHECK(body["state"]["names"]["1"] == "Аня");

    // Без имён поля нет; сохранение без поля (до M16a) — имена из базы данных.
    GameSnapshot plain = sampleSnapshot();
    const auto plainContainer = data::decodeSaveFile(encodeSave(header, plain), "slot01.rccsave");
    REQUIRE(plainContainer.ok());
    CHECK_FALSE(Json::parse(plainContainer.value->body)["state"].contains("names"));
    Json old = body;
    old["state"].erase("names");
    const auto oldLoaded = decodeSave(data::encodeSaveFile(headerJson.dump(), old.dump()), "slot01.rccsave");
    REQUIRE_MESSAGE(oldLoaded.ok(), oldLoaded.error);
    CHECK(oldLoaded.value->snapshot.state.actorNames().empty());

    // Имя — не строка, имена — не объект: снимок повреждён.
    Json number = body;
    number["state"]["names"]["1"] = 5;
    CHECK_FALSE(decodeSave(data::encodeSaveFile(headerJson.dump(), number.dump()), "slot01.rccsave").ok());
    Json list = body;
    list["state"]["names"] = Json::array({"Аня"});
    CHECK_FALSE(decodeSave(data::encodeSaveFile(headerJson.dump(), list.dump()), "slot01.rccsave").ok());
}

TEST_CASE("Снимок: генераторы случайных чисел (M16c) — сохраняются, без них поля нет, неверные — повреждён") {
    using Json = nlohmann::json;
    GameSnapshot snapshot = sampleSnapshot();
    core::Random walk(11);
    (void)walk.range(0, 3);
    core::Random encounter(12);
    snapshot.random = SavedRandom{walk.state(), encounter.state(), 17};
    snapshot.pluginRandom = core::Random(13).state();
    const SaveHeader header = makeSaveHeader(snapshot, "Луг", 1);
    const auto file = encodeSave(header, snapshot);
    const auto loaded = decodeSave(file, "slot01.rccsave");
    REQUIRE_MESSAGE(loaded.ok(), loaded.error);
    CHECK(loaded.value->snapshot.random == snapshot.random);
    CHECK(loaded.value->snapshot.pluginRandom == snapshot.pluginRandom);

    const auto container = data::decodeSaveFile(file, "slot01.rccsave");
    REQUIRE(container.ok());
    const Json headerJson = Json::parse(container.value->header);
    const Json body = Json::parse(container.value->body);
    CHECK(body["random"]["encounterSteps"] == 17);
    CHECK(body["random"]["walk"] == core::formatRandomState(walk.state()));

    // Без генераторов поля нет (снимок до M16c) — после загрузки ходьба и встречи с зерном карты.
    const auto plain = data::decodeSaveFile(encodeSave(header, sampleSnapshot()), "slot01.rccsave");
    REQUIRE(plain.ok());
    CHECK_FALSE(Json::parse(plain.value->body).contains("random"));
    Json old = body;
    old.erase("random");
    const auto oldLoaded = decodeSave(data::encodeSaveFile(headerJson.dump(), old.dump()), "slot01.rccsave");
    REQUIRE_MESSAGE(oldLoaded.ok(), oldLoaded.error);
    CHECK_FALSE(oldLoaded.value->snapshot.random);
    CHECK_FALSE(oldLoaded.value->snapshot.pluginRandom);

    // Не 32 шестнадцатеричные цифры, одного генератора карты нет — снимок повреждён.
    Json bad = body;
    bad["random"]["walk"] = "xyz";
    CHECK_FALSE(decodeSave(data::encodeSaveFile(headerJson.dump(), bad.dump()), "slot01.rccsave").ok());
    Json half = body;
    half["random"].erase("encounter");
    CHECK_FALSE(decodeSave(data::encodeSaveFile(headerJson.dump(), half.dump()), "slot01.rccsave").ok());
}
