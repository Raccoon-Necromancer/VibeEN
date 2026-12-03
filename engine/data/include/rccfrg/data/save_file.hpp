#pragma once

#include <rccfrg/data/load_result.hpp>

#include <nlohmann/json_fwd.hpp>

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

// withBody == false — только заголовок (для списка слотов), тело не распаковывается; контрольная
// сумма проверяется всегда.
[[nodiscard]] LoadResult<SaveData> decodeSaveFile(std::span<const std::uint8_t> bytes, std::string_view sourceName,
                                                  bool withBody = true);

// CRC-32 (IEEE 802.3, как в zip и PNG).
[[nodiscard]] std::uint32_t crc32(std::span<const std::uint8_t> bytes) noexcept;

// Настройки игрока (12.6) — settings.json в папке сохранений:
//
//   { "format": "rccfrg.settings", "version": 1,
//     "volume": { "master": 100, "music": 80, "sound": 100 },
//     "alwaysDash": false, "uiScale": "auto" | 1.2, "showDebug": false,
//     "battleSpeed": 1, "autoBattle": false }
//
// Громкость — проценты 0…100; "uiScale" — "auto" (по плотности экрана) или 1.0…1.5.
// "battleSpeed" — скорость боя ×1…×3 (журнал, анимации, цифры), "autoBattle" — партия в бою
// действует сама (решение 3 M4c).
struct Settings {
    int masterVolume = 100;
    int musicVolume = 100;
    int soundVolume = 100;
    bool alwaysDash = false;
    double uiScale = 0.0; // 0 — «авто»
    bool showDebug = false;
    int battleSpeed = 1;
    bool autoBattle = false;

    friend bool operator==(const Settings&, const Settings&) = default;
};

[[nodiscard]] LoadResult<Settings> parseSettings(std::span<const std::uint8_t> bytes, std::string_view sourceName);
[[nodiscard]] std::string serializeSettings(const Settings& settings);

} // namespace rccfrg::data
