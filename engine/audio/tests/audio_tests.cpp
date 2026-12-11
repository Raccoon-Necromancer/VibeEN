#include <rccfrg/audio/audio.hpp>
#include <rccfrg/audio/decode.hpp>
#include <rccfrg/core/event_bus.hpp>
#include <rccfrg/core/file.hpp>

#include <doctest/doctest.h>

#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <thread>
#include <vector>

using namespace rccfrg::audio;

namespace {

void put16(std::vector<std::uint8_t>& out, std::uint32_t value) {
    out.push_back(static_cast<std::uint8_t>(value & 0xff));
    out.push_back(static_cast<std::uint8_t>((value >> 8) & 0xff));
}

void put32(std::vector<std::uint8_t>& out, std::uint32_t value) {
    put16(out, value & 0xffff);
    put16(out, value >> 16);
}

// WAV PCM 16 бит моно: frames отсчётов тишины.
std::vector<std::uint8_t> makeWav(std::uint32_t sampleRate, std::uint32_t frames) {
    std::vector<std::uint8_t> out;
    const std::uint32_t dataSize = frames * 2;
    for (const char c : {'R', 'I', 'F', 'F'}) {
        out.push_back(static_cast<std::uint8_t>(c));
    }
    put32(out, 36 + dataSize);
    for (const char c : {'W', 'A', 'V', 'E', 'f', 'm', 't', ' '}) {
        out.push_back(static_cast<std::uint8_t>(c));
    }
    put32(out, 16);
    put16(out, 1); // PCM
    put16(out, 1); // моно
    put32(out, sampleRate);
    put32(out, sampleRate * 2);
    put16(out, 2);
    put16(out, 16);
    for (const char c : {'d', 'a', 't', 'a'}) {
        out.push_back(static_cast<std::uint8_t>(c));
    }
    put32(out, dataSize);
    out.resize(out.size() + dataSize, 0);
    return out;
}

// WAV PCM 16 бит моно: отсчёт i — число (i % 30000), ровно представимое в f32 после декодера (i / 32768).
std::vector<std::uint8_t> makeRampWav(std::uint32_t frames) {
    std::vector<std::uint8_t> out = makeWav(44100, frames);
    const std::size_t data = out.size() - std::size_t{frames} * 2;
    for (std::uint32_t i = 0; i < frames; ++i) {
        const std::uint32_t value = i % 30000;
        out[data + std::size_t{i} * 2] = static_cast<std::uint8_t>(value & 0xff);
        out[data + std::size_t{i} * 2 + 1] = static_cast<std::uint8_t>(value >> 8);
    }
    return out;
}

// Номер отсчёта рампы по значению после декодера.
long rampIndex(float sample) {
    return std::lround(static_cast<double>(sample) * 32768.0);
}

} // namespace

TEST_CASE("Петля без щели: вступление один раз, дальше только петля, запасной декодер (M15b)") {
    const std::vector<std::uint8_t> wav = makeRampWav(8000);
    const SoundTuning tuning{1000, 5000, 1.0f};
    for (const bool service : {true, false}) {
        CAPTURE(service);
        // Порции разной длины: стык попадает и внутрь порции, и на её край.
        for (const std::uint64_t chunk : {std::uint64_t{777}, std::uint64_t{1000}, std::uint64_t{4096}}) {
            CAPTURE(chunk);
            const std::vector<float> out = readLooped(wav, tuning, 0, 20000, chunk, service);
            REQUIRE(out.size() == 20000);
            bool exact = true;
            for (std::size_t i = 0; i < out.size() && exact; ++i) {
                // 0…5999 — вступление и первый круг, дальше 1000…5999 снова и снова.
                const long expected = i < 6000 ? static_cast<long>(i) : 1000 + static_cast<long>((i - 6000) % 5000);
                exact = rampIndex(out[i]) == expected;
                if (!exact) {
                    FAIL_CHECK("отсчёт " << i << ": " << rampIndex(out[i]) << " вместо " << expected);
                }
            }
        }
    }
    // Начало за концом петли (продолжение после боя) — внутрь петли.
    const std::vector<float> late = readLooped(wav, tuning, 7500, 10, 64);
    REQUIRE(late.size() == 10);
    CHECK(rampIndex(late[0]) == 1000 + (7500 - 1000) % 5000);
    // Без петли в метаданных — петля весь файл: после последнего отсчёта — первый.
    const std::vector<float> whole = readLooped(wav, {}, 7990, 20, 7);
    REQUIRE(whole.size() == 20);
    CHECK(rampIndex(whole[9]) == 7999);
    CHECK(rampIndex(whole[10]) == 0);
    // Петля до самого конца файла: стык на последнем отсчёте.
    const std::vector<float> tail = readLooped(wav, {7000, 1000, 1.0f}, 7998, 4, 3);
    REQUIRE(tail.size() == 4);
    CHECK(rampIndex(tail[1]) == 7999);
    CHECK(rampIndex(tail[2]) == 7000);
}

