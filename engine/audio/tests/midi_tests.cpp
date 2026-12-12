// Тесты MIDI (шаг M15d): разбор мелодии, CC111, темп, SoundFont и замена недостающих инструментов, синтез без
// выделений памяти, «догон» после перемотки, петля голоса музыки в графе без устройства.

#include <rccfrg/audio/audio.hpp>
#include <rccfrg/audio/midi.hpp>
#include <rccfrg/core/file.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <string>
#include <vector>

using namespace rccfrg::audio;

namespace {

std::vector<std::uint8_t> demoFile(const std::string& relative) {
    const std::optional<std::vector<std::uint8_t>> bytes =
        rccfrg::core::readFile(std::string(RCCFRG_TEST_AUDIO_DIR) + relative);
    REQUIRE(bytes.has_value());
    return *bytes;
}

std::vector<std::uint8_t> demoSoundFont() {
    return demoFile("/soundfonts/default.sf2");
}

// Мелодия MIDI формата 0 из событий (тик, байты): 480 тиков на четверть, темп 120 (по умолчанию) или свой в начале.
struct MidiEvent {
    std::uint32_t tick;
    std::vector<std::uint8_t> bytes;
};

std::vector<std::uint8_t> makeMidi(const std::vector<MidiEvent>& events, std::uint32_t endTick,
                                   std::uint32_t tempo = 0) {
    std::vector<std::uint8_t> track;
    const auto varlen = [&](std::uint32_t value) {
        std::vector<std::uint8_t> out{static_cast<std::uint8_t>(value & 0x7f)};
        while ((value >>= 7) != 0) {
            out.insert(out.begin(), static_cast<std::uint8_t>(0x80 | (value & 0x7f)));
        }
        track.insert(track.end(), out.begin(), out.end());
    };
    std::uint32_t now = 0;
    if (tempo != 0) {
        varlen(0);
        track.insert(track.end(), {0xff, 0x51, 0x03, static_cast<std::uint8_t>(tempo >> 16),
                                   static_cast<std::uint8_t>(tempo >> 8), static_cast<std::uint8_t>(tempo)});
    }
    for (const MidiEvent& event : events) {
        varlen(event.tick - now);
        now = event.tick;
        track.insert(track.end(), event.bytes.begin(), event.bytes.end());
    }
    varlen(endTick - now);
    track.insert(track.end(), {0xff, 0x2f, 0x00});
    std::vector<std::uint8_t> out{'M', 'T', 'h', 'd', 0, 0, 0, 6, 0, 0, 0, 1, 0x01, 0xe0, 'M', 'T', 'r', 'k'};
    const auto size = static_cast<std::uint32_t>(track.size());
    out.insert(out.end(), {static_cast<std::uint8_t>(size >> 24), static_cast<std::uint8_t>(size >> 16),
                           static_cast<std::uint8_t>(size >> 8), static_cast<std::uint8_t>(size)});
    out.insert(out.end(), track.begin(), track.end());
    return out;
}

double peak(const std::vector<float>& samples) {
    double top = 0.0;
    for (const float value : samples) {
        top = std::max(top, static_cast<double>(std::fabs(value)));
    }
    return top;
}

} // namespace

TEST_CASE("Мелодия шкатулки демо: темп, длина, метка CC111, инструменты (M15d)") {
    const std::vector<std::uint8_t> bytes = demoFile("/music/musicbox.mid");
    CHECK(isMidi(bytes));
    const auto song = MidiSong::parse(bytes);
    REQUIRE(song);
    const MidiInfo& info = song->info();
    CHECK(info.division == 480);
    // Десять тактов 3/4 по 1440 тиков, 100 ударов в минуту: 18 с.
    CHECK(info.ticks == 14400);
    CHECK(info.seconds() == doctest::Approx(18.0).epsilon(0.001));
    REQUIRE(info.loopTick.has_value());
    CHECK(*info.loopTick == 2880);
    REQUIRE(song->loopFrame().has_value());
    CHECK(static_cast<double>(*song->loopFrame()) / kMidiSampleRate == doctest::Approx(3.6).epsilon(0.001));
    CHECK(info.notes > 50);
    CHECK(info.channels == 1);
    CHECK(info.programs == std::vector<MidiProgram>{{0, 10}});
    CHECK(song->ticksToFrames(480) == 26460); // четверть — 0,6 с
    CHECK(song->framesToTicks(26460) == 480);
}

