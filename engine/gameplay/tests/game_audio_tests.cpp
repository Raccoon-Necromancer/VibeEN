#include <rccfrg/audio/audio.hpp>
#include <rccfrg/data/event.hpp>
#include <rccfrg/data/project.hpp>
#include <rccfrg/gameplay/game_audio.hpp>

#include <doctest/doctest.h>

#include <filesystem>
#include <fstream>
#include <memory>
#include <string>

using namespace rccfrg;
using namespace rccfrg::gameplay;

namespace {

// Звук без устройства (CI без вывода): вызовы запоминаются, громкость и места в треке нет.
struct AudioLab {
    data::ProjectPaths paths = data::ProjectPaths::fromProjectFile("/games/demo/game.rccfrg");
    std::unique_ptr<audio::AudioSystem> system = audio::AudioSystem::create({.device = false});
    GameAudio sound;

    AudioLab() { sound.bind(system.get(), &paths); }

    [[nodiscard]] std::string file(const std::string& relative) const { return paths.resolve(relative); }
};

} // namespace

TEST_CASE("Звук игры (M15a): музыка и фон — в путях проекта, команды идут в систему звука") {
    AudioLab lab;
    lab.sound.playMusic({"assets/audio/music/meadow.ogg", 80, 110, -20}, 60);
    CHECK(lab.system->currentMusic() == lab.file("assets/audio/music/meadow.ogg"));
    CHECK(lab.system->musicState().volume == doctest::Approx(0.8f));
    CHECK(lab.system->musicState().pitch == doctest::Approx(1.1f));
    CHECK(lab.system->musicState().pan == doctest::Approx(-0.2f));
    CHECK(lab.sound.music().file == "assets/audio/music/meadow.ogg");

    data::PlayAmbienceCommand birds;
    birds.track = 2;
    birds.sound = {"assets/audio/ambience/birds.ogg", 60, 100, 0};
    CHECK(lab.sound.run({birds}));
    CHECK(lab.sound.ambience()[1].file == "assets/audio/ambience/birds.ogg");
    CHECK(lab.system->ambience()[1].path == lab.file("assets/audio/ambience/birds.ogg"));
    CHECK(lab.system->ambience()[1].params.volume == doctest::Approx(0.6f));

    // Фон карты: дорожки по порядку, остальные затихают.
    const data::SoundSetting wind{"assets/audio/ambience/wind.ogg", 40, 100, 0};
    lab.sound.setAmbience(std::span(&wind, 1), 60);
    CHECK(lab.sound.ambience()[0] == wind);
    CHECK(lab.sound.ambience()[1].file.empty());
    CHECK(lab.system->stats().ambience == 1);

    CHECK(lab.sound.run({data::StopAmbienceCommand{}}));
    CHECK(lab.system->stats().ambience == 0);
    CHECK(lab.sound.run({data::FadeMusicCommand{30}}));
    CHECK(lab.system->currentMusic().empty());
    CHECK(lab.sound.music().file.empty());
    CHECK_FALSE(lab.sound.run({data::WaitCommand{}})); // не о звуке
}

TEST_CASE("Звук игры (M15a): «Сохранить музыку» и «Вернуть музыку» — с местом в треке") {
    AudioLab lab;
    lab.system->resumeMusic({lab.file("assets/audio/music/house.ogg"), 0.7f, 21.5, 1.2f, 0.3f});
    lab.sound.saveMusic();
    REQUIRE(lab.sound.savedMusic().has_value());
    CHECK(lab.sound.savedMusic()->music == data::SoundSetting{"assets/audio/music/house.ogg", 70, 120, 30});
    CHECK(lab.sound.savedMusic()->seconds == doctest::Approx(21.5));
    lab.sound.playMusic({"assets/audio/music/battle.ogg"}, 0);
    lab.sound.restoreMusic(30);
    CHECK(lab.system->currentMusic() == lab.file("assets/audio/music/house.ogg"));
    CHECK(lab.system->musicState().seconds == doctest::Approx(21.5));
    CHECK(lab.sound.music().file == "assets/audio/music/house.ogg");
}

TEST_CASE("Звук игры (M15a): бой — музыка и фон карты возвращаются, команды боя их не меняют") {
    AudioLab lab;
    lab.sound.playMusic({"assets/audio/music/meadow.ogg"}, 60);
    lab.sound.playAmbience(0, {"assets/audio/ambience/birds.ogg", 50, 100, 0}, 60);
    lab.sound.beginBattle("assets/audio/music/battle.ogg");
    CHECK(lab.sound.inBattle());
    CHECK(lab.system->currentMusic() == lab.file("assets/audio/music/battle.ogg"));
    CHECK(lab.system->stats().ambience == 0); // фон в бою молчит
    // Команды боевых событий звучат, но то, что вернётся на карту, не меняют.
    lab.sound.playAmbience(1, {"assets/audio/ambience/wind.ogg"}, 0);
    lab.sound.fadeMusic(0);
    CHECK(lab.sound.music().file == "assets/audio/music/meadow.ogg");
    CHECK(lab.sound.ambience()[1].file.empty());
    lab.sound.endBattle();
    CHECK_FALSE(lab.sound.inBattle());
    CHECK(lab.system->currentMusic() == lab.file("assets/audio/music/meadow.ogg"));
    CHECK(lab.system->ambience()[0].path == lab.file("assets/audio/ambience/birds.ogg"));
    CHECK(lab.system->ambience()[1].path.empty());
}