TEST_CASE("Петля из тегов файла: LOOPSTART и LOOPLENGTH в Ogg, LOOPEND во FLAC, smpl в WAV (M15b)") {
    const auto file = [](const char* name) {
        const auto bytes = rccfrg::core::readFile(std::string(RCCFRG_TEST_AUDIO_DATA_DIR) + "/" + name);
        REQUIRE(bytes.has_value());
        return *bytes;
    };
    CHECK(readLoopTags(file("tone-loop.ogg")) == LoopPoints{1000, 8000});
    CHECK(readLoopTags(file("tone-loop.flac")) == LoopPoints{500, 10000}); // LOOPEND 10500
    CHECK_FALSE(readLoopTags(file("tone.flac")));
    CHECK_FALSE(readLoopTags(file("tone.mp3")));
    // WAV: блок smpl после данных, конец петли — включительно.
    std::vector<std::uint8_t> wav = makeWav(22050, 4000);
    CHECK_FALSE(readLoopTags(wav));
    std::vector<std::uint8_t> smpl;
    for (const char c : {'s', 'm', 'p', 'l'}) {
        smpl.push_back(static_cast<std::uint8_t>(c));
    }
    put32(smpl, 36 + 24);
    for (int i = 0; i < 7; ++i) {
        put32(smpl, 0); // производитель, продукт, период, нота, доля ноты, SMPTE
    }
    put32(smpl, 1); // одна петля
    put32(smpl, 0); // данных сэмплера нет
    put32(smpl, 0); // ID точки
    put32(smpl, 0); // вперёд
    put32(smpl, 300); // начало
    put32(smpl, 3299); // конец — включительно
    put32(smpl, 0);
    put32(smpl, 0);
    wav.insert(wav.end(), smpl.begin(), smpl.end());
    CHECK(readLoopTags(wav) == LoopPoints{300, 3000});
    // Обрезанный файл и мусор — без петли, без падения.
    const std::vector<std::uint8_t> ogg = file("tone-loop.ogg");
    for (std::size_t size = 0; size < 200; size += 7) {
        CHECK_FALSE(readLoopTags(std::span(ogg).first(std::min(size, ogg.size()))));
    }
    CHECK_FALSE(readLoopTags(std::span(wav).first(wav.size() - 10)));
    // Испорченные байты (длины блоков и сегментов) — без чтения за краем (санитайзеры).
    std::uint32_t seed = 20261210u;
    for (const std::vector<std::uint8_t>& source : {ogg, file("tone-loop.flac"), wav}) {
        for (int round = 0; round < 300; ++round) {
            std::vector<std::uint8_t> broken = source;
            for (int flip = 0; flip < 4; ++flip) {
                seed = seed * 1664525u + 1013904223u;
                const std::size_t at = (seed >> 8) % std::min<std::size_t>(broken.size(), 4096);
                broken[at] = static_cast<std::uint8_t>(seed >> 24);
            }
            (void)readLoopTags(broken);
        }
    }
}

TEST_CASE("Разбор звука из памяти: WAV и мусор") {
    const std::vector<std::uint8_t> wav = makeWav(22050, 11025);
    const auto info = probeSound(wav);
    REQUIRE(info.has_value());
    CHECK(info->channels == 1);
    CHECK(info->sampleRate == 22050);
    CHECK(info->frames == 11025);
    CHECK(info->seconds() == doctest::Approx(0.5));

    const std::vector<std::uint8_t> junk(100, 0x42);
    CHECK_FALSE(probeSound(junk).has_value());
}

TEST_CASE("MP3 и FLAC разбираются (M15a)") {
    // Тон 440 Гц, 0,5 с, 22 050 Гц, моно — сделан ffmpeg (sine): с тегом ID3, без тега (сразу кадр MPEG) и FLAC.
    for (const char* file : {"/tone.mp3", "/tone-raw.mp3", "/tone.flac"}) {
        CAPTURE(file);
        const auto bytes = rccfrg::core::readFile(std::string(RCCFRG_TEST_AUDIO_DATA_DIR) + file);
        REQUIRE(bytes.has_value());
        const auto info = probeSound(*bytes);
        REQUIRE(info.has_value());
        CHECK(info->channels == 1);
        CHECK(info->sampleRate == 22050);
        // У MP3 кодер добавляет задержку и дополняет последний кадр: длина — около 0,5 с.
        CHECK(info->seconds() > 0.45);
        CHECK(info->seconds() < 0.62);
    }
}

