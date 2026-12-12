// Запись ввода .rccrec и контрольный хеш состояния (M16c).

#include <rccfrg/data/save_file.hpp>
#include <rccfrg/gameplay/input_record.hpp>
#include <rccfrg/gameplay/save_game.hpp>
#include <rccfrg/gameplay/state_hash.hpp>
#include <rccfrg/scene/components.hpp>

#include <doctest/doctest.h>
#include <nlohmann/json.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <tuple>
#include <vector>

using namespace rccfrg;
using namespace rccfrg::gameplay;

namespace {

InputRecord sampleRecord() {
    InputRecord record;
    record.header.engine = "0.16.3";
    record.header.platform = "linux";
    record.header.project = "demo";
    record.header.dataHash = "0123456789abcdef";
    record.header.startedAt = 1765400000;
    record.header.steps = 300;
    record.header.device = input::Device::Gamepad;
    record.header.window = {1280, 720, 1.25, -1, std::array<int, 4>{0, 0, 1280, 700}};
    record.header.settings = R"({"alwaysDash":true,"battleSpeed":2})";
    record.header.newGame = {"meadow", 5, 7, 3, 21, 30};
    record.header.clockEpoch = 1765400000000;
    record.header.clockSteps = 1200;
    record.header.virtualPad = true;
    record.header.screenKeyboard = true;
    record.header.debugPanel = false;
    record.header.recordingExport = true;

    RecordStart fresh;
    fresh.fade = false;
    fresh.plugins = core::Random(7).state();
    record.starts.push_back(fresh);
    GameSnapshot snapshot;
    snapshot.mapId = "meadow";
    snapshot.state.setGold(50);
    RecordStart load;
    load.step = 200;
    load.newGame = false;
    load.slot = 2;
    load.save = encodeSave(makeSaveHeader(snapshot, "Луг", 0), snapshot);
    load.plugins = core::Random(9).state();
    record.starts.push_back(load);
    record.slots.push_back({3, slotHeaderSave(load.save)});
    record.slots.push_back({0, slotHeaderSave(load.save)});

    RecordInput ok;
    ok.step = 10;
    ok.input.pressed = 1u << static_cast<unsigned>(input::Action::Ok);
    ok.input.triggered = ok.input.pressed;
    ok.input.repeated = ok.input.pressed;
    ok.input.moveX = -90;
    ok.input.moveY = 127;
    ok.input.lastDevice = input::Device::Gamepad;
    record.inputs.push_back(ok);
    RecordInput typed;
    typed.step = 11;
    typed.input.lastDevice = input::Device::Keyboard;
    typed.input.screenKeyboardShown = true;
    typed.input.edits = {{input::TextEditKind::Backspace, {}}, {input::TextEditKind::Insert, "Аня"}};
    typed.input.composition = {"かな", 3};
    typed.input.editTouch = {true, true, false, 120.5f, 64.0f};
    record.inputs.push_back(typed);
    record.inputs.push_back({12, {}});
    // M16d: действие плагина (бит 40 — за пределами 32 бит), долгое нажатие, сырые нажатия захвата клавиши.
    RecordInput remap;
    remap.step = 13;
    remap.input.pressed = (std::uint64_t{1} << 40) | (std::uint64_t{1} << static_cast<unsigned>(input::Action::Cancel));
    remap.input.longPressed = std::uint64_t{1} << static_cast<unsigned>(input::Action::Cancel);
    remap.input.captured = {
        {false, SDL_SCANCODE_F, true}, {false, SDL_SCANCODE_F, false}, {true, input::kRightTrigger, true}};
    record.inputs.push_back(remap);

    record.windows.push_back({150, {1920, 1080, 1.0, 600, std::nullopt}});
    record.limits = {42, 42, 99};
    StateHash hash;
    hash.parts = {1u, 2u, 0xffffffffffffffffull, 4u};
    record.hashes.push_back({60, hash});
    record.hashes.push_back({120, StateHash{}});
    return record;
}

} // namespace

