// Перевод звука в Ogg Vorbis (M15e): кодер, сведение каналов, контейнер MP4 (петля и задержка кодера AAC), перевод
// файлов WAV и AAC. AAC — только если в системе есть ffmpeg (в CI Linux он ставится).

#include <rccfrg/audio/decode.hpp>
#include <rccfrg/core/file.hpp>
#include <rccfrg/transcode/transcode.hpp>

#include <doctest/doctest.h>
#include <SDL3/SDL.h>

#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using namespace rccfrg;
using namespace rccfrg::transcode;

namespace {

constexpr double kPi = 3.141592653589793;

// Тон: amplitude·sin(2π·frequency·t), у правого канала — вдвое тише.
audio::DecodedSound tone(int channels, int rate, std::uint64_t frames, double frequency = 440.0,
                         double amplitude = 0.5) {
    audio::DecodedSound sound;
    sound.info = {channels, rate, frames};
    sound.samples.resize(static_cast<std::size_t>(frames) * static_cast<std::size_t>(channels));
    for (std::uint64_t i = 0; i < frames; ++i) {
        const double value = amplitude * std::sin(2.0 * kPi * frequency * static_cast<double>(i) / rate);
        for (int c = 0; c < channels; ++c) {
            sound.samples[static_cast<std::size_t>(i) * static_cast<std::size_t>(channels) +
                          static_cast<std::size_t>(c)] = static_cast<float>(c == 0 ? value : value / 2.0);
        }
    }
    return sound;
}

// Отношение сигнал/шум, дБ: decoded против original по каналу channel, отсчёты [from, to).
double snr(const audio::DecodedSound& original, const audio::DecodedSound& decoded, int channel, std::uint64_t from,
           std::uint64_t to) {
    double signal = 0.0;
    double noise = 0.0;
    const auto at = [&](const audio::DecodedSound& sound, std::uint64_t i) {
        return static_cast<double>(
            sound.samples[static_cast<std::size_t>(i) * static_cast<std::size_t>(sound.info.channels) +
                          static_cast<std::size_t>(channel)]);
    };
    for (std::uint64_t i = from; i < to; ++i) {
        const double a = at(original, i);
        const double d = at(decoded, i) - a;
        signal += a * a;
        noise += d * d;
    }
    return 10.0 * std::log10(signal / std::max(noise, 1e-20));
}

std::vector<std::uint8_t> be32(std::uint32_t value) {
    return {static_cast<std::uint8_t>(value >> 24), static_cast<std::uint8_t>(value >> 16),
            static_cast<std::uint8_t>(value >> 8), static_cast<std::uint8_t>(value)};
}

// Блок MP4: размер, тип, содержимое.
std::vector<std::uint8_t> box(const char* type, const std::vector<std::uint8_t>& body) {
    std::vector<std::uint8_t> out = be32(static_cast<std::uint32_t>(body.size() + 8));
    out.insert(out.end(), type, type + 4);
    out.insert(out.end(), body.begin(), body.end());
    return out;
}

std::vector<std::uint8_t> join(std::initializer_list<std::vector<std::uint8_t>> parts) {
    std::vector<std::uint8_t> out;
    for (const std::vector<std::uint8_t>& part : parts) {
        out.insert(out.end(), part.begin(), part.end());
    }
    return out;
}

std::vector<std::uint8_t> text(std::string_view value) {
    return {value.begin(), value.end()};
}

// Блок data с текстом UTF-8 (тип 1).
std::vector<std::uint8_t> dataBox(std::string_view value) {
    return box("data", join({be32(1), be32(0), text(value)}));
}

// Тег iTunes "----": mean, name, data.
std::vector<std::uint8_t> freeform(std::string_view name, std::string_view value) {
    return box("----", join({box("mean", join({be32(0), text("com.apple.iTunes")})),
                             box("name", join({be32(0), text(name)})), dataBox(value)}));
}

// Дорожка звука: hdlr "soun", mdhd (timescale, duration), правка elst (начало, длительность в единицах фильма), таблица
// stts — кадров frames по 1024 отсчёта, последний — короче, как у ffmpeg (0 — таблицы нет).
std::vector<std::uint8_t> soundTrack(std::uint32_t timescale, std::uint32_t duration, std::int32_t editStart,
                                     std::uint32_t editLength, std::uint32_t frames = 0) {
    const std::vector<std::uint8_t> mdhd =
        box("mdhd", join({be32(0), be32(0), be32(0), be32(timescale), be32(duration), be32(0)}));
    const std::vector<std::uint8_t> hdlr =
        box("hdlr", join({be32(0), be32(0), text("soun"), be32(0), be32(0), be32(0)}));
    const std::vector<std::uint8_t> elst = box(
        "elst", join({be32(0), be32(1), be32(editLength), be32(static_cast<std::uint32_t>(editStart)), be32(0x10000)}));
    const std::vector<std::uint8_t> minf =
        frames > 0
            ? box("minf",
                  box("stbl", box("stts", join({be32(0), be32(2), be32(frames - 1), be32(1024), be32(1), be32(512)}))))
            : std::vector<std::uint8_t>{};
    return box("trak", join({box("edts", elst), box("mdia", join({mdhd, hdlr, minf}))}));
}

std::vector<std::uint8_t> ftyp() {
    return box("ftyp", join({text("M4A "), be32(0), text("M4A isom")}));
}

bool haveFfmpeg() {
    const char* args[] = {"ffmpeg", "-hide_banner", "-version", nullptr};
    SDL_PropertiesID props = SDL_CreateProperties();
    SDL_SetPointerProperty(props, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, static_cast<void*>(args));
    SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDOUT_NUMBER, SDL_PROCESS_STDIO_NULL);
    SDL_Process* process = SDL_CreateProcessWithProperties(props);
    SDL_DestroyProperties(props);
    if (process == nullptr) {
        return false;
    }
    int code = -1;
    SDL_WaitProcess(process, true, &code);
    SDL_DestroyProcess(process);
    return code == 0;
}