TEST_CASE("WAV всех видов: 8, 24, 32 бита, float, A-law, µ-law, ADPCM — вид и отсчёты (M15e)") {
    // Тон 440 Гц, 0,25 с, 8000 Гц, половина полной громкости — сделан ffmpeg (sine, volume=0.5, -c:a …). 24, 32 бита и
    // float — WAVE_FORMAT_EXTENSIBLE (так их пишет ffmpeg), 24 бита — стерео (правый канал вдвое тише).
    struct Kind {
        const char* file;
        WavCodec codec;
        int bits;
        bool extensible;
        int channels;
        double tolerance; // отличие от идеального тона: у 8 бит и сжатых видов — больше
    };
    const Kind kinds[] = {
        {"tone-u8.wav", WavCodec::Pcm, 8, false, 1, 0.02},
        {"tone-s24.wav", WavCodec::Pcm, 24, true, 2, 0.001},
        {"tone-s32.wav", WavCodec::Pcm, 32, true, 1, 0.001},
        {"tone-f32.wav", WavCodec::Float, 32, true, 1, 0.001},
        {"tone-f64.wav", WavCodec::Float, 64, true, 1, 0.001},
        {"tone-alaw.wav", WavCodec::ALaw, 8, false, 1, 0.03},
        {"tone-mulaw.wav", WavCodec::MuLaw, 8, false, 1, 0.03},
        {"tone-ima.wav", WavCodec::ImaAdpcm, 4, false, 1, 0.08},
        {"tone-msadpcm.wav", WavCodec::MsAdpcm, 4, false, 1, 0.08},
    };
    for (const Kind& kind : kinds) {
        const std::string name = kind.file;
        CAPTURE(name);
        const auto bytes = rccfrg::core::readFile(std::string(RCCFRG_TEST_AUDIO_DATA_DIR) + "/" + kind.file);
        REQUIRE(bytes.has_value());
        const std::optional<WavFormat> format = readWavFormat(*bytes);
        REQUIRE(format.has_value());
        CHECK(format->codec == kind.codec);
        CHECK(format->bits == kind.bits);
        CHECK(format->extensible == kind.extensible);
        CHECK(format->channels == kind.channels);
        CHECK(format->sampleRate == 8000);
        CHECK(format->dataBytes > 0);
        CHECK(format->playable());
        const std::optional<DecodedSound> sound = decodeSound(*bytes);
        REQUIRE(sound.has_value());
        CHECK(sound->info.channels == kind.channels);
        CHECK(sound->info.sampleRate == 8000);
        // ADPCM дополняет последний блок: отсчётов не меньше 2000 и не больше блока сверху.
        CHECK(sound->info.frames >= 2000);
        CHECK(sound->info.frames <= 2000 + 1017);
        REQUIRE(sound->samples.size() == sound->info.frames * static_cast<std::size_t>(kind.channels));
        // Отсчёты — тот же тон: средний квадрат отличия от 0,5·sin(2π·440·t/8000) мал. ADPCM начинает с нуля
        // и догоняет сигнал за несколько отсчётов — первые 64 не считаются.
        double error = 0.0;
        for (std::size_t i = 64; i < 2000; ++i) {
            const double ideal = 0.5 * std::sin(2.0 * 3.141592653589793 * 440.0 * static_cast<double>(i) / 8000.0);
            const double diff =
                static_cast<double>(sound->samples[i * static_cast<std::size_t>(kind.channels)]) - ideal;
            error += diff * diff;
        }
        CHECK(std::sqrt(error / (2000.0 - 64.0)) < kind.tolerance);
    }
    // WAV PCM 16 бит без EXTENSIBLE.
    const std::vector<std::uint8_t> plain = makeWav(22050, 100);
    const std::optional<WavFormat> pcm = readWavFormat(plain);
    REQUIRE(pcm.has_value());
    CHECK(pcm->codec == WavCodec::Pcm);
    CHECK(pcm->bits == 16);
    CHECK_FALSE(pcm->extensible);
    CHECK(pcm->dataBytes == 200);
    CHECK(wavCodecName(*pcm) == "PCM");
    // Чужой кодек внутри WAV (MP3, 0x0055) и неизвестный — не играют, у них имя для сообщения.
    std::vector<std::uint8_t> mp3 = plain;
    mp3[20] = 0x55;
    const std::optional<WavFormat> foreign = readWavFormat(mp3);
    REQUIRE(foreign.has_value());
    CHECK(foreign->codec == WavCodec::Other);
    CHECK_FALSE(foreign->playable());
    CHECK(wavCodecName(*foreign) == "MPEG Layer 3");
    mp3[20] = 0x34;
    mp3[21] = 0x12;
    CHECK(wavCodecName(*readWavFormat(mp3)) == "0x1234");
    // PCM 12 бит движок не играет; не WAV и обрезанный заголовок — nullopt.
    std::vector<std::uint8_t> odd = plain;
    odd[34] = 12;
    CHECK_FALSE(readWavFormat(odd)->playable());
    CHECK_FALSE(readWavFormat(std::vector<std::uint8_t>(100, 0x42)));
    CHECK_FALSE(readWavFormat(std::span(plain).first(30)));
    CHECK_FALSE(decodeSound(std::vector<std::uint8_t>(100, 0x42)));
}

TEST_CASE("Капель погреба демо: WAV IMA ADPCM, петля из smpl, стык без щелчка (M15e)") {
    const auto bytes = rccfrg::core::readFile(std::string(RCCFRG_TEST_AUDIO_DIR) + "/ambience/drip.wav");
    REQUIRE(bytes.has_value());
    const std::optional<WavFormat> format = readWavFormat(*bytes);
    REQUIRE(format.has_value());
    CHECK(format->codec == WavCodec::ImaAdpcm);
    CHECK(format->channels == 1);
    CHECK(format->sampleRate == 22050);
    // Ровно 210 блоков по 2041 отсчёту: декодер не добавляет тишины в конце.
    const std::optional<SoundInfo> info = probeSound(*bytes);
    REQUIRE(info.has_value());
    CHECK(info->frames == 210u * 2041u);
    const std::optional<LoopPoints> loop = readLoopTags(*bytes);
    REQUIRE(loop.has_value());
    CHECK(*loop == LoopPoints{11025, 210u * 2041u - 11025});
    // Стык: последние отсчёты петли и первые после него — без скачка больше обычного шага волны.
    const SoundTuning tuning{loop->start, loop->length, 1.0f};
    const std::uint64_t from = loop->start + loop->length - 64;
    const std::vector<float> seam = readLooped(*bytes, tuning, from, 128, 4096);
    REQUIRE(seam.size() == 128);
    float largest = 0.0f;
    for (std::size_t i = 1; i < seam.size(); ++i) {
        largest = std::max(largest, std::fabs(seam[i] - seam[i - 1]));
    }
    CHECK(std::fabs(seam[64] - seam[63]) <= std::max(largest * 0.5f, 0.01f));
}

TEST_CASE("Позиция музыки читается из главного потока, пока поток звука её двигает") {
    // Без звуковой карты miniaudio играет в «нулевое» устройство — поток звука идёт так же. Позицию
    // ведёт свой источник данных с атомарной переменной (M7a): раньше главный поток читал её прямо
    // из декодера, который в это время менял поток звука (гонка, найдена TSan).
    auto audio = AudioSystem::create({.device = true});
    REQUIRE(audio != nullptr);
    if (!audio->available()) {
        MESSAGE("устройства звука нет — проверка пропущена");
        return;
    }
    audio->setVolume(Bus::Master, 0.0f);
    audio->resumeMusic({std::string(RCCFRG_TEST_AUDIO_DIR) + "/music/meadow.ogg", 1.0f, 1.5});
    double seconds = audio->musicState().seconds;
    CHECK(seconds >= 1.4);
    for (int i = 0; i < 300 && seconds < 1.6; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        seconds = audio->musicState().seconds;
    }
    CHECK(seconds >= 1.6);
    audio->stopMusic();
}

