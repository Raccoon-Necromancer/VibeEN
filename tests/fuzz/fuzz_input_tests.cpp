// Входы целей фаззинга (решение 2 плана M7): цель должна доходить до того, что фаззит. Тест собирается и
// без RCCFRG_FUZZ — входы проверяются в каждой сборке с тестами.

#include "fuzz_record_input.hpp"
#include "fuzz_save_input.hpp"

#include <rccfrg/data/save_file.hpp>
#include <rccfrg/gameplay/save_game.hpp>

#include <doctest/doctest.h>

#include <cstdint>
#include <string>
#include <vector>

using namespace rccfrg;

namespace {

// Сохранение движка с непустыми снимком и заголовком слота: события, музыка, данные плагинов, партия.
data::SaveData engineSave() {
    gameplay::GameSnapshot snapshot;
    snapshot.mapId = "meadow";
    snapshot.x = 3;
    snapshot.y = 4;
    snapshot.direction = data::Direction::Left;
    snapshot.events.push_back({2, 5, 6, data::Direction::Up});
    snapshot.audio.music.file = "assets/audio/music/meadow.ogg";
    snapshot.pluginData = R"({"chatter":{"talks":2}})";
    snapshot.state.setGold(120);
    snapshot.state.setSwitch(7, true);
    snapshot.state.setParty({1, 2});
    snapshot.state.setPlayFrames(3600);
    const std::vector<std::uint8_t> file =
        gameplay::encodeSave(gameplay::makeSaveHeader(snapshot, "Луг", 1700000000), snapshot);
    const data::LoadResult<data::SaveData> container = data::decodeSaveFile(file, "test.rccsave");
    REQUIRE_MESSAGE(container, container.error);
    return *container.value;
}

} // namespace

TEST_CASE("Фаззинг сохранений: бит первого байта ветки снимка выбирает тело или заголовок") {
    using fuzz::SnapshotPart;
    // Семена ветки снимка, сделанные раньше (--make-seed: байт 1 и тело снимка), остаются телом.
    CHECK(fuzz::seedByte(SnapshotPart::Body) == 1);
    CHECK(fuzz::snapshotPart(1) == SnapshotPart::Body);
    CHECK(fuzz::snapshotPart(3) == SnapshotPart::Header);
    CHECK(fuzz::snapshotPart(0xFD) == SnapshotPart::Body);
    CHECK(fuzz::snapshotPart(0xFF) == SnapshotPart::Header);
    for (const SnapshotPart part : {SnapshotPart::Body, SnapshotPart::Header}) {
        const std::uint8_t seed = fuzz::seedByte(part);
        CHECK(seed % 2 == 1); // нечётный — ветка снимка, а не файл сохранения целиком
        CHECK(fuzz::snapshotPart(seed) == part);
    }
}

TEST_CASE("Фаззинг сохранений: тело снимка в контейнере ветки снимка разбирается целиком") {
    const data::SaveData save = engineSave();
    const data::LoadResult<gameplay::LoadedSave> loaded =
        gameplay::decodeSave(fuzz::snapshotFile(fuzz::SnapshotPart::Body, save.body), "fuzz.rccsave");
    REQUIRE_MESSAGE(loaded, loaded.error);
    const gameplay::GameSnapshot& back = loaded.value->snapshot;
    CHECK(back.mapId == "meadow");
    CHECK(back.x == 3);
    CHECK(back.direction == data::Direction::Left);
    CHECK(back.events == std::vector<gameplay::SavedEvent>{{2, 5, 6, data::Direction::Up}});
    CHECK(back.audio.music.file == "assets/audio/music/meadow.ogg");
    CHECK(back.state.gold() == 120);
    CHECK(back.state.switchValue(7));

    // Ошибка в теле — ошибка разбора самого снимка (первое поле состояния), а не заголовка контейнера.
    const data::LoadResult<gameplay::LoadedSave> broken = gameplay::decodeSave(
        fuzz::snapshotFile(fuzz::SnapshotPart::Body, R"({"version":2,"state":{}})"), "fuzz.rccsave");
    REQUIRE_FALSE(broken);
    CHECK(broken.error == "fuzz.rccsave: снимок повреждён: нет поля «switches»");
}

