#pragma once

#include <cstdint>
#include <optional>
#include <span>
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

// Отсчёты звука (f32, каналы подряд) так, как их читает голос музыки или фона с петлёй tuning (M15b): с отсчёта
// startFrame, frames отсчётов, порциями по chunk (как поток звука), между порциями главный поток готовит запасной
// декодер, если serviceSpare. Для тестов стыка: на нём не должно быть ни щели, ни лишнего отсчёта.
[[nodiscard]] std::vector<float> readLooped(std::span<const std::uint8_t> bytes, const SoundTuning& tuning,
                                            std::uint64_t startFrame, std::uint64_t frames, std::uint64_t chunk,
                                            bool serviceSpare = true);

} // namespace rccfrg::audio
