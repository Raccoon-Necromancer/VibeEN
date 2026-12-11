#pragma once

#include <rccfrg/core/random.hpp>
#include <rccfrg/data/direction.hpp>
#include <rccfrg/data/event.hpp>
#include <rccfrg/data/lighting.hpp>
#include <rccfrg/data/load_result.hpp>
#include <rccfrg/data/parallax.hpp>
#include <rccfrg/gameplay/game_audio.hpp>
#include <rccfrg/gameplay/game_state.hpp>
#include <rccfrg/gameplay/plugin_shaders.hpp>
#include <rccfrg/gameplay/screen_effects.hpp>

#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace rccfrg::gameplay {

using data::Direction;

// Положение события карты в снимке. Поля route* — состояние маршрута активной страницы; после загрузки их берёт
// только активная страница с тем же маршрутом (routeHash), какой бы ни был её номер: проект могли изменить между
// сохранением и загрузкой (горячая перезагрузка плейтеста — тоже снимок и загрузка; обновлённая игра загружает старое
// сохранение) — вставить или удалить страницу перед ней, изменить маршрут.
struct SavedEvent {
    int id = 0;
    // Клетка события; посреди шага — та, куда оно шло: после загрузки событие сразу в ней, остаток шага теряется, и
    // следующий шаг маршрута начинается раньше (на остаток шага). Точно, кадр в кадр, маршрут продолжается после
    // сохранения между шагами — в том числе посреди ожидания (routeWait).
    int x = 0;
    int y = 0;
    Direction direction = Direction::Down;
    // Маршрут страницы без повтора ("repeat": false) пройден: после загрузки он не начинается заново.
    bool routeDone = false;
    // Шаг маршрута страницы, с которого он продолжится после загрузки (0 — с начала).
    int routeStep = 0;
    // Сколько кадров ещё ждать перед этим шагом: сохранение пришлось на шаг "wait" перед ним.
    int routeWait = 0;
    // Активная страница при сохранении (-1 — ни одной); nullopt — поля нет (ранний снимок версии 3). По ней после
    // загрузки узнаётся страница для «сквозь» из команды (through) — только по номеру: страницу перед ней удалили или
    // вставили — «сквозь» как у страницы, на её номер встала другая страница — «сквозь» достаётся ей.
    std::optional<int> page = std::nullopt;
    // Скорость маршрута страницы (кадров на клетку), если шаг "speed" сделал её не такой, как у страницы; nullopt —
    // как у страницы.
    std::optional<int> routeStepTicks = std::nullopt;
    // «Сквозь», если шаг "through" маршрута из команды сделал его не таким, как у страницы; nullopt — как у страницы
    // (или его задал маршрут страницы — routeThrough). Так изменённые в проекте скорость и «сквозь» страницы после
    // горячей перезагрузки действуют.
    std::optional<bool> through = std::nullopt;
    // Отпечаток маршрута активной страницы (routeFingerprint); nullopt — у страницы нет маршрута или поля нет (ранний
    // снимок версии 3): поля route* после загрузки никому не достаются, маршрут идёт с первого шага.
    std::optional<std::uint32_t> routeHash = std::nullopt;
    // «Сквозь», если шаг "through" маршрута страницы сделал его не таким, как у страницы; nullopt — как у страницы (или
    // его задал маршрут из команды — through).
    std::optional<bool> routeThrough = std::nullopt;
    // Свет из команды «Свет» (M13d); nullopt — нет (свет страницы — по странице).
    std::optional<data::LightSource> light = std::nullopt;
    // Материал плагина (shaders.material, M13e); nullopt — нет (материал страницы — по странице).
    std::optional<data::MaterialSetting> material = std::nullopt;

    friend bool operator==(const SavedEvent&, const SavedEvent&) = default;
};

// Отпечаток маршрута для снимка: по шагам (вид, направление шага и поворота, число ожидания, скорости и «сквозь») и
// повтору ("skip" не входит). Один и тот же на всех платформах и во всех запусках (FNV-1a, 32 бита; std::hash — нет).
// Числа видов шагов и направлений — как в перечислениях data/event.hpp: поменять там порядок — маршруты из старых
// сохранений пойдут с первого шага.
[[nodiscard]] std::uint32_t routeFingerprint(const data::MoveRoute& route);

// Камера карты в снимке (M13c): за кем следует, сдвиг прокрутки и масштаб — те, к которым она шла (прокрутка и
// масштаб после загрузки — сразу на месте). По умолчанию — за героем, без сдвига, масштаб 1.
struct SavedCamera {
    int target = data::kRoutePlayer; // kRoutePlayer, ID события или data::kCameraStay — точка (pointX, pointY)
    float pointX = 0.0f; // лп
    float pointY = 0.0f;
    float scrollX = 0.0f; // лп
    float scrollY = 0.0f;
    float zoom = 1.0f;