TEST_CASE("Фаззинг сохранений: заголовок слота в контейнере ветки снимка разбирается целиком") {
    // Заголовок читают оба разбора: список слотов (decodeSaveHeader) и загрузка (decodeSave). Тело — движка,
    // так что загрузка доходит до конца.
    const data::SaveData save = engineSave();
    const std::vector<std::uint8_t> file = fuzz::snapshotFile(fuzz::SnapshotPart::Header, save.header);
    const data::LoadResult<gameplay::SaveHeader> header = gameplay::decodeSaveHeader(file, "fuzz.rccsave");
    REQUIRE_MESSAGE(header, header.error);
    CHECK(header.value->mapName == "Луг");
    CHECK(header.value->playFrames == 3600);
    CHECK(header.value->party == std::vector<int>{1, 2});
    CHECK(header.value->levels == std::vector<int>{1, 1});
    CHECK(header.value->savedAt == 1700000000);
    const data::LoadResult<gameplay::LoadedSave> loaded = gameplay::decodeSave(file, "fuzz.rccsave");
    REQUIRE_MESSAGE(loaded, loaded.error);
    CHECK(loaded.value->header.mapName == "Луг");
    CHECK(loaded.value->header.party == std::vector<int>{1, 2});

    // Ошибка в заголовке — ошибка разбора самого заголовка слота (его первое поле) в обоих разборах.
    const std::vector<std::uint8_t> broken = fuzz::snapshotFile(fuzz::SnapshotPart::Header, R"({"version":2})");
    const data::LoadResult<gameplay::SaveHeader> brokenHeader = gameplay::decodeSaveHeader(broken, "fuzz.rccsave");
    REQUIRE_FALSE(brokenHeader);
    CHECK(brokenHeader.error == "fuzz.rccsave: заголовок повреждён: нет поля «mapName»");
    const data::LoadResult<gameplay::LoadedSave> brokenSave = gameplay::decodeSave(broken, "fuzz.rccsave");
    REQUIRE_FALSE(brokenSave);
    CHECK(brokenSave.error == "fuzz.rccsave: снимок повреждён: нет поля «mapName»");
}

TEST_CASE("Фаззинг сохранений: «savedAt» заголовка слота вне пределов int64 — ошибка заголовка (вход фаззера)") {
    // Вход, на котором rccfrg_fuzz_save падал под UBSan (float-cast-overflow в get<std::int64_t>()): целое
    // длиннее 64 бит JSON читает как число с точкой, и его приведение к int64 — неопределённое поведение.
    // В файле фаззера — байт 3 (ветка снимка, заголовок слота) и этот JSON.
    const std::vector<std::uint8_t> file = fuzz::snapshotFile(
        fuzz::SnapshotPart::Header,
        R"({"version":2,"mapName":"a","playFrames":0,"party":[],"levels":[],"savedAt":17000000000000000000000})");
    REQUIRE_FALSE(file.empty());
    const data::LoadResult<gameplay::SaveHeader> header = gameplay::decodeSaveHeader(file, "fuzz.rccsave");
    REQUIRE_FALSE(header);
    CHECK(header.error ==
          "fuzz.rccsave: заголовок повреждён: поле «savedAt» — не целое число секунд от -9223372036 до 9223372036");
    const data::LoadResult<gameplay::LoadedSave> loaded = gameplay::decodeSave(file, "fuzz.rccsave");
    REQUIRE_FALSE(loaded);
    CHECK(loaded.error ==
          "fuzz.rccsave: снимок повреждён: поле «savedAt» — не целое число секунд от -9223372036 до 9223372036");
}

TEST_CASE("Фаззинг записи ввода: тело и заголовок в контейнере ветки JSON разбираются целиком (M16c)") {
    using fuzz::RecordPart;
    CHECK(fuzz::recordPart(fuzz::recordSeedByte(RecordPart::Body)) == RecordPart::Body);
    CHECK(fuzz::recordPart(fuzz::recordSeedByte(RecordPart::Header)) == RecordPart::Header);
    const data::SaveData& engine = fuzz::engineRecordParts();
    REQUIRE_FALSE(engine.header.empty());
    REQUIRE_FALSE(engine.body.empty());
    for (const RecordPart part : {RecordPart::Body, RecordPart::Header}) {
        const std::vector<std::uint8_t> file =
            fuzz::recordFile(part, part == RecordPart::Body ? engine.body : engine.header);
        const data::LoadResult<gameplay::InputRecord> record = gameplay::decodeRecord(file, "fuzz.rccrec");
        REQUIRE_MESSAGE(record, record.error);
        CHECK(record.value->starts.size() == 1);
        CHECK(record.value->header.project == "fuzz");
    }
    // Ошибка в теле — ошибка разбора самой записи, а не контейнера.
    const data::LoadResult<gameplay::InputRecord> broken =
        gameplay::decodeRecord(fuzz::recordFile(RecordPart::Body, R"({"inputs": 3})"), "fuzz.rccrec");
    REQUIRE_FALSE(broken);
    CHECK(broken.error == "fuzz.rccrec: запись повреждена: поле «inputs» — не массив");
}