TEST_CASE("Звук игры (M15a): снимок и загрузка, новая игра") {
    AudioLab lab;
    lab.sound.playMusic({"assets/audio/music/house.ogg", 90, 100, 0}, 60);
    lab.sound.playAmbience(3, {"assets/audio/ambience/fire.ogg", 30, 100, 40}, 60);
    lab.sound.saveMusic();
    const AudioSnapshot saved = lab.sound.snapshot();
    CHECK(saved.music.volume == 90);
    CHECK(saved.ambience[3].pan == 40);
    REQUIRE(saved.savedMusic.has_value());

    AudioLab other;
    other.sound.restore(saved);
    CHECK(other.sound.snapshot() == saved);
    CHECK(other.system->currentMusic() == other.file("assets/audio/music/house.ogg"));
    CHECK(other.system->ambience()[3].params.pan == doctest::Approx(0.4f));

    other.sound.reset();
    CHECK(other.sound.snapshot() == AudioSnapshot{});
}

TEST_CASE("Звук игры: выход на титул — фон и джингл затихают, запомненное сброшено (замечание после M15a)") {
    AudioLab lab;
    lab.sound.playMusic({"assets/audio/music/meadow.ogg", 100, 100, 0}, 0);
    const data::SoundSetting tracks[] = {{"assets/audio/ambience/birds.ogg", 80, 100, 0},
                                         {"assets/audio/ambience/wind.ogg", 30, 100, 0}};
    lab.sound.setAmbience(tracks, 0);
    lab.sound.saveMusic();
    CHECK(lab.system->stats().ambience == 2);
    lab.sound.leaveGame(30);
    CHECK(lab.system->stats().ambience == 0);
    CHECK(lab.sound.ambience()[0].file.empty());
    CHECK(lab.sound.music().file.empty());
    CHECK_FALSE(lab.sound.savedMusic());
    // Музыку меняет титул: выход её не трогает.
    CHECK(lab.system->currentMusic() == lab.file("assets/audio/music/meadow.ogg"));
}

TEST_CASE("Звук игры без системы звука: состояние всё равно ведётся") {
    GameAudio sound;
    sound.playMusic({"assets/audio/music/meadow.ogg"}, 60);
    sound.playAmbience(0, {"assets/audio/ambience/birds.ogg"}, 60);
    sound.saveMusic();
    CHECK(sound.music().file == "assets/audio/music/meadow.ogg");
    CHECK(sound.ambience()[0].file == "assets/audio/ambience/birds.ogg");
    REQUIRE(sound.savedMusic().has_value());
    CHECK(sound.savedMusic()->music.file == "assets/audio/music/meadow.ogg");
    CHECK_FALSE(sound.jinglePlaying());
}

TEST_CASE("Звук игры (M15b): метаданные звука — петля и громкость для модуля звука") {
    const audio::SoundTuning tuned = gameplay::soundTuning({data::SoundLoop{1000, 44100}, 80});
    CHECK(tuned.loopStart == 1000);
    CHECK(tuned.loopLength == 44100);
    CHECK(tuned.volume == doctest::Approx(0.8f));
    CHECK(gameplay::soundTuning({}) == audio::SoundTuning{});

    // Поставщик читает <звук>.meta.json рядом с файлом; нет файла или он не разбирается — без метаданных.
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "rccfrg-tuning-provider";
    std::filesystem::create_directories(dir);
    std::ofstream(dir / "song.meta.json")
        << R"({ "format": "rccfrg.sound", "version": 1, "loop": { "start": 5, "length": 10 }, "volume": 50 })";
    std::ofstream(dir / "broken.meta.json") << R"({ "format": "rccfrg.sound", "version": 1, "volume": "loud" })";
    const audio::SoundTuningProvider provider = gameplay::soundTuningProvider();
    const audio::SoundTuning song = provider((dir / "song.ogg").string());
    CHECK(song.loopStart == 5);
    CHECK(song.loopLength == 10);
    CHECK(song.volume == doctest::Approx(0.5f));
    CHECK(provider((dir / "broken.ogg").string()) == audio::SoundTuning{});
    CHECK(provider((dir / "none.ogg").string()) == audio::SoundTuning{});
    std::filesystem::remove_all(dir);
}
