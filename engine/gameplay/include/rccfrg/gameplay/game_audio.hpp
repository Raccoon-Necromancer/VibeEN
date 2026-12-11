#pragma once

// Звук игры со стороны логики (шаг M15a): что звучит — музыка, дорожки фона, запомненная музыка — в путях от корня
// проекта (для снимка сохранения), команды звука событий и переходы в бой и обратно. Живёт в MapContext:
// переживает переход между картами и бой. Звучит через audio::AudioSystem; без него (тесты, --no-audio без системы)
// состояние всё равно ведётся.
//
// Бой (как в MZ): музыка карты запоминается с местом, фон затихает; после боя музыка продолжается с того же места,
// фон возвращается. Музыка и фон из команд в бою (боевые события) не трогают того, что вернётся на карту.
//
// Эффекты (M15c): акустика карты (или проекта) при входе, команда «Эффект звука» перекрывает её до перехода. Бой
// акустику не меняет (бой — там же, где герой); «Эффект звука» в бою — только до его конца.

#include <rccfrg/audio/audio.hpp>
#include <rccfrg/data/database.hpp>
#include <rccfrg/data/event.hpp>
#include <rccfrg/data/project.hpp>
#include <rccfrg/data/sound.hpp>
#include <rccfrg/data/sound_meta.hpp>

#include <array>
#include <map>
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
// Эффекты шин мира (M15c) по порядку audio::EffectBus: музыка, фон, звуки мира.
using EffectSettings = std::array<data::AcousticsSetting, audio::kEffectBusCount>;

// Звук в снимке сохранения.
struct AudioSnapshot {
    data::SoundSetting music; // file пусто — тишина
    AmbienceTracks ambience; // file пусто — дорожка молчит
    std::optional<SavedMusic> savedMusic;
    // Эффекты шин (M15c); nullopt — сохранение до M15c: после загрузки — акустика карты.
    std::optional<EffectSettings> effects;

    friend bool operator==(const AudioSnapshot&, const AudioSnapshot&) = default;
};

class GameAudio {
public:
    // audio — nullptr: без звука; paths — корень проекта (пути данных → пути файлов). Живут дольше привязки.
    void bind(audio::AudioSystem* audio, const data::ProjectPaths* paths) noexcept;
    // Эффекты (M15c): пресеты — из system (стандартные и свои; живёт дольше привязки), enabled — возможность «Эффекты
    // звука». Без привязки (nullptr) или с выключенной возможностью эффекты не ставятся.
    void bindEffects(const data::AudioSystemDef* system, bool enabled) noexcept;
    // MIDI (M15d): SoundFont проекта ("audio.soundFont", путь данных) — в систему звука; enabled — возможность «MIDI».
    // Выключена — SoundFont не задаётся, мелодии MIDI молчат.
    void bindMidi(const std::string& soundFont, bool enabled);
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
    // Джингл (M16c, решение 8 плана M16): звучит, пока не пройдёт столько шагов логики, сколько длится файл (у MIDI —
    // мелодия до конца дорожек) с его высотой, — а не пока его играет поток звука: ожидание конца джингла и событие
    // JingleEnded одинаковы на любой машине и без устройства вывода. Новый сменяет прежний (события о прежнем нет).
    void playJingle(const data::SoundSetting& jingle, bool duck);
    [[nodiscard]] bool jinglePlaying() const noexcept { return m_jingleSteps > 0; }
    // Шаг логики (плеер — раз в шаг игры): джингл доиграл — событие шины JingleEnded (в очередь).
    void step();
    // Длина звука в шагах логики (60 в секунду) при высоте pitch (1 — обычная): файл по пути данных (MIDI — мелодия до
    // конца дорожек). 0 — файла нет или формат не распознан. Длина файла запоминается.
    [[nodiscard]] int soundSteps(const std::string& file, float pitch = 1.0f);
    // Звук мира (высота — 50–200 %).
    void playSound(const data::SoundSetting& sound);
    void stopSounds();
    // «Сохранить музыку» и «Вернуть музыку» (как в MZ): музыка, которая звучит сейчас (и в бою), с местом.
    void saveMusic();
    void restoreMusic(int fadeFrames);
    // Эффект (M15c) на шинах target: пресет (пусто — снять) и доля; смена — за frames шагов. Неизвестный пресет —
    // предупреждение в лог, эффект снимается.
    void setEffect(data::EffectTarget target, const data::AcousticsSetting& effect, int frames);
    // Вход на карту (M15c): её акустика, у карты нет — проекта ("audio.acoustics"). Шины без отметки (M15d, пункт 0) —
    // без эффекта.
    void enterMap(const std::optional<data::AcousticsDef>& acoustics, int frames);
    [[nodiscard]] const EffectSettings& effects() const noexcept { return m_effects; }
    // Пресет есть у проекта (стандартный или свой); пресеты не привязаны — любой.
    [[nodiscard]] bool knowsEffect(std::string_view preset) const noexcept {
        return m_system == nullptr || m_system->effectPreset(preset) != nullptr;
    }

    // Команды звука событий M15a, "audio-effect" (M15c) и "play-music", "play-sound": false — команда не о звуке.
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
    // Эффект шины bus в системе звука (без запоминания).
    void applyEffect(audio::EffectBus bus, const data::AcousticsSetting& effect, int frames);
    // Эффект на шинах buses (по порядку audio::EffectBus) — с запоминанием и строкой лога.
    void setEffectOn(const std::array<bool, audio::kEffectBusCount>& buses, const data::AcousticsSetting& effect,
                     int frames);

    audio::AudioSystem* m_audio = nullptr;
    const data::ProjectPaths* m_paths = nullptr;
    data::SoundSetting m_music;
    AmbienceTracks m_ambience;
    std::optional<SavedMusic> m_saved;
    std::optional<Battle> m_battle;
    const data::AudioSystemDef* m_system = nullptr;
    bool m_effectsEnabled = true;
    bool m_midiOffLogged = false;
    EffectSettings m_effects;
    // Джингл (M16c): путь данных и сколько шагов логики он ещё звучит; длины файлов в секундах (по пути данных).
    std::string m_jingle;
    int m_jingleSteps = 0;
    std::map<std::string, double, std::less<>> m_lengths;
};

// Пресет данных (проценты, мс) → параметры цепочки эффектов (audio/effects.hpp).
[[nodiscard]] audio::EffectPreset effectPreset(const data::EffectPresetDef& def) noexcept;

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
