#include <rccfrg/audio/audio.hpp>
#include <rccfrg/audio/decode.hpp>
#include <rccfrg/core/event_bus.hpp>
#include <rccfrg/core/file.hpp>
#include <rccfrg/data/event.hpp>
#include <rccfrg/data/project.hpp>
#include <rccfrg/gameplay/game_audio.hpp>
#include <rccfrg/gameplay/sound_sources.hpp>

#include <doctest/doctest.h>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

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
    CHECK(other.sound.snapshot() == AudioSnapshot{{}, {}, {}, EffectSettings{}});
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

TEST_CASE("Позиционный звук (M15b): громкость линейно до радиуса, панорама по горизонтали, через край карты") {
    using gameplay::positionalMix;
    const gameplay::PositionalMix here = positionalMix(5.5f, 5.5f, 5.5f, 5.5f, 6.0f);
    CHECK(here.volume == doctest::Approx(1.0f));
    CHECK(here.pan == doctest::Approx(0.0f));
    const gameplay::PositionalMix left = positionalMix(5.5f, 5.5f, 2.5f, 5.5f, 6.0f);
    CHECK(left.distance == doctest::Approx(3.0f));
    CHECK(left.volume == doctest::Approx(0.5f));
    CHECK(left.pan == doctest::Approx(-gameplay::kMaxPositionalPan));
    const gameplay::PositionalMix diagonal = positionalMix(0.0f, 0.0f, 3.0f, 4.0f, 10.0f);
    CHECK(diagonal.volume == doctest::Approx(0.5f));
    CHECK(diagonal.pan == doctest::Approx(0.6f * gameplay::kMaxPositionalPan)); // направление: 3 из 5
    CHECK(positionalMix(0.0f, 0.0f, 0.0f, 6.0f, 6.0f).volume == 0.0f); // на радиусе — тишина
    CHECK(positionalMix(0.0f, 0.0f, 0.5f, 0.0f, 6.0f).pan == doctest::Approx(0.5f * gameplay::kMaxPositionalPan));
    // Зацикленная по X карта шириной 40: источник в клетке 39 — в двух клетках слева через край.
    const gameplay::PositionalMix wrapped = positionalMix(1.5f, 5.5f, 39.5f, 5.5f, 6.0f, 40.0f);
    CHECK(wrapped.distance == doctest::Approx(2.0f));
    CHECK(wrapped.pan < 0.0f);
    CHECK(positionalMix(1.5f, 5.5f, 39.5f, 5.5f, 6.0f).volume == 0.0f); // без зацикливания — далеко
    // По Y — так же; слушатель за краем (камера зацикленной карты) — тоже.
    CHECK(positionalMix(5.5f, 0.5f, 5.5f, 29.5f, 6.0f, 0.0f, 30.0f).distance == doctest::Approx(1.0f));
    CHECK(positionalMix(41.5f, 5.5f, 2.5f, 5.5f, 6.0f, 40.0f).distance == doctest::Approx(1.0f));
}

