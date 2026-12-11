#include <rccfrg/gameplay/input_record.hpp>

#include <rccfrg/core/file.hpp>
#include <rccfrg/core/log.hpp>
#include <rccfrg/data/save_file.hpp>
#include <rccfrg/gameplay/game_data.hpp>
#include <rccfrg/gameplay/save_game.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <utility>

namespace rccfrg::gameplay {

using Json = nlohmann::json;

namespace {

// Ошибка разбора записи: текст для LoadResult.
struct RecordError {
    std::string message;
};

[[noreturn]] void broken(const std::string& what) {
    throw RecordError{what};
}

const Json& need(const Json& object, const char* key) {
    if (!object.is_object() || !object.contains(key)) {
        broken(std::string("нет поля «") + key + "»");
    }
    return object.at(key);
}

const Json& arrayOf(const Json& value, const char* what) {
    if (!value.is_array()) {
        broken(std::string("поле «") + what + "» — не массив");
    }
    return value;
}

std::int64_t integerOf(const Json& value, const char* what, std::int64_t min, std::int64_t max) {
    std::int64_t result = 0;
    if (value.is_number_unsigned()) {
        if (value.get<std::uint64_t>() > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
            broken(std::string("поле «") + what + "» — слишком большое число");
        }
        result = static_cast<std::int64_t>(value.get<std::uint64_t>());
    } else if (value.is_number_integer()) {
        result = value.get<std::int64_t>();
    } else {
        broken(std::string("поле «") + what + "» — не целое число");
    }
    if (result < min || result > max) {
        broken(std::string("поле «") + what + "» — вне " + std::to_string(min) + "…" + std::to_string(max));
    }
    return result;
}

int intOf(const Json& value, const char* what, int min, int max) {
    return static_cast<int>(integerOf(value, what, min, max));
}

std::uint64_t u64Of(const Json& value, const char* what) {
    if (value.is_number_unsigned()) {
        return value.get<std::uint64_t>();
    }
    return static_cast<std::uint64_t>(integerOf(value, what, 0, std::numeric_limits<std::int64_t>::max()));
}

std::string stringOf(const Json& value, const char* what) {
    if (!value.is_string()) {
        broken(std::string("поле «") + what + "» — не строка");
    }
    return value.get<std::string>();
}

bool boolOf(const Json& value, const char* what) {
    if (!value.is_boolean()) {
        broken(std::string("поле «") + what + "» — не true или false");
    }
    return value.get<bool>();
}

double numberOf(const Json& value, const char* what) {
    if (!value.is_number()) {
        broken(std::string("поле «") + what + "» — не число");
    }
    const double number = value.get<double>();
    if (!std::isfinite(number)) {
        broken(std::string("поле «") + what + "» — не конечное число");
    }
    return number;
}

constexpr const char* kDevices[] = {"keyboard", "gamepad", "touch"};

input::Device deviceOf(const Json& value) {
    const std::string name = stringOf(value, "device");
    for (int i = 0; i < 3; ++i) {
        if (name == kDevices[i]) {
            return static_cast<input::Device>(i);
        }
    }
    broken("неизвестное устройство «" + name + "»");
}

Json windowToJson(const RecordWindow& window) {
    Json json = {{"width", window.width},
                 {"height", window.height},
                 {"uiScale", window.uiScale},
                 {"keyboardTop", window.keyboardTop}};
    if (window.safeArea) {
        json["safeArea"] = *window.safeArea;
    }
    return json;
}

constexpr int kMaxWindowSide = 1 << 16;

RecordWindow windowFromJson(const Json& json) {
    if (!json.is_object()) {
        broken("поле «window» — не объект");
    }
    RecordWindow window;
    window.width = intOf(need(json, "width"), "window.width", 1, kMaxWindowSide);
    window.height = intOf(need(json, "height"), "window.height", 1, kMaxWindowSide);
    window.uiScale = numberOf(need(json, "uiScale"), "window.uiScale");
    if (window.uiScale <= 0.0 || window.uiScale > 8.0) {
        broken("поле «window.uiScale» — вне 0…8");
    }
    window.keyboardTop = intOf(need(json, "keyboardTop"), "window.keyboardTop", -1, kMaxWindowSide);
    if (const auto safe = json.find("safeArea"); safe != json.end()) {
        const Json& list = arrayOf(*safe, "window.safeArea");
        if (list.size() != 4) {
            broken("поле «window.safeArea» — не четыре числа");
        }
        std::array<int, 4> area{};
        for (std::size_t i = 0; i < 4; ++i) {
            area[i] = intOf(list[i], "window.safeArea", 0, kMaxWindowSide);
        }
        window.safeArea = area;
    }
    return window;
}

// Ввод шага: восемь чисел и, если есть редкое, объект.
Json inputToJson(const RecordInput& entry) {
    const input::StepInput& in = entry.input;
    Json row = Json::array({entry.step, in.pressed, in.triggered, in.released, in.repeated, in.moveX, in.moveY,
                            static_cast<int>(in.lastDevice) * 2 + (in.screenKeyboardShown ? 1 : 0)});
    Json rare = Json::object();
    if (in.editTouch != input::EditTouch{}) {
        const input::EditTouch& t = in.editTouch;
        rare["touch"] = Json::array({t.pressed, t.triggered, t.released, t.x, t.y});
    }
    if (!in.edits.empty()) {
        Json edits = Json::array();
        for (const input::TextEdit& edit : in.edits) {
            Json item = Json::array({static_cast<int>(edit.kind)});
            if (edit.kind == input::TextEditKind::Insert) {
                item.push_back(edit.text);
            }
            edits.push_back(std::move(item));
        }
        rare["edits"] = std::move(edits);
    }
    if (!in.composition.empty()) {
        rare["composition"] = Json::array({in.composition.text, in.composition.caret});
    }
    if (in.longPressed != 0) {
        rare["long"] = in.longPressed;
    }
    if (!in.captured.empty()) {
        Json captured = Json::array();
        for (const input::CaptureEvent& event : in.captured) {
            captured.push_back(Json::array({event.button, event.code, event.down}));
        }
        rare["capture"] = std::move(captured);
    }
    if (!rare.empty()) {
        row.push_back(std::move(rare));
    }
    return row;
}

constexpr std::size_t kMaxTextBytes = 4096; // правка или строка составления шага — с запасом
constexpr std::size_t kMaxCaptureEvents = 256; // сырых нажатий захвата за шаг — с запасом

RecordInput inputFromJson(const Json& row) {
    const Json& list = arrayOf(row, "inputs");
    if (list.size() != 8 && list.size() != 9) {
        broken("строка «inputs» — не 8 или 9 элементов");
    }
    RecordInput entry;
    entry.step = u64Of(list[0], "inputs.step");
    input::StepInput& in = entry.input;
    in.pressed = u64Of(list[1], "inputs.pressed");
    in.triggered = u64Of(list[2], "inputs.triggered");
    in.released = u64Of(list[3], "inputs.released");
    in.repeated = u64Of(list[4], "inputs.repeated");
    in.moveX = static_cast<std::int8_t>(intOf(list[5], "inputs.x", -127, 127));
    in.moveY = static_cast<std::int8_t>(intOf(list[6], "inputs.y", -127, 127));
    const int device = intOf(list[7], "inputs.device", 0, 5);
    in.lastDevice = static_cast<input::Device>(device / 2);
    in.screenKeyboardShown = device % 2 == 1;
    if (list.size() == 9) {
        const Json& rare = list[8];
        if (!rare.is_object()) {
            broken("строка «inputs»: девятый элемент — не объект");
        }
        if (const auto touch = rare.find("touch"); touch != rare.end()) {
            const Json& t = arrayOf(*touch, "inputs.touch");
            if (t.size() != 5) {
                broken("поле «inputs.touch» — не пять элементов");
            }
            // Точка — пиксели окна: в пределах float без потерь (приведение большего числа к float — неопределённое
            // поведение).
            const auto coordinate = [](const Json& value) {
                const double number = numberOf(value, "inputs.touch");
                if (std::abs(number) > 1e6) {
                    broken("поле «inputs.touch» — точка дальше миллиона пикселей");
                }
                return static_cast<float>(number);
            };
            in.editTouch = {boolOf(t[0], "inputs.touch"), boolOf(t[1], "inputs.touch"), boolOf(t[2], "inputs.touch"),
                            coordinate(t[3]), coordinate(t[4])};
        }
        if (const auto edits = rare.find("edits"); edits != rare.end()) {
            for (const Json& item : arrayOf(*edits, "inputs.edits")) {
                const Json& e = arrayOf(item, "inputs.edits");
                if (e.empty() || e.size() > 2) {
                    broken("правка «inputs.edits» — не один или два элемента");
                }
                input::TextEdit edit;
                edit.kind = static_cast<input::TextEditKind>(
                    intOf(e[0], "inputs.edits", 0, static_cast<int>(input::TextEditKind::End)));
                if (edit.kind == input::TextEditKind::Insert) {
                    if (e.size() != 2) {
                        broken("у вставки «inputs.edits» нет текста");
                    }
                    edit.text = stringOf(e[1], "inputs.edits");
                    if (edit.text.size() > kMaxTextBytes) {
                        broken("текст «inputs.edits» длиннее " + std::to_string(kMaxTextBytes) + " байт");
                    }
                } else if (e.size() != 1) {
                    broken("у клавиши правки «inputs.edits» есть текст");
                }
                in.edits.push_back(std::move(edit));
            }
        }
        if (const auto composition = rare.find("composition"); composition != rare.end()) {
            const Json& c = arrayOf(*composition, "inputs.composition");
            if (c.size() != 2) {
                broken("поле «inputs.composition» — не два элемента");
            }
            in.composition.text = stringOf(c[0], "inputs.composition");
            if (in.composition.text.size() > kMaxTextBytes) {
                broken("строка составления длиннее " + std::to_string(kMaxTextBytes) + " байт");
            }
            in.composition.caret = static_cast<std::size_t>(
                intOf(c[1], "inputs.composition", 0, static_cast<int>(in.composition.text.size())));
        }
        if (const auto longPressed = rare.find("long"); longPressed != rare.end()) {
            in.longPressed = u64Of(*longPressed, "inputs.long");
        }
        if (const auto captured = rare.find("capture"); captured != rare.end()) {
            const Json& events = arrayOf(*captured, "inputs.capture");
            if (events.size() > kMaxCaptureEvents) {
                broken("нажатий «inputs.capture» больше " + std::to_string(kMaxCaptureEvents));
            }
            for (const Json& item : events) {
                const Json& e = arrayOf(item, "inputs.capture");
                if (e.size() != 3) {
                    broken("нажатие «inputs.capture» — не три элемента");
                }
                input::CaptureEvent event;
                event.button = boolOf(e[0], "inputs.capture");
                event.code = static_cast<std::int16_t>(
                    intOf(e[1], "inputs.capture", 0,
                          event.button ? static_cast<int>(input::kPadButtonCount) - 1 : SDL_SCANCODE_COUNT - 1));
                event.down = boolOf(e[2], "inputs.capture");
                in.captured.push_back(event);
            }
        }
    }
    return entry;
}

Json startToJson(const RecordStart& start) {
    Json json = {{"step", start.step},
                 {"new", start.newGame},
                 {"fade", start.fade},
                 {"plugins", core::formatRandomState(start.plugins)}};
    if (!start.save.empty()) {
        json["save"] = encodeBase64(start.save);
    }
    if (start.slot >= 0) {
        json["slot"] = start.slot;
    }
    return json;
}

std::vector<std::uint8_t> bytesOf(const Json& value, const char* what) {
    std::optional<std::vector<std::uint8_t>> bytes = decodeBase64(stringOf(value, what));
    if (!bytes) {
        broken(std::string("поле «") + what + "» — не base64");
    }
    return std::move(*bytes);
}

RecordStart startFromJson(const Json& json) {
    if (!json.is_object()) {
        broken("строка «starts» — не объект");
    }
    RecordStart start;
    start.step = u64Of(need(json, "step"), "starts.step");
    start.newGame = boolOf(need(json, "new"), "starts.new");
    start.fade = boolOf(need(json, "fade"), "starts.fade");
    const std::optional<core::RandomState> plugins =
        core::parseRandomState(stringOf(need(json, "plugins"), "starts.plugins"));
    if (!plugins) {
        broken("поле «starts.plugins» — не 32 шестнадцатеричные цифры");
    }
    start.plugins = *plugins;
    if (const auto save = json.find("save"); save != json.end()) {
        start.save = bytesOf(*save, "starts.save");
    }
    if (const auto slot = json.find("slot"); slot != json.end()) {
        start.slot = intOf(*slot, "starts.slot", 0, 9999);
    }
    if (!start.newGame && start.save.empty()) {
        broken("у старта со снимка нет «save»");
    }
    return start;
}

Json headerToJson(const RecordHeader& header) {
    Json settings = Json::parse(header.settings, nullptr, false);
    if (!settings.is_object()) {
        settings = Json::object();
    }
    return {{"format", "rccfrg.record"},
            {"version", header.version},
            {"engine", header.engine},
            {"platform", header.platform},
            {"project", header.project},
            {"data", header.dataHash},
            {"startedAt", header.startedAt},
            {"steps", header.steps},
            {"device", kDevices[static_cast<int>(header.device)]},
            {"window", windowToJson(header.window)},
            {"settings", std::move(settings)},
            {"newGame",
             {{"map", header.newGame.map},
              {"x", header.newGame.x},
              {"y", header.newGame.y},
              {"direction", header.newGame.direction},
              {"hour", header.newGame.hour},
              {"minute", header.newGame.minute}}},
            {"clock", Json::array({header.clockEpoch, header.clockSteps})},
            {"virtualPad", header.virtualPad},
            {"screenKeyboard", header.screenKeyboard},
            {"debugPanel", header.debugPanel},
            {"recordingExport", header.recordingExport}};
}

RecordHeader headerFromJson(const Json& json) {
    if (!json.is_object()) {
        broken("заголовок — не объект");
    }
    if (stringOf(need(json, "format"), "format") != "rccfrg.record") {
        broken("это не запись ввода (поле «format»)");
    }
    RecordHeader header;
    header.version = intOf(need(json, "version"), "version", 1, std::numeric_limits<int>::max());
    if (header.version > kRecordVersion) {
        broken("запись сделана более новой версией движка (формат " + std::to_string(header.version) + ")");
    }
    header.engine = stringOf(need(json, "engine"), "engine");
    header.platform = stringOf(need(json, "platform"), "platform");
    header.project = stringOf(need(json, "project"), "project");
    header.dataHash = stringOf(need(json, "data"), "data");
    header.startedAt = integerOf(need(json, "startedAt"), "startedAt", -(std::int64_t{1} << 40), std::int64_t{1} << 40);
    header.steps = u64Of(need(json, "steps"), "steps");
    header.device = deviceOf(need(json, "device"));
    header.window = windowFromJson(need(json, "window"));
    const Json& settings = need(json, "settings");
    if (!settings.is_object()) {
        broken("поле «settings» — не объект");
    }
    header.settings = settings.dump();
    const Json& start = need(json, "newGame");
    if (!start.is_object()) {
        broken("поле «newGame» — не объект");
    }
    constexpr int kMaxCell = 1 << 20;
    header.newGame.map = stringOf(need(start, "map"), "newGame.map");
    header.newGame.x = intOf(need(start, "x"), "newGame.x", 0, kMaxCell);
    header.newGame.y = intOf(need(start, "y"), "newGame.y", 0, kMaxCell);
    header.newGame.direction = intOf(need(start, "direction"), "newGame.direction", 0, 3);
    header.newGame.hour = intOf(need(start, "hour"), "newGame.hour", 0, 23);
    header.newGame.minute = intOf(need(start, "minute"), "newGame.minute", 0, 59);
    const Json& clock = arrayOf(need(json, "clock"), "clock");
    if (clock.size() != 2) {
        broken("поле «clock» — не два числа");
    }
    constexpr std::int64_t kLimit = std::int64_t{1} << 52; // точно в double: часы плагинов — числа JavaScript
    header.clockEpoch = integerOf(clock[0], "clock", -kLimit, kLimit);
    header.clockSteps = static_cast<std::uint64_t>(integerOf(clock[1], "clock", 0, kLimit));
    header.virtualPad = boolOf(need(json, "virtualPad"), "virtualPad");
    header.screenKeyboard = boolOf(need(json, "screenKeyboard"), "screenKeyboard");
    header.debugPanel = boolOf(need(json, "debugPanel"), "debugPanel");
    header.recordingExport = boolOf(need(json, "recordingExport"), "recordingExport");
    return header;
}

// Списки тела — по возрастанию шага; у ввода и окна — строго (на шаге одна строка).
template <class List, class Step> void checkOrder(const List& list, Step step, bool strict, const char* what) {
    for (std::size_t i = 1; i < list.size(); ++i) {
        const std::uint64_t previous = step(list[i - 1]);
        const std::uint64_t current = step(list[i]);
        if (current < previous || (strict && current == previous)) {
            broken(std::string("список «") + what + "» — не по возрастанию шага");
        }
    }
}

} // namespace

std::vector<std::uint8_t> encodeRecord(const InputRecord& record) {
    Json inputs = Json::array();
    for (const RecordInput& entry : record.inputs) {
        inputs.push_back(inputToJson(entry));
    }
    Json starts = Json::array();
    for (const RecordStart& start : record.starts) {
        starts.push_back(startToJson(start));
    }
    Json slots = Json::array();
    for (const RecordSlot& slot : record.slots) {
        slots.push_back(Json::array({slot.slot, encodeBase64(slot.save)}));
    }
    Json windows = Json::array();
    for (const RecordWindowChange& change : record.windows) {
        Json row = Json::array(
            {change.step, change.window.width, change.window.height, change.window.uiScale, change.window.keyboardTop});
        if (change.window.safeArea) {
            for (const int value : *change.window.safeArea) {
                row.push_back(value);
            }
        }
        windows.push_back(std::move(row));
    }
    Json hashes = Json::array();
    for (const RecordHash& entry : record.hashes) {
        Json row = Json::array({entry.step});
        for (const std::uint64_t part : entry.hash.parts) {
            row.push_back(part);
        }
        hashes.push_back(std::move(row));
    }
    Json body = {{"inputs", std::move(inputs)},   {"starts", std::move(starts)}, {"slots", std::move(slots)},
                 {"windows", std::move(windows)}, {"limits", record.limits},     {"hashes", std::move(hashes)}};
    return data::encodeContainerDocuments(data::kRecordContainer, headerToJson(record.header), body);
}

data::LoadResult<InputRecord> decodeRecord(std::span<const std::uint8_t> bytes, std::string_view sourceName) {
    using Result = data::LoadResult<InputRecord>;
    auto container = data::decodeContainer(data::kRecordContainer, bytes, sourceName);
    if (!container) {
        return Result::failure(container.error);
    }
    try {
        InputRecord record;
        record.header = headerFromJson(Json::parse(container.value->header));
        const Json body = Json::parse(container.value->body);
        if (!body.is_object()) {
            broken("тело — не объект");
        }
        for (const Json& row : arrayOf(need(body, "inputs"), "inputs")) {
            record.inputs.push_back(inputFromJson(row));
        }
        for (const Json& row : arrayOf(need(body, "starts"), "starts")) {
            record.starts.push_back(startFromJson(row));
        }
        for (const Json& row : arrayOf(need(body, "slots"), "slots")) {
            const Json& list = arrayOf(row, "slots");
            if (list.size() != 2) {
                broken("строка «slots» — не два элемента");
            }
            RecordSlot slot;
            slot.slot = intOf(list[0], "slots", 0, 9999);
            slot.save = bytesOf(list[1], "slots");
            record.slots.push_back(std::move(slot));
        }
        for (const Json& row : arrayOf(need(body, "windows"), "windows")) {
            const Json& list = arrayOf(row, "windows");
            if (list.size() != 5 && list.size() != 9) {
                broken("строка «windows» — не 5 или 9 элементов");
            }
            RecordWindowChange change;
            change.step = u64Of(list[0], "windows.step");
            Json window = {{"width", list[1]}, {"height", list[2]}, {"uiScale", list[3]}, {"keyboardTop", list[4]}};
            if (list.size() == 9) {
                window["safeArea"] = Json::array({list[5], list[6], list[7], list[8]});
            }
            change.window = windowFromJson(window);
            record.windows.push_back(change);
        }
        for (const Json& step : arrayOf(need(body, "limits"), "limits")) {
            record.limits.push_back(u64Of(step, "limits"));
        }
        for (const Json& row : arrayOf(need(body, "hashes"), "hashes")) {
            const Json& list = arrayOf(row, "hashes");
            if (list.size() != 1 + kHashPartCount) {
                broken("строка «hashes» — не " + std::to_string(1 + kHashPartCount) + " элементов");
            }
            RecordHash entry;
            entry.step = u64Of(list[0], "hashes.step");
            for (std::size_t i = 0; i < kHashPartCount; ++i) {
                entry.hash.parts[i] = u64Of(list[i + 1], "hashes");
            }
            record.hashes.push_back(entry);
        }
        checkOrder(record.inputs, [](const RecordInput& e) { return e.step; }, true, "inputs");
        checkOrder(record.starts, [](const RecordStart& e) { return e.step; }, false, "starts");
        checkOrder(record.windows, [](const RecordWindowChange& e) { return e.step; }, true, "windows");
        checkOrder(record.limits, [](std::uint64_t step) { return step; }, false, "limits");
        checkOrder(record.hashes, [](const RecordHash& e) { return e.step; }, true, "hashes");
        if (record.starts.empty()) {
            broken("нет ни одного старта игры («starts»)");
        }
        return Result::success(std::move(record));
    } catch (const RecordError& error) {
        return Result::failure(std::string(sourceName) + ": запись повреждена: " + error.message);
    } catch (const Json::exception& error) {
        return Result::failure(std::string(sourceName) + ": запись повреждена: " + error.what());
    }
}

data::LoadResult<RecordHeader> decodeRecordHeader(std::span<const std::uint8_t> bytes, std::string_view sourceName) {
    using Result = data::LoadResult<RecordHeader>;
    auto container = data::decodeContainer(data::kRecordContainer, bytes, sourceName, false);
    if (!container) {
        return Result::failure(container.error);
    }
    try {
        return Result::success(headerFromJson(Json::parse(container.value->header)));
    } catch (const RecordError& error) {
        return Result::failure(std::string(sourceName) + ": заголовок записи повреждён: " + error.message);
    } catch (const Json::exception& error) {
        return Result::failure(std::string(sourceName) + ": заголовок записи повреждён: " + error.what());
    }
}

std::vector<HashedFile> dataHashFiles(const GameData& game, const std::string& projectFile) {
    std::vector<HashedFile> files;
    files.push_back({projectFile, "project"});
    for (const char* folder : {"data/strings/", "data/tilemaps/", "data/database/", "data/common-events/"}) {
        // По имени: порядок папки на диске и в архиве собранной игры разный, а хеш должен совпасть.
        std::vector<std::string> names = core::listFiles(game.paths.resolve(folder));
        std::sort(names.begin(), names.end());
        for (const std::string& name : names) {
            if (name.ends_with(".json") && name.find('/') == std::string::npos) {
                files.push_back({game.paths.resolve(std::string(folder) + name), std::string(folder) + name});
            }
        }
    }
    files.push_back({game.paths.mapIndex(), "data/maps/index.json"});
    for (const data::MapIndexEntry& entry : game.maps.maps) {
        files.push_back({game.paths.map(entry.file), entry.file});
    }
    return files;
}

std::string hashFiles(const std::vector<HashedFile>& files) {
    StateHasher hasher;
    for (const HashedFile& file : files) {
        hasher.add(std::string_view(file.name));
        if (const std::optional<std::vector<std::uint8_t>> bytes = core::readFile(file.path)) {
            hasher.add(static_cast<std::uint64_t>(bytes->size()));
            hasher.bytes(bytes->data(), bytes->size());
        } else {
            hasher.add(std::uint64_t{0});
        }
    }
    char text[17];
    std::snprintf(text, sizeof(text), "%016llx", static_cast<unsigned long long>(hasher.value()));
    return text;
}

std::string dataHash(const GameData& game, const std::string& projectFile) {
    return hashFiles(dataHashFiles(game, projectFile));
}

std::vector<std::uint8_t> slotHeaderSave(std::span<const std::uint8_t> save) {
    data::LoadResult<SaveHeader> header = decodeSaveHeader(save, "слот");
    if (!header) {
        return {};
    }
    header.value->thumbnail.clear();
    return encodeSave(*header.value, GameSnapshot{});
}

const char* recordPlatform() noexcept {
#if defined(__ANDROID__)
    return "android";
#elif defined(_WIN32)
    return "windows";
#elif defined(__APPLE__)
    return "macos";
#else
    return "linux";
#endif
}

} // namespace rccfrg::gameplay
