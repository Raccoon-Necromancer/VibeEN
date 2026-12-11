// Кодер Ogg Vorbis (M15e): libvorbis в режиме переменного битрейта по качеству, страницы Ogg — libogg. Комментарии —
// LOOPSTART и LOOPLENGTH, если у звука есть петля (их читает audio::readLoopTags, как у файлов автора игры).

#include <rccfrg/core/message.hpp>
#include <rccfrg/transcode/transcode.hpp>

#include <vorbis/vorbisenc.h>

#include <algorithm>
#include <cmath>
#include <string>

namespace rccfrg::transcode {

namespace {

// Порция кодирования, отсчётов: прогресс обновляется после каждой.
constexpr long kChunk = 4096;
// Номер потока Ogg — постоянный: один и тот же звук даёт одни и те же байты.
constexpr int kSerial = 0x52434346; // "RCCF"

void append(std::vector<std::uint8_t>& out, const ogg_page& page) {
    out.insert(out.end(), page.header, page.header + page.header_len);
    out.insert(out.end(), page.body, page.body + page.body_len);
}

// Все состояния libvorbis и libogg — с освобождением в любом случае.
struct Encoder {
    vorbis_info info{};
    vorbis_comment comment{};
    vorbis_dsp_state dsp{};
    vorbis_block block{};
    ogg_stream_state stream{};
    bool dspReady = false;
    bool streamReady = false;

    Encoder() {
        vorbis_info_init(&info);
        vorbis_comment_init(&comment);
    }
    Encoder(const Encoder&) = delete;
    Encoder& operator=(const Encoder&) = delete;
    ~Encoder() {
        if (streamReady) {
            ogg_stream_clear(&stream);
        }
        if (dspReady) {
            vorbis_block_clear(&block);
            vorbis_dsp_clear(&dsp);
        }
        vorbis_comment_clear(&comment);
        vorbis_info_clear(&info);
    }

