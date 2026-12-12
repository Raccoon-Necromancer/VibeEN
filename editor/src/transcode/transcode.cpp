// Перевод файла звука в Ogg Vorbis (M15e): декодер движка или системный, задержка кодера AAC, петля, кодер.

#include <rccfrg/core/file.hpp>
#include <rccfrg/core/log.hpp>
#include <rccfrg/core/message.hpp>
#include <rccfrg/transcode/transcode.hpp>

namespace rccfrg::transcode {

ConvertResult convertToOgg(const std::string& path, const ConvertOptions& options) {
    ConvertResult result;
    const std::optional<std::vector<std::uint8_t>> bytes = core::readFile(path);
    if (!bytes) {
        result.error = core::msg("transcode.readFailed", "{0}: не удалось прочитать файл", path);
        return result;
    }
    const Mp4Info mp4 = readMp4Info(*bytes);
    // WAV, FLAC, MP3, Ogg — декодером движка (как их сыграла бы игра); MP4 он не знает.
    std::optional<audio::DecodedSound> sound = mp4.mp4 ? std::nullopt : audio::decodeSound(*bytes);
    if (sound && sound->info.frames > 0) {
        result.decoder = "miniaudio";
    } else {
        SystemDecodeResult system = decodeWithSystem(path, options.system);
        if (!system.sound) {
            result.error = std::move(system.error);
            result.noDecoder = system.noDecoder;
            return result;
        }
        sound = std::move(system.sound);
        result.decoder = std::move(system.decoder);
    }
    // Задержка кодера AAC: петля в метаданных MP4 — в отсчётах без неё.
    if (mp4.mp4) {
        result.trimmed = trimEncoderDelay(*sound, mp4);
    }
    downmixToStereo(*sound);

    std::optional<audio::LoopPoints> loop = options.loop;
    if (!loop) {
        loop = mp4.mp4 ? mp4.loop : audio::readLoopTags(*bytes);
    }
    if (loop &&
        (loop->length == 0 || loop->start >= sound->info.frames || loop->length > sound->info.frames - loop->start)) {
        RCCFRG_LOG_WARN("transcode", "%s: петля %llu+%llu за концом звука (%llu отсчётов) — не записана", path.c_str(),
                        static_cast<unsigned long long>(loop->start), static_cast<unsigned long long>(loop->length),
                        static_cast<unsigned long long>(sound->info.frames));
        loop.reset();
        result.loopDropped = true;
    }

    EncodeOptions encode;
    encode.quality = options.quality;
    encode.loop = loop;
    encode.progress = options.progress;
    result.ogg = encodeOggVorbis(*sound, encode, result.error);
    if (result.ogg.empty()) {
        return result;
    }
    result.info = sound->info;
    result.loop = loop;
    const std::string loopText = loop ? std::to_string(loop->start) + "+" + std::to_string(loop->length) : "нет";
    RCCFRG_LOG_INFO("transcode",
                    "%s → Ogg Vorbis (качество %d): %s, %d Гц, каналов %d, отсчётов %llu, задержки кодера убрано %llu, "
                    "петля %s, %zu байт",
                    path.c_str(), options.quality, result.decoder.c_str(), sound->info.sampleRate, sound->info.channels,
                    static_cast<unsigned long long>(sound->info.frames),
                    static_cast<unsigned long long>(result.trimmed), loopText.c_str(), result.ogg.size());
    return result;
}

} // namespace rccfrg::transcode