TEST_CASE("Источники звука карты (M15b): за радиусом без голоса, ближние важнее, «только на экране»") {
    auto audio = audio::AudioSystem::create({.device = false});
    gameplay::SoundSources sources;
    sources.bind(audio.get(), nullptr);
    // Десять источников в ряд через клетку: голосов восемь — у ближних.
    std::vector<data::SoundSource> sounds(10, data::SoundSource{"assets/audio/ambience/fire.ogg", 100, 100, 30});
    std::vector<gameplay::SoundSources::Source> list;
    list.reserve(sounds.size());
    for (int i = 0; i < 10; ++i) {
        list.push_back({i + 1, &sounds[static_cast<std::size_t>(i)], 0.5f + static_cast<float>(i), 0.5f, true});
    }
    sources.update(list, 0.5f, 0.5f);
    CHECK(sources.playing() == audio::kMaxEmitters);
    CHECK(audio->stats().emitters == audio::kMaxEmitters);
    CHECK(sources.isPlaying(1));
    CHECK(sources.isPlaying(8));
    CHECK_FALSE(sources.isPlaying(9));
    CHECK(sources.volumeOf(1) == doctest::Approx(1.0f));
    CHECK(sources.volumeOf(4) == doctest::Approx(0.9f));
    // Слушатель ушёл к дальнему краю ряда: звучат дальние, голоса ближних освободились.
    sources.update(list, 9.5f, 0.5f);
    CHECK(sources.isPlaying(10));
    CHECK(sources.isPlaying(3));
    CHECK_FALSE(sources.isPlaying(2));
    CHECK(audio->stats().emitters == audio::kMaxEmitters);
    // Далеко от всех — ни одного голоса.
    sources.update(list, 200.5f, 0.5f);
    CHECK(sources.playing() == 0);
    CHECK(audio->stats().emitters == 0);
    // «Только на экране»: невидимое событие молчит.
    data::SoundSource shy{"assets/audio/ambience/fire.ogg", 100, 100, 6, true};
    const gameplay::SoundSources::Source hidden{20, &shy, 1.5f, 1.5f, false};
    sources.update(std::span(&hidden, 1), 1.5f, 1.5f);
    CHECK(sources.playing() == 0);
    gameplay::SoundSources::Source shown = hidden;
    shown.visible = true;
    sources.update(std::span(&shown, 1), 1.5f, 1.5f);
    CHECK(sources.isPlaying(20));
    // Другой звук у того же события (сменилась страница) — новый голос вместо прежнего.
    data::SoundSource other{"assets/audio/ambience/wind.ogg", 50, 100, 6};
    shown.sound = &other;
    sources.update(std::span(&shown, 1), 1.5f, 1.5f);
    CHECK(sources.playing() == 1);
    CHECK(audio->stats().emitters == 1);
    CHECK(sources.volumeOf(20) == doctest::Approx(0.5f));
    sources.stopAll();
    CHECK(audio->stats().emitters == 0);
}

TEST_CASE("Эффекты звука (M15c): акустика карты, команда, бой, снимок, титул, выключатель") {
    AudioLab lab;
    data::AudioSystemDef system;
    data::EffectPresetDef cellar;
    cellar.id = "cellar";
    cellar.reverbLevel = 40;
    system.effects.push_back(cellar);
    system.acoustics = {"room", 25};
    lab.sound.bindEffects(&system, true);
    const auto share = [&](audio::EffectBus bus) { return lab.system->effect(bus).share; };

    // Карта со своей акустикой — на всех шинах мира; пресет — из данных (проценты → доли).
    lab.sound.enterMap(data::AcousticsDef{"cave", 100}, 30);
    for (int bus = 0; bus < audio::kEffectBusCount; ++bus) {
        CHECK(share(static_cast<audio::EffectBus>(bus)) == doctest::Approx(1.0f));
        CHECK(lab.sound.effects()[static_cast<std::size_t>(bus)] == data::AcousticsSetting{"cave", 100});
    }
    CHECK(lab.system->effect(audio::EffectBus::World).preset == effectPreset(*data::defaultEffectPreset("cave")));
    CHECK(lab.system->effect(audio::EffectBus::World).preset.echoDelay == doctest::Approx(0.32f));
    CHECK(lab.system->stats().effects == 3);

    // Карта без акустики — акустика проекта.
    lab.sound.enterMap(std::nullopt, 30);
    CHECK(share(audio::EffectBus::Music) == doctest::Approx(0.25f));
    CHECK(lab.sound.effects()[0] == data::AcousticsSetting{"room", 25});

    // Команда: одна шина, свой пресет.
    data::AudioEffectCommand command;
    command.bus = data::EffectTarget::Music;
    command.effect = {"cellar", 50};
    CHECK(lab.sound.run({command}));
    CHECK(share(audio::EffectBus::Music) == doctest::Approx(0.5f));
    CHECK(lab.system->effect(audio::EffectBus::Music).preset.reverbLevel == doctest::Approx(0.4f));
    CHECK(share(audio::EffectBus::World) == doctest::Approx(0.25f));

    // Бой: команда в бою звучит, но после боя — эффекты карты.
    lab.sound.beginBattle({});
    lab.sound.setEffect(data::EffectTarget::All, {}, 0);
    CHECK(share(audio::EffectBus::World) == 0.0f);
    CHECK(lab.sound.effects()[2] == data::AcousticsSetting{"room", 25});
    lab.sound.endBattle();
    CHECK(share(audio::EffectBus::World) == doctest::Approx(0.25f));
    CHECK(share(audio::EffectBus::Music) == doctest::Approx(0.5f));

    // Снимок и загрузка; сохранение до M15c — без эффектов в снимке.
    const AudioSnapshot saved = lab.sound.snapshot();
    REQUIRE(saved.effects.has_value());
    CHECK((*saved.effects)[0] == data::AcousticsSetting{"cellar", 50});
    AudioLab other;
    other.sound.bindEffects(&system, true);
    other.sound.restore(saved);
    CHECK(other.sound.effects() == *saved.effects);
    CHECK(other.system->effect(audio::EffectBus::Music).share == doctest::Approx(0.5f));

    // Неизвестный пресет (удалён из проекта) — эффект снят.
    lab.sound.setEffect(data::EffectTarget::World, {"gone", 100}, 0);
    CHECK(share(audio::EffectBus::World) == 0.0f);

    // Выход на титул — эффекты сняты.
    lab.sound.leaveGame(30);
    CHECK(lab.system->stats().effects == 0);
    CHECK(lab.sound.effects() == EffectSettings{});

    // Возможность «Эффекты звука» выключена — акустика не действует.
    AudioLab off;
    off.sound.bindEffects(&system, false);
    off.sound.enterMap(data::AcousticsDef{"cave", 100}, 0);
    CHECK(off.system->stats().effects == 0);
}

