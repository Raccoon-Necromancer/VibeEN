#pragma once

// Звук игры со стороны логики (шаг M15a): что звучит — музыка, дорожки фона, запомненная музыка — в путях от корня
// проекта (для снимка сохранения), команды звука событий и переходы в бой и обратно. Живёт в MapContext:
// переживает переход между картами и бой. Звучит через audio::AudioSystem; без него (тесты, --no-audio без системы)
// состояние всё равно ведётся.
//
// Бой (как в MZ): музыка карты запоминается с местом, фон затихает; после боя музыка продолжается с того же места,
// фон возвращается. Музыка и фон из команд в бою (боевые события) не трогают того, что вернётся на карту.

#include <rccfrg/audio/audio.hpp>
#include <rccfrg/data/event.hpp>
#include <rccfrg/data/project.hpp>
#include <rccfrg/data/sound.hpp>
#include <rccfrg/data/sound_meta.hpp>

#include <array>
#include <optional>
#include <span>
#include <string>

namespace rccfrg::gameplay {

// Музыка, запомненная командой «Сохранить музыку» (одна на игру), и место в ней.
struct SavedMusic {
    data::SoundSetting music;
    double seconds = 0.0;

    friend bool operator==(const SavedMusic&, const SavedMusic&) = default;
};

using AmbienceTracks = std::array<data::SoundSetting, data::kAmbienceTracks>;

// Звук в снимке сохранения.
struct AudioSnapshot {
    data::SoundSetting music; // file пусто — тишина
    AmbienceTracks ambience; // file пусто — дорожка молчит
    std::optional<SavedMusic> savedMusic;

    friend bool operator==(const AudioSnapshot&, const AudioSnapshot&) = default;
};

class GameAudio {
public:
    // audio — nullptr: без звука; paths — корень проекта (пути данных → пути файлов). Живут дольше привязки.
    void bind(audio::AudioSystem* audio, const data::ProjectPaths* paths) noexcept;
    [[nodiscard]] audio::AudioSystem* system() const noexcept { return m_audio; }

    // Новая игра: ничего не запомнено (звучащее не трогается — его сменит карта).
    void reset();
    // Выход из игры на титул: фон и джингл затихают за fadeFrames, запомненное сброшено (reset). Музыку меняет титул.
    void leaveGame(int fadeFrames);

    // Музыка: пусто — затихает. Тот же файл не перезапускается.
    void playMusic(const data::SoundSetting& music, int fadeFrames);
    void fadeMusic(int fadeFrames);
    // Фон: track — 0…kAmbienceTracks-1; пусто — дорожка затихает. stopAmbience(-1) — все.
    void playAmbience(int track, const data::SoundSetting& sound, int fadeFrames);
    void stopAmbience(int track, int fadeFrames);
    // Фон карты при входе: дорожки по порядку, остальные затихают.
    void setAmbience(std::span<const data::SoundSetting> tracks, int fadeFrames);
    void playJingle(const data::SoundSetting& jingle, bool duck);
    [[nodiscard]] bool jinglePlaying() const;
    // Звук мира (высота — 50–200 %).
    void playSound(const data::SoundSetting& sound);
    void stopSounds();
    // «Сохранить музыку» и «Вернуть музыку» (как в MZ): музыка, которая звучит сейчас (и в бою), с местом.
    void saveMusic();
    void restoreMusic(int fadeFrames);

    // Команды звука событий M15a и "play-music", "play-sound": false — команда не о звуке.
    bool run(const data::EventCommand& command);

    // Бой поверх карты: battleMusic — музыка боя (пусто — играет прежняя).
    void beginBattle(const std::string& battleMusic);
    void endBattle();
    [[nodiscard]] bool inBattle() const noexcept { return m_battle.has_value(); }

    [[nodiscard]] const data::SoundSetting& music() const noexcept { return m_music; }
    [[nodiscard]] const AmbienceTracks& ambience() const noexcept { return m_ambience; }
    [[nodiscard]] const std::optional<SavedMusic>& savedMusic() const noexcept { return m_saved; }

    [[nodiscard]] AudioSnapshot snapshot() const;
    // Загрузка: звучит то, что звучало при сохранении.
    void restore(const AudioSnapshot& snapshot);

private:
    struct Battle {
        audio::MusicState music; // музыка карты с местом (путь — файла)
    };

    [[nodiscard]] std::string resolve(const std::string& file) const;
    [[nodiscard]] std::string relative(const std::string& path) const;
    void startMusic(const data::SoundSetting& music, int fadeFrames, double seconds);
    void startAmbience(int track, const data::SoundSetting& sound, int fadeFrames);

    audio::AudioSystem* m_audio = nullptr;
    const data::ProjectPaths* m_paths = nullptr;
    data::SoundSetting m_music;
    AmbienceTracks m_ambience;
    std::optional<SavedMusic> m_saved;
    std::optional<Battle> m_battle;
};

// Метаданные звука (M15b) → петля и громкость для модуля звука.
[[nodiscard]] audio::SoundTuning soundTuning(const data::SoundMeta& meta) noexcept;
// Поставщик метаданных для audio::AudioSystem::setTuningProvider: <звук>.meta.json рядом с файлом (из папки, APK или
// архива); нет файла — петля весь файл. Файл не разбирается — предупреждение в лог (его же показывает «Проверка»), звук
// играет без метаданных.
[[nodiscard]] audio::SoundTuningProvider soundTuningProvider();

// Проценты данных → параметры звука: громкость 0–1, высота 0,5–2, панорама −1…1.
[[nodiscard]] audio::SoundParams soundParams(const data::SoundSetting& sound) noexcept;
[[nodiscard]] float framesToSeconds(int frames) noexcept;

} // namespace rccfrg::gameplay