TEST_CASE("Звук без устройства вывода работает молча") {
    auto audio = AudioSystem::create({.device = false});
    REQUIRE(audio != nullptr);
    CHECK_FALSE(audio->available());

    audio->playMusic("assets/audio/meadow.ogg");
    CHECK(audio->currentMusic() == "assets/audio/meadow.ogg");
    audio->playMusic("");
    CHECK(audio->currentMusic().empty());

    // Перед боем музыка карты запоминается, после — продолжается (без устройства позиция не идёт).
    audio->playMusic("assets/audio/meadow.ogg", 0.8f);
    const MusicState saved = audio->musicState();
    CHECK(saved.path == "assets/audio/meadow.ogg");
    CHECK(saved.volume == doctest::Approx(0.8f));
    audio->playMusic("assets/audio/battle.ogg");
    audio->playMusicOnce("assets/audio/victory.ogg");
    CHECK(audio->currentMusic().empty()); // фанфары без устройства «доиграли» сразу
    audio->resumeMusic({"assets/audio/meadow.ogg", 0.8f, 12.5});
    CHECK(audio->currentMusic() == "assets/audio/meadow.ogg");
    CHECK(audio->musicState().seconds == doctest::Approx(12.5));
    audio->resumeMusic({});
    CHECK(audio->currentMusic().empty());

    audio->playSound("нет/такого/файла.ogg");
    CHECK(audio->activeSounds() == 0);

    audio->setVolume(Bus::Music, 1.5f);
    CHECK(audio->volume(Bus::Music) == doctest::Approx(1.0f));
    audio->setVolume(Bus::Sound, 0.25f);
    CHECK(audio->volume(Bus::Sound) == doctest::Approx(0.25f));

    audio->pause();
    CHECK(audio->paused());
    audio->resume();
    CHECK_FALSE(audio->paused());
    audio->update();
}

TEST_CASE("Ogg Vorbis демо-проекта декодируется") {
    struct Expected {
        const char* file;
        double minSeconds;
        double maxSeconds;
    };
    const Expected files[] = {
        {"/music/meadow.ogg", 60.0, 80.0},
        {"/music/house.ogg", 40.0, 60.0},
        {"/sounds/cursor.ogg", 0.1, 0.5},
        {"/sounds/ok.ogg", 0.1, 0.5},
        {"/sounds/cancel.ogg", 0.1, 0.5},
        {"/sounds/error.ogg", 0.1, 0.5},
        {"/sounds/buy.ogg", 0.1, 0.6},
        {"/sounds/use.ogg", 0.1, 0.5},
        {"/sounds/equip.ogg", 0.1, 0.6},
        {"/music/battle.ogg", 50.0, 60.0},
        {"/music/boss.ogg", 105.0, 120.0},
        {"/jingles/victory.ogg", 10.0, 14.0},
        {"/music/defeat.ogg", 40.0, 50.0},
        {"/sounds/slash.ogg", 0.1, 0.5},
        {"/sounds/enemy_damage.ogg", 0.3, 0.9},
        {"/sounds/encounter.ogg", 0.2, 0.6},
        // M15a: фон (петли) и джинглы.
        {"/ambience/birds.ogg", 40.0, 50.0},
        {"/ambience/wind.ogg", 29.0, 31.0},
        {"/jingles/item.ogg", 2.0, 3.5},
        {"/jingles/levelup.ogg", 1.0, 2.0},
    };
    for (const Expected& expected : files) {
        CAPTURE(expected.file);
        const auto bytes = rccfrg::core::readFile(std::string(RCCFRG_TEST_AUDIO_DIR) + expected.file);
        REQUIRE(bytes.has_value());
        const auto info = probeSound(*bytes);
        REQUIRE(info.has_value());
        CHECK(info->sampleRate == 44100);
        CHECK(info->seconds() > expected.minSeconds);
        CHECK(info->seconds() < expected.maxSeconds);
    }
}

namespace {

std::string demoAudio(const char* file) {
    return std::string(RCCFRG_TEST_AUDIO_DIR) + file;
}

// Звук с «пустым» устройством (CI) или настоящим — тихо. Без устройства вовсе — nullptr (проверка пропускается).
std::unique_ptr<AudioSystem> quietDevice() {
    auto audio = AudioSystem::create({.device = true});
    if (!audio->available()) {
        MESSAGE("устройства звука нет — проверка пропущена");
        return nullptr;
    }
    audio->setVolume(Bus::Master, 0.0f);
    return audio;
}

// Ждать, пока джингл доиграет (update — раз в 10 мс, как кадры), не дольше limit секунд.
bool waitJingle(AudioSystem& audio, double limit) {
    for (int i = 0; i < static_cast<int>(limit * 100.0) && audio.jinglePlaying(); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        audio.update();
    }
    return !audio.jinglePlaying();
}

} // namespace

TEST_CASE("Джингл ставит музыку на паузу и возвращает её с того же места (M15a)") {
    auto audio = quietDevice();
    if (!audio) {
        return;
    }
    audio->resumeMusic({demoAudio("/music/meadow.ogg"), 1.0f, 5.0});
    audio->playJingle(demoAudio("/sounds/ok.ogg"));
    CHECK(audio->jinglePlaying());
    CHECK(audio->stats().musicHeld);
    // Пауза — после короткого затухания: место в треке больше не идёт.
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    const double paused = audio->musicState().seconds;
    CHECK(paused >= 4.99);
    CHECK(paused < 5.4);
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    CHECK(audio->musicState().seconds == doctest::Approx(paused));
    REQUIRE(waitJingle(*audio, 3.0));
    CHECK_FALSE(audio->stats().musicHeld);
    CHECK(audio->currentMusic() == demoAudio("/music/meadow.ogg"));
    // Музыка идёт дальше с того же места, а не с начала.
    double seconds = audio->musicState().seconds;
    for (int i = 0; i < 300 && seconds < paused + 0.1; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        seconds = audio->musicState().seconds;
    }
    CHECK(seconds >= paused + 0.1);
    CHECK(seconds < paused + 3.5);
    audio->stopMusic(0.0f);
}