TEST_CASE("Шины акустики карты (M15d, пункт 0): эффект только на отмеченных шинах") {
    AudioLab lab;
    data::AudioSystemDef system;
    system.acoustics = {.preset = "room", .share = 25, .world = false};
    lab.sound.bindEffects(&system, true);
    const auto share = [&](audio::EffectBus bus) { return lab.system->effect(bus).share; };

    // «Пещера» на всех шинах, потом погреб без эффекта на музыке: музыка затихает до прямого звука, фон и звуки мира —
    // с эхом.
    lab.sound.enterMap(data::AcousticsDef{"cave", 100}, 0);
    CHECK(lab.system->stats().effects == 3);
    lab.sound.enterMap(data::AcousticsDef{.preset = "cave", .share = 100, .music = false}, 0);
    CHECK(share(audio::EffectBus::Music) == 0.0f);
    CHECK(share(audio::EffectBus::Ambience) == doctest::Approx(1.0f));
    CHECK(share(audio::EffectBus::World) == doctest::Approx(1.0f));
    CHECK(lab.sound.effects() == EffectSettings{data::AcousticsSetting{}, data::AcousticsSetting{"cave", 100},
                                                data::AcousticsSetting{"cave", 100}});

    // Акустика проекта со снятой шиной: звуки мира без эффекта, музыка и фон — «Комната».
    lab.sound.enterMap(std::nullopt, 0);
    CHECK(share(audio::EffectBus::Music) == doctest::Approx(0.25f));
    CHECK(share(audio::EffectBus::Ambience) == doctest::Approx(0.25f));
    CHECK(share(audio::EffectBus::World) == 0.0f);
    CHECK(lab.sound.effects()[2] == data::AcousticsSetting{});

    // Все шины сняты — эффектов нет, как у карты «Без эффектов».
    lab.sound.enterMap(data::AcousticsDef{.preset = "cave", .music = false, .ambience = false, .world = false}, 0);
    CHECK(lab.system->stats().effects == 0);
    CHECK(lab.sound.effects() == EffectSettings{});
    CHECK_FALSE((data::AcousticsDef{.preset = "cave", .music = false, .ambience = false, .world = false}).active());
}