int run(const std::vector<std::string>& args) {
    std::vector<const char*> argv;
    argv.reserve(args.size() + 1);
    for (const std::string& arg : args) {
        argv.push_back(arg.c_str());
    }
    argv.push_back(nullptr);
    SDL_PropertiesID props = SDL_CreateProperties();
    SDL_SetPointerProperty(props, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, static_cast<void*>(argv.data()));
    SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDOUT_NUMBER, SDL_PROCESS_STDIO_NULL);
    SDL_Process* process = SDL_CreateProcessWithProperties(props);
    SDL_DestroyProperties(props);
    if (process == nullptr) {
        return -1;
    }
    int code = -1;
    SDL_WaitProcess(process, true, &code);
    SDL_DestroyProcess(process);
    return code;
}

} // namespace

TEST_CASE("Ogg Vorbis: длина до отсчёта, звук близок к исходному, петля в комментариях (M15e)") {
    for (const int channels : {1, 2}) {
        for (const int rate : {22050, 44100, 48000}) {
            CAPTURE(channels);
            CAPTURE(rate);
            // Длина — не кратна ни порции кодера, ни блоку Vorbis.
            const audio::DecodedSound original = tone(channels, rate, static_cast<std::uint64_t>(rate) + 777);
            std::atomic<float> progress{0.0f};
            EncodeOptions options;
            options.loop = audio::LoopPoints{1000, 12345};
            options.progress = &progress;
            std::string error;
            const std::vector<std::uint8_t> ogg = encodeOggVorbis(original, options, error);
            REQUIRE_MESSAGE(!ogg.empty(), error);
            CHECK(progress.load() == doctest::Approx(1.0f));
            CHECK(ogg[0] == 'O');
            const std::optional<audio::DecodedSound> decoded = audio::decodeSound(ogg);
            REQUIRE(decoded.has_value());
            CHECK(decoded->info.channels == channels);
            CHECK(decoded->info.sampleRate == rate);
            CHECK(decoded->info.frames == original.info.frames);
            CHECK(audio::probeSound(ogg)->frames == original.info.frames);
            // Без сдвига: тон совпадает по фазе (сдвиг на отсчёт дал бы около 30 дБ).
            for (int c = 0; c < channels; ++c) {
                CHECK(snr(original, *decoded, c, 2000, original.info.frames - 2000) > 35.0);
            }
            CHECK(audio::readLoopTags(ogg) == audio::LoopPoints{1000, 12345});
        }
    }
    // Без петли — без тегов петли; тот же звук — те же байты.
    const audio::DecodedSound sound = tone(1, 22050, 5000);
    std::string error;
    const std::vector<std::uint8_t> first = encodeOggVorbis(sound, {}, error);
    CHECK_FALSE(audio::readLoopTags(first));
    CHECK(encodeOggVorbis(sound, {}, error) == first);
    // Качество меняет размер.
    const audio::DecodedSound noise = [] {
        audio::DecodedSound out = tone(2, 44100, 44100, 3000.0, 0.3);
        std::uint32_t seed = 1;
        for (float& value : out.samples) {
            seed = seed * 1664525u + 1013904223u;
            value += static_cast<float>(seed >> 8) / 16777216.0f * 0.2f - 0.1f;
        }
        return out;
    }();
    EncodeOptions low;
    low.quality = 1;
    EncodeOptions high;
    high.quality = 9;
    CHECK(encodeOggVorbis(noise, low, error).size() * 2 < encodeOggVorbis(noise, high, error).size());
    // Каналов больше двух, пустой звук — ошибка.
    CHECK(encodeOggVorbis(tone(6, 44100, 100), {}, error).empty());
    CHECK(error.find("1–2 канала") != std::string::npos);
    CHECK(encodeOggVorbis(tone(1, 44100, 0), {}, error).empty());
    // Частота 8000 Гц: качества 9 у неё нет — берётся ближайшее, что есть.
    EncodeOptions top;
    top.quality = 10;
    CHECK_FALSE(encodeOggVorbis(tone(1, 8000, 8000), top, error).empty());
}

