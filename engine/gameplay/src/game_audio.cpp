#include <rccfrg/gameplay/game_audio.hpp>

#include <rccfrg/audio/decode.hpp>
#include <rccfrg/audio/midi.hpp>
#include <rccfrg/core/event_bus.hpp>
#include <rccfrg/core/file.hpp>
#include <rccfrg/core/log.hpp>

#include <cmath>
#include <type_traits>
#include <utility>
#include <variant>

namespace rccfrg::gameplay {

audio::SoundParams soundParams(const data::SoundSetting& sound) noexcept {
    return {static_cast<float>(sound.volume) / 100.0f, static_cast<float>(sound.pitch) / 100.0f,
            static_cast<float>(sound.pan) / 100.0f};
}

audio::SoundTuning soundTuning(const data::SoundMeta& meta) noexcept {
    audio::SoundTuning tuning;
    if (meta.loop) {
        tuning.loopStart = static_cast<std::uint64_t>(meta.loop->start);
        tuning.loopLength = static_cast<std::uint64_t>(meta.loop->length);
    }
    tuning.volume = static_cast<float>(meta.volume) / 100.0f;
    return tuning;
}

audio::SoundTuningProvider soundTuningProvider() {
    return [](const std::string& path) {
        const std::string metaPath = data::soundMetaPath(path);
        std::string error;
        const std::optional<std::vector<std::uint8_t>> bytes = core::readFile(metaPath, error);
        if (!bytes) {
            return audio::SoundTuning{}; // метаданных нет — обычный случай
        }
        const data::LoadResult<data::SoundMeta> meta = data::parseSoundMeta(*bytes, metaPath);
        if (!meta) {
            RCCFRG_LOG_WARN("audio", "%s — звук без метаданных", meta.error.c_str());
            return audio::SoundTuning{};
        }
        return soundTuning(*meta.value);
    };
}

audio::EffectPreset effectPreset(const data::EffectPresetDef& def) noexcept {
    const auto percent = [](int value) { return static_cast<float>(value) / 100.0f; };
    audio::EffectPreset preset;
    preset.highpass = static_cast<float>(def.highpass);
    preset.lowpass = static_cast<float>(def.lowpass);
    preset.eqFrequency = static_cast<float>(def.eqFrequency);
    preset.eqGain = static_cast<float>(def.eqGain);
    preset.eqQ = static_cast<float>(def.eqQ);
    preset.echoDelay = static_cast<float>(def.echoDelay) / 1000.0f;
    preset.echoFeedback = percent(def.echoFeedback);
    preset.echoLevel = percent(def.echoLevel);
    preset.reverbSize = percent(def.reverbSize);
    preset.reverbDamping = percent(def.reverbDamping);
    preset.reverbWidth = percent(def.reverbWidth);
    preset.reverbLevel = percent(def.reverbLevel);
    preset.dry = percent(def.dry);
    return preset;
}

float framesToSeconds(int frames) noexcept {
    return static_cast<float>(frames) / 60.0f;
}

void GameAudio::bind(audio::AudioSystem* audio, const data::ProjectPaths* paths) noexcept {
    m_audio = audio;
    m_paths = paths;
}

void GameAudio::bindMidi(const std::string& soundFont, bool enabled) {
    if (m_audio == nullptr) {
        return;
    }
    if (!enabled && !soundFont.empty() && !std::exchange(m_midiOffLogged, true)) {
        RCCFRG_LOG_INFO("audio", "MIDI выключен (\"features\" файла проекта): мелодии MIDI не звучат");
    }
    m_audio->setSoundFont(enabled && !soundFont.empty() ? resolve(soundFont) : std::string());
}

void GameAudio::bindEffects(const data::AudioSystemDef* system, bool enabled) noexcept {
    m_system = system;
    m_effectsEnabled = enabled;
}

std::string GameAudio::resolve(const std::string& file) const {
    if (file.empty() || m_paths == nullptr) {
        return file;
    }
    return m_paths->resolve(file);
}

std::string GameAudio::relative(const std::string& path) const {
    if (m_paths != nullptr && !m_paths->root().empty() && path.starts_with(m_paths->root())) {
        return path.substr(m_paths->root().size());
    }
    return path;
}

void GameAudio::reset() {
    m_music = {};
    m_ambience = {};
    m_saved.reset();
    m_battle.reset();
    m_effects = {};
}

void GameAudio::leaveGame(int fadeFrames) {
    if (m_jingleSteps > 0) {
        m_jingleSteps = 0;
        core::events().enqueue(audio::JingleEnded{std::exchange(m_jingle, {})}); // оборван (M16c)
    }
    if (m_audio != nullptr) {
        m_audio->stopAmbience(-1, framesToSeconds(fadeFrames));
        m_audio->stopJingle(framesToSeconds(fadeFrames));
        // Титул — без эффектов: эхо погреба не остаётся на музыке титула (M15c).
        for (int bus = 0; bus < audio::kEffectBusCount; ++bus) {
            applyEffect(static_cast<audio::EffectBus>(bus), {}, fadeFrames);
        }
    }
    reset();
}

void GameAudio::startMusic(const data::SoundSetting& music, int fadeFrames, double seconds) {
    if (m_audio == nullptr) {
        return;
    }
    if (music.file.empty()) {
        m_audio->stopMusic(framesToSeconds(fadeFrames));
        return;
    }
    const audio::SoundParams params = soundParams(music);
    m_audio->resumeMusic({resolve(music.file), params.volume, seconds, params.pitch, params.pan},
                         framesToSeconds(fadeFrames));
}

void GameAudio::playMusic(const data::SoundSetting& music, int fadeFrames) {
    if (!inBattle()) {
        m_music = music;
    }
    startMusic(music, fadeFrames, 0.0);
}

void GameAudio::fadeMusic(int fadeFrames) {
    playMusic({}, fadeFrames);
}

void GameAudio::startAmbience(int track, const data::SoundSetting& sound, int fadeFrames) {
    if (m_audio != nullptr) {
        m_audio->playAmbience(track, resolve(sound.file), soundParams(sound), framesToSeconds(fadeFrames));
    }
}

void GameAudio::playAmbience(int track, const data::SoundSetting& sound, int fadeFrames) {
    if (track < 0 || track >= data::kAmbienceTracks) {
        RCCFRG_LOG_WARN("audio", "Дорожки фона %d нет (есть 1–%d)", track + 1, data::kAmbienceTracks);
        return;
    }
    if (!inBattle()) {
        m_ambience[static_cast<std::size_t>(track)] = sound;
    }
    startAmbience(track, sound, fadeFrames);
}

void GameAudio::stopAmbience(int track, int fadeFrames) {
    for (int i = 0; i < data::kAmbienceTracks; ++i) {
        if (track < 0 || i == track) {
            playAmbience(i, {}, fadeFrames);
        }
    }
}

void GameAudio::setAmbience(std::span<const data::SoundSetting> tracks, int fadeFrames) {
    for (int i = 0; i < data::kAmbienceTracks; ++i) {
        const auto index = static_cast<std::size_t>(i);
        playAmbience(i, index < tracks.size() ? tracks[index] : data::SoundSetting{}, fadeFrames);
    }
}

void GameAudio::playJingle(const data::SoundSetting& jingle, bool duck) {
    if (jingle.file.empty()) {
        return;
    }
    if (m_audio != nullptr) {
        m_audio->playJingle(resolve(jingle.file), soundParams(jingle),
                            duck ? audio::JingleMode::Duck : audio::JingleMode::Pause);
    }
    m_jingle = jingle.file;
    m_jingleSteps = soundSteps(jingle.file, soundParams(jingle).pitch);
    if (m_jingleSteps <= 0) {
        // Длины нет (файла нет, формат не распознан) — джингл сразу доиграл, как без звука.
        m_jingleSteps = 0;
        core::events().enqueue(audio::JingleEnded{std::exchange(m_jingle, {})});
    }
}

void GameAudio::step() {
    if (m_jingleSteps <= 0) {
        return;
    }
    --m_jingleSteps;
    if (m_jingleSteps == 0) {
        core::events().enqueue(audio::JingleEnded{std::exchange(m_jingle, {})});
    }
}

int GameAudio::soundSteps(const std::string& file, float pitch) {
    if (file.empty()) {
        return 0;
    }
    auto it = m_lengths.find(file);
    if (it == m_lengths.end()) {
        double seconds = 0.0;
        if (const std::optional<std::vector<std::uint8_t>> bytes = core::readFile(resolve(file))) {
            if (audio::isMidi(*bytes)) {
                if (const std::shared_ptr<const audio::MidiSong> song = audio::MidiSong::parse(*bytes)) {
                    seconds = song->info().seconds();
                }
            } else if (const std::optional<audio::SoundInfo> info = audio::probeSound(*bytes)) {
                seconds = info->seconds();
            }
        }
        if (seconds <= 0.0) {
            RCCFRG_LOG_WARN("audio", "Длина звука %s неизвестна — он не ждётся", file.c_str());
        }
        it = m_lengths.emplace(file, seconds).first;
    }
    const double rate = pitch > 0.0f ? static_cast<double>(pitch) : 1.0;
    return static_cast<int>(std::ceil(it->second / rate * 60.0 - 1e-9));
}

void GameAudio::playSound(const data::SoundSetting& sound) {
    if (m_audio != nullptr && !sound.file.empty()) {
        const audio::SoundParams params = soundParams(sound);
        m_audio->playSound(resolve(sound.file), params.volume, params.pitch, params.pan);
    }
}

void GameAudio::stopSounds() {
    if (m_audio != nullptr) {
        m_audio->stopSounds();
    }
}

void GameAudio::saveMusic() {
    if (m_audio == nullptr) {
        m_saved = SavedMusic{m_music, 0.0};
        return;
    }
    const audio::MusicState state = m_audio->musicState();
    if (state.path.empty()) {
        m_saved = SavedMusic{};
        return;
    }
    data::SoundSetting music;
    music.file = relative(state.path);
    music.volume = static_cast<int>(std::lround(state.volume * 100.0f));
    music.pitch = static_cast<int>(std::lround(state.pitch * 100.0f));
    music.pan = static_cast<int>(std::lround(state.pan * 100.0f));
    m_saved = SavedMusic{std::move(music), state.seconds};
    RCCFRG_LOG_INFO("audio", "Музыка %s запомнена на %.2f с", m_saved->music.file.c_str(), m_saved->seconds);
}

void GameAudio::restoreMusic(int fadeFrames) {
    if (!m_saved) {
        RCCFRG_LOG_INFO("audio", "«Вернуть музыку»: музыку не запоминали");
        return;
    }
    if (!inBattle()) {
        m_music = m_saved->music;
    }
    startMusic(m_saved->music, fadeFrames, m_saved->seconds);
}

void GameAudio::applyEffect(audio::EffectBus bus, const data::AcousticsSetting& effect, int frames) {
    if (m_audio == nullptr) {
        return;
    }
    const audio::EffectState current = m_audio->effect(bus);
    const data::EffectPresetDef* def =
        m_effectsEnabled && m_system != nullptr && effect.active() ? m_system->effectPreset(effect.preset) : nullptr;
    if (def == nullptr) {
        if (effect.active() && m_effectsEnabled && m_system != nullptr) {
            RCCFRG_LOG_WARN("audio", "Пресета эффектов «%s» нет: звук без эффекта", effect.preset.c_str());
        }
        if (current.share > 0.0f) {
            // Снять: пресет прежний — его хвост затихает вместе с долей.
            m_audio->setEffect(bus, current.preset, 0.0f, framesToSeconds(frames));
        }
        return;
    }
    const audio::EffectState target{effectPreset(*def), static_cast<float>(effect.share) / 100.0f};
    if (target != current) {
        m_audio->setEffect(bus, target.preset, target.share, framesToSeconds(frames));
    }
}

void GameAudio::setEffect(data::EffectTarget target, const data::AcousticsSetting& effect, int frames) {
    std::array<bool, audio::kEffectBusCount> buses{};
    for (int bus = 0; bus < audio::kEffectBusCount; ++bus) {
        buses[static_cast<std::size_t>(bus)] = target == data::EffectTarget::All || static_cast<int>(target) == bus + 1;
    }
    setEffectOn(buses, effect, frames);
}

void GameAudio::setEffectOn(const std::array<bool, audio::kEffectBusCount>& buses, const data::AcousticsSetting& effect,
                            int frames) {
    static constexpr const char* kNames[] = {"музыка", "фон", "звуки мира"};
    std::string names;
    for (int bus = 0; bus < audio::kEffectBusCount; ++bus) {
        if (!buses[static_cast<std::size_t>(bus)]) {
            continue;
        }
        if (!inBattle()) {
            m_effects[static_cast<std::size_t>(bus)] = effect;
        }
        applyEffect(static_cast<audio::EffectBus>(bus), effect, frames);
        names += (names.empty() ? "" : ", ") + std::string(kNames[bus]);
    }
    if (!m_effectsEnabled || names.empty()) {
        return;
    }
    if (effect.active()) {
        RCCFRG_LOG_INFO("audio", "Акустика «%s», доля %d %%: %s", effect.preset.c_str(), effect.share, names.c_str());
    } else {
        RCCFRG_LOG_INFO("audio", "Акустика снята: %s", names.c_str());
    }
}

void GameAudio::enterMap(const std::optional<data::AcousticsDef>& acoustics, int frames) {
    const data::AcousticsDef& def =
        acoustics ? *acoustics : (m_system != nullptr ? m_system->acoustics : data::AcousticsDef{});
    const data::AcousticsSetting effect = def.preset.empty() ? data::AcousticsSetting{} : def.setting();
    // Шины с отметкой — акустика, без отметки — без эффекта (M15d, пункт 0).
    std::array<bool, audio::kEffectBusCount> covered{};
    std::array<bool, audio::kEffectBusCount> changed{};
    std::array<bool, audio::kEffectBusCount> cleared{};
    for (int bus = 0; bus < audio::kEffectBusCount; ++bus) {
        const auto index = static_cast<std::size_t>(bus);
        covered[index] = def.covers(static_cast<data::EffectTarget>(bus + 1));
        const data::AcousticsSetting wanted = covered[index] ? effect : data::AcousticsSetting{};
        // Та же акустика — ничего не меняется (и в лог не пишется).
        if (wanted == m_effects[index]) {
            continue;
        }
        (covered[index] ? changed : cleared)[index] = true;
    }
    // Есть что менять у шин с отметкой — строка про все отмеченные (как при входе на карту без снятых шин).
    if (changed != std::array<bool, audio::kEffectBusCount>{}) {
        setEffectOn(covered, effect, frames);
    }
    if (cleared != std::array<bool, audio::kEffectBusCount>{}) {
        setEffectOn(cleared, data::AcousticsSetting{}, frames);
    }
}

bool GameAudio::run(const data::EventCommand& command) {
    return std::visit(
        [this](const auto& cmd) {
            using T = std::decay_t<decltype(cmd)>;
            if constexpr (std::is_same_v<T, data::PlayMusicCommand>) {
                playMusic({cmd.file, cmd.volume, cmd.pitch, cmd.pan}, cmd.fadeFrames);
                return true;
            } else if constexpr (std::is_same_v<T, data::PlaySoundCommand>) {
                playSound({cmd.file, cmd.volume, cmd.pitch, cmd.pan});
                return true;
            } else if constexpr (std::is_same_v<T, data::PlayAmbienceCommand>) {
                playAmbience(cmd.track - 1, cmd.sound, cmd.fadeFrames);
                return true;
            } else if constexpr (std::is_same_v<T, data::StopAmbienceCommand>) {
                stopAmbience(cmd.track - 1, cmd.fadeFrames);
                return true;
            } else if constexpr (std::is_same_v<T, data::PlayJingleCommand>) {
                playJingle(cmd.sound, cmd.duck);
                return true;
            } else if constexpr (std::is_same_v<T, data::FadeMusicCommand>) {
                fadeMusic(cmd.fadeFrames);
                return true;
            } else if constexpr (std::is_same_v<T, data::SaveMusicCommand>) {
                saveMusic();
                return true;
            } else if constexpr (std::is_same_v<T, data::RestoreMusicCommand>) {
                restoreMusic(cmd.fadeFrames);
                return true;
            } else if constexpr (std::is_same_v<T, data::StopSoundsCommand>) {
                stopSounds();
                return true;
            } else if constexpr (std::is_same_v<T, data::AudioEffectCommand>) {
                setEffect(cmd.bus, cmd.effect, cmd.frames);
                return true;
            } else {
                return false;
            }
        },
        command.body);
}

void GameAudio::beginBattle(const std::string& battleMusic) {
    Battle battle;
    if (m_audio != nullptr) {
        battle.music = m_audio->musicState();
        if (!battleMusic.empty()) {
            m_audio->playMusic(resolve(battleMusic), 1.0f, 0.2f);
        }
        m_audio->stopAmbience(-1, 0.5f);
    }
    m_battle = std::move(battle);
}

void GameAudio::endBattle() {
    if (!m_battle) {
        return;
    }
    const Battle battle = std::move(*m_battle);
    m_battle.reset();
    if (m_audio == nullptr) {
        return;
    }
    // Музыка карты — с того места, где её прервал бой; фон — тот, что был; эффекты — карты (если бой их менял).
    m_audio->resumeMusic(battle.music, 1.0f);
    for (int i = 0; i < data::kAmbienceTracks; ++i) {
        startAmbience(i, m_ambience[static_cast<std::size_t>(i)], 60);
    }
    for (int bus = 0; bus < audio::kEffectBusCount; ++bus) {
        applyEffect(static_cast<audio::EffectBus>(bus), m_effects[static_cast<std::size_t>(bus)], 30);
    }
}

AudioSnapshot GameAudio::snapshot() const {
    return {m_music, m_ambience, m_saved, m_effects};
}

void GameAudio::restore(const AudioSnapshot& snapshot) {
    m_battle.reset();
    m_saved = snapshot.savedMusic;
    playMusic(snapshot.music, 60);
    for (int i = 0; i < data::kAmbienceTracks; ++i) {
        playAmbience(i, snapshot.ambience[static_cast<std::size_t>(i)], 60);
    }
    if (snapshot.effects) {
        m_effects = *snapshot.effects;
        for (int bus = 0; bus < audio::kEffectBusCount; ++bus) {
            applyEffect(static_cast<audio::EffectBus>(bus), m_effects[static_cast<std::size_t>(bus)], 0);
        }
    }
}

} // namespace rccfrg::gameplay
