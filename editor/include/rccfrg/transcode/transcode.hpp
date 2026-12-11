#pragma once

// Перевод звука в Ogg Vorbis в редакторе (шаг M15e, решения 12 и 13 плана M15). Игра AAC не декодирует, а большой WAV
// целиком лежит в памяти — редактор переводит такие файлы в Ogg Vorbis: AAC (.m4a, .aac) — при импорте, WAV и FLAC —
// кнопкой «Перевести в Ogg» в «Ресурсах». Петля переносится: комментарии LOOPSTART и LOOPLENGTH в файле Ogg (из
// метаданных звука, блока smpl, тегов файла или метаданных MP4 — со сдвигом на задержку кодера AAC).
//
// Кодер — libvorbis (BSD-3-Clause), только у редактора (третий слой зависимостей, как glslang у шейдеров). Декодеры:
// свой движка (miniaudio: WAV, FLAC, MP3, Ogg) и системный для AAC и прочего — Media Foundation на Windows, ffmpeg из
// PATH на Linux (и на Windows, если Media Foundation нет).

#include <rccfrg/audio/decode.hpp>

#include <atomic>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace rccfrg::transcode {

// Качество Ogg Vorbis 0…10, как у oggenc -q: 3 — около 112 кбит/с стерео 44,1 кГц, 5 — около 160, 10 — около 500.
inline constexpr int kMinQuality = 0;
inline constexpr int kMaxQuality = 10;
inline constexpr int kDefaultQuality = 5;

struct EncodeOptions {
    int quality = kDefaultQuality;
    std::optional<audio::LoopPoints> loop; // → комментарии LOOPSTART и LOOPLENGTH (отсчёты)
    std::atomic<float>* progress = nullptr; // доля закодированного 0…1 (читает другой поток); nullptr — не нужно
};

// Закодировать звук (f32, каналы подряд; 1–2 канала) в Ogg Vorbis. Длина при декодировании — та же до отсчёта (позиции
// гранул Ogg). Ошибка — пустой результат и текст в error.
[[nodiscard]] std::vector<std::uint8_t> encodeOggVorbis(const audio::DecodedSound& sound, const EncodeOptions& options,
                                                        std::string& error);

// Свести больше двух каналов в стерео (5.1 — по коэффициентам ITU: центр и тыл с −3 дБ, низкочастотный — без него;
// прочие — чётные влево, нечётные вправо). 1–2 канала — без изменений.
void downmixToStereo(audio::DecodedSound& sound);

// --- AAC в контейнере MP4 (.m4a)

// Что о звуке известно из контейнера MP4: петля из метаданных и «чистая» длина без задержки кодера AAC.
struct Mp4Info {
    bool mp4 = false; // файл — MP4 (блок ftyp)
    // LOOPSTART и LOOPLENGTH (или LOOPEND) в метаданных: iTunes ("----:com.apple.iTunes:LOOPSTART" — так пишут Mp3tag,
    // foobar2000) или QuickTime (ключи mdta — так пишет ffmpeg с -movflags use_metadata_tags). Отсчёты без задержки
    // кодера, как у RPG Maker MV.
    std::optional<audio::LoopPoints> loop;
    // Задержка кодера (priming), дополнение последнего кадра и длина без них — из тега iTunSMPB (iTunes) или списка
    // правок elst (ffmpeg). Единицы — отсчёты частоты timescale.
    std::uint64_t delay = 0;
    std::uint64_t padding = 0;
    std::optional<std::uint64_t> length;
    std::uint64_t mediaLength = 0; // весь поток звука (таблица stts, иначе mdhd): задержка + длина + дополнение
    std::uint32_t timescale = 0; // частота единиц выше (mdhd дорожки звука); 0 — неизвестна
    bool smpb = false; // задержка — из iTunSMPB (иначе — из elst)
};
[[nodiscard]] Mp4Info readMp4Info(std::span<const std::uint8_t> bytes);

// Привести декодированный AAC к длине без задержки кодера: декодер мог её оставить (ffmpeg и Media Foundation убирают
// её по-разному) — тогда первые delay отсчётов убираются; дополнение в конце обрезается до length. Что сделал декодер,
// видно по длине: она ближе к «с задержкой» или к «без неё». Ответ — число убранных в начале отсчётов.
std::uint64_t trimEncoderDelay(audio::DecodedSound& sound, const Mp4Info& info);

// --- системный декодер

struct SystemDecoderOptions {
    std::string ffmpeg = "ffmpeg"; // программа ffmpeg (ищется в PATH); тесты подменяют её несуществующей
    bool mediaFoundation = true; // Windows: сначала Media Foundation
};

struct SystemDecodeResult {
    std::optional<audio::DecodedSound> sound;
    std::string decoder; // "Media Foundation" или "ffmpeg"
    std::string error; // нет звука — почему
    bool noDecoder = false; // ни Media Foundation, ни ffmpeg нет: error — что поставить
};

// Декодировать файл path (путь диска, UTF-8) системным декодером: Media Foundation (Windows), затем ffmpeg. Каналов —
// не больше двух (ffmpeg сводит сам, у Media Foundation — downmixToStereo).
[[nodiscard]] SystemDecodeResult decodeWithSystem(const std::string& path, const SystemDecoderOptions& options = {});

// --- перевод файла

struct ConvertOptions {
    int quality = kDefaultQuality;
    // Петля из метаданных звука проекта (<звук>.meta.json) — важнее тегов файла; nullopt — из тегов файла.
    std::optional<audio::LoopPoints> loop;
    SystemDecoderOptions system;
    std::atomic<float>* progress = nullptr; // доля кодирования 0…1
};

struct ConvertResult {
    std::vector<std::uint8_t> ogg; // пусто — ошибка (error)
    audio::SoundInfo info; // звук Ogg: каналы, частота, длина
    std::optional<audio::LoopPoints> loop; // петля, записанная в Ogg
    std::uint64_t trimmed = 0; // отсчётов задержки кодера AAC убрано в начале
    std::string decoder; // "miniaudio", "Media Foundation" или "ffmpeg"
    std::string error;
    bool noDecoder = false; // системного декодера нет (AAC не перевести): error — что поставить
    bool loopDropped = false; // петля из тегов не поместилась в звук — не записана
};

// Перевести файл path (путь диска, UTF-8) в Ogg Vorbis: WAV, FLAC, MP3 — декодером движка; AAC и то, чего он не знает
// (WAV с кодеком MP3 и т. п.), — системным. У AAC в MP4 — петля и задержка кодера из контейнера.
[[nodiscard]] ConvertResult convertToOgg(const std::string& path, const ConvertOptions& options = {});

} // namespace rccfrg::transcode