TEST_CASE("Музыка, включённая во время джингла, ждёт его конца; «приглушать» не ставит на паузу (M15a)") {
    auto audio = quietDevice();
    if (!audio) {
        return;
    }
    audio->playJingle(demoAudio("/sounds/ok.ogg"));
    audio->playMusic(demoAudio("/music/house.ogg"));
    CHECK(audio->currentMusic() == demoAudio("/music/house.ogg"));
    CHECK(audio->stats().musicHeld);
    std::this_thread::sleep_for(std::chrono::milliseconds(150));
    CHECK(audio->musicState().seconds == doctest::Approx(0.0));
    REQUIRE(waitJingle(*audio, 3.0));
    CHECK_FALSE(audio->stats().musicHeld);

    // Джингл «приглушать»: музыка не останавливается.
    audio->playJingle(demoAudio("/sounds/use.ogg"), {0.8f, 1.2f, -0.5f}, JingleMode::Duck);
    CHECK(audio->jinglePlaying());
    CHECK_FALSE(audio->stats().musicHeld);
    // Джингл во время джингла сменяет прежний.
    audio->playJingle(demoAudio("/sounds/ok.ogg"));
    CHECK(audio->stats().musicHeld);
    REQUIRE(waitJingle(*audio, 3.0));
    CHECK_FALSE(audio->stats().musicHeld);
    audio->stopMusic(0.0f);
}

TEST_CASE("Оборванный джингл: музыка — с места паузы (замечание после M15a)") {
    auto audio = quietDevice();
    if (!audio) {
        return;
    }
    // Событие JingleEnded ставит логика (gameplay::GameAudio, M16c), система звука — нет.
    std::vector<std::string> ended;
    const rccfrg::core::Subscription subscription =
        rccfrg::core::events().subscribe<JingleEnded>([&](const JingleEnded& event) { ended.push_back(event.path); });
    audio->stopJingle(); // джингла нет — ничего
    audio->resumeMusic({demoAudio("/music/meadow.ogg"), 1.0f, 3.0});
    audio->playJingle(demoAudio("/jingles/victory.ogg")); // 10–14 с: сам не доиграет
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    REQUIRE(audio->jinglePlaying());
    CHECK(audio->stats().musicHeld);
    audio->stopJingle(0.1f);
    CHECK_FALSE(audio->jinglePlaying());
    CHECK_FALSE(audio->stats().musicHeld);
    CHECK(audio->currentMusic() == demoAudio("/music/meadow.ogg"));
    CHECK(audio->musicState().seconds >= 2.99);
    CHECK(audio->musicState().seconds < 3.6);
    rccfrg::core::events().dispatchQueued();
    CHECK(ended.empty());
    audio->stopMusic(0.0f);
}

TEST_CASE("Четыре дорожки фона, высота и панорама (M15a)") {
    auto audio = quietDevice();
    if (!audio) {
        return;
    }
    const SoundParams quiet{0.5f, 0.8f, -1.0f};
    for (int track = 0; track < kAmbienceTracks; ++track) {
        audio->playAmbience(track, demoAudio(track % 2 == 0 ? "/music/house.ogg" : "/music/meadow.ogg"), quiet, 0.0f);
    }
    audio->playAmbience(kAmbienceTracks, demoAudio("/music/house.ogg")); // такой дорожки нет
    CHECK(audio->stats().ambience == kAmbienceTracks);
    CHECK(audio->ambience()[1].path == demoAudio("/music/meadow.ogg"));
    CHECK(audio->ambience()[1].params == quiet);
    // Тот же файл на дорожке не перезапускается — меняются громкость, высота, панорама.
    const int voices = audio->stats().voices;
    audio->playAmbience(1, demoAudio("/music/meadow.ogg"), {1.0f, 1.0f, 0.5f});
    CHECK(audio->stats().voices == voices);
    CHECK(audio->ambience()[1].params.pan == doctest::Approx(0.5f));
    // setAmbience меняет только отличающиеся дорожки.
    AmbienceState state = audio->ambience();
    state[3] = {};
    audio->setAmbience(state, 0.0f);
    CHECK(audio->stats().ambience == 3);
    CHECK(audio->stats().fading == 1);
    audio->stopAmbience(-1, 0.0f);
    CHECK(audio->stats().ambience == 0);
    CHECK(audio->ambience()[0].path.empty());

    // Звуки мира и интерфейса с высотой и панорамой; «Остановить звуки» обрывает все.
    audio->playSound(demoAudio("/sounds/ok.ogg"), 1.0f, 1.5f, 1.0f, SoundBus::Interface);
    audio->playSound(demoAudio("/sounds/slash.ogg"), 1.0f, 0.5f, -1.0f);
    CHECK(audio->activeSounds() == 2);
    audio->stopSounds();
    CHECK(audio->activeSounds() == 0);
    // Высота и панорама музыки.
    audio->playMusic(demoAudio("/music/house.ogg"), 0.7f, 0.0f, 1.25f, 0.25f);
    const MusicState music = audio->musicState();
    CHECK(music.pitch == doctest::Approx(1.25f));
    CHECK(music.pan == doctest::Approx(0.25f));
    CHECK(music.volume == doctest::Approx(0.7f));
    audio->stopMusic(0.0f);
}

TEST_CASE("Без устройства: фон запоминается, джингл сразу доиграл, события шины с путями от корня проекта (M15a)") {
    rccfrg::core::EventBus& bus = rccfrg::core::events();
    std::vector<std::string> music;
    std::vector<std::string> jingles;
    const rccfrg::core::Subscription musicSub =
        bus.subscribe<MusicChanged>([&](const MusicChanged& event) { music.push_back(event.path); });
    const rccfrg::core::Subscription jingleSub =
        bus.subscribe<JingleEnded>([&](const JingleEnded& event) { jingles.push_back(event.path); });
    auto audio = AudioSystem::create({.device = false});
    audio->setProjectRoot("/games/demo/");
    audio->playMusic("/games/demo/assets/audio/music/meadow.ogg", 0.8f);
    audio->playMusic("/games/demo/assets/audio/music/meadow.ogg", 0.8f); // то же — без события
    audio->playJingle("/games/demo/assets/audio/me/find.ogg");
    CHECK_FALSE(audio->jinglePlaying());
    audio->playAmbience(2, "/games/demo/assets/audio/ambience/birds.ogg", {0.6f, 1.0f, 0.0f});
    CHECK(audio->ambience()[2].path == "/games/demo/assets/audio/ambience/birds.ogg");
    CHECK(audio->stats().ambience == 1);
    audio->update();
    audio->stopMusic();
    bus.dispatchQueued();
    REQUIRE(music.size() == 2);
    CHECK(music[0] == "assets/audio/music/meadow.ogg");
    CHECK(music[1].empty());
    CHECK(jingles.empty()); // JingleEnded — от логики по длине джингла в шагах (M16c)
    audio->setVolume(Bus::Ambience, 0.3f);
    CHECK(audio->volume(Bus::Ambience) == doctest::Approx(0.3f));
    CHECK(audio->volume(Bus::Jingle) == doctest::Approx(1.0f));
}

