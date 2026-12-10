#pragma once

#include <cstdint>
#include <optional>
#include <span>

namespace rccfrg::audio {

struct SoundInfo {
    int channels = 0;
    int sampleRate = 0;
    std::uint64_t frames = 0;

    [[nodiscard]] double seconds() const noexcept {
        return sampleRate > 0 ? static_cast<double>(frames) / static_cast<double>(sampleRate) : 0.0;
    }
};

// Разобрать файл звука (Ogg Vorbis, WAV, MP3 или FLAC) без устройства вывода: каналы, частота, длина.
// nullopt — формат не распознан. Нужен проверкам ресурсов и тестам.
[[nodiscard]] std::optional<SoundInfo> probeSound(std::span<const std::uint8_t> bytes);

} // namespace rccfrg::audio