    friend bool operator==(const SavedCamera&, const SavedCamera&) = default;
};

// Генераторы случайных чисел карты (M16c, решение 9 плана M16): случайная ходьба жителей, встречи и сколько шагов до
// встречи осталось (-1 — ещё не брошено). После загрузки последовательности продолжаются с того же места.
struct SavedRandom {
    core::RandomState walk;
    core::RandomState encounter;
    int encounterSteps = -1;

    friend bool operator==(const SavedRandom&, const SavedRandom&) = default;
};

// Слои параллакса после команды «Параллакс» (M13c): все kMaxParallaxLayers, скрытый — с пустой картинкой.
using SavedParallax = std::array<data::ParallaxLayer, data::kMaxParallaxLayers>;

// Снимок игры (docs/architecture/12-data.md, 12.5): всё, что нужно, чтобы продолжить с того же
// места. Идущее событие не сохраняется: снимок делается вне событий (кроме параллельных), а
// сохранение командой "save-menu" после загрузки продолжается без остатка события.
struct GameSnapshot {
    GameState state;
    std::string mapId;
    int x = 0;
    int y = 0;
    Direction direction = Direction::Down;
    std::vector<SavedEvent> events; // события текущей карты
    // Звук (M15a): музыка (путь от корня проекта; пусто — тишина) с громкостью, высотой, панорамой, дорожки фона и
    // запомненная музыка.
    AudioSnapshot audio;
    std::string pluginData = "{}"; // JSON: ID плагина → его объект (rccfrg.storage)
    ScreenEffects::Saved screen; // тон и эффекты экрана (версия 4); у старых снимков — нейтральные
    data::WeatherSetting weather; // погода (версия 4, M13b); нет в снимке — без погоды
    SavedCamera camera; // камера (версия 4, M13c); нет в снимке — по умолчанию
    std::optional<SavedParallax> parallax; // слои параллакса (версия 4, M13c); nullopt — как у карты
    std::optional<data::LightSource> heroLight; // фонарь героя — команда «Свет» (версия 4, M13d); nullopt — нет
    PluginShaders::Saved shaders; // включённые фильтры плагинов (версия 4, M13e)
    std::optional<data::MaterialSetting> heroMaterial; // материал героя (версия 4, M13e); nullopt — нет
    // Генераторы карты (версия 4, M16c); nullopt — снимок до M16c: ходьба — с зерном карты, встречи — от шагов героя.
    std::optional<SavedRandom> random;
    // Генератор Math.random плагинов (версия 4, M16c); nullopt — нет в снимке: остаётся тот, что был.
    std::optional<core::RandomState> pluginRandom;
    // Сохранение версии 1 (снаряжение одним видом): снаряжение инвентаря, ID → количество. Разложить
    // по видам — Party::restoreEquipmentKinds (нужна база данных).
    std::map<int, int> legacyEquipment;
};

// Заголовок слота: то, что показывает список сохранений, не распаковывая тело.
struct SaveHeader {
    std::string mapName; // название карты, как его видел игрок
    std::uint64_t playFrames = 0; // игровое время в шагах (60 в секунду)
    std::vector<int> party; // ID персонажей по порядку
    std::vector<int> levels; // их уровни
    std::int64_t savedAt = 0; // время записи, секунды с 1970 года (UTC)
    // Миниатюра слота — PNG (kThumbnailWidth × kThumbnailHeight, версия 4); пусто — нет (старое сохранение).
    std::vector<std::uint8_t> thumbnail;
};

inline constexpr int kThumbnailWidth = 240;
inline constexpr int kThumbnailHeight = 135;