TEST_CASE("Темп MIDI: смена темпа, тики ↔ отсчёты, испорченный файл (M15d)") {
    // 120 ударов в минуту: четверть — 0,5 с; на тике 960 темп вдвое быстрее.
    const std::vector<std::uint8_t> bytes =
        makeMidi({{960, {0xff, 0x51, 0x03, 0x03, 0xd0, 0x90}}, {960, {0x90, 60, 100}}, {1440, {0x80, 60, 0}}}, 1920);
    const auto song = MidiSong::parse(bytes);
    REQUIRE(song);
    CHECK(song->ticksToFrames(960) == 44100);
    CHECK(song->ticksToFrames(1440) == 44100 + 11025);
    CHECK(song->framesToTicks(44100 + 11025) == 1440);
    CHECK(song->info().ticks == 1920);
    CHECK(song->length() == 44100 + 22050);
    CHECK_FALSE(song->info().loopTick.has_value());
    CHECK(song->info().programs == std::vector<MidiProgram>{{0, 0}});

    std::string error;
    CHECK_FALSE(MidiSong::parse(std::vector<std::uint8_t>{'O', 'g', 'g', 'S'}, &error));
    CHECK_FALSE(error.empty());
    std::vector<std::uint8_t> broken = bytes;
    broken.resize(20);
    CHECK_FALSE(MidiSong::parse(broken, &error));
}

TEST_CASE("SoundFont по умолчанию: 128 инструментов и ударные, замена недостающих (M15d)") {
    std::string error;
    const auto font = SoundFont::load(demoSoundFont(), &error);
    REQUIRE_MESSAGE(font, error);
    CHECK(font->presetCount() == 129);
    CHECK(font->has({0, 10}));
    CHECK(font->has({128, 0}));
    CHECK(font->presetName({0, 10}) == "Music Box");
    // Банка 5 нет — тот же номер банка 0; набора ударных 25 нет — набор 0.
    CHECK_FALSE(font->has({5, 10}));
    CHECK(font->presetName({5, 10}) == "Music Box");
    CHECK(font->presetName({128, 25}) == "Standard Kit");
    MidiInfo info;
    info.programs = {{0, 10}, {5, 10}, {128, 0}};
    CHECK(missingPrograms(info, *font) == std::vector<MidiProgram>{{5, 10}});

    CHECK_FALSE(SoundFont::load(std::vector<std::uint8_t>(64, 0), &error));
    CHECK_FALSE(error.empty());
}

TEST_CASE("Синтез: звук есть, память не выделяется, мелодия без петли кончается (M15d)") {
    const auto font = SoundFont::load(demoSoundFont());
    REQUIRE(font);
    const auto song = MidiSong::parse(makeMidi({{0, {0xc0, 0}}, {0, {0x90, 60, 110}}, {240, {0x80, 60, 0}}}, 480));
    REQUIRE(song);
    MidiSynth synth(font, song);
    REQUIRE(synth.ready());
    std::vector<float> out(std::size_t{4410} * 2);
    const std::size_t before = midiAllocations();
    CHECK(synth.render(out.data(), 4410) == 4410);
    CHECK(peak(out) > 0.05);
    synth.seek(0, false);
    synth.seek(10000, true);
    // Конец дорожек — 0,5 с, затем затухание ноты (не дольше kMidiTailSeconds) и конец.
    for (int i = 0; i < 100 && synth.render(out.data(), 4410) == 4410; ++i) {
    }
    CHECK(midiAllocations() == before);
    CHECK(synth.position() > song->length());
    CHECK(synth.position() <= song->length() + static_cast<std::uint64_t>(kMidiTailSeconds * kMidiSampleRate));
    CHECK(synth.render(out.data(), 4410) == 0);
}