TEST_CASE("Музыка с петлёй из метаданных: после стыка — внутри петли, место для боя — тоже (M15b)") {
    auto audio = quietDevice();
    if (!audio) {
        return;
    }
    // Файл на диске: рампа 3 с, петля 1–2 с.
    const std::filesystem::path path = std::filesystem::temp_directory_path() / "rccfrg-loop-ramp.wav";
    {
        const std::vector<std::uint8_t> wav = makeRampWav(3 * 44100);
        std::ofstream(path, std::ios::binary)
            .write(reinterpret_cast<const char*>(wav.data()), static_cast<std::streamsize>(wav.size()));
    }
    std::vector<std::string> asked;
    audio->setTuningProvider([&](const std::string& file) {
        asked.push_back(file);
        return SoundTuning{44100, 44100, 0.5f};
    });
    // Перед самым концом петли: через 0,1 с — стык, музыка снова в начале петли.
    audio->resumeMusic({path.string(), 1.0f, 1.95}, 0.0f);
    REQUIRE(asked.size() == 1);
    for (int i = 0; i < 300 && audio->stats().musicLoops == 0; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        audio->update();
    }
    REQUIRE(audio->stats().musicLoops >= 1);
    const double seconds = audio->musicState().seconds;
    CHECK(seconds >= 1.0);
    CHECK(seconds < 2.0);
    // Место за концом петли (сохранённое до правки метаданных) — внутрь петли.
    audio->stopMusic(0.0f);
    audio->resumeMusic({path.string(), 1.0f, 2.5}, 0.0f);
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    const double inside = audio->musicState().seconds;
    CHECK(inside >= 1.5);
    CHECK(inside < 1.9);
    // Метаданные спрашиваются один раз на путь, forgetFiles — снова.
    CHECK(asked.size() == 1);
    audio->forgetFiles();
    audio->playAmbience(0, path.string());
    CHECK(asked.size() == 2);
    audio->stopAmbience(-1, 0.0f);
    audio->stopMusic(0.0f);
    std::filesystem::remove(path);
}

TEST_CASE("Источники звука на карте: не больше восьми, голос освобождается сразу (M15b)") {
    for (const bool device : {false, true}) {
        CAPTURE(device);
        auto audio = device ? quietDevice() : AudioSystem::create({.device = false});
        if (!audio) {
            continue;
        }
        const int voicesBefore = audio->stats().voices;
        std::vector<int> ids;
        for (int i = 0; i < kMaxEmitters; ++i) {
            const int id = audio->startEmitter(demoAudio("/ambience/wind.ogg"), {0.5f, 1.0f, -0.5f});
            REQUIRE(id != 0);
            ids.push_back(id);
        }
        CHECK(audio->stats().emitters == kMaxEmitters);
        CHECK(audio->startEmitter(demoAudio("/ambience/wind.ogg"), {}) == 0); // места нет
        CHECK(audio->startEmitter({}, {}) == 0);
        audio->moveEmitter(ids[0], 0.2f, 0.8f);
        audio->moveEmitter(12345, 0.2f, 0.8f); // нет такого — ничего
        audio->stopEmitter(ids[0], 0.0f);
        audio->stopEmitter(ids[0], 0.0f); // уже остановлен — ничего
        CHECK(audio->stats().emitters == kMaxEmitters - 1);
        const int again = audio->startEmitter(demoAudio("/ambience/wind.ogg"), {});
        CHECK(again != 0);
        CHECK(again != ids[0]); // номера не повторяются
        for (const int id : ids) {
            audio->stopEmitter(id, 0.0f);
        }
        audio->stopEmitter(again, 0.0f);
        CHECK(audio->stats().emitters == 0);
        if (device) {
            // Затихшие голоса уходят из пула в update().
            for (int i = 0; i < 50 && audio->stats().voices > voicesBefore; ++i) {
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
                audio->update();
            }
            CHECK(audio->stats().voices == voicesBefore);
        }
    }
}

TEST_CASE("Волна звука для «Ресурсов»: столбцы с наименьшим и наибольшим значением (M15b)") {
    // Рампа 0…29999 и снова с нуля: в первой половине столбцов значения растут.
    const std::vector<std::uint8_t> wav = makeRampWav(60000);
    const std::optional<Waveform> wave = readWaveform(wav, 60);
    REQUIRE(wave.has_value());
    CHECK(wave->info.frames == 60000);
    REQUIRE(wave->high.size() == 60);
    CHECK(wave->high[0] < wave->high[20]);
    CHECK(wave->high[29] == doctest::Approx(29999.0 / 32768.0).epsilon(0.001));
    CHECK(wave->low[30] == doctest::Approx(0.0));
    CHECK_FALSE(readWaveform(wav, 0));
    const std::vector<std::uint8_t> junk(64, 7);
    CHECK_FALSE(readWaveform(junk, 10));
}

// --- эффекты на шинах (M15c) ----------------------------------------------------------------------------------------

