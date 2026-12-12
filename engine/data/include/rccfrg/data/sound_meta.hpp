#pragma once

// Метаданные звука (шаг M15b, решение 8 плана M15): файл <имя>.meta.json рядом с файлом звука <имя>.ogg (как у листа
// персонажа — без расширения звука):
//
//   { "format": "rccfrg.sound", "version": 1, "loop": { "start": 215914, "length": 2202856 }, "volume": 80 }
//
// "loop" — петля в отсчётах файла (кадрах PCM на его частоте): музыка и фон играют вступление [0, start) один раз и
// дальше крутят только отрезок [start, start + length); нет поля — петля — весь файл. У мелодии MIDI (M15d) — в тиках
// MIDI; нет поля — петля с метки CC111 до конца дорожек (как в RPG Maker), нет и метки — вся мелодия. "volume" —
// громкость по умолчанию, проценты 0–100: множитель любой громкости этого звука (тихий или громкий файл не нужно
// переписывать). Нет файла метаданных — петля весь файл, громкость 100. Файл звука не переписывается: теги LOOPSTART и
// LOOPLENGTH (Ogg, FLAC) и блок smpl (WAV) редактор читает при импорте и кнопкой «Взять из файла»
// (audio::readLoopTags).

#include <rccfrg/data/json_writer.hpp>
#include <rccfrg/data/load_result.hpp>

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace rccfrg::data {

inline constexpr std::string_view kSoundMetaFormat = "rccfrg.sound";
inline constexpr int kSoundMetaVersion = 1;
// Самое большое число отсчётов в метаданных: 2^31 − 1 — 13,5 часа при 44,1 кГц.
inline constexpr std::int64_t kMaxSoundFrames = 2147483647;

struct SoundLoop {
    std::int64_t start = 0; // первый отсчёт петли
    std::int64_t length = 0; // отсчётов в петле (больше 0)

    [[nodiscard]] std::int64_t end() const noexcept { return start + length; }
    friend bool operator==(const SoundLoop&, const SoundLoop&) = default;
};

struct SoundMeta {
    std::optional<SoundLoop> loop; // нет — петля весь файл
    int volume = 100; // громкость по умолчанию, проценты

    friend bool operator==(const SoundMeta&, const SoundMeta&) = default;
};

[[nodiscard]] LoadResult<SoundMeta> parseSoundMeta(std::span<const std::uint8_t> bytes, std::string_view sourceName);

// Документ метаданных (как его пишет редактор): поля по умолчанию не пишутся.
[[nodiscard]] JsonDocument soundMetaDocument(const SoundMeta& meta);

// Путь метаданных звука: "assets/audio/music/house.ogg" → "assets/audio/music/house.meta.json". Без расширения —
// путь + ".meta.json".
[[nodiscard]] std::string soundMetaPath(std::string_view soundPath);

// Петля внутри файла длиной frames отсчётов (ticks — тиков мелодии MIDI): пусто — в порядке, иначе — что не так (для
// «Проверки» и редактора).
[[nodiscard]] std::string validateSoundLoop(const SoundLoop& loop, std::uint64_t frames, bool ticks = false);

} // namespace rccfrg::data
