#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace rccfrg::audio {

struct SoundInfo {
    int channels = 0;
    int sampleRate = 0;
    std::uint64_t frames = 0;

    [[nodiscard]] double seconds() const noexcept {
        return sampleRate > 0 ? static_cast<double>(frames) / static_cast<double>(sampleRate) : 0.0;
    }
};

// Петля и громкость звука из его метаданных (M15b, data/sound_meta.hpp): петля — отсчёты файла; loopLength 0 — петля
// весь файл. volume — множитель любой громкости этого звука.
struct SoundTuning {
    std::uint64_t loopStart = 0;
    std::uint64_t loopLength = 0;
    float volume = 1.0f;

    friend bool operator==(const SoundTuning&, const SoundTuning&) = default;
};

// Разобрать файл звука (Ogg Vorbis, WAV, MP3 или FLAC) без устройства вывода: каналы, частота, длина.
// nullopt — формат не распознан. Нужен проверкам ресурсов и тестам.
[[nodiscard]] std::optional<SoundInfo> probeSound(std::span<const std::uint8_t> bytes);

// Петля, записанная в самом файле (M15b, решение 8 плана M15): теги LOOPSTART и LOOPLENGTH (или LOOPEND) в
// комментариях Vorbis — у Ogg Vorbis и FLAC, как у RPG Maker; первая петля блока smpl — у WAV (её конец в блоке
// включительный). Числа — отсчёты файла. nullopt — тегов нет, они не числа или петля пустая. Файл не декодируется:
// разбираются только заголовки.
struct LoopPoints {
    std::uint64_t start = 0;
    std::uint64_t length = 0;

    friend bool operator==(const LoopPoints&, const LoopPoints&) = default;
};
[[nodiscard]] std::optional<LoopPoints> readLoopTags(std::span<const std::uint8_t> bytes);

// Волна звука для редактора (M15b, «Ресурсы»): файл декодируется целиком, каналы сводятся, на каждый из columns
// столбцов — наименьшее и наибольшее значение (−1…1). nullopt — формат не распознан.
struct Waveform {
    SoundInfo info;
    std::vector<float> low;
    std::vector<float> high;
};
[[nodiscard]] std::optional<Waveform> readWaveform(std::span<const std::uint8_t> bytes, int columns);

// Звук целиком (M15e): отсчёты f32, каналы подряд, с частотой и каналами файла — вход кодера Ogg Vorbis редактора
// (перевод большого WAV в Ogg). nullopt — формат не распознан.
struct DecodedSound {
    SoundInfo info;
    std::vector<float> samples;
};
[[nodiscard]] std::optional<DecodedSound> decodeSound(std::span<const std::uint8_t> bytes);

// Вид файла WAV по блоку fmt (M15e, решение 13 плана M15). Движок (декодер WAV miniaudio) играет PCM 8, 16, 24 и
// 32 бита, float 32 и 64 бита, A-law, µ-law, MS ADPCM и IMA ADPCM — и в WAVE_FORMAT_EXTENSIBLE. Другие кодеки внутри
// WAV (MP3, GSM, AAC…) не звучат: «Проверка» — ошибка с предложением перевести файл в Ogg.
enum class WavCodec : std::uint8_t { Pcm, Float, ALaw, MuLaw, MsAdpcm, ImaAdpcm, Other };

struct WavFormat {
    std::uint16_t tag = 0; // кодек блока fmt; у WAVE_FORMAT_EXTENSIBLE — из подформата
    WavCodec codec = WavCodec::Other;
    int bits = 0; // бит на отсчёт (у ADPCM — 4)
    int channels = 0;
    int sampleRate = 0;
    bool extensible = false; // WAVE_FORMAT_EXTENSIBLE (0xFFFE)
    std::uint64_t dataBytes = 0; // размер блока data; 0 — блока нет в прочитанных байтах

    // Декодирует ли этот WAV движок.
    [[nodiscard]] bool playable() const noexcept;
};

// Блок fmt файла WAV (RIFF…WAVE) по началу файла head (блок fmt обычно в первых сотнях байт). nullopt — не WAV или
// блока fmt нет в прочитанных байтах.
[[nodiscard]] std::optional<WavFormat> readWavFormat(std::span<const std::uint8_t> head);

// Название кодека WAV для сообщений: "PCM", "IEEE float", "A-law", "µ-law", "MS ADPCM", "IMA ADPCM", известные
// чужие ("MPEG Layer 3", "GSM 6.10", "AAC"…) и "0x0055" для неизвестных.
[[nodiscard]] std::string wavCodecName(const WavFormat& format);

// Отсчёты звука (f32, каналы подряд) так, как их читает голос музыки или фона с петлёй tuning (M15b): с отсчёта
// startFrame, frames отсчётов, порциями по chunk (как поток звука), между порциями главный поток готовит запасной
// декодер, если serviceSpare. Для тестов стыка: на нём не должно быть ни щели, ни лишнего отсчёта.
[[nodiscard]] std::vector<float> readLooped(std::span<const std::uint8_t> bytes, const SoundTuning& tuning,
                                            std::uint64_t startFrame, std::uint64_t frames, std::uint64_t chunk,
                                            bool serviceSpare = true);

} // namespace rccfrg::audio