    // Готовые блоки — в пакеты, пакеты — в страницы.
    void drain(std::vector<std::uint8_t>& out) {
        ogg_packet packet;
        ogg_page page;
        while (vorbis_analysis_blockout(&dsp, &block) == 1) {
            vorbis_analysis(&block, nullptr);
            vorbis_bitrate_addblock(&block);
            while (vorbis_bitrate_flushpacket(&dsp, &packet) != 0) {
                ogg_stream_packetin(&stream, &packet);
                while (ogg_stream_pageout(&stream, &page) != 0) {
                    append(out, page);
                }
            }
        }
    }
};

} // namespace

std::vector<std::uint8_t> encodeOggVorbis(const audio::DecodedSound& sound, const EncodeOptions& options,
                                          std::string& error) {
    const int channels = sound.info.channels;
    const int rate = sound.info.sampleRate;
    if (channels < 1 || channels > 2 || rate <= 0) {
        error = core::msg("transcode.badFormat", "кодер Ogg Vorbis принимает 1–2 канала (каналов {0}, частота {1} Гц)",
                          channels, rate);
        return {};
    }
    const auto frames = static_cast<std::uint64_t>(sound.samples.size() / static_cast<std::size_t>(channels));
    if (frames == 0) {
        error = core::msg("transcode.empty", "в звуке нет ни одного отсчёта");
        return {};
    }
    Encoder encoder;
    // Качество −0,1…1,0 (oggenc -q n — n/10). Не каждое качество есть у каждой частоты: тогда ближайшее, что есть.
    const int wanted = std::clamp(options.quality, kMinQuality, kMaxQuality);
    bool ready = false;
    for (int step = 0; step <= 2 * kMaxQuality && !ready; ++step) {
        const int quality = step % 2 == 0 ? wanted + step / 2 : wanted - (step + 1) / 2;
        if (quality < -1 || quality > kMaxQuality) {
            continue;
        }
        vorbis_info_clear(&encoder.info);
        vorbis_info_init(&encoder.info);
        ready = vorbis_encode_init_vbr(&encoder.info, channels, rate, static_cast<float>(quality) / 10.0f) == 0;
    }
    if (!ready) {
        error =
            core::msg("transcode.badRate", "кодер Ogg Vorbis не умеет частоту {0} Гц ({1} каналов)", rate, channels);
        return {};
    }
    if (options.loop && options.loop->length > 0) {
        vorbis_comment_add_tag(&encoder.comment, "LOOPSTART", std::to_string(options.loop->start).c_str());
        vorbis_comment_add_tag(&encoder.comment, "LOOPLENGTH", std::to_string(options.loop->length).c_str());
    }
    vorbis_analysis_init(&encoder.dsp, &encoder.info);
    vorbis_block_init(&encoder.dsp, &encoder.block);
    encoder.dspReady = true;
    ogg_stream_init(&encoder.stream, kSerial);
    encoder.streamReady = true;

    std::vector<std::uint8_t> out;
    // Размер — на глаз (около 128 кбит/с на канал с запасом): меньше перевыделений.
    out.reserve(static_cast<std::size_t>(frames / static_cast<std::uint64_t>(rate) + 1) * 24000 *
                static_cast<std::size_t>(channels));
    ogg_packet header;
    ogg_packet comments;
    ogg_packet codebooks;
    vorbis_analysis_headerout(&encoder.dsp, &encoder.comment, &header, &comments, &codebooks);
    ogg_stream_packetin(&encoder.stream, &header);
    ogg_stream_packetin(&encoder.stream, &comments);
    ogg_stream_packetin(&encoder.stream, &codebooks);
    // Заголовки — на своих страницах: звук начинается с новой (так требует спецификация Vorbis).
    ogg_page page;
    while (ogg_stream_flush(&encoder.stream, &page) != 0) {
        append(out, page);
    }

    std::uint64_t done = 0;
    while (done < frames) {
        const auto count = static_cast<long>(std::min<std::uint64_t>(kChunk, frames - done));
        float** buffer = vorbis_analysis_buffer(&encoder.dsp, static_cast<int>(count));
        const float* source = sound.samples.data() + done * static_cast<std::uint64_t>(channels);
        for (long i = 0; i < count; ++i) {
            for (int c = 0; c < channels; ++c) {
                // Вне −1…1 кодер не ломается, но NaN и бесконечность портят блок — заменяются тишиной.
                const float value = source[i * channels + c];
                buffer[c][i] = std::isfinite(value) ? value : 0.0f;
            }
        }
        vorbis_analysis_wrote(&encoder.dsp, static_cast<int>(count));
        encoder.drain(out);
        done += static_cast<std::uint64_t>(count);
        if (options.progress != nullptr) {
            options.progress->store(static_cast<float>(static_cast<double>(done) / static_cast<double>(frames)),
                                    std::memory_order_relaxed);
        }
    }
    vorbis_analysis_wrote(&encoder.dsp, 0); // конец звука: последний пакет с концом потока
    encoder.drain(out);
    while (ogg_stream_flush(&encoder.stream, &page) != 0) {
        append(out, page);
    }
    return out;
}

void downmixToStereo(audio::DecodedSound& sound) {
    const int channels = sound.info.channels;
    if (channels <= 2) {
        return;
    }
    const auto in = static_cast<std::size_t>(channels);
    const std::size_t frames = sound.samples.size() / in;
    std::vector<float> stereo(frames * 2);
    // Порядок каналов WAV и AAC после декодера: FL, FR, FC, LFE, BL, BR (5.1); у прочих — чётные влево.
    const float k = 1.0f / std::sqrt(2.0f);
    for (std::size_t i = 0; i < frames; ++i) {
        const float* frame = sound.samples.data() + i * in;
        float left = 0.0f;
        float right = 0.0f;
        if (channels == 6) {
            left = frame[0] + k * frame[2] + k * frame[4];
            right = frame[1] + k * frame[2] + k * frame[5];
            left /= 1.0f + 2.0f * k;
            right /= 1.0f + 2.0f * k;
        } else {
            for (int c = 0; c < channels; ++c) {
                (c % 2 == 0 ? left : right) += frame[c];
            }
            left /= static_cast<float>((channels + 1) / 2);
            right /= static_cast<float>(channels / 2);
        }
        stereo[i * 2] = left;
        stereo[i * 2 + 1] = right;
    }
    sound.samples = std::move(stereo);
    sound.info.channels = 2;
}

} // namespace rccfrg::transcode