TEST_CASE("Запись ввода: записать и прочитать — то же самое") {
    const InputRecord record = sampleRecord();
    const std::vector<std::uint8_t> file = encodeRecord(record);
    REQUIRE_FALSE(file.empty());
    const data::LoadResult<InputRecord> back = decodeRecord(file, "test.rccrec");
    REQUIRE_MESSAGE(back, back.error);
    CHECK(back.value->header == record.header);
    CHECK(back.value->inputs == record.inputs);
    CHECK(back.value->starts == record.starts);
    CHECK(back.value->slots == record.slots);
    CHECK(back.value->windows == record.windows);
    CHECK(back.value->limits == record.limits);
    CHECK(back.value->hashes == record.hashes);
    CHECK(*back.value == record);

    // Снимок старта — файл сохранения, который читается.
    const data::LoadResult<LoadedSave> save = decodeSave(back.value->starts[1].save, "start");
    REQUIRE_MESSAGE(save, save.error);
    CHECK(save.value->snapshot.mapId == "meadow");
    CHECK(save.value->snapshot.state.gold() == 50);
    // Слот — только заголовок: название карты есть, снимка нет.
    REQUIRE_FALSE(back.value->slots[0].save.empty());
    const data::LoadResult<SaveHeader> slot = decodeSaveHeader(back.value->slots[0].save, "slot");
    REQUIRE_MESSAGE(slot, slot.error);
    CHECK(slot.value->mapName == "Луг");
    CHECK(slot.value->thumbnail.empty());
    CHECK(back.value->slots[0].save.size() < back.value->starts[1].save.size());

    const data::LoadResult<RecordHeader> header = decodeRecordHeader(file, "test.rccrec");
    REQUIRE_MESSAGE(header, header.error);
    CHECK(*header.value == record.header);
}

TEST_CASE("Запись ввода: испорченный файл — ошибка, а не падение") {
    const std::vector<std::uint8_t> file = encodeRecord(sampleRecord());
    std::vector<std::uint8_t> damaged = file;
    damaged[damaged.size() / 2] ^= 0x5Au;
    const data::LoadResult<InputRecord> broken = decodeRecord(damaged, "broken.rccrec");
    REQUIRE_FALSE(broken);
    CHECK(broken.error.find("контрольная сумма") != std::string::npos);

    std::vector<std::uint8_t> cut(file.begin(), file.begin() + static_cast<std::ptrdiff_t>(file.size() / 3));
    CHECK_FALSE(decodeRecord(cut, "cut.rccrec"));

    // Файл сохранения — не запись (подпись другая), и наоборот.
    GameSnapshot snapshot;
    const std::vector<std::uint8_t> save = encodeSave(makeSaveHeader(snapshot, "Луг", 0), snapshot);
    const data::LoadResult<InputRecord> notRecord = decodeRecord(save, "slot01.rccsave");
    REQUIRE_FALSE(notRecord);
    CHECK(notRecord.error == "slot01.rccsave: это не файл записи ввода");
    CHECK_FALSE(decodeSave(file, "test.rccrec"));
    CHECK(decodeSave(file, "test.rccrec").error == "test.rccrec: это не файл сохранения");
}

