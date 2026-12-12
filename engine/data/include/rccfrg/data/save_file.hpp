#pragma once

#include <rccfrg/core/reflect.hpp>
#include <rccfrg/data/controls.hpp>
#include <rccfrg/data/load_result.hpp>

#include <nlohmann/json_fwd.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace rccfrg::data {

// Файл сохранения (docs/architecture/12-data.md, 12.5). Двоичный контейнер, числа — little-endian:
//
//   "RCCFSAVE"           8 байт — подпись
//   версия контейнера    4 байта (kSaveContainerVersion)
//   длина заголовка      4 байта, затем заголовок — CBOR, не сжат (его читает список слотов)
//   размер тела          4 байта (распакованное), 4 байта (сжатое), затем тело — CBOR + zstd
//   CRC-32               4 байта — по всем байтам выше
//
// Заголовок и тело на входе и выходе — JSON-текст: что в них лежит, решает Логика (снимок игры).
// Повреждённый файл (подпись, контрольная сумма, обрезан, не распаковывается) — понятная ошибка.
inline constexpr std::uint32_t kSaveContainerVersion = 1;

// Тот же контейнер со своей подписью (M16c, решение 14 плана M16): запись ввода .rccrec — подпись "RCCFRECD". what —
// что это за файл, для ошибки «это не …».
struct ContainerKind {
    std::array<char, 8> magic;
    std::string_view what;
};
inline constexpr ContainerKind kSaveContainer{{'R', 'C', 'C', 'F', 'S', 'A', 'V', 'E'}, "файл сохранения"};
inline constexpr ContainerKind kRecordContainer{{'R', 'C', 'C', 'F', 'R', 'E', 'C', 'D'}, "файл записи ввода"};

// Предел вложенности заголовка и тела (уровни массивов и объектов, корень — первый). Глубже файл не
// читается (разбор CBOR рекурсивный) — поэтому глубже и не пишется: иначе сохранение легло бы поверх
// хорошего слота, а загрузить его было бы нельзя.
inline constexpr std::size_t kMaxSaveDepth = 256;

struct SaveData {
    std::string header; // JSON
    std::string body; // JSON; пусто, если тело не читали
};

// Пустой результат — JSON на входе не разбирается, вложен глубже kMaxSaveDepth, тело больше предела
// или сжатие не удалось (в лог): файла, который decodeSaveFile не прочтёт, запись не выдаёт.
[[nodiscard]] std::vector<std::uint8_t> encodeSaveFile(std::string_view headerJson, std::string_view bodyJson);
// То же из документов JSON — без перевода в текст и разбора обратно (снимок для автосохранения раз в секунду:
// на карте с тысячами событий текст тела разбирался дольше, чем сжимался, — M7b).
[[nodiscard]] std::vector<std::uint8_t> encodeSaveDocuments(const nlohmann::json& header, const nlohmann::json& body);
// То же с подписью kind (запись ввода).
[[nodiscard]] std::vector<std::uint8_t>
encodeContainerDocuments(const ContainerKind& kind, const nlohmann::json& header, const nlohmann::json& body);

// withBody == false — только заголовок (для списка слотов), тело не распаковывается; контрольная
// сумма проверяется всегда.
[[nodiscard]] LoadResult<SaveData> decodeSaveFile(std::span<const std::uint8_t> bytes, std::string_view sourceName,
                                                  bool withBody = true);
// То же с подписью kind.
[[nodiscard]] LoadResult<SaveData> decodeContainer(const ContainerKind& kind, std::span<const std::uint8_t> bytes,
                                                   std::string_view sourceName, bool withBody = true);

// CRC-32 (IEEE 802.3, как в zip и PNG).
[[nodiscard]] std::uint32_t crc32(std::span<const std::uint8_t> bytes) noexcept;