TEST_CASE("5.1 сводится в стерео, стерео и моно — как есть (M15e)") {
    audio::DecodedSound surround;
    surround.info = {6, 48000, 2};
    surround.samples = {1, 0, 0, 0.9f, 0, 0, /**/ 0, 0, 1, 0, 0, 1};
    downmixToStereo(surround);
    REQUIRE(surround.info.channels == 2);
    REQUIRE(surround.samples.size() == 4);
    const float norm = 1.0f + std::sqrt(2.0f);
    CHECK(surround.samples[0] == doctest::Approx(1.0f / norm)); // левый фронт — только влево
    CHECK(surround.samples[1] == doctest::Approx(0.0f)); // низкочастотный канал не слышен
    CHECK(surround.samples[2] == doctest::Approx(std::sqrt(0.5f) / norm)); // центр — в оба
    CHECK(surround.samples[3] == doctest::Approx(2.0f * std::sqrt(0.5f) / norm)); // центр и правый тыл
    audio::DecodedSound stereo = tone(2, 44100, 10);
    const std::vector<float> before = stereo.samples;
    downmixToStereo(stereo);
    CHECK(stereo.samples == before);
    // Четыре канала: чётные влево, нечётные вправо, среднее.
    audio::DecodedSound quad;
    quad.info = {4, 44100, 1};
    quad.samples = {0.2f, 0.4f, 0.6f, 0.8f};
    downmixToStereo(quad);
    CHECK(quad.samples[0] == doctest::Approx(0.4f));
    CHECK(quad.samples[1] == doctest::Approx(0.6f));
}

TEST_CASE("MP4: петля iTunes и QuickTime, задержка кодера из iTunSMPB и elst (M15e)") {
    // iTunes: moov/udta/meta (полный блок) / ilst / "----"; задержка 2112, дополнение 448, длина 100000.
    const std::vector<std::uint8_t> itunes = join(
        {ftyp(),
         box("moov",
             join({box("mvhd", join({be32(0), be32(0), be32(0), be32(600), be32(0)})),
                   soundTrack(44100, 102560, 2112, 100000 * 600 / 44100),
                   box("udta", box("meta", join({be32(0), box("hdlr", join({be32(0), be32(0), text("mdir"), be32(0)})),
                                                 box("ilst", join({freeform("LOOPSTART", "5000"),
                                                                   freeform("LOOPLENGTH", "60000"),
                                                                   freeform("iTunSMPB", " 00000000 00000840 000001C0 "
                                                                                        "00000000000186A0 00000000 "
                                                                                        "00000000")}))})))}))});
    Mp4Info info = readMp4Info(itunes);
    CHECK(info.mp4);
    REQUIRE(info.loop.has_value());
    CHECK(*info.loop == audio::LoopPoints{5000, 60000});
    CHECK(info.smpb);
    CHECK(info.delay == 2112);
    CHECK(info.padding == 448);
    CHECK(info.length == 100000);
    CHECK(info.timescale == 44100);
    CHECK(info.mediaLength == 102560);

    // QuickTime (ffmpeg): moov/meta без версии — hdlr "mdta", keys, ilst с номерами ключей; LOOPEND вместо длины.
    // Задержка — из elst: 1024 в единицах дорожки 48000, длительность правки — 1 с в единицах фильма 1000.
    const std::vector<std::uint8_t> keys =
        box("keys", join({be32(0), be32(2), be32(17), text("mdtaLOOPSTART"), be32(15), text("mdtaLOOPEND")}));
    const std::vector<std::uint8_t> ilst =
        box("ilst", join({box("\0\0\0\1", dataBox("100")), box("\0\0\0\2", dataBox("40100"))}));
    const std::vector<std::uint8_t> quicktime =
        join({ftyp(), box("moov", join({box("mvhd", join({be32(0), be32(0), be32(0), be32(1000), be32(1000)})),
                                        soundTrack(48000, 49024, 1024, 1000, 49),
                                        box("meta", join({box("hdlr", join({be32(0), be32(0), text("mdta"), be32(0)})),
                                                          keys, ilst}))}))});
    info = readMp4Info(quicktime);
    REQUIRE(info.loop.has_value());
    CHECK(*info.loop == audio::LoopPoints{100, 40000});
    CHECK_FALSE(info.smpb);
    CHECK(info.delay == 1024);
    CHECK(info.length == 48000);
    // Длительность mdhd (49024) — без дополнения последнего кадра, как пишет ffmpeg: весь поток — по stts (кадры по
    // 1024 отсчёта; у ffmpeg последний кадр в stts короче — отсчётов в кадре — наибольшая длительность).
    CHECK(info.mediaLength == 49 * 1024);
    CHECK(info.padding == 49 * 1024 - 1024 - 48000);
    CHECK(info.timescale == 48000);

    // Не MP4, обрезанный и испорченный — без падений (санитайзеры).
    CHECK_FALSE(readMp4Info(text("RIFF....WAVE")).mp4);
    for (std::size_t size = 0; size < itunes.size(); size += 5) {
        (void)readMp4Info(std::span(itunes).first(size));
    }
    std::uint32_t seed = 20261211u;
    for (int round = 0; round < 500; ++round) {
        std::vector<std::uint8_t> broken = round % 2 == 0 ? itunes : quicktime;
        for (int flip = 0; flip < 3; ++flip) {
            seed = seed * 1664525u + 1013904223u;
            broken[(seed >> 8) % broken.size()] = static_cast<std::uint8_t>(seed >> 24);
        }
        (void)readMp4Info(broken);
    }
}

