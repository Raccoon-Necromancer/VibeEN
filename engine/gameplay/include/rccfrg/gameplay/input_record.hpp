#pragma once

// Запись ввода .rccrec (M16c, решения 6–8 и 14 плана M16; docs/architecture/12-data.md, 12.5): игру можно записать и
// воспроизвести шаг в шаг — для баг-репортов, автотестов и реплеев. Файл — контейнер сохранений (data/save_file.hpp)
// с подписью "RCCFRECD": заголовок CBOR без сжатия, тело CBOR + zstd, CRC-32.
//
// Запись идёт по шагам игры (шаги логики без ожидания загрузки и снимка мира — scene::SceneManager::waiting) и пишет
// не клавиши, а то, что видит логика (input::StepInput): действия, вектор движения, последнее устройство, правки поля
// ввода, касание правки экранного геймпада — только изменения. Кроме ввода — старты игры (новая игра или снимок
// сохранения: загрузка слота, «с этого места»), размер окна и масштаб интерфейса, отметки срабатывания предела времени
// плагинов и контрольные хеши состояния (gameplay/state_hash.hpp) каждые kRecordHashInterval шагов.
//
// Заголовок (JSON до CBOR):
//
//   { "format": "rccfrg.record", "version": 1, "engine": "0.16.3", "platform": "linux", "project": "demo",
//     "data": "9f…", "startedAt": 1765400000, "steps": 5400, "device": "keyboard",
//     "window": { "width": 1280, "height": 720, "uiScale": 1, "keyboardTop": -1, "safeArea": [0, 0, 1280, 720] },
//     "settings": { … настройки игрока, как в settings.json … },
//     "newGame": { "map": "meadow", "x": 5, "y": 7, "direction": 0, "hour": 9, "minute": 0 },
//     "clock": [1765400000000, 0], "virtualPad": false, "screenKeyboard": false, "debugPanel": true,
//     "recordingExport": false }
//
// newGame — откуда начинается новая игра (с флагами плейтеста --start-map, --start-pos, --start-time — не как в
// проекте); clock — часы плагинов на шаге 0 (script::ScriptEngine::setClock: начало эпохи в мс и шаги); virtualPad,
// screenKeyboard, debugPanel, recordingExport — есть ли экранный геймпад, экранная клавиатура, панель отладки и строка
// «Сохранить запись…» (от них зависят строки настроек и ввод имени).
//
// Тело:
//
//   { "inputs": [ [шаг, нажато, нажато в шаге, отпущено, автоповтор, x, y, устройство×2+клавиатура, {…}?], … ],
//     "starts": [ { "step": 0, "new": true, "fade": true, "plugins": "<PCG32>",
//                   "save": "<base64 файла сохранения>"?, "slot": 1? }, … ],
//     "slots": [ [слот, "<base64 заголовка сохранения>"], … ],
//     "windows": [ [шаг, ширина, высота, масштаб, верх клавиатуры, x, y, ш, в]?, … ],
//     "limits": [ шаг, … ],
//     "hashes": [ [шаг, состояние, партия, мир, генераторы], … ] }
//
// У ввода шага: биты действий (64 бита: input::Action по порядку, за ними — действия плагинов, M16d), оси −127…127,
// устройство (0 — клавиатура, 1 — геймпад, 2 — экранный геймпад) и видна ли экранная клавиатура; редкое — объектом:
// "touch": [нажато, началось, кончилось, x, y], "edits": [ [вид, "текст"?], … ] (input::TextEditKind),
// "composition": [ "текст", каретка ], "long": биты долгого нажатия (M16d), "capture": [ [кнопка?, код, нажата], … ]
// (сырые нажатия захвата клавиши экрана «Управление», M16d: клавиша — SDL_Scancode, кнопка — input::PadButton). Ввод
// действует с этого шага до следующей строки. Записи M16c (без "long" и "capture", биты — только встроенных действий)
// читаются так же. slots — сохранения в слотах на начало записи (файлы без снимка и миниатюры, от
// старых к новым): по ним воспроизведение показывает те же «Продолжить» и списки слотов.