// Настройки игрока (12.6) — settings.json в папке сохранений:
//
//   { "format": "rccfrg.settings", "version": 1,
//     "volume": { "master": 100, "music": 80, "sound": 100 },
//     "alwaysDash": false, "uiScale": "auto" | 1.2, "showDebug": false,
//     "battleSpeed": 1, "autoBattle": false, "effectsQuality": "medium" (нет — "auto"),
//     "virtualGamepad": { "size": 1.0, "transparency": 50,
//                         "elements": { "ok": { "x": 0.9, "y": 0.8, "scale": 1.2 }, … } } }
//
// Громкость — проценты 0…100; "uiScale" — "auto" (по плотности экрана) или 1.0…1.5.
// Формат — по описанию типов (шаг M12e, data/reflect_json.hpp): описания структур — ниже, после них.
// "battleSpeed" — скорость боя ×1…×3 (журнал, анимации, цифры), "autoBattle" — партия в бою
// действует сама (решение 3 M4c). "virtualGamepad" — экранный геймпад (решение 6 M8): размер всего
// геймпада ×0,8…×1,4, прозрачность 10…90 %; у элемента (dpad, ok, cancel, dash, menu) — середина в
// долях экрана (0…1) и размер ×0,6…×1,6. Элемента нет в "elements" или у него нет "x" и "y" — он на
// месте по умолчанию.

// Элементы экранного геймпада по порядку input::PadElement: крестовина, «действие», «отмена», «бег», «≡».
inline constexpr std::size_t kPadElementCount = 5;
inline constexpr std::array<std::string_view, kPadElementCount> kPadElementKeys = {"dpad", "ok", "cancel", "dash",
                                                                                   "menu"};

struct PadPlacement {
    double x = -1.0; // середина — доля ширины экрана; меньше нуля — место по умолчанию
    double y = -1.0; // доля высоты экрана
    double scale = 1.0;

    [[nodiscard]] bool placed() const noexcept { return x >= 0.0 && y >= 0.0; }
    friend bool operator==(const PadPlacement&, const PadPlacement&) = default;
};

RCCFRG_REFLECT(PadPlacement, RCCFRG_FIELD(x, core::range(0.0, 1.0), core::step(0.0001), core::absent(-1.0)),
               RCCFRG_FIELD(y, core::range(0.0, 1.0), core::step(0.0001), core::absent(-1.0)),
               RCCFRG_FIELD(scale, core::range(0.6, 1.6), core::step(0.01)))

// Элемент на своём месте или в точке: «x» и «y» вместе.
[[nodiscard]] std::string rccfrgValidate(const PadPlacement& placement);

struct VirtualGamepadSettings {
    double size = 1.0;
    int transparency = 50; // проценты
    std::array<PadPlacement, kPadElementCount> elements{};

    friend bool operator==(const VirtualGamepadSettings&, const VirtualGamepadSettings&) = default;
};

RCCFRG_REFLECT(VirtualGamepadSettings, RCCFRG_FIELD(size, core::range(0.8, 1.4), core::step(0.01)),
               RCCFRG_FIELD(transparency, core::range(10, 90)),
               RCCFRG_FIELD(elements, core::keys(kPadElementKeys), core::omitDefault()))

// Качество эффектов (M13a, решение 17 плана M13): «авто» — высокое на компьютере, среднее на телефоне. От него
// зависят число частиц (100, 60, 30 %) и размытие (полное, в четверть разрешения, без размытия).
enum class EffectsQuality : std::uint8_t { Auto, High, Medium, Low };
RCCFRG_ENUM(EffectsQuality, {EffectsQuality::Auto, "auto"}, {EffectsQuality::High, "high"},
            {EffectsQuality::Medium, "medium"}, {EffectsQuality::Low, "low"})
// «Авто» → высокое или (phone) среднее.
[[nodiscard]] EffectsQuality resolveEffectsQuality(EffectsQuality quality, bool phone) noexcept;
// Доля частиц качества (resolveEffectsQuality уже сделан): 1, 0.6, 0.3.
[[nodiscard]] double particleDensity(EffectsQuality quality) noexcept;