TEST_CASE("Задержка кодера AAC: убирается, только если декодер её оставил (M15e)") {
    Mp4Info info;
    info.mp4 = true;
    info.timescale = 44100;
    info.delay = 2112;
    info.padding = 448;
    info.length = 100000;
    // Рампа: отсчёт i — i, чтобы видеть, что именно убрано.
    const auto ramp = [](std::uint64_t frames) {
        audio::DecodedSound sound;
        sound.info = {1, 44100, frames};
        for (std::uint64_t i = 0; i < frames; ++i) {
            sound.samples.push_back(static_cast<float>(i));
        }
        return sound;
    };
    // Декодер оставил всё (Media Foundation без правок): задержка убирается, дополнение обрезается.
    audio::DecodedSound raw = ramp(2112 + 100000 + 448);
    CHECK(trimEncoderDelay(raw, info) == 2112);
    CHECK(raw.info.frames == 100000);
    CHECK(raw.samples.front() == 2112.0f);
    CHECK(raw.samples.size() == 100000);
    // Только задержку оставил (конец обрезан).
    audio::DecodedSound head = ramp(2112 + 100000);
    CHECK(trimEncoderDelay(head, info) == 2112);
    CHECK(head.info.frames == 100000);
    // Задержку убрал сам (ffmpeg): остаётся как есть, дополнение — обрезается.
    audio::DecodedSound clean = ramp(100000 + 448);
    CHECK(trimEncoderDelay(clean, info) == 0);
    CHECK(clean.info.frames == 100000);
    CHECK(clean.samples.front() == 0.0f);
    // Частота вывода вдвое выше частоты дорожки (HE-AAC): единицы контейнера — вдвое.
    Mp4Info half = info;
    half.timescale = 22050;
    half.delay = 1056;
    half.padding = 224;
    half.length = 50000;
    audio::DecodedSound twice = ramp(2112 + 100000 + 448);
    CHECK(trimEncoderDelay(twice, half) == 2112);
    CHECK(twice.info.frames == 100000);
    // Длины нет — ничего.
    Mp4Info unknown;
    unknown.timescale = 44100;
    audio::DecodedSound same = ramp(5000);
    CHECK(trimEncoderDelay(same, unknown) == 0);
    CHECK(same.info.frames == 5000);
}