namespace {

constexpr std::uint32_t kRate = 48000;

// Реверберация без прямого звука: только хвост.
EffectPreset reverbOnly() {
    EffectPreset preset;
    preset.dry = 0.0f;
    preset.reverbSize = 0.8f;
    preset.reverbDamping = 0.4f;
    preset.reverbLevel = 1.0f;
    return preset;
}

// Сумма квадратов отсчётов [from, to) канала 0 (стерео).
double energy(const std::vector<float>& stereo, std::size_t from, std::size_t to) {
    double sum = 0.0;
    for (std::size_t i = from; i < to && i * 2 < stereo.size(); ++i) {
        sum += static_cast<double>(stereo[i * 2]) * stereo[i * 2];
    }
    return sum;
}

std::vector<float> runChain(EffectChain& chain, const std::vector<float>& input, std::uint32_t chunk = 480) {
    std::vector<float> output(input.size(), 0.0f);
    const std::size_t frames = input.size() / 2;
    for (std::size_t done = 0; done < frames; done += chunk) {
        const auto n = static_cast<std::uint32_t>(std::min<std::size_t>(chunk, frames - done));
        chain.process(input.data() + done * 2, output.data() + done * 2, n);
    }
    return output;
}

// WAV PCM 16 бит моно 48 кГц: щелчок (первый отсчёт — наибольший) и тишина.
std::string writeClick(const std::string& name, std::uint32_t frames) {
    std::vector<std::uint8_t> wav = makeWav(kRate, frames);
    const std::size_t data = wav.size() - std::size_t{frames} * 2;
    wav[data] = 0xff;
    wav[data + 1] = 0x7f;
    const std::filesystem::path path = std::filesystem::temp_directory_path() / name;
    std::ofstream(path, std::ios::binary)
        .write(reinterpret_cast<const char*>(wav.data()), static_cast<std::streamsize>(wav.size()));
    return path.string();
}

} // namespace

TEST_CASE("Эффект с долей 0 — звук как есть, цепочка не считает (M15c)") {
    EffectChain chain(kRate, 2);
    std::vector<float> input(std::size_t{kRate} * 2);
    for (std::size_t i = 0; i < input.size(); ++i) {
        input[i] = std::sin(static_cast<float>(i) * 0.013f) * 0.5f;
    }
    CHECK(chain.bypassed());
    CHECK(runChain(chain, input) == input);

    // Пресет без доли — тоже обход.
    chain.set(reverbOnly(), 0.0f, 0.0f);
    CHECK(chain.bypassed());
    CHECK(runChain(chain, input) == input);

    // С долей — звук другой; доля снова 0 — после перехода опять точь-в-точь.
    chain.set(reverbOnly(), 1.0f, 0.0f);
    CHECK_FALSE(chain.bypassed());
    CHECK(runChain(chain, input) != input);
    chain.set(reverbOnly(), 0.0f, 0.1f);
    runChain(chain, input);
    CHECK(chain.bypassed());
    CHECK(runChain(chain, input) == input);
}

TEST_CASE("Смена эффекта плавная: доля — по отсчётам, «сразу» — за 20 мс (M15c)") {
    EffectChain chain(kRate, 2);
    EffectPreset half;
    half.dry = 0.5f; // эффект — половина громкости
    std::vector<float> ones(std::size_t{kRate} * 2, 1.0f);
    chain.set(half, 0.0f, 0.0f); // пресет без доли: его громкости уже на месте, обход
    runChain(chain, std::vector<float>(2000, 1.0f));
    chain.set(half, 1.0f, 1.0f);
    const std::vector<float> out = runChain(chain, ones, 777);
    // Доля растёт линейно за секунду: 1 → 0,5 ровно, без ступенек.
    float biggestStep = 0.0f;
    for (std::size_t i = 1; i < kRate; ++i) {
        CHECK(out[i * 2] <= out[(i - 1) * 2] + 1e-6f);
        biggestStep = std::max(biggestStep, out[(i - 1) * 2] - out[i * 2]);
    }
    CHECK(biggestStep < 0.5f / static_cast<float>(kRate) * 1.5f);
    CHECK(out[std::size_t{kRate / 2} * 2] == doctest::Approx(0.75f).epsilon(0.01));
    CHECK(out.back() == doctest::Approx(0.5f).epsilon(0.001));

    // «Сразу» — тоже переход, но короткий.
    chain.set({}, 1.0f, 0.0f); // dry 1: эффект ничего не меняет
    std::vector<float> shortRun(std::size_t{2000} * 2, 1.0f);
    const std::vector<float> back = runChain(chain, shortRun, 64);
    CHECK(back[std::size_t{10} * 2] < 0.51f); // через 10 отсчётов — ещё почти 0,5
    CHECK(back[std::size_t{1500} * 2] == doctest::Approx(1.0f)); // через 31 мс — уже 1

    // Фильтр низких частот съезжает с 8 кГц на 300 Гц за полсекунды: синус 1 кГц стихает без щелчков.
    EffectChain sweep(kRate, 2);
    EffectPreset bright;
    bright.lowpass = 8000.0f;
    EffectPreset dull;
    dull.lowpass = 300.0f;
    std::vector<float> sine(std::size_t{kRate} * 2);
    for (std::size_t i = 0; i < kRate; ++i) {
        sine[i * 2] = sine[i * 2 + 1] = 0.5f * std::sin(2.0f * 3.14159265f * 1000.0f * static_cast<float>(i) / kRate);
    }
    sweep.set(bright, 1.0f, 0.0f);
    std::vector<float> filtered = runChain(sweep, sine, 512);
    sweep.set(dull, 1.0f, 0.5f);
    filtered = runChain(sweep, sine, 512);
    float jump = 0.0f;
    for (std::size_t i = 1; i < kRate; ++i) {
        jump = std::max(jump, std::abs(filtered[i * 2] - filtered[(i - 1) * 2]));
    }
    CHECK(jump < 0.08f); // синус 1 кГц сам меняется за отсчёт не больше чем на 0,066
    const auto peak = [&](std::size_t from, std::size_t to) {
        float value = 0.0f;
        for (std::size_t i = from; i < to; ++i) {
            value = std::max(value, std::abs(filtered[i * 2]));
        }
        return value;
    };
    CHECK(peak(0, 480) > 0.45f); // в начале — почти не тише
    CHECK(peak(36000, 48000) < 0.1f); // после перехода 1 кГц на срезе 300 Гц — тихо
}