// Подсказки кнопок (M16e, настройка игрока): «авто» — значки устройства, которым играют (клавиатура, семейство
// геймпада, экранный геймпад); клавиатура, Xbox, PlayStation, Nintendo — всегда эти; «скрыть» — без строки подсказок
// (значки в тексте сообщений остаются — как «авто»).
enum class ButtonHints : std::uint8_t { Auto, Keyboard, Xbox, PlayStation, Nintendo, Hidden };
RCCFRG_ENUM(ButtonHints, {ButtonHints::Auto, "auto"}, {ButtonHints::Keyboard, "keyboard"}, {ButtonHints::Xbox, "xbox"},
            {ButtonHints::PlayStation, "playstation"}, {ButtonHints::Nintendo, "nintendo"},
            {ButtonHints::Hidden, "hidden"})

struct Settings {
    int masterVolume = 100;
    int musicVolume = 100;
    int soundVolume = 100;
    int ambienceVolume = 100; // фон (M15a)
    int jingleVolume = 100; // джинглы (M15a)
    bool alwaysDash = false;
    double uiScale = 0.0; // 0 — «авто»
    bool showDebug = false;
    int battleSpeed = 1;
    bool autoBattle = false;
    EffectsQuality effectsQuality = EffectsQuality::Auto;
    VirtualGamepadSettings virtualGamepad;
    // Раскладка игрока поверх раскладки проекта (M16d, экран «Управление»): только изменённые действия.
    std::vector<ActionBinding> controls;
    // Подсказки кнопок и вибрация (M16e): вибрация — геймпада или телефона (команда «Вибрация», удар в бою, плагины).
    ButtonHints buttonHints = ButtonHints::Auto;
    bool vibration = true;

    friend bool operator==(const Settings&, const Settings&) = default;
};

// hint — строка списка API плагинов (rccfrg.settings).
RCCFRG_REFLECT(
    Settings,
    RCCFRG_FIELD(masterVolume, core::key("volume.master"), core::range(0, 100), core::hint("общая громкость, %")),
    RCCFRG_FIELD(musicVolume, core::key("volume.music"), core::range(0, 100), core::hint("громкость музыки, %")),
    RCCFRG_FIELD(soundVolume, core::key("volume.sound"), core::range(0, 100), core::hint("громкость звуков, %")),
    RCCFRG_FIELD(ambienceVolume, core::key("volume.ambience"), core::range(0, 100), core::hint("громкость фона, %")),
    RCCFRG_FIELD(jingleVolume, core::key("volume.jingle"), core::range(0, 100), core::hint("громкость джинглов, %")),
    RCCFRG_FIELD(alwaysDash, core::hint("всегда бежать")),
    RCCFRG_FIELD(uiScale, core::range(1.0, 1.5), core::step(0.01), core::special(0.0, "auto"),
                 core::hint("масштаб интерфейса; 0 — «авто»")),
    RCCFRG_FIELD(showDebug, core::hint("панель отладки")),
    RCCFRG_FIELD(battleSpeed, core::range(1, 3), core::hint("скорость боя ×1…×3")),
    RCCFRG_FIELD(autoBattle, core::hint("автобой")),
    RCCFRG_FIELD(effectsQuality, core::hint("качество эффектов: auto, high, medium, low"), core::omitDefault()),
    RCCFRG_FIELD(virtualGamepad, core::hint("экранный геймпад: размер, прозрачность, места кнопок")),
    RCCFRG_FIELD(controls, core::omitDefault(),
                 core::hint("раскладка игрока: действие, клавиши, кнопка геймпада (изменённые)")),
    RCCFRG_FIELD(buttonHints, core::omitDefault(),
                 core::hint("подсказки кнопок: auto, keyboard, xbox, playstation, nintendo, hidden")),
    RCCFRG_FIELD(vibration, core::omitDefault(), core::hint("вибрация геймпада и телефона")))

[[nodiscard]] LoadResult<Settings> parseSettings(std::span<const std::uint8_t> bytes, std::string_view sourceName);
[[nodiscard]] std::string serializeSettings(const Settings& settings);

// Описания типов модуля — в реестр (core::types()) при запуске.
void registerTypes();

} // namespace rccfrg::data