TEST_CASE("Перевод файла в Ogg: WAV с петлёй smpl и из метаданных, AAC через ffmpeg (M15e)") {
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "rccfrg-transcode";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    // IMA ADPCM из тестов модуля звука — декодер движка; петля — из метаданных.
    const std::string ima = std::string(RCCFRG_TEST_AUDIO_DATA_DIR) + "/tone-ima.wav";
    ConvertOptions options;
    options.loop = audio::LoopPoints{100, 1500};
    ConvertResult result = convertToOgg(ima, options);
    REQUIRE_MESSAGE(result.error.empty(), result.error);
    CHECK(result.decoder == "miniaudio");
    CHECK(result.info.sampleRate == 8000);
    CHECK(result.info.frames == audio::decodeSound(*core::readFile(ima))->info.frames);
    CHECK(audio::readLoopTags(result.ogg) == audio::LoopPoints{100, 1500});
    // Петля за концом звука — не записывается.
    options.loop = audio::LoopPoints{100, 1000000};
    result = convertToOgg(ima, options);
    CHECK(result.error.empty());
    CHECK(result.loopDropped);
    CHECK_FALSE(result.loop);
    CHECK_FALSE(audio::readLoopTags(result.ogg));
    // Нет файла — ошибка.
    CHECK_FALSE(convertToOgg((dir / "none.wav").string()).error.empty());

    // Нет ffmpeg — «нет декодера» с подсказкой, что поставить.
    const std::filesystem::path junk = dir / "junk.m4a";
    const std::vector<std::uint8_t> header = ftyp();
    std::ofstream(junk, std::ios::binary)
        .write(reinterpret_cast<const char*>(header.data()), static_cast<std::streamsize>(header.size()));
    ConvertOptions missing;
    missing.system.ffmpeg = "rccfrg-no-such-ffmpeg";
    missing.system.mediaFoundation = false;
    result = convertToOgg(junk.string(), missing);
    CHECK(result.ogg.empty());
    CHECK(result.noDecoder);
    CHECK(result.error.find("ffmpeg") != std::string::npos);

    if (!haveFfmpeg()) {
        MESSAGE("ffmpeg нет — перевод AAC не проверяется");
        std::filesystem::remove_all(dir);
        return;
    }
    // AAC из тона 44,1 кГц стерео с петлёй в метаданных (ffmpeg пишет ключи QuickTime и правку elst). Длины разные:
    // дополнение последнего кадра то меньше задержки кодера, то больше — по длине без stts их было не различить.
    for (const char* seconds : {"1.5", "6", "2.99"}) {
        CAPTURE(std::string(seconds));
        const std::filesystem::path wav = dir / "tone.wav";
        const std::filesystem::path m4a = dir / "tone.m4a";
        REQUIRE(run({"ffmpeg", "-v", "error", "-y", "-f", "lavfi", "-i",
                     std::string("aevalsrc=0.5*sin(2*PI*440*t)|0.25*sin(2*PI*440*t):s=44100:d=") + seconds, "-c:a",
                     "pcm_s16le", wav.string()}) == 0);
        REQUIRE(run({"ffmpeg", "-v", "error", "-y", "-i", wav.string(), "-c:a", "aac", "-b:a", "128k", "-metadata",
                     "LOOPSTART=4410", "-metadata", "LOOPLENGTH=44100", "-movflags", "+use_metadata_tags",
                     m4a.string()}) == 0);
        const audio::DecodedSound source = *audio::decodeSound(*core::readFile(wav.string()));
        const Mp4Info info = readMp4Info(*core::readFile(m4a.string()));
        CHECK(info.mp4);
        CHECK(info.loop == audio::LoopPoints{4410, 44100});
        CHECK(info.length == source.info.frames);
        CHECK(info.delay > 0);
        CHECK(info.mediaLength % 1024 == 0);
        std::atomic<float> progress{0.0f};
        ConvertOptions aac;
        aac.system.mediaFoundation = false; // в тесте — ffmpeg и на Windows
        aac.progress = &progress;
        result = convertToOgg(m4a.string(), aac);
        REQUIRE_MESSAGE(result.error.empty(), result.error);
        CHECK(result.decoder == "ffmpeg");
        CHECK(progress.load() == doctest::Approx(1.0f));
        CHECK(result.info.channels == 2);
        CHECK(result.info.sampleRate == 44100);
        CHECK(result.info.frames == source.info.frames); // ровно исходная длина: задержка и дополнение кодера убраны
        CHECK(result.loop == audio::LoopPoints{4410, 44100});
        CHECK(audio::readLoopTags(result.ogg) == audio::LoopPoints{4410, 44100});
        // Звук на месте: тон без сдвига (сдвиг на задержку кодера дал бы шум вместо тона).
        const std::optional<audio::DecodedSound> decoded = audio::decodeSound(result.ogg);
        REQUIRE(decoded.has_value());
        CHECK(snr(source, *decoded, 0, 4410, source.info.frames - 4410) > 15.0);
    }
    std::filesystem::remove_all(dir);
}
