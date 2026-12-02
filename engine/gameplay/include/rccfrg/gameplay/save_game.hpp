#pragma once

#include <rccfrg/data/direction.hpp>
#include <rccfrg/data/load_result.hpp>
#include <rccfrg/gameplay/game_state.hpp>

#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace rccfrg::gameplay {

using data::Direction;

// Положение события карты в снимке.
struct SavedEvent {
    int id = 0;
    int x = 0;
    int y = 0;
    Direction direction = Direction::Down;
    // Маршрут страницы без повтора ("repeat": false) пройден: после загрузки он не начинается заново.
    bool routeDone = false;
    // Шаг маршрута страницы, с которого он продолжится после загрузки (0 — с начала).
    int routeStep = 0;
    // Сколько кадров ещё ждать перед этим шагом: сохранение пришлось на шаг "wait" перед ним.
    int routeWait = 0;
    // Активная страница при сохранении (-1 — ни одной). Маршрут, его скорость и «сквозь» из снимка после загрузки
    // берёт только она: проект могли изменить (горячая перезагрузка плейтеста — тоже снимок и загрузка). nullopt —
    // поля нет (ранний снимок версии 3): маршрут берёт активная страница с маршрутом.
    std::optional<int> page = std::nullopt;
    // Скорость маршрута страницы (кадров на клетку), если шаг "speed" сделал её не такой, как у страницы; nullopt —
    // как у страницы. После загрузки — только если в маршруте по-прежнему есть шаг "speed" с ней.
    std::optional<int> routeStepTicks = std::nullopt;
    // «Сквозь», если шаг "through" маршрута страницы или команды сделал его не таким, как у страницы; nullopt — как у
    // страницы. Так изменённые в проекте скорость и «сквозь» страницы после горячей перезагрузки действуют.
    std::optional<bool> through = std::nullopt;

    friend bool operator==(const SavedEvent&, const SavedEvent&) = default;
};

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
    std::string music; // путь от корня проекта; пусто — тишина
    std::string pluginData = "{}"; // JSON: ID плагина → его объект (rccfrg.storage)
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
};

// Версия формата снимка (тело и заголовок). Старше — ошибка «сохранение новее игры». Версия 2 (M5d) —
// снаряжение по видам; версия 1 загружается (вид — по слоту и по ID в базе данных). Версия 3 (M7a) — у
// событий "routeDone", "routeStep", "routeWait", "page" и, если они не как у страницы, "routeStepTicks" и
// "through" (SavedEvent); в версиях 1 и 2 их нет — маршрут не пройден и идёт сначала.
inline constexpr int kSnapshotVersion = 3;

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

// Время игры «Ч:ММ:СС».
[[nodiscard]] std::string formatPlayTime(std::uint64_t frames);

} // namespace rccfrg::gameplay