TEST_CASE("Реверберация и эхо на импульсе: хвост затухает, потом цепочка засыпает (M15c)") {
    EffectChain chain(kRate, 2);
    chain.set(reverbOnly(), 1.0f, 0.0f);
    std::vector<float> input(std::size_t{kRate} * 4 * 2, 0.0f);
    const std::size_t click = 4800; // 0,1 с: доля уже 1
    input[click * 2] = input[click * 2 + 1] = 1.0f;
    const std::vector<float> out = runChain(chain, input);
    CHECK(energy(out, 0, click) == 0.0);
    const double early = energy(out, click, click + 4800);
    const double middle = energy(out, click + 9600, click + 14400);
    const double late = energy(out, click + 24000, click + 28800);
    CHECK(early > 0.0);
    CHECK(middle > 0.0);
    CHECK(late > 0.0); // через полсекунды хвост ещё слышен
    CHECK(early > middle);
    CHECK(middle > late);
    // Через 4 с хвост затих и на входе тишина: цепочка не считает.
    CHECK(chain.quiet());

    // Эхо: повторы через 0,25 с, каждый тише.
    EffectChain echo(kRate, 2);
    EffectPreset preset;
    preset.dry = 0.0f;
    preset.echoDelay = 0.25f;
    preset.echoFeedback = 0.5f;
    preset.echoLevel = 1.0f;
    echo.set(preset, 1.0f, 0.0f);
    const std::vector<float> echoed = runChain(echo, input);
    const auto peak = [&](std::size_t from, std::size_t to) {
        float value = 0.0f;
        for (std::size_t i = from; i < to; ++i) {
            value = std::max(value, std::abs(echoed[i * 2]));
        }
        return value;
    };
    CHECK(peak(0, click + 11900) < 1e-6f);
    const float first = peak(click + 11900, click + 12100);
    const float second = peak(click + 23900, click + 24200);
    CHECK(first > 0.9f);
    CHECK(second > 0.05f);
    CHECK(second < first * 0.6f);
}

TEST_CASE("Граф: эффект у звуков мира, интерфейс и шины без эффекта — мимо (M15c)") {
    auto audio = AudioSystem::create({.device = false, .offline = true});
    REQUIRE(audio->available());
    const std::string click = writeClick("rccfrg-fx-click.wav", 4800);
    audio->setEffect(EffectBus::World, reverbOnly(), 1.0f, 0.0f);
    CHECK(audio->effect(EffectBus::World).share == doctest::Approx(1.0f));
    CHECK(audio->effect(EffectBus::Music).share == 0.0f);
    CHECK(audio->stats().effects == 1);

    std::vector<float> out(std::size_t{kRate} * 2);
    audio->render(out); // узел забрал цель, доля дошла до 1

    // Щелчок по шине интерфейса: после него — тишина (эффекты его не слышат).
    audio->playSound(click, 1.0f, 1.0f, 0.0f, SoundBus::Interface);
    REQUIRE(audio->render(out) == kRate);
    CHECK(energy(out, 0, 4800) > 0.0);
    CHECK(energy(out, 9600, kRate) == 0.0);
    audio->update();

    // Тот же щелчок по шине мира — с хвостом реверберации.
    audio->playSound(click, 1.0f, 1.0f, 0.0f, SoundBus::World);
    REQUIRE(audio->render(out) == kRate);
    CHECK(energy(out, 9600, kRate) > 0.0);
    audio->update();

    // Эффект снят: после перехода и хвоста мир снова сухой.
    audio->setEffect(EffectBus::World, reverbOnly(), 0.0f, 0.05f);
    CHECK(audio->stats().effects == 0);
    audio->render(out);
    audio->playSound(click, 1.0f, 1.0f, 0.0f, SoundBus::World);
    audio->render(out);
    CHECK(energy(out, 0, 4800) > 0.0);
    CHECK(energy(out, 9600, kRate) == 0.0);
    std::filesystem::remove(click);
}

TEST_CASE("Замер: эффекты «пещеры» на трёх шинах — доля времени звука (M15c)") {
    EffectPreset cave;
    cave.lowpass = 9000.0f;
    cave.eqFrequency = 400.0f;
    cave.eqGain = 3.0f;
    cave.echoDelay = 0.32f;
    cave.echoFeedback = 0.35f;
    cave.echoLevel = 0.4f;
    cave.reverbSize = 0.88f;
    cave.reverbLevel = 0.55f;
    cave.dry = 0.85f;
    std::vector<float> noise(std::size_t{kRate} * 2);
    std::uint32_t seed = 1;
    for (float& value : noise) {
        seed = seed * 1664525u + 1013904223u;
        value = static_cast<float>(seed >> 8) / static_cast<float>(1u << 24) - 0.5f;
    }
    std::vector<std::unique_ptr<EffectChain>> chains;
    chains.reserve(kEffectBusCount);
    for (int i = 0; i < kEffectBusCount; ++i) {
        chains.push_back(std::make_unique<EffectChain>(kRate, 2));
    }
    const auto start = std::chrono::steady_clock::now();
    constexpr int kSeconds = 5;
    for (int second = 0; second < kSeconds; ++second) {
        for (const std::unique_ptr<EffectChain>& chain : chains) {
            chain->set(cave, 1.0f, 0.0f);
            runChain(*chain, noise);
        }
    }
    const double spent = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    MESSAGE("Эффекты на трёх шинах (48 кГц, стерео, «пещера»): " << spent / kSeconds * 100.0 << " % времени звука");
    CHECK(spent > 0.0);
}