TEST_CASE("MIDI (M15d): SoundFont проекта и выключатель «MIDI» идут в систему звука") {
    const data::ProjectPaths paths = data::ProjectPaths::fromProjectFile(std::string(RCCFRG_DEMO_DIR) + "/game.rccfrg");
    const std::unique_ptr<audio::AudioSystem> system = audio::AudioSystem::create({.device = false, .offline = true});
    REQUIRE(system->available());
    GameAudio sound;
    sound.bind(system.get(), &paths);
    const auto play = [&] {
        sound.run({data::FadeMusicCommand{0}});
        sound.playMusic({"assets/audio/music/musicbox.mid"}, 0);
        return system->stats().midi;
    };
    CHECK(play() == 0); // SoundFont не задан — мелодия молчит
    sound.bindMidi("assets/audio/soundfonts/default.sf2", false);
    CHECK(play() == 0); // возможность выключена — SoundFont не задаётся
    sound.bindMidi("assets/audio/soundfonts/default.sf2", true);
    CHECK(play() == 1);
    CHECK(system->currentMusic() == paths.resolve("assets/audio/music/musicbox.mid"));
    sound.bindMidi("", true);
    CHECK(play() == 0);
}

TEST_CASE("Джингл в шагах логики (M16c): ожидание и событие JingleEnded — по длине файла, а не по потоку звука") {
    const data::ProjectPaths paths(std::string(RCCFRG_DEMO_DIR) + "/");
    std::unique_ptr<audio::AudioSystem> system = audio::AudioSystem::create({.device = false});
    GameAudio sound;
    sound.bind(system.get(), &paths);
    std::vector<std::string> ended;
    const core::Subscription subscription =
        core::events().subscribe<audio::JingleEnded>([&](const audio::JingleEnded& e) { ended.push_back(e.path); });

    // Длина — из файла (Ogg Vorbis): шагов — секунд × 60 вверх; вдвое выше — вдвое короче.
    const std::optional<std::vector<std::uint8_t>> bytes =
        core::readFile(paths.resolve("assets/audio/jingles/item.ogg"));
    REQUIRE(bytes);
    const std::optional<audio::SoundInfo> info = audio::probeSound(*bytes);
    REQUIRE(info);
    const int steps = static_cast<int>(std::ceil(info->seconds() * 60.0 - 1e-9));
    CHECK(sound.soundSteps("assets/audio/jingles/item.ogg") == steps);
    CHECK(sound.soundSteps("assets/audio/jingles/item.ogg", 2.0f) ==
          static_cast<int>(std::ceil(info->seconds() * 30.0 - 1e-9)));
    // MIDI — мелодия до конца дорожек.
    CHECK(sound.soundSteps("assets/audio/music/musicbox.mid") > 60);
    CHECK(sound.soundSteps("assets/audio/нет.ogg") == 0);

    // Без устройства джингл звучит для логики столько же шагов, сколько с ним.
    sound.playJingle({"assets/audio/jingles/item.ogg"}, false);
    CHECK_FALSE(system->jinglePlaying());
    for (int i = 1; i < steps; ++i) {
        REQUIRE(sound.jinglePlaying());
        sound.step();
    }
    core::events().dispatchQueued();
    CHECK(ended.empty());
    CHECK(sound.jinglePlaying());
    sound.step();
    CHECK_FALSE(sound.jinglePlaying());
    core::events().dispatchQueued();
    REQUIRE(ended.size() == 1);
    CHECK(ended[0] == "assets/audio/jingles/item.ogg");

    // Новый сменяет прежний без события о прежнем; выход на титул обрывает — событие сразу.
    sound.playJingle({"assets/audio/jingles/victory.ogg"}, false);
    sound.playJingle({"assets/audio/jingles/levelup.ogg"}, false);
    sound.step();
    sound.leaveGame(0);
    CHECK_FALSE(sound.jinglePlaying());
    core::events().dispatchQueued();
    REQUIRE(ended.size() == 2);
    CHECK(ended[1] == "assets/audio/jingles/levelup.ogg");

    // Файла нет — длина неизвестна: джингл сразу доиграл.
    sound.playJingle({"assets/audio/нет.ogg"}, false);
    CHECK_FALSE(sound.jinglePlaying());
    core::events().dispatchQueued();
    REQUIRE(ended.size() == 3);
}