TEST_CASE("Перемотка «догоняет» программу, громкость и звучащие ноты (M15d)") {
    const auto font = SoundFont::load(demoSoundFont());
    REQUIRE(font);
    // Канал 1: флейта (73) с громкостью 0 до тика 960; нота держится с 0 до 1440. Канал 2: орган (19), нота 0–240.
    const auto song = MidiSong::parse(makeMidi({{0, {0xc0, 73}},
                                                {0, {0xb0, 7, 127}},
                                                {0, {0x90, 72, 100}},
                                                {0, {0xc1, 19}},
                                                {0, {0x91, 48, 100}},
                                                {240, {0x81, 48, 0}},
                                                {960, {0xb0, 7, 0}},
                                                {1440, {0x80, 72, 0}}},
                                               1920));
    REQUIRE(song);
    MidiSynth synth(font, song);
    REQUIRE(synth.ready());
    std::vector<float> out(std::size_t{2205} * 2);
    // На 0,25 с (тик 240 — после отпускания органа): звучит только флейта — нота взята заново.
    synth.seek(song->ticksToFrames(480), false);
    CHECK(synth.activeVoices() == 1);
    synth.render(out.data(), 2205);
    CHECK(peak(out) > 0.02);
    // После тика 960 громкость канала — 0: нота держится, но не слышна.
    synth.seek(song->ticksToFrames(1200), false);
    synth.render(out.data(), 2205);
    CHECK(peak(out) < 1e-4);
    // Назад к началу — громкость снова полная.
    synth.seek(0, false);
    synth.render(out.data(), 2205);
    CHECK(peak(out) > 0.02);
}

TEST_CASE("Голос музыки MIDI в графе: петля с CC111, место для боя внутри петли, без SoundFont — тишина (M15d)") {
    auto audio = AudioSystem::create({.device = false, .offline = true});
    REQUIRE(audio->available());
    const std::filesystem::path dir = std::filesystem::temp_directory_path();
    const std::string midi = (dir / "rccfrg-midi-loop.mid").string();
    const std::string sf2 = (dir / "rccfrg-midi-loop.sf2").string();
    {
        // Две четверти вступления, метка CC111, четверть петли: 1,5 с, петля 1–1,5 с.
        const std::vector<std::uint8_t> bytes = makeMidi({{0, {0x90, 60, 100}},
                                                          {480, {0x80, 60, 0}},
                                                          {960, {0xb0, 111, 0}},
                                                          {960, {0x90, 64, 100}},
                                                          {1200, {0x80, 64, 0}}},
                                                         1440);
        std::ofstream(midi, std::ios::binary)
            .write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        const std::vector<std::uint8_t> font = demoSoundFont();
        std::ofstream(sf2, std::ios::binary)
            .write(reinterpret_cast<const char*>(font.data()), static_cast<std::streamsize>(font.size()));
    }
    std::vector<float> out(std::size_t{48000} * 2);

    // Без SoundFont мелодия не звучит.
    audio->playMusic(midi, 1.0f, 0.0f);
    CHECK(audio->stats().midi == 0);
    audio->stopMusic(0.0f);

    audio->setSoundFont(sf2);
    audio->playMusic(midi, 1.0f, 0.0f);
    CHECK(audio->stats().midi == 1);
    audio->render(out);
    CHECK(peak(out) > 0.01);
    audio->render(out); // 2 с: стык петли пройден
    audio->update();
    CHECK(audio->stats().musicLoops >= 1);
    const double seconds = audio->musicState().seconds;
    CHECK(seconds >= 1.0);
    CHECK(seconds < 1.5);

    // Продолжение «после боя» с места за концом петли — внутрь петли.
    audio->stopMusic(0.0f);
    audio->update();
    audio->resumeMusic({midi, 1.0f, 1.7}, 0.0f);
    audio->render(out);
    audio->update();
    CHECK(audio->musicState().seconds >= 1.0);
    CHECK(audio->musicState().seconds < 1.5);
    audio->stopMusic(0.0f);
    audio->update();
    std::filesystem::remove(midi);
    std::filesystem::remove(sf2);
}

TEST_CASE("Волна мелодии для «Ресурсов» (M15d)") {
    const std::vector<std::uint8_t> bytes = demoFile("/music/musicbox.mid");
    const std::optional<Waveform> wave = readMidiWaveform(bytes, demoSoundFont(), 64);
    REQUIRE(wave.has_value());
    CHECK(wave->info.sampleRate == kMidiSampleRate);
    CHECK(wave->info.channels == 2);
    CHECK(wave->info.seconds() == doctest::Approx(18.0).epsilon(0.001));
    REQUIRE(wave->high.size() == 64);
    CHECK(*std::max_element(wave->high.begin(), wave->high.end()) > 0.05f);
    CHECK_FALSE(readMidiWaveform(bytes, std::vector<std::uint8_t>(16, 0), 64));
}
