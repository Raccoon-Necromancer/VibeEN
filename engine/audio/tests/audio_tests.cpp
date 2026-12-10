#include <rccfrg/audio/audio.hpp>
#include <rccfrg/audio/decode.hpp>
#include <rccfrg/core/file.hpp>

#include <doctest/doctest.h>

#include <chrono>
#include <cstdint>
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

} // namespace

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
        {"/music/meadow.ogg", 60.0, 80.0},   {"/music/house.ogg", 40.0, 60.0},  {"/sounds/cursor.ogg", 0.1, 0.5},
        {"/sounds/ok.ogg", 0.1, 0.5},        {"/sounds/cancel.ogg", 0.1, 0.5},  {"/sounds/error.ogg", 0.1, 0.5},
        {"/sounds/buy.ogg", 0.1, 0.6},       {"/sounds/use.ogg", 0.1, 0.5},     {"/sounds/equip.ogg", 0.1, 0.6},
        {"/music/battle.ogg", 50.0, 60.0},   {"/music/boss.ogg", 105.0, 120.0}, {"/music/victory.ogg", 10.0, 14.0},
        {"/music/defeat.ogg", 40.0, 50.0},   {"/sounds/slash.ogg", 0.1, 0.5},   {"/sounds/enemy_damage.ogg", 0.3, 0.9},
        {"/sounds/encounter.ogg", 0.2, 0.6},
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