#include <rccfrg/core/random.hpp>
#include <rccfrg/data/load_result.hpp>
#include <rccfrg/gameplay/state_hash.hpp>
#include <rccfrg/input/input.hpp>

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace rccfrg::gameplay {

struct GameData;

inline constexpr int kRecordVersion = 1;
// Контрольный хеш — каждые столько шагов игры (секунда).
inline constexpr std::uint64_t kRecordHashInterval = 60;

// Окно на шаге (решение 8 плана M16): от размера в пикселях, масштаба интерфейса, безопасной области и экранной
// клавиатуры зависят видимые строки списков (а по ним листают PageUp и PageDown) и раскладка экранов.
struct RecordWindow {
    int width = 0; // пиксели окна
    int height = 0;
    double uiScale = 1.0;
    int keyboardTop = -1; // верх экранной клавиатуры в пикселях окна; -1 — её нет
    std::optional<std::array<int, 4>> safeArea; // x, y, ширина, высота; nullopt — всё окно

    friend bool operator==(const RecordWindow&, const RecordWindow&) = default;
};

// Откуда начинается новая игра.
struct RecordNewGame {
    std::string map;
    int x = 0;
    int y = 0;
    int direction = 0; // data::Direction
    int hour = 9; // часы новой игры (M13d)
    int minute = 0;

    friend bool operator==(const RecordNewGame&, const RecordNewGame&) = default;
};

struct RecordHeader {
    int version = kRecordVersion;
    std::string engine; // версия движка (core::versionString)
    std::string platform; // "linux", "windows", "android", "macos"
    std::string project; // ID проекта
    std::string dataHash; // хеш данных игры (dataHash); пусто — не посчитан
    std::int64_t startedAt = 0; // начало записи, секунды с 1970 года
    std::uint64_t steps = 0; // шагов в записи
    input::Device device = input::Device::Keyboard; // последнее устройство на первом шаге
    RecordWindow window; // на первом шаге
    std::string settings = "{}"; // настройки игрока (JSON settings.json): бег, скорость боя, автобой, масштаб…
    RecordNewGame newGame;
    std::int64_t clockEpoch = 0; // часы плагинов на шаге 0 (script::ScriptEngine::setClock)
    std::uint64_t clockSteps = 0;
    bool virtualPad = false; // экранный геймпад
    bool screenKeyboard = false; // экранная клавиатура (телефон или --screen-keyboard)
    bool debugPanel = true; // панель отладки разрешена (строка «Панель отладки» в настройках)
    bool recordingExport = false; // строка «Сохранить запись…» в настройках (собранная игра с записью ввода)

    friend bool operator==(const RecordHeader&, const RecordHeader&) = default;
};

// Старт игры (решение 7): новая игра или снимок сохранения — загрузка слота или «с этого места» (снимок и сразу его
// загрузка). Шаг старта — шаг, на котором собрана его карта (scene::SceneManager::SceneBuilder); первый старт — шаг 0.
// Генератор плагинов — каким его получила игра (у первой игры запуска он от часов системы).
struct RecordStart {
    std::uint64_t step = 0;
    bool newGame = true;
    // Перед стартом экран гас (затемнение со сцены, которая была на экране): на шаге старта сцены не обновляются.
    // Без затемнения (первая сцена запуска, «с этого места») новая карта обновляется уже на шаге старта.
    bool fade = true;
    std::vector<std::uint8_t> save; // файл сохранения без миниатюры; пусто у новой игры
    int slot = -1; // слот загрузки (событие gameLoaded); -1 — снимок «с этого места»
    core::RandomState plugins;

    friend bool operator==(const RecordStart&, const RecordStart&) = default;
};

// Сохранение в слоте на начало записи: файл без снимка и миниатюры (только заголовок).
struct RecordSlot {
    int slot = 0;
    std::vector<std::uint8_t> save;

    friend bool operator==(const RecordSlot&, const RecordSlot&) = default;
};

struct RecordInput {
    std::uint64_t step = 0;
    input::StepInput input;

    friend bool operator==(const RecordInput&, const RecordInput&) = default;
};

struct RecordWindowChange {
    std::uint64_t step = 0;
    RecordWindow window;

    friend bool operator==(const RecordWindowChange&, const RecordWindowChange&) = default;
};

struct RecordHash {
    std::uint64_t step = 0;
    StateHash hash;

    friend bool operator==(const RecordHash&, const RecordHash&) = default;
};

// Запись целиком. Списки — по возрастанию шага (у ввода и окна — строго).
struct InputRecord {
    RecordHeader header;
    std::vector<RecordInput> inputs;
    std::vector<RecordStart> starts;
    std::vector<RecordSlot> slots; // от старых к новым
    std::vector<RecordWindowChange> windows;
    std::vector<std::uint64_t> limits;
    std::vector<RecordHash> hashes;

    friend bool operator==(const InputRecord&, const InputRecord&) = default;
};

// Файл записи; пустой — ошибка (в логе).
[[nodiscard]] std::vector<std::uint8_t> encodeRecord(const InputRecord& record);
// Испорченный файл — ошибка с причиной, не падение (разборщик — под фаззером, tests/fuzz/fuzz_record.cpp).
[[nodiscard]] data::LoadResult<InputRecord> decodeRecord(std::span<const std::uint8_t> bytes,
                                                         std::string_view sourceName);
// Только заголовок (тело не распаковывается).
[[nodiscard]] data::LoadResult<RecordHeader> decodeRecordHeader(std::span<const std::uint8_t> bytes,
                                                                std::string_view sourceName);

// Хеш данных игры (16 шестнадцатеричных цифр): файл проекта и файлы data/ — строки, тайлмапы, база данных, общие
// события, дерево карт и карты из него. Читает файлы — звать в фоне: dataHashFiles — в главном потоке (данные игры
// меняет горячая перезагрузка), hashFiles — в фоне.
struct HashedFile {
    std::string path; // путь для чтения
    std::string name; // имя в хеше: от корня проекта
};
[[nodiscard]] std::vector<HashedFile> dataHashFiles(const GameData& game, const std::string& projectFile);
[[nodiscard]] std::string hashFiles(const std::vector<HashedFile>& files);
[[nodiscard]] std::string dataHash(const GameData& game, const std::string& projectFile);

// Сохранение без снимка и миниатюры — для RecordSlot; пусто — файл не читается.
[[nodiscard]] std::vector<std::uint8_t> slotHeaderSave(std::span<const std::uint8_t> save);

// Платформа сборки для заголовка: "linux", "windows", "android", "macos".
[[nodiscard]] const char* recordPlatform() noexcept;

} // namespace rccfrg::gameplay