// Версия формата снимка (тело и заголовок). Старше — ошибка «сохранение новее игры». Версия 2 (M5d) —
// снаряжение по видам; версия 1 загружается (вид — по слоту и по ID в базе данных). Версия 3 (M7a) — у
// событий "routeDone", "routeStep", "routeWait", "page"; у страницы с маршрутом — "routeHash", а скорость и «сквозь»
// из шагов маршрута, если они не как у страницы, — "routeStepTicks" и "routeThrough"; "through" — «сквозь» из
// маршрута команды, если оно не как у страницы, у любой активной страницы (SavedEvent). В версиях 1 и 2 их нет —
// маршрут не пройден и идёт сначала. Версия 4 (M13a) — в теле "screen" (тон и эффекты экрана), в заголовке
// "thumbnail" (миниатюра PNG в base64); в старых их нет — тон нейтральный, миниатюры нет. Погода (M13b) — "weather"
// в теле той же версии: { "kind": "storm", "power": 6 }, без погоды поля нет. Камера и параллакс (M13c) — тоже:
// "camera": { "target": 3 | "stay", "x": 480, "y": 240, "scrollX": 0, "scrollY": -96, "zoom": 2 } (камера по
// умолчанию — поля нет), "parallax": [ слой | null, … ] — 4 слоя после команды «Параллакс» (поля слоя —
// data/parallax.hpp, null — скрыт; слои как у карты — поля нет). Время суток и свет (M13d) — тоже: в "state" —
// "clock": { "day": 2, "minute": 1180, "units": 120, "running": true, "speed": 100 } (нет — 9:00 первого дня), в теле —
// "heroLight" (свет героя, поля data/lighting.hpp), у события — "light" (свет из команды). Шейдеры плагинов (M13e) —
// тоже: "shaders": [ { "shader": "daynight-grade.grade", "params": { "strength": 0.8 } } ] — включённые фильтры по
// порядку, "heroMaterial" и у события "material" — материал из shaders.material ({ "shader": …, "params": { … } }).
// Звук (M15a) — тоже: "music" — путь, как прежде, "musicParams": { "volume": 80, "pitch": 120, "pan": 0 } — если не
// 100 %, 100 % и 0; "ambience": [ звук | null, … ] — 4 дорожки фона (data/sound.hpp; все молчат — поля нет),
// "savedMusic": { "file": …, "volume": …, "seconds": 12.5 } — музыка команды «Сохранить музыку». Имена персонажей,
// заданные игроком (M16a), — тоже: в "state" — "names": { "1": "Аня" } (нет имён — поля нет). Генераторы случайных
// чисел (M16c) — тоже: "random": { "walk": "…", "encounter": "…", "encounterSteps": 12, "plugins": "…" } — состояния
// PCG32 по 32 шестнадцатеричные цифры (core::formatRandomState); нет поля — как до M16c.
inline constexpr int kSnapshotVersion = 4;

[[nodiscard]] SaveHeader makeSaveHeader(const GameSnapshot& snapshot, std::string mapName, std::int64_t savedAt);

// Файл сохранения целиком (контейнер data/save_file.hpp). Пустой — ошибка (в логе), в том числе тело
// глубже data::kMaxSaveDepth (глубокое значение хранилища плагина): такого файла не загрузить, и
// SaveStore::write пустой файл не пишет — прежнее сохранение в слоте остаётся.
[[nodiscard]] std::vector<std::uint8_t> encodeSave(const SaveHeader& header, const GameSnapshot& snapshot);

struct LoadedSave {
    SaveHeader header;
    GameSnapshot snapshot;
};
[[nodiscard]] data::LoadResult<LoadedSave> decodeSave(std::span<const std::uint8_t> bytes, std::string_view sourceName);
[[nodiscard]] data::LoadResult<SaveHeader> decodeSaveHeader(std::span<const std::uint8_t> bytes,
                                                            std::string_view sourceName);

// Слоты сохранений в папке: 0 — автосохранение (auto.rccsave), 1…slots — slot01.rccsave…
// Запись атомарная, с резервной копией .bak; если основной файл повреждён, читается копия.
class SaveStore {
public:
    static constexpr int kAutosave = 0;

    SaveStore(std::string directory, int slots);

    [[nodiscard]] const std::string& directory() const noexcept { return m_directory; }
    [[nodiscard]] int slots() const noexcept { return m_slots; }
    [[nodiscard]] std::string path(int slot) const;
    [[nodiscard]] bool exists(int slot) const;

    bool write(int slot, std::span<const std::uint8_t> bytes);
    bool write(int slot, const SaveHeader& header, const GameSnapshot& snapshot);
    [[nodiscard]] data::LoadResult<LoadedSave> read(int slot) const;
    // Заголовок слота; nullopt — пусто или файл не читается (причина в логе).
    [[nodiscard]] std::optional<SaveHeader> header(int slot) const;
    // Самое новое сохранение по времени записи файла (для «Продолжить»).
    [[nodiscard]] std::optional<int> latest() const;

private:
    std::string m_directory; // с '/' на конце
    int m_slots;
};

// Base64 (RFC 4648, с «=» в конце) — миниатюра в заголовке сохранения. decode: nullopt — не base64.
[[nodiscard]] std::string encodeBase64(std::span<const std::uint8_t> bytes);
[[nodiscard]] std::optional<std::vector<std::uint8_t>> decodeBase64(std::string_view text);

// Время игры «Ч:ММ:СС».
[[nodiscard]] std::string formatPlayTime(std::uint64_t frames);

} // namespace rccfrg::gameplay
