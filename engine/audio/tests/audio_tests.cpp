#include <rccfrg/audio/audio.hpp>
#include <rccfrg/audio/decode.hpp>
#include <rccfrg/core/event_bus.hpp>
#include <rccfrg/core/file.hpp>

#include <doctest/doctest.h>

#include <chrono>
#include <cstdint>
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

TEST_CASE("Оборванный джингл: музыка — с места паузы, событие JingleEnded (замечание после M15a)") {
    auto audio = quietDevice();
    if (!audio) {
        return;
    }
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
    REQUIRE(ended.size() == 1);
    CHECK(ended[0] == demoAudio("/jingles/victory.ogg"));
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

TEST_CASE("Без устройства: фон и джингл запоминаются, события шины с путями от корня проекта (M15a)") {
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
    REQUIRE(jingles.size() == 1);
    CHECK(jingles[0] == "assets/audio/me/find.ogg");
    audio->setVolume(Bus::Ambience, 0.3f);
    CHECK(audio->volume(Bus::Ambience) == doctest::Approx(0.3f));
    CHECK(audio->volume(Bus::Jingle) == doctest::Approx(1.0f));
}