TEST_CASE("Запись ввода: неверное содержимое — понятная ошибка") {
    const auto withBody = [](const std::string& body) {
        InputRecord record = sampleRecord();
        const std::vector<std::uint8_t> file = encodeRecord(record);
        const data::LoadResult<data::SaveData> parts = data::decodeContainer(data::kRecordContainer, file, "x");
        REQUIRE(parts);
        return data::encodeContainerDocuments(data::kRecordContainer, nlohmann::json::parse(parts.value->header),
                                              nlohmann::json::parse(body));
    };
    const auto error = [](const std::vector<std::uint8_t>& file) {
        const data::LoadResult<InputRecord> record = decodeRecord(file, "bad.rccrec");
        REQUIRE_FALSE(record);
        return record.error;
    };
    const std::string tail = R"(, "slots": [], "windows": [], "limits": [], "hashes": [])";
    const std::string start =
        R"([{"step": 0, "new": true, "fade": true, "plugins": "00000000000000000000000000000001"}])";
    CHECK(error(withBody(R"({"inputs": [[2,0,0,0,0,0,0,0],[1,0,0,0,0,0,0,0]], "starts": )" + start + tail + "}")) ==
          "bad.rccrec: запись повреждена: список «inputs» — не по возрастанию шага");
    CHECK(error(withBody(R"({"inputs": [[1,0,0,0,0,200,0,0]], "starts": )" + start + tail + "}")) ==
          "bad.rccrec: запись повреждена: поле «inputs.x» — вне -127…127");
    CHECK(error(withBody(R"({"inputs": [], "starts": [])" + tail + "}")) ==
          "bad.rccrec: запись повреждена: нет ни одного старта игры («starts»)");
    CHECK(error(withBody(R"({"inputs": [[1,0,0,0,0,0,0,0,{"edits":[[0]]}]], "starts": )" + start + tail + "}")) ==
          "bad.rccrec: запись повреждена: у вставки «inputs.edits» нет текста");
    CHECK(error(withBody(R"({"inputs": [], "starts": [{"step": 0, "new": false, "fade": false, )"
                         R"("plugins": "00000000000000000000000000000001"}])" +
                         tail + "}")) == "bad.rccrec: запись повреждена: у старта со снимка нет «save»");
}

TEST_CASE("Контрольный хеш: одинаковое состояние — одинаковый хеш, изменение видно в своей части") {
    GameState a;
    a.setGold(100);
    a.setSwitch(3, true);
    a.setParty({1});
    GameState b = a;
    const core::RandomState plugins = core::Random(1).state();
    CHECK(hashState(a, nullptr, plugins) == hashState(b, nullptr, plugins));

    b.setVariable(4, 9);
    StateHash ha = hashState(a, nullptr, plugins);
    StateHash hb = hashState(b, nullptr, plugins);
    CHECK(ha.parts[static_cast<std::size_t>(HashPart::State)] != hb.parts[static_cast<std::size_t>(HashPart::State)]);
    CHECK(ha.parts[static_cast<std::size_t>(HashPart::Party)] == hb.parts[static_cast<std::size_t>(HashPart::Party)]);
    CHECK(ha.parts[static_cast<std::size_t>(HashPart::Random)] == hb.parts[static_cast<std::size_t>(HashPart::Random)]);

    GameState c = a;
    c.setParty({1, 2});
    CHECK(hashState(a, nullptr, plugins).parts[static_cast<std::size_t>(HashPart::Party)] !=
          hashState(c, nullptr, plugins).parts[static_cast<std::size_t>(HashPart::Party)]);
    core::Random advanced(1);
    (void)advanced.next();
    CHECK(hashState(a, nullptr, plugins).parts[static_cast<std::size_t>(HashPart::Random)] !=
          hashState(a, nullptr, advanced.state()).parts[static_cast<std::size_t>(HashPart::Random)]);
    CHECK(std::string(hashPartName(HashPart::Map)) == "мир карты");
}

TEST_CASE("Контрольный хеш: описанные типы — по полям, контейнеры — с размером") {
    const auto hashOf = [](const auto& value) {
        StateHasher hasher;
        hasher.add(value);
        return hasher.value();
    };
    const scene::GridPosition at{3, 4, data::Direction::Left};
    CHECK(hashOf(at) == hashOf(scene::GridPosition{3, 4, data::Direction::Left}));
    CHECK(hashOf(at) != hashOf(scene::GridPosition{3, 5, data::Direction::Left}));
    CHECK(hashOf(at) != hashOf(scene::GridPosition{3, 4, data::Direction::Up}));
    CHECK(hashOf(std::vector<int>{1, 2}) != hashOf(std::vector<int>{1, 2, 0}));
    CHECK(hashOf(std::optional<int>{}) != hashOf(std::optional<int>{0}));
    CHECK(hashOf(std::tuple<std::string, int>{"a", 1}) != hashOf(std::tuple<std::string, int>{"a", 2}));
}
