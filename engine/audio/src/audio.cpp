#include <rccfrg/audio/audio.hpp>
#include <rccfrg/audio/decode.hpp>
#include <rccfrg/audio/midi.hpp>

#include <rccfrg/core/event_bus.hpp>
#include <rccfrg/core/file.hpp>
#include <rccfrg/core/log.hpp>
#include <rccfrg/core/pool.hpp>
#include <rccfrg/core/resources.hpp>

#include <miniaudio.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <map>
#include <set>
#include <utility>
#include <vector>

namespace rccfrg::audio {

namespace {

using Bytes = std::shared_ptr<const std::vector<std::uint8_t>>;

ma_uint64 milliseconds(float seconds) {
    return static_cast<ma_uint64>(std::max(0.0f, seconds) * 1000.0f);
}

// Источник данных miniaudio для голоса (M7a, петля — M15b): декодер с позицией в атомарной переменной и своя петля.
// Декодер — любой источник данных miniaudio: ma_decoder файла или синтезатор мелодии MIDI (MidiSource, M15d).
//
// Позицию музыки (musicState) спрашивает главный поток, а сам декодер её меняет в потоке звука: чтение напрямую из
// декодера — гонка (TSan). Поэтому место в треке — атомарный cursor.
//
// Петля (решение 8 плана M15): у музыки и фона отрезок [loopStart, loopEnd) крутится сам, без зацикливания miniaudio:
// на конце петли чтение продолжается с её начала в том же буфере вывода — стык без щели. Перемотка stb_vorbis на
// середину файла дорогая (поиск страницы и разбор пакетов) и в потоке звука на телефоне дала бы провал. Поэтому у петли
// со вступлением (loopStart > 0) есть второй декодер, заранее стоящий на начале петли: на стыке поток звука лишь
// меняет декодеры местами, а прежний перематывает главный поток (serviceSpare, раз в кадр) — к следующему стыку он
// снова готов. Кто владеет запасным декодером, решает атомарный spare: «перемотать i» — главный поток, «i готов» —
// поток звука (передача с release/acquire). Петля короче кадра или запасной не готов — перемотка в потоке звука.
enum : std::uint8_t { kSpareNone = 0, kSpareSeek0, kSpareSeek1, kSpareReady0, kSpareReady1 };

struct VoiceSource {
    ma_data_source_base base{}; // первым: miniaudio приводит адрес источника к ma_data_source_base
    std::array<ma_data_source*, 2> decoders{nullptr, nullptr}; // второй — запасной (петля со вступлением)
    ma_uint32 channels = 1;
    ma_uint64 length = 0; // отсчётов в файле; 0 — неизвестно
    bool loop = false; // крутить петлю (музыка, фон)
    ma_uint64 loopStart = 0; // после запуска не меняется
    // Поток звука (после запуска голоса — только он):
    int active = 0; // декодер, из которого идёт чтение
    ma_uint64 loopEnd = 0; // конец петли (не включая); конец файла раньше — loopEnd = конец файла
    ma_uint64 position = 0; // место в файле
    // Главный поток читает:
    std::atomic<ma_uint64> cursor{0};
    std::atomic<std::uint8_t> spare{kSpareNone};
    std::atomic<std::uint32_t> wraps{0}; // сколько раз прошли стык петли
    // Панорама голоса (M15b): miniaudio хранит её не атомарно и читает в потоке звука каждый буфер, поэтому её меняет
    // только поток звука — в начале sourceRead берёт новую из pan (kNoPan — нового значения нет). Источник на карте
    // меняет панораму каждый шаг, пока звучит: из главного потока это была гонка (нашёл ThreadSanitizer).
    ma_panner* panner = nullptr;
    std::atomic<float> pan{2.0f};
};

constexpr float kNoPan = 2.0f; // вне −1…1

VoiceSource& sourceOf(ma_data_source* data) {
    return *static_cast<VoiceSource*>(data);
}

// Место петли для отсчёта frame: за концом петли — внутрь неё (продолжение после боя, «Вернуть музыку»).
ma_uint64 intoLoop(const VoiceSource& source, ma_uint64 frame) {
    if (source.loop && source.loopEnd > source.loopStart && frame >= source.loopEnd) {
        return source.loopStart + (frame - source.loopStart) % (source.loopEnd - source.loopStart);
    }
    if (source.length > 0 && frame >= source.length) {
        return source.loop ? frame % source.length : source.length;
    }
    return frame;
}

// Стык петли (поток звука): запасной декодер готов — меняемся с ним, иначе перематываем свой.
void wrapLoop(VoiceSource& source) {
    const std::uint8_t spare = source.spare.load(std::memory_order_acquire);
    if ((spare == kSpareReady0 && source.active == 1) || (spare == kSpareReady1 && source.active == 0)) {
        const int old = source.active;
        source.active = 1 - old;
        source.spare.store(old == 0 ? kSpareSeek0 : kSpareSeek1, std::memory_order_release);
    } else {
        ma_data_source_seek_to_pcm_frame(source.decoders[static_cast<std::size_t>(source.active)], source.loopStart);
    }
    source.position = source.loopStart;
    source.wraps.fetch_add(1, std::memory_order_relaxed);
}

ma_result sourceRead(ma_data_source* data, void* out, ma_uint64 count, ma_uint64* read) {
    VoiceSource& source = sourceOf(data);
    if (const float pan = source.pan.exchange(kNoPan, std::memory_order_acq_rel); pan != kNoPan && source.panner) {
        ma_panner_set_pan(source.panner, pan); // miniaudio панорамирует уже прочитанное — этот же буфер
    }
    auto* bytes = static_cast<std::uint8_t*>(out);
    const std::size_t frameBytes = source.channels * sizeof(float);
    ma_uint64 total = 0;
    int emptyReads = 0;
    while (total < count) {
        ma_uint64 want = count - total;
        if (source.loop) {
            if (source.position >= source.loopEnd) {
                wrapLoop(source);
            }
            want = std::min(want, source.loopEnd - source.position);
        }
        ma_uint64 got = 0;
        ma_data_source_read_pcm_frames(source.decoders[static_cast<std::size_t>(source.active)],
                                       bytes + total * frameBytes, want, &got);
        total += got;
        source.position += got;
        if (got < want) {
            // Конец файла раньше конца петли (или петли нет).
            if (!source.loop || (got == 0 && ++emptyReads > 1)) {
                break; // без петли — звук кончился; петля за концом пустого файла — тишина
            }
            source.loopEnd = std::max(source.position, source.loopStart + 1);
        }
    }
    source.cursor.store(source.position, std::memory_order_relaxed);
    if (read != nullptr) {
        *read = total;
    }
    return total == 0 && count > 0 ? MA_AT_END : MA_SUCCESS;
}

ma_result sourceSeek(ma_data_source* data, ma_uint64 frame) {
    VoiceSource& source = sourceOf(data);
    frame = intoLoop(source, frame);
    const ma_result result =
        ma_data_source_seek_to_pcm_frame(source.decoders[static_cast<std::size_t>(source.active)], frame);
    if (result == MA_SUCCESS) {
        source.position = frame;
        source.cursor.store(frame, std::memory_order_relaxed);
    }
    return result;
}

ma_result sourceFormat(ma_data_source* data, ma_format* format, ma_uint32* channels, ma_uint32* sampleRate,
                       ma_channel* channelMap, size_t channelMapCap) {
    // Формат у декодеров одинаковый и после создания не меняется: спрашиваем первый.
    return ma_data_source_get_data_format(sourceOf(data).decoders[0], format, channels, sampleRate, channelMap,
                                          channelMapCap);
}

ma_result sourceCursor(ma_data_source* data, ma_uint64* cursor) {
    *cursor = sourceOf(data).cursor.load(std::memory_order_relaxed);
    return MA_SUCCESS;
}

ma_result sourceLength(ma_data_source* data, ma_uint64* length) {
    // Длина запомнена при создании: спрашивать декодер, который читает поток звука, — гонка.
    *length = sourceOf(data).length;
    return *length > 0 ? MA_SUCCESS : MA_NOT_IMPLEMENTED;
}

const ma_data_source_vtable kVoiceSource = {sourceRead, sourceSeek, sourceFormat, sourceCursor, sourceLength,
                                            nullptr,    0};

// Мелодия MIDI как источник данных miniaudio (M15d): синтезатор в потоке звука — стерео, kMidiSampleRate. Читает и
// перематывает его только поток звука (голос — VoiceSource поверх него). Перемотка назад — стык петли (с метки CC111
// или из метаданных): прежние ноты затихают сами; вперёд (продолжение после боя — у нового голоса) — обрываются.
struct MidiSource {
    ma_data_source_base base{}; // первым: miniaudio приводит адрес источника к ma_data_source_base
    std::unique_ptr<MidiSynth> synth;
};

MidiSynth& synthOf(ma_data_source* data) {
    return *static_cast<MidiSource*>(data)->synth;
}

ma_result midiRead(ma_data_source* data, void* out, ma_uint64 count, ma_uint64* read) {
    const std::uint64_t got = synthOf(data).render(static_cast<float*>(out), count);
    if (read != nullptr) {
        *read = got;
    }
    return got == 0 && count > 0 ? MA_AT_END : MA_SUCCESS;
}

ma_result midiSeek(ma_data_source* data, ma_uint64 frame) {
    MidiSynth& synth = synthOf(data);
    synth.seek(frame, frame < synth.position());
    return MA_SUCCESS;
}

ma_result midiFormat(ma_data_source*, ma_format* format, ma_uint32* channels, ma_uint32* sampleRate,
                     ma_channel* channelMap, size_t channelMapCap) {
    if (format != nullptr) {
        *format = ma_format_f32;
    }
    if (channels != nullptr) {
        *channels = 2;
    }
    if (sampleRate != nullptr) {
        *sampleRate = kMidiSampleRate;
    }
    ma_channel_map_init_standard(ma_standard_channel_map_default, channelMap, channelMapCap, 2);
    return MA_SUCCESS;
}

ma_result midiCursor(ma_data_source* data, ma_uint64* cursor) {
    *cursor = synthOf(data).position();
    return MA_SUCCESS;
}

ma_result midiLength(ma_data_source* data, ma_uint64* length) {
    *length = synthOf(data).length();
    return MA_SUCCESS;
}

const ma_data_source_vtable kMidiSource = {midiRead, midiSeek, midiFormat, midiCursor, midiLength, nullptr, 0};

// Звук, который сейчас играет: байты файла, декодеры из памяти (второй — запасной у петли со вступлением) и сам звук
// miniaudio. Адрес не должен меняться (miniaudio хранит указатели): голос живёт в блоке пула (M12d) — звук без
// выделения памяти.
struct Voice {
    Bytes bytes;
    ma_decoder decoder{};
    ma_decoder spareDecoder{};
    VoiceSource source;
    MidiSource midi; // мелодия MIDI (M15d) вместо декодеров
    ma_sound sound{};
    float gain = 1.0f; // громкость по умолчанию из метаданных звука (M15b)
    bool midiReady = false;
    bool decoderReady = false;
    bool spareReady = false;
    bool sourceReady = false;
    bool soundReady = false;

    Voice() = default;
    Voice(const Voice&) = delete;
    Voice& operator=(const Voice&) = delete;
    ~Voice() {
        if (soundReady) {
            ma_sound_uninit(&sound);
        }
        if (sourceReady) {
            ma_data_source_uninit(&source.base);
        }
        if (spareReady) {
            ma_decoder_uninit(&spareDecoder);
        }
        if (decoderReady) {
            ma_decoder_uninit(&decoder);
        }
        if (midiReady) {
            ma_data_source_uninit(&midi.base);
        }
    }
};

// Главный поток, раз в кадр: запасной декодер петли, который поток звука отдал после стыка, — снова на начало петли.
void serviceSpare(VoiceSource& source) {
    const std::uint8_t spare = source.spare.load(std::memory_order_acquire);
    if (spare == kSpareSeek0 || spare == kSpareSeek1) {
        const std::size_t index = spare == kSpareSeek0 ? 0 : 1;
        ma_data_source_seek_to_pcm_frame(source.decoders[index], source.loopStart);
        source.spare.store(index == 0 ? kSpareReady0 : kSpareReady1, std::memory_order_release);
    }
}

// Узел эффектов шины мира (M15c) в графе miniaudio: группа шины → узел → её выход. Цепочку (EffectChain) меняет
// только поток звука: главный кладёт новую цель в почтовый ящик (mailbox, флаг pending — передача с
// release/acquire), поток звука забирает её в начале обработки. Ящик занят — цель ждёт update() (важна последняя).
struct EffectNode {
    ma_node_base base{}; // первым: miniaudio приводит адрес узла к ma_node_base
    std::unique_ptr<EffectChain> chain;
    EffectState mailbox;
    float mailboxSeconds = 0.0f;
    std::atomic<bool> pending{false};
    // Замер (поток звука пишет, главный читает): время эффектов и отсчёты звука.
    std::atomic<std::uint64_t> nanoseconds{0};
    std::atomic<std::uint64_t> frames{0};
    bool ready = false;
};

void effectProcess(ma_node* node, const float** in, ma_uint32* inCount, float** out, ma_uint32* outCount) {
    (void)inCount;
    auto& fx = *static_cast<EffectNode*>(node);
    if (fx.pending.load(std::memory_order_acquire)) {
        const EffectState target = fx.mailbox;
        const float seconds = fx.mailboxSeconds;
        fx.pending.store(false, std::memory_order_release);
        fx.chain->set(target.preset, target.share, seconds);
    }
    const ma_uint32 count = *outCount;
    if (fx.chain->bypassed()) {
        fx.chain->process(in != nullptr ? in[0] : nullptr, out[0], count);
        return;
    }
    const auto start = std::chrono::steady_clock::now();
    fx.chain->process(in != nullptr ? in[0] : nullptr, out[0], count);
    const auto spent = std::chrono::steady_clock::now() - start;
    fx.nanoseconds.fetch_add(
        static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(spent).count()),
        std::memory_order_relaxed);
    fx.frames.fetch_add(count, std::memory_order_relaxed);
}

// Хвост эха и реверберации звучит и без входа: узел считает всегда; нет входа — in == nullptr.
const ma_node_vtable kEffectNode = {effectProcess, nullptr, 1, 1,
                                    MA_NODE_FLAG_CONTINUOUS_PROCESSING | MA_NODE_FLAG_ALLOW_NULL_INPUT};

const char* effectBusName(EffectBus bus) {
    switch (bus) {
    case EffectBus::Music:
        return "музыка";
    case EffectBus::Ambience:
        return "фон";
    case EffectBus::World:
        return "звуки мира";
    }
    return "";
}

constexpr float kJinglePauseFade = 0.12f; // музыка замолкает перед джинглом
constexpr float kJingleResumeFade = 0.5f; // и нарастает после (как в MZ)
constexpr float kDuckFade = 0.3f; // приглушение и возврат музыки и фона
constexpr float kMusicDuck = 0.25f; // громкость музыки под джинглом «приглушать»
constexpr float kAmbienceDuck = 0.35f; // громкость фона под джинглом
constexpr float kSoundStopFade = 0.03f; // «Остановить звуки» — без щелчка

float clampPitch(float pitch) {
    return std::clamp(pitch, 0.25f, 4.0f);
}

float clampPan(float pan) {
    return std::clamp(pan, -1.0f, 1.0f);
}

bool validTrack(int track) {
    return track >= 0 && track < kAmbienceTracks;
}

// Общее у обеих реализаций: пути для событий и лога, события шины.
class AudioBase : public AudioSystem {
public:
    void setProjectRoot(std::string root) override { m_root = std::move(root); }

protected:
    // Путь от корня проекта: без префикса, который добавил data::ProjectPaths::resolve.
    [[nodiscard]] std::string relative(const std::string& path) const {
        if (!m_root.empty() && path.starts_with(m_root)) {
            return path.substr(m_root.size());
        }
        return path;
    }

    void musicChanged(const std::string& path, const SoundParams& params) const {
        if (core::events().hasSubscribers<MusicChanged>()) {
            core::events().enqueue(MusicChanged{relative(path), params.volume, params.pitch, params.pan});
        }
    }

    void jingleEnded(const std::string& path) const {
        if (core::events().hasSubscribers<JingleEnded>()) {
            core::events().enqueue(JingleEnded{relative(path)});
        }
    }

private:
    std::string m_root;
};

// Без устройства: ничего не играет, но выбор музыки, фона и громкость запоминаются.
class SilentAudio final : public AudioBase {
public:
    bool available() const override { return false; }
    void playMusic(const std::string& path, float volume, float, float pitch, float pan) override {
        if (path.empty()) {
            stopMusic(0.0f);
            return;
        }
        const bool changed =
            path != m_music.path || volume != m_music.volume || pitch != m_music.pitch || pan != m_music.pan;
        if (path != m_music.path) {
            m_music = {path, volume, 0.0, pitch, pan};
        }
        m_music.volume = volume;
        m_music.pitch = pitch;
        m_music.pan = pan;
        if (changed) {
            musicChanged(path, {volume, pitch, pan});
        }
    }
    void stopMusic(float) override {
        if (!m_music.path.empty()) {
            musicChanged({}, {});
        }
        m_music = {};
    }
    const std::string& currentMusic() const override { return m_music.path; }
    // Без устройства «однократная» музыка сразу закончилась.
    void playMusicOnce(const std::string&, float, float) override { stopMusic(0.0f); }
    MusicState musicState() const override { return m_music; }
    void resumeMusic(const MusicState& state, float) override {
        if (state.path.empty()) {
            stopMusic(0.0f);
            return;
        }
        if (state.path != m_music.path) {
            m_music = state;
            musicChanged(state.path, {state.volume, state.pitch, state.pan});
            return;
        }
        playMusic(state.path, state.volume, 0.0f, state.pitch, state.pan);
    }
    void playAmbience(int track, const std::string& path, const SoundParams& params, float) override {
        if (validTrack(track)) {
            m_ambience[static_cast<std::size_t>(track)] = path.empty() ? AmbienceTrack{} : AmbienceTrack{path, params};
        }
    }
    void stopAmbience(int track, float) override {
        if (track < 0) {
            m_ambience = {};
        } else if (validTrack(track)) {
            m_ambience[static_cast<std::size_t>(track)] = {};
        }
    }
    AmbienceState ambience() const override { return m_ambience; }
    void setAmbience(const AmbienceState& state, float) override { m_ambience = state; }
    // Без устройства джингл сразу доиграл: событие — в следующем update().
    void playJingle(const std::string& path, const SoundParams&, JingleMode) override {
        if (!path.empty()) {
            m_endedJingle = path;
        }
    }
    bool jinglePlaying() const override { return false; }
    void stopJingle(float) override {} // уже доиграл: событие — в update()
    void playSound(const std::string&, float, float, float, SoundBus) override {}
    // Без устройства источник «звучит»: место занято, пока его не остановят (тесты логики позиционного звука).
    int startEmitter(const std::string& path, const SoundParams&, float) override {
        if (path.empty() || m_emitters.size() >= static_cast<std::size_t>(kMaxEmitters)) {
            return 0;
        }
        m_emitters.push_back(++m_nextEmitter);
        return m_nextEmitter;
    }
    void moveEmitter(int, float, float) override {}
    void stopEmitter(int id, float) override { std::erase(m_emitters, id); }
    void setEffect(EffectBus bus, const EffectPreset& preset, float share, float) override {
        m_effects[static_cast<std::size_t>(bus)] = {preset, std::clamp(share, 0.0f, 1.0f)};
    }
    EffectState effect(EffectBus bus) const override { return m_effects[static_cast<std::size_t>(bus)]; }
    void stopSounds() override {}
    int activeSounds() const override { return 0; }
    AudioStats stats() const override {
        AudioStats stats;
        for (const AmbienceTrack& track : m_ambience) {
            stats.ambience += track.path.empty() ? 0 : 1;
        }
        stats.emitters = static_cast<int>(m_emitters.size());
        for (const EffectState& effect : m_effects) {
            stats.effects += effect.share > 0.0f ? 1 : 0;
        }
        return stats;
    }
    void setVolume(Bus bus, float value) override { m_volumes[static_cast<int>(bus)] = std::clamp(value, 0.0f, 1.0f); }
    float volume(Bus bus) const override { return m_volumes[static_cast<int>(bus)]; }
    void pause() override { m_paused = true; }
    void resume() override { m_paused = false; }
    bool paused() const override { return m_paused; }
    void update() override {
        if (!m_endedJingle.empty()) {
            jingleEnded(std::exchange(m_endedJingle, {}));
        }
    }
    std::size_t render(std::span<float>) override { return 0; }
    void setResources(core::Resources*) override {}
    void setTuningProvider(SoundTuningProvider) override {}
    void setSoundFont(const std::string&) override {}
    void forgetFiles() override {}

private:
    MusicState m_music;
    AmbienceState m_ambience;
    std::string m_endedJingle;
    std::vector<int> m_emitters;
    int m_nextEmitter = 0;
    std::array<EffectState, kEffectBusCount> m_effects{};
    float m_volumes[kBusCount] = {1.0f, 1.0f, 1.0f, 1.0f, 1.0f};
    std::atomic<bool> m_paused{false};
};

class MiniaudioSystem final : public AudioBase {
    using VoicePtr = core::Pool<Voice>::Ptr;
    static constexpr std::size_t kMaxSounds = 32; // звуков сразу
    static constexpr std::size_t kMaxFading = 12; // затихающих музыки и фона сразу
    // Музыка, джингл, дорожки фона, источники на карте (M15b), затихающие и звуки: голоса берутся из пула, память за
    // кадр не выделяется (M12d).
    static constexpr std::size_t kVoices = kMaxSounds + kMaxFading + 2 + kAmbienceTracks + kMaxEmitters;

    static std::vector<VoicePtr> reserved(std::size_t count) {
        std::vector<VoicePtr> list;
        list.reserve(count);
        return list;
    }

    struct Sound {
        VoicePtr voice;
        SoundBus bus = SoundBus::World;
    };

    static std::vector<Sound> reservedSounds() {
        std::vector<Sound> list;
        list.reserve(kMaxSounds);
        return list;
    }

    struct Ambience {
        VoicePtr voice;
        AmbienceTrack track;
    };

    struct Emitter {
        int id = 0; // 0 — место свободно
        VoicePtr voice;
    };

public:
    ~MiniaudioSystem() override {
        m_sounds.clear();
        m_fading.clear();
        m_music.reset();
        m_jingle.reset();
        for (Ambience& track : m_ambience) {
            track.voice.reset();
        }
        for (Emitter& emitter : m_emitters) {
            emitter.voice.reset();
        }
        for (EffectNode& fx : m_effectNodes) {
            if (fx.ready) {
                ma_node_uninit(&fx.base, nullptr);
            }
        }
        if (m_groupsReady) {
            ma_sound_group_uninit(&m_worldGroup);
            ma_sound_group_uninit(&m_uiGroup);
            ma_sound_group_uninit(&m_soundGroup);
            ma_sound_group_uninit(&m_jingleGroup);
            ma_sound_group_uninit(&m_ambienceGroup);
            ma_sound_group_uninit(&m_musicGroup);
        }
        if (m_engineReady) {
            ma_engine_uninit(&m_engine);
        }
    }

    bool init(bool offline) {
        ma_engine_config config = ma_engine_config_init();
        // Громкость меняется плавно (~10 мс): источники на карте меняют её каждый кадр — без щелчков (M15b).
        config.defaultVolumeSmoothTimeInPCMFrames = 480;
        if (offline) {
            // Звук считает render() (тесты): без устройства и потока звука.
            config.noDevice = MA_TRUE;
            config.channels = 2;
            config.sampleRate = 48000;
            m_offline = true;
        }
        if (ma_engine_init(&config, &m_engine) != MA_SUCCESS) {
            return false;
        }
        m_engineReady = true;
        // Шины: Общая → Музыка, Фон, Джингл, Звук (→ Мир, Интерфейс).
        ma_sound_group* const groups[] = {&m_musicGroup, &m_ambienceGroup, &m_jingleGroup, &m_soundGroup};
        std::size_t ready = 0;
        for (ma_sound_group* group : groups) {
            if (ma_sound_group_init(&m_engine, 0, nullptr, group) != MA_SUCCESS) {
                break;
            }
            ++ready;
        }
        if (ready == std::size(groups) &&
            ma_sound_group_init(&m_engine, 0, &m_soundGroup, &m_worldGroup) == MA_SUCCESS) {
            if (ma_sound_group_init(&m_engine, 0, &m_soundGroup, &m_uiGroup) == MA_SUCCESS) {
                m_groupsReady = true;
            } else {
                ma_sound_group_uninit(&m_worldGroup);
            }
        }
        if (!m_groupsReady) {
            for (std::size_t i = ready; i > 0; --i) {
                ma_sound_group_uninit(groups[i - 1]);
            }
            return false;
        }
        initEffects();
        if (ma_device* device = ma_engine_get_device(&m_engine)) {
            const ma_backend backend = device->pContext->backend;
            RCCFRG_LOG_INFO("audio", "Звук: %s, %u Гц, каналов: %u%s", ma_get_backend_name(backend),
                            ma_engine_get_sample_rate(&m_engine), ma_engine_get_channels(&m_engine),
                            backend == ma_backend_null ? " — устройства вывода нет, звук не слышен" : "");
        }
        return true;
    }

    bool available() const override { return true; }

    void playMusic(const std::string& path, float volume, float fadeSeconds, float pitch, float pan) override {
        if (path.empty()) {
            stopMusic(fadeSeconds);
            return;
        }
        const SoundParams params{volume, pitch, pan};
        if (path == m_musicPath && m_music) {
            if (params != m_musicParams) {
                m_musicParams = params;
                applyParams(*m_music, params);
                musicChanged(path, params);
            }
            return;
        }
        startMusic(path, params, fadeSeconds, true, 0.0);
    }

    void stopMusic(float fadeSeconds) override {
        fadeOut(m_music, fadeSeconds);
        m_musicHeld = false;
        if (!m_musicPath.empty()) {
            m_musicPath.clear();
            musicChanged({}, {});
        }
    }

    const std::string& currentMusic() const override { return m_musicPath; }

    void playMusicOnce(const std::string& path, float volume, float fadeSeconds) override {
        if (path.empty()) {
            stopMusic(fadeSeconds);
            return;
        }
        startMusic(path, {volume, 1.0f, 0.0f}, fadeSeconds, false, 0.0);
    }

    MusicState musicState() const override {
        MusicState state{m_musicPath, m_musicParams.volume, 0.0, m_musicParams.pitch, m_musicParams.pan};
        float cursor = 0.0f;
        if (m_music && ma_sound_get_cursor_in_seconds(&m_music->sound, &cursor) == MA_SUCCESS) {
            state.seconds = static_cast<double>(cursor);
        }
        return state;
    }

    void resumeMusic(const MusicState& state, float fadeSeconds) override {
        if (state.path.empty()) {
            stopMusic(fadeSeconds);
            return;
        }
        if (state.path == m_musicPath && m_music) {
            playMusic(state.path, state.volume, fadeSeconds, state.pitch, state.pan);
            return;
        }
        startMusic(state.path, {state.volume, state.pitch, state.pan}, fadeSeconds, true, state.seconds);
    }

    void playAmbience(int track, const std::string& path, const SoundParams& params, float fadeSeconds) override {
        if (!validTrack(track)) {
            RCCFRG_LOG_WARN("audio", "Дорожки фона %d нет (есть 1–%d)", track + 1, kAmbienceTracks);
            return;
        }
        if (path.empty()) {
            stopAmbience(track, fadeSeconds);
            return;
        }
        Ambience& slot = m_ambience[static_cast<std::size_t>(track)];
        if (slot.voice && slot.track.path == path) {
            if (slot.track.params != params) {
                slot.track.params = params;
                applyParams(*slot.voice, params);
            }
            return;
        }
        fadeOut(slot.voice, fadeSeconds);
        slot.track = {path, params};
        slot.voice = makeVoice(path, &m_ambienceGroup, true);
        if (!slot.voice) {
            return;
        }
        applyParams(*slot.voice, params);
        ma_sound_set_fade_in_milliseconds(&slot.voice->sound, 0.0f, 1.0f, milliseconds(fadeSeconds));
        ma_sound_start(&slot.voice->sound);
        RCCFRG_LOG_INFO("audio", "Фон, дорожка %d: %s (громкость %.2f, высота %.2f, панорама %.2f)", track + 1,
                        relative(path).c_str(), static_cast<double>(params.volume), static_cast<double>(params.pitch),
                        static_cast<double>(params.pan));
    }

    void stopAmbience(int track, float fadeSeconds) override {
        for (int i = 0; i < kAmbienceTracks; ++i) {
            if (track >= 0 && i != track) {
                continue;
            }
            Ambience& slot = m_ambience[static_cast<std::size_t>(i)];
            if (!slot.track.path.empty()) {
                RCCFRG_LOG_INFO("audio", "Фон, дорожка %d затихает", i + 1);
            }
            fadeOut(slot.voice, fadeSeconds);
            slot.track = {};
        }
    }

    AmbienceState ambience() const override {
        AmbienceState state;
        for (std::size_t i = 0; i < state.size(); ++i) {
            state[i] = m_ambience[i].track;
        }
        return state;
    }

    void setAmbience(const AmbienceState& state, float fadeSeconds) override {
        for (std::size_t i = 0; i < state.size(); ++i) {
            if (state[i] != m_ambience[i].track) {
                playAmbience(static_cast<int>(i), state[i].path, state[i].params, fadeSeconds);
            }
        }
    }

    void playJingle(const std::string& path, const SoundParams& params, JingleMode mode) override {
        if (path.empty()) {
            return;
        }
        if (m_jingle) {
            // Джингл во время джингла сменяет прежний.
            fadeOut(m_jingle, kSoundStopFade);
        }
        VoicePtr voice = makeVoice(path, &m_jingleGroup);
        if (!voice) {
            finishJingle();
            return;
        }
        m_jingle = std::move(voice);
        m_jinglePath = path;
        applyParams(*m_jingle, params);
        ma_sound_start(&m_jingle->sound);
        holdMusic(mode);
        ma_sound_group_set_fade_in_milliseconds(&m_ambienceGroup, -1.0f, kAmbienceDuck, milliseconds(kDuckFade));
        RCCFRG_LOG_INFO("audio", "Джингл %s: музыка %s", relative(path).c_str(),
                        m_musicPath.empty()        ? "не играет"
                        : mode == JingleMode::Duck ? "приглушена"
                                                   : "на паузе");
    }

    bool jinglePlaying() const override { return m_jingle != nullptr; }

    void stopJingle(float fadeSeconds) override {
        if (!m_jingle) {
            return;
        }
        fadeOut(m_jingle, fadeSeconds);
        finishJingle("остановлен");
    }

    void playSound(const std::string& path, float volume, float pitch, float pan, SoundBus bus) override {
        // Предохранитель: десятки одинаковых звуков в одном кадре только искажают звук (kMaxSounds).
        if (m_sounds.size() >= kMaxSounds) {
            return;
        }
        VoicePtr voice = makeVoice(path, bus == SoundBus::Interface ? &m_uiGroup : &m_worldGroup);
        if (!voice) {
            return;
        }
        applyParams(*voice, {volume, pitch, pan});
        ma_sound_start(&voice->sound);
        m_sounds.push_back({std::move(voice), bus});
    }

    int startEmitter(const std::string& path, const SoundParams& params, float fadeSeconds) override {
        const auto free =
            std::find_if(m_emitters.begin(), m_emitters.end(), [](const Emitter& e) { return e.id == 0; });
        if (free == m_emitters.end()) {
            return 0;
        }
        VoicePtr voice = makeVoice(path, &m_worldGroup, true);
        if (!voice) {
            return 0;
        }
        applyParams(*voice, params);
        ma_sound_set_fade_in_milliseconds(&voice->sound, 0.0f, 1.0f, milliseconds(fadeSeconds));
        ma_sound_start(&voice->sound);
        free->id = ++m_nextEmitter;
        free->voice = std::move(voice);
        return free->id;
    }

    void moveEmitter(int id, float volume, float pan) override {
        if (Emitter* emitter = findEmitter(id)) {
            ma_sound_set_volume(&emitter->voice->sound, std::max(0.0f, volume * emitter->voice->gain));
            setPan(*emitter->voice, pan);
        }
    }

    void stopEmitter(int id, float fadeSeconds) override {
        if (Emitter* emitter = findEmitter(id)) {
            fadeOut(emitter->voice, fadeSeconds);
            emitter->id = 0;
        }
    }

    void setEffect(EffectBus bus, const EffectPreset& preset, float share, float seconds) override {
        const auto index = static_cast<std::size_t>(bus);
        const EffectState target{preset, std::clamp(share, 0.0f, 1.0f)};
        const bool was = m_effects[index].share > 0.0f;
        m_effects[index] = target;
        m_queuedEffects[index] = QueuedEffect{target, std::max(0.0f, seconds), true};
        deliverEffects();
        if (target.share > 0.0f && !was) {
            m_effectLoadLogged = false; // замер — в лог через секунду (update)
        }
        RCCFRG_LOG_INFO("audio", "Эффект звука, %s: доля %.2f за %.2f с%s", effectBusName(bus),
                        static_cast<double>(target.share), static_cast<double>(seconds),
                        m_effectNodes[index].ready ? "" : " — узла эффектов нет, звук без эффекта");
    }

    EffectState effect(EffectBus bus) const override { return m_effects[static_cast<std::size_t>(bus)]; }

    void stopSounds() override {
        for (Sound& sound : m_sounds) {
            fadeOut(sound.voice, kSoundStopFade);
        }
        m_sounds.clear();
    }

    int activeSounds() const override { return static_cast<int>(m_sounds.size()); }

    AudioStats stats() const override {
        AudioStats stats;
        stats.sounds = static_cast<int>(m_sounds.size());
        for (const Ambience& slot : m_ambience) {
            stats.ambience += slot.voice ? 1 : 0;
        }
        stats.fading = static_cast<int>(m_fading.size());
        stats.jingle = m_jingle != nullptr;
        stats.musicHeld = m_musicHeld;
        stats.voices = static_cast<int>(m_voices.used());
        stats.musicLoops = m_music ? m_music->source.wraps.load(std::memory_order_relaxed) : 0;
        for (const Emitter& emitter : m_emitters) {
            stats.emitters += emitter.id != 0 ? 1 : 0;
        }
        for (const EffectState& effect : m_effects) {
            stats.effects += effect.share > 0.0f ? 1 : 0;
        }
        stats.effectLoad = m_effectLoad;
        const auto midi = [](const VoicePtr& voice) { return voice && voice->midiReady ? 1 : 0; };
        stats.midi = midi(m_music) + midi(m_jingle);
        for (const Ambience& slot : m_ambience) {
            stats.midi += midi(slot.voice);
        }
        for (const Sound& sound : m_sounds) {
            stats.midi += midi(sound.voice);
        }
        return stats;
    }

    void setVolume(Bus bus, float value) override {
        value = std::clamp(value, 0.0f, 1.0f);
        m_volumes[static_cast<int>(bus)] = value;
        switch (bus) {
        case Bus::Master:
            ma_engine_set_volume(&m_engine, value);
            break;
        case Bus::Music:
            ma_sound_group_set_volume(&m_musicGroup, value);
            break;
        case Bus::Sound:
            ma_sound_group_set_volume(&m_soundGroup, value);
            break;
        case Bus::Ambience:
            ma_sound_group_set_volume(&m_ambienceGroup, value);
            break;
        case Bus::Jingle:
            ma_sound_group_set_volume(&m_jingleGroup, value);
            break;
        }
    }

    float volume(Bus bus) const override { return m_volumes[static_cast<int>(bus)]; }

    void pause() override {
        if (!m_paused.exchange(true)) {
            ma_engine_stop(&m_engine);
            RCCFRG_LOG_INFO("audio", "Звук на паузе");
        }
    }

    void resume() override {
        if (m_paused.exchange(false)) {
            ma_engine_start(&m_engine);
            RCCFRG_LOG_INFO("audio", "Звук продолжен");
        }
    }

    bool paused() const override { return m_paused; }

    void update() override {
        if (m_paused) {
            return;
        }
        deliverEffects();
        measureEffects();
        const auto finished = [](const VoicePtr& voice) {
            return !voice || !ma_sound_is_playing(&voice->sound) || ma_sound_at_end(&voice->sound);
        };
        std::erase_if(m_sounds, [&](const Sound& sound) { return finished(sound.voice); });
        std::erase_if(m_fading, finished);
        // Однократная музыка доиграла — тишина.
        if (m_music && !m_musicLoops && !m_musicHeld && ma_sound_at_end(&m_music->sound)) {
            m_music.reset();
            m_musicPath.clear();
            musicChanged({}, {});
        }
        if (m_jingle && finished(m_jingle)) {
            finishJingle();
        }
        // Петли (M15b): запасные декодеры — снова на начало петли; стык музыки — в лог (проверки CI).
        const auto service = [](const VoicePtr& voice) {
            if (voice && voice->source.loop) {
                serviceSpare(voice->source);
            }
        };
        service(m_music);
        for (const Ambience& slot : m_ambience) {
            service(slot.voice);
        }
        for (const Emitter& emitter : m_emitters) {
            service(emitter.voice);
        }
        for (const VoicePtr& voice : m_fading) {
            service(voice);
        }
        if (m_music && m_music->source.loop) {
            const std::uint32_t wraps = m_music->source.wraps.load(std::memory_order_relaxed);
            if (wraps != m_musicWraps) {
                m_musicWraps = wraps;
                RCCFRG_LOG_INFO("audio", "Музыка %s: стык петли %u, с %.2f с", relative(m_musicPath).c_str(),
                                static_cast<unsigned>(wraps),
                                static_cast<double>(m_music->source.loopStart) / m_musicRate);
            }
        }
    }

    std::size_t render(std::span<float> out) override {
        if (!m_offline || out.size() < 2) {
            return 0;
        }
        ma_uint64 read = 0;
        ma_engine_read_pcm_frames(&m_engine, out.data(), out.size() / 2, &read);
        return static_cast<std::size_t>(read);
    }

private:
    struct QueuedEffect {
        EffectState state;
        float seconds = 0.0f;
        bool waiting = false; // ещё не отдана потоку звука
    };

    // Узлы эффектов (M15c): музыка, фон — между группой и выходом движка, звуки мира — между своей группой и шиной
    // «Звук» (громкость «Звуки» — после эффекта, как у музыки и фона громкость их шин — до него). Не создались —
    // шина звучит без эффектов.
    void initEffects() {
        const ma_uint32 channels = ma_engine_get_channels(&m_engine);
        const ma_uint32 rate = ma_engine_get_sample_rate(&m_engine);
        ma_sound_group* const sources[] = {&m_musicGroup, &m_ambienceGroup, &m_worldGroup};
        ma_node* const targets[] = {ma_engine_get_endpoint(&m_engine), ma_engine_get_endpoint(&m_engine),
                                    &m_soundGroup};
        for (std::size_t i = 0; i < m_effectNodes.size(); ++i) {
            EffectNode& fx = m_effectNodes[i];
            fx.chain = std::make_unique<EffectChain>(rate, channels);
            ma_node_config config = ma_node_config_init();
            config.vtable = &kEffectNode;
            config.pInputChannels = &channels;
            config.pOutputChannels = &channels;
            if (ma_node_init(ma_engine_get_node_graph(&m_engine), &config, nullptr, &fx.base) != MA_SUCCESS) {
                RCCFRG_LOG_WARN("audio", "Узел эффектов (%s) не создан: шина без эффектов",
                                effectBusName(static_cast<EffectBus>(i)));
                continue;
            }
            fx.ready = true;
            ma_node_attach_output_bus(&fx.base, 0, targets[i], 0);
            ma_node_attach_output_bus(sources[i], 0, &fx.base, 0);
        }
    }

    // Цели эффектов — в почтовые ящики узлов; занятый ящик — до следующего update().
    void deliverEffects() {
        for (std::size_t i = 0; i < m_effectNodes.size(); ++i) {
            QueuedEffect& queued = m_queuedEffects[i];
            EffectNode& fx = m_effectNodes[i];
            if (!queued.waiting || !fx.ready || fx.pending.load(std::memory_order_acquire)) {
                continue;
            }
            fx.mailbox = queued.state;
            fx.mailboxSeconds = queued.seconds;
            fx.pending.store(true, std::memory_order_release);
            queued.waiting = false;
        }
    }

    // Раз в секунду: доля времени звука, которую заняли эффекты (F3 и замер шага M15c — строка лога через секунду
    // после включения эффекта).
    void measureEffects() {
        const auto now = std::chrono::steady_clock::now();
        if (now - m_effectMeasured < std::chrono::seconds(1)) {
            return;
        }
        m_effectMeasured = now;
        std::uint64_t nanoseconds = 0;
        std::uint64_t frames = 0;
        for (EffectNode& fx : m_effectNodes) {
            nanoseconds += fx.nanoseconds.exchange(0, std::memory_order_relaxed);
            frames = std::max(frames, fx.frames.exchange(0, std::memory_order_relaxed));
        }
        const double rate = ma_engine_get_sample_rate(&m_engine);
        m_effectLoad =
            frames > 0 && rate > 0.0
                ? static_cast<float>(static_cast<double>(nanoseconds) / (static_cast<double>(frames) / rate * 1e7))
                : 0.0f;
        const bool active = std::any_of(m_effects.begin(), m_effects.end(),
                                        [](const EffectState& effect) { return effect.share > 0.0f; });
        if (active && frames > 0 && !m_effectLoadLogged) {
            m_effectLoadLogged = true;
            RCCFRG_LOG_INFO("audio", "Эффекты звука: %.2f %% времени звука (%llu отсчётов за секунду)",
                            static_cast<double>(m_effectLoad), static_cast<unsigned long long>(frames));
        }
    }

    Emitter* findEmitter(int id) {
        if (id == 0) {
            return nullptr;
        }
        const auto it =
            std::find_if(m_emitters.begin(), m_emitters.end(), [&](const Emitter& e) { return e.id == id; });
        return it != m_emitters.end() && it->voice ? &*it : nullptr;
    }

    static void applyParams(Voice& voice, const SoundParams& params) {
        ma_sound_set_volume(&voice.sound, std::max(0.0f, params.volume * voice.gain));
        ma_sound_set_pitch(&voice.sound, clampPitch(params.pitch));
        setPan(voice, params.pan);
    }

    // Громкость и высоту miniaudio хранит атомарно, панораму — нет: её ставит поток звука (VoiceSource::pan).
    static void setPan(Voice& voice, float pan) { voice.source.pan.store(clampPan(pan), std::memory_order_release); }

    void startMusic(const std::string& path, const SoundParams& params, float fadeSeconds, bool loop, double seconds) {
        fadeOut(m_music, fadeSeconds);
        m_musicHeld = false;
        const bool changed = path != m_musicPath || params != m_musicParams;
        m_musicPath = path;
        m_musicParams = params;
        m_musicLoops = loop;
        m_music = makeVoice(path, &m_musicGroup, loop);
        m_musicWraps = 0;
        if (changed) {
            musicChanged(path, params);
        }
        if (!m_music) {
            return;
        }
        ma_uint32 sampleRate = 0;
        ma_sound_get_data_format(&m_music->sound, nullptr, nullptr, &sampleRate, nullptr, 0);
        m_musicRate = sampleRate > 0 ? static_cast<double>(sampleRate) : 44100.0;
        if (seconds > 0.0) {
            // Место за концом петли источник переводит внутрь неё (intoLoop): после боя музыка — в петле.
            ma_sound_seek_to_pcm_frame(&m_music->sound, static_cast<ma_uint64>(seconds * m_musicRate));
        }
        applyParams(*m_music, params);
        if (m_jingle && m_jingleMode == JingleMode::Pause) {
            // Джингл с паузой: новая музыка начнётся, когда он доиграет (как в MZ).
            m_musicHeld = true;
            return;
        }
        ma_sound_set_fade_in_milliseconds(&m_music->sound, 0.0f, 1.0f, milliseconds(fadeSeconds));
        ma_sound_start(&m_music->sound);
    }

    // Музыка под джинглом: пауза с коротким затуханием или приглушение шины музыки.
    void holdMusic(JingleMode mode) {
        m_jingleMode = mode;
        if (mode == JingleMode::Duck) {
            releaseMusic(kDuckFade);
            ma_sound_group_set_fade_in_milliseconds(&m_musicGroup, -1.0f, kMusicDuck, milliseconds(kDuckFade));
            return;
        }
        ma_sound_group_set_fade_in_milliseconds(&m_musicGroup, -1.0f, 1.0f, milliseconds(kDuckFade));
        if (m_music && !m_musicHeld) {
            float cursor = 0.0f;
            ma_sound_get_cursor_in_seconds(&m_music->sound, &cursor);
            // Музыка стихает за kJinglePauseFade: продолжится с места, где стихла (cursor + затухание).
            RCCFRG_LOG_INFO("audio", "Музыка %s на паузе на %.2f с (стихает %.2f с)", relative(m_musicPath).c_str(),
                            static_cast<double>(cursor), static_cast<double>(kJinglePauseFade));
            ma_sound_stop_with_fade_in_milliseconds(&m_music->sound, milliseconds(kJinglePauseFade));
            m_musicHeld = true;
        }
    }

    // Вернуть музыку, которая ждёт конца джингла: с того же места, с нарастанием.
    void releaseMusic(float fadeSeconds) {
        if (!m_musicHeld) {
            return;
        }
        m_musicHeld = false;
        if (!m_music) {
            return;
        }
        ma_sound_reset_stop_time_and_fade(&m_music->sound);
        ma_sound_set_fade_in_milliseconds(&m_music->sound, 0.0f, 1.0f, milliseconds(fadeSeconds));
        ma_sound_start(&m_music->sound);
        float cursor = 0.0f;
        ma_sound_get_cursor_in_seconds(&m_music->sound, &cursor);
        RCCFRG_LOG_INFO("audio", "Музыка %s продолжается с %.2f с", relative(m_musicPath).c_str(),
                        static_cast<double>(cursor));
    }

    // how — «доиграл» или «остановлен» (stopJingle): строка лога.
    void finishJingle(const char* how = "доиграл") {
        const std::string path = std::exchange(m_jinglePath, {});
        m_jingle.reset();
        releaseMusic(kJingleResumeFade);
        ma_sound_group_set_fade_in_milliseconds(&m_musicGroup, -1.0f, 1.0f, milliseconds(kDuckFade));
        ma_sound_group_set_fade_in_milliseconds(&m_ambienceGroup, -1.0f, 1.0f, milliseconds(kDuckFade));
        if (!path.empty()) {
            RCCFRG_LOG_INFO("audio", "Джингл %s %s", relative(path).c_str(), how);
            jingleEnded(path);
        }
    }

    // Голос затихает и доигрывает в m_fading; затихающих больше kMaxFading — самый старый обрывается.
    void fadeOut(VoicePtr& voice, float fadeSeconds) {
        if (!voice) {
            return;
        }
        if (m_fading.size() >= kMaxFading) {
            m_fading.erase(m_fading.begin());
        }
        ma_sound_stop_with_fade_in_milliseconds(&voice->sound, milliseconds(fadeSeconds));
        m_fading.push_back(std::move(voice));
    }

    void setResources(core::Resources* resources) override {
        m_resources = resources;
        m_files.clear();
    }

    void setTuningProvider(SoundTuningProvider provider) override {
        m_tuningProvider = std::move(provider);
        m_tunings.clear();
    }

    void forgetFiles() override {
        m_files.clear();
        m_missing.clear();
        m_tunings.clear();
        m_songs.clear();
        m_soundFont.reset(); // звучащие мелодии держат свою копию
        m_soundFontFailed = false;
    }

    void setSoundFont(const std::string& path) override {
        if (path != m_soundFontPath) {
            m_soundFontPath = path;
            m_soundFont.reset();
            m_soundFontFailed = false;
        }
    }

    const SoundTuning& tuning(const std::string& path) {
        if (const auto it = m_tunings.find(path); it != m_tunings.end()) {
            return it->second;
        }
        return m_tunings.emplace(path, m_tuningProvider ? m_tuningProvider(path) : SoundTuning{}).first->second;
    }

    Bytes load(const std::string& path) {
        if (m_resources != nullptr) {
            // Небольшие файлы, нужные в этом кадре: прочитанный реестром — сразу, без диска.
            const core::Handle<SoundData> sound = m_resources->loadNow<SoundData>(path);
            if (!sound.ready()) {
                if (m_missing.insert(path).second) {
                    RCCFRG_LOG_WARN("audio", "Не удалось прочитать звук %s", sound.error().c_str());
                }
                return nullptr;
            }
            return sound->bytes;
        }
        if (const auto it = m_files.find(path); it != m_files.end()) {
            return it->second;
        }
        auto bytes = core::readFile(path);
        if (!bytes) {
            if (m_missing.insert(path).second) {
                RCCFRG_LOG_WARN("audio", "Не удалось прочитать звук %s", path.c_str());
            }
            return nullptr;
        }
        Bytes shared = std::make_shared<const std::vector<std::uint8_t>>(std::move(*bytes));
        m_files.emplace(path, shared);
        return shared;
    }

    // loop — голос крутит петлю сам (музыка, фон): из метаданных звука или весь файл.
    VoicePtr makeVoice(const std::string& path, ma_sound_group* group, bool loop = false) {
        Bytes bytes = load(path);
        if (!bytes) {
            return nullptr;
        }
        if (isMidi(*bytes)) {
            return makeMidiVoice(path, std::move(bytes), group, loop);
        }
        VoicePtr voice = m_voices.make();
        voice->bytes = std::move(bytes);
        const ma_decoder_config config = ma_decoder_config_init(ma_format_f32, 0, 0);
        if (ma_decoder_init_memory(voice->bytes->data(), voice->bytes->size(), &config, &voice->decoder) !=
            MA_SUCCESS) {
            if (m_missing.insert(path).second) {
                RCCFRG_LOG_WARN("audio", "%s: формат звука не распознан (нужен Ogg Vorbis, WAV, MP3 или FLAC)",
                                path.c_str());
            }
            return nullptr;
        }
        voice->decoderReady = true;
        const SoundTuning& tuned = tuning(path);
        voice->gain = std::max(0.0f, tuned.volume);
        VoiceSource& source = voice->source;
        source.decoders = {&voice->decoder, nullptr};
        source.channels = std::max<ma_uint32>(1, voice->decoder.outputChannels);
        ma_uint64 length = 0;
        if (ma_decoder_get_length_in_pcm_frames(&voice->decoder, &length) == MA_SUCCESS) {
            source.length = length;
        }
        source.loop = loop;
        source.loopEnd = ~ma_uint64{0};
        if (loop && tuned.loopLength > 0) {
            const ma_uint64 end = tuned.loopStart + tuned.loopLength;
            if (source.length > 0 && end > source.length) {
                if (m_missing.insert(path + "#loop").second) {
                    RCCFRG_LOG_WARN("audio", "%s: петля %llu–%llu за концом звука (%llu): петля — весь файл",
                                    relative(path).c_str(), static_cast<unsigned long long>(tuned.loopStart),
                                    static_cast<unsigned long long>(end),
                                    static_cast<unsigned long long>(source.length));
                }
            } else {
                source.loopStart = tuned.loopStart;
                source.loopEnd = end;
            }
        }
        // Петля со вступлением: запасной декодер заранее на её начале (решение 8 плана M15).
        if (loop && source.loopStart > 0 &&
            ma_decoder_init_memory(voice->bytes->data(), voice->bytes->size(), &config, &voice->spareDecoder) ==
                MA_SUCCESS) {
            voice->spareReady = true;
            source.decoders[1] = &voice->spareDecoder;
            if (ma_decoder_seek_to_pcm_frame(&voice->spareDecoder, source.loopStart) == MA_SUCCESS) {
                source.spare.store(kSpareReady1, std::memory_order_release);
            }
        }
        return startVoice(std::move(voice), path, group);
    }

    // Голос готов (декодеры или синтезатор и петля): источник голоса и звук miniaudio в группе group.
    VoicePtr startVoice(VoicePtr voice, const std::string& path, ma_sound_group* group) {
        VoiceSource& source = voice->source;
        ma_data_source_config sourceConfig = ma_data_source_config_init();
        sourceConfig.vtable = &kVoiceSource;
        if (ma_data_source_init(&sourceConfig, &source.base) != MA_SUCCESS) {
            return nullptr;
        }
        voice->sourceReady = true;
        if (ma_sound_init_from_data_source(&m_engine, &voice->source, MA_SOUND_FLAG_NO_SPATIALIZATION, group,
                                           &voice->sound) != MA_SUCCESS) {
            RCCFRG_LOG_WARN("audio", "%s: не удалось начать звук", path.c_str());
            return nullptr;
        }
        voice->soundReady = true;
        voice->source.panner = &voice->sound.engineNode.panner;
        return voice;
    }

    // Мелодия MIDI (M15d): синтезатор по SoundFont проекта. Петля: из метаданных (тики), иначе с метки CC111 до конца
    // дорожек, иначе вся мелодия.
    VoicePtr makeMidiVoice(const std::string& path, Bytes bytes, ma_sound_group* group, bool loop) {
        const std::shared_ptr<const SoundFont> font = soundFont();
        if (!font) {
            if (m_missing.insert(path + "#soundfont").second) {
                RCCFRG_LOG_WARN("audio", "%s: MIDI без SoundFont не звучит (SoundFont — в «Технологии → Звук»)",
                                relative(path).c_str());
            }
            return nullptr;
        }
        const std::shared_ptr<const MidiSong> song = midiSong(path, *bytes);
        if (!song) {
            return nullptr;
        }
        VoicePtr voice = m_voices.make();
        voice->bytes = std::move(bytes);
        voice->midi.synth = std::make_unique<MidiSynth>(font, song);
        ma_data_source_config midiConfig = ma_data_source_config_init();
        midiConfig.vtable = &kMidiSource;
        if (!voice->midi.synth->ready() || ma_data_source_init(&midiConfig, &voice->midi.base) != MA_SUCCESS) {
            RCCFRG_LOG_WARN("audio", "%s: синтезатор MIDI не запустился", relative(path).c_str());
            return nullptr;
        }
        voice->midiReady = true;
        const SoundTuning& tuned = tuning(path);
        voice->gain = std::max(0.0f, tuned.volume);
        VoiceSource& source = voice->source;
        source.decoders = {&voice->midi, nullptr};
        source.channels = 2;
        source.length = song->length();
        source.loop = loop;
        source.loopEnd = ~ma_uint64{0};
        if (loop) {
            source.loopEnd = song->length();
            if (tuned.loopLength > 0) {
                const std::uint64_t start = song->ticksToFrames(tuned.loopStart);
                const std::uint64_t end = song->ticksToFrames(tuned.loopStart + tuned.loopLength);
                if (end > song->length() || end <= start) {
                    if (m_missing.insert(path + "#loop").second) {
                        RCCFRG_LOG_WARN("audio", "%s: петля %llu–%llu тиков за концом мелодии (%llu): петля — с CC111",
                                        relative(path).c_str(), static_cast<unsigned long long>(tuned.loopStart),
                                        static_cast<unsigned long long>(tuned.loopStart + tuned.loopLength),
                                        static_cast<unsigned long long>(song->info().ticks));
                    }
                } else {
                    source.loopStart = start;
                    source.loopEnd = end;
                }
            }
            if (source.loopStart == 0 && source.loopEnd == song->length()) {
                if (const std::optional<std::uint64_t> mark = song->loopFrame(); mark && *mark < song->length()) {
                    source.loopStart = *mark;
                }
            }
        }
        RCCFRG_LOG_INFO("audio", "MIDI %s: %.2f с, нот %d, %s", relative(path).c_str(), song->info().seconds(),
                        song->info().notes,
                        loop ? ("петля " + secondsText(source.loopStart) + "–" + secondsText(source.loopEnd)).c_str()
                             : "без петли");
        return startVoice(std::move(voice), path, group);
    }

    static std::string secondsText(std::uint64_t frames) {
        char text[32];
        std::snprintf(text, sizeof text, "%.2f с", static_cast<double>(frames) / kMidiSampleRate);
        return text;
    }

    // SoundFont проекта (M15d): читается при первой мелодии MIDI и ждёт до смены пути или forgetFiles().
    std::shared_ptr<const SoundFont> soundFont() {
        if (!m_soundFont && !m_soundFontPath.empty() && !m_soundFontFailed) {
            const Bytes bytes = load(m_soundFontPath);
            std::string error = "файл не прочитан";
            m_soundFont = bytes ? SoundFont::load(*bytes, &error) : nullptr;
            if (m_soundFont) {
                RCCFRG_LOG_INFO("audio", "SoundFont %s: пресетов %d", relative(m_soundFontPath).c_str(),
                                m_soundFont->presetCount());
            } else {
                m_soundFontFailed = true;
                RCCFRG_LOG_WARN("audio", "SoundFont %s: %s — MIDI не звучит", relative(m_soundFontPath).c_str(),
                                error.c_str());
            }
        }
        return m_soundFont;
    }

    // Мелодия по пути: разбирается один раз (до forgetFiles()).
    std::shared_ptr<const MidiSong> midiSong(const std::string& path, std::span<const std::uint8_t> bytes) {
        if (const auto it = m_songs.find(path); it != m_songs.end()) {
            return it->second;
        }
        std::string error;
        std::shared_ptr<const MidiSong> song = MidiSong::parse(bytes, &error);
        if (song && song->length() == 0) {
            song.reset();
            error = "в мелодии нет событий";
        }
        if (!song && m_missing.insert(path).second) {
            RCCFRG_LOG_WARN("audio", "%s: %s", relative(path).c_str(), error.c_str());
        }
        m_songs.emplace(path, song);
        return song;
    }

    ma_engine m_engine{};
    ma_sound_group m_musicGroup{};
    ma_sound_group m_ambienceGroup{};
    ma_sound_group m_jingleGroup{};
    ma_sound_group m_soundGroup{};
    ma_sound_group m_worldGroup{}; // звуки мира — в шине «Звук»
    ma_sound_group m_uiGroup{}; // звуки интерфейса — в шине «Звук»
    bool m_engineReady = false;
    bool m_groupsReady = false;
    bool m_offline = false;
    std::array<EffectNode, kEffectBusCount> m_effectNodes;
    std::array<EffectState, kEffectBusCount> m_effects{};
    std::array<QueuedEffect, kEffectBusCount> m_queuedEffects{};
    std::chrono::steady_clock::time_point m_effectMeasured = std::chrono::steady_clock::now();
    float m_effectLoad = 0.0f;
    bool m_effectLoadLogged = true;
    // pause() и resume() можно звать из наблюдателя событий SDL — не обязательно из главного потока.
    std::atomic<bool> m_paused{false};
    float m_volumes[kBusCount] = {1.0f, 1.0f, 1.0f, 1.0f, 1.0f};

    core::Resources* m_resources = nullptr;
    std::map<std::string, Bytes, std::less<>> m_files; // без реестра
    SoundTuningProvider m_tuningProvider;
    std::map<std::string, SoundTuning, std::less<>> m_tunings; // метаданные по пути (M15b)
    std::set<std::string, std::less<>> m_missing; // о каких файлах уже предупредили
    std::string m_soundFontPath; // SoundFont мелодий MIDI (M15d); пусто — MIDI не звучит
    std::shared_ptr<const SoundFont> m_soundFont;
    bool m_soundFontFailed = false; // не разобран: не читать снова до смены пути или forgetFiles()
    std::map<std::string, std::shared_ptr<const MidiSong>, std::less<>> m_songs; // разобранные мелодии MIDI
    std::string m_musicPath;
    SoundParams m_musicParams;
    bool m_musicLoops = true;
    double m_musicRate = 44100.0; // частота файла музыки
    std::uint32_t m_musicWraps = 0; // стыков петли музыки в логе
    bool m_musicHeld = false; // музыка стоит и ждёт конца джингла
    std::string m_jinglePath;
    JingleMode m_jingleMode = JingleMode::Pause;
    // Пул голосов — раньше голосов: удаляется после них.
    core::Pool<Voice> m_voices{"audio.voices", kVoices};
    VoicePtr m_music;
    VoicePtr m_jingle;
    std::array<Ambience, kAmbienceTracks> m_ambience;
    std::array<Emitter, kMaxEmitters> m_emitters;
    int m_nextEmitter = 0;
    std::vector<VoicePtr> m_fading = reserved(kMaxFading); // прежние музыка и фон затихают
    std::vector<Sound> m_sounds = reservedSounds();
};

} // namespace

std::unique_ptr<AudioSystem> AudioSystem::create(const AudioConfig& config) {
    if (config.device || config.offline) {
        auto system = std::make_unique<MiniaudioSystem>();
        if (system->init(config.offline)) {
            return system;
        }
        RCCFRG_LOG_WARN("audio", "Устройство вывода звука недоступно: игра идёт без звука");
    }
    return std::make_unique<SilentAudio>();
}

void registerSoundResource(core::Resources& resources) {
    resources.registerType(core::ResourceLoader<SoundData>{
        .name = "sound",
        .decode =
            [](core::Bytes&& bytes, const core::ResourceKey&) {
                return SoundData{std::make_shared<const std::vector<std::uint8_t>>(std::move(bytes))};
            },
        .create = {},
        .destroy = {},
        .memory = [](const SoundData& sound) { return sound.bytes ? sound.bytes->size() : std::size_t{0}; },
        .replace = {},
        .watch = true});
}

std::optional<SoundInfo> probeSound(std::span<const std::uint8_t> bytes) {
    const ma_decoder_config config = ma_decoder_config_init(ma_format_f32, 0, 0);
    ma_decoder decoder;
    if (ma_decoder_init_memory(bytes.data(), bytes.size(), &config, &decoder) != MA_SUCCESS) {
        return std::nullopt;
    }
    SoundInfo info;
    info.channels = static_cast<int>(decoder.outputChannels);
    info.sampleRate = static_cast<int>(decoder.outputSampleRate);
    ma_uint64 frames = 0;
    if (ma_decoder_get_length_in_pcm_frames(&decoder, &frames) != MA_SUCCESS || frames == 0) {
        // У потоковых форматов длина может быть неизвестна заранее: считаем, читая до конца.
        float buffer[4096];
        const ma_uint64 chunk = 4096 / std::max<ma_uint32>(1, decoder.outputChannels);
        ma_uint64 read = 0;
        while (ma_decoder_read_pcm_frames(&decoder, buffer, chunk, &read) == MA_SUCCESS && read > 0) {
            frames += read;
        }
    }
    info.frames = static_cast<std::uint64_t>(frames);
    ma_decoder_uninit(&decoder);
    return info;
}

std::optional<Waveform> readWaveform(std::span<const std::uint8_t> bytes, int columns) {
    const ma_decoder_config config = ma_decoder_config_init(ma_format_f32, 0, 0);
    ma_decoder decoder;
    if (columns <= 0 || ma_decoder_init_memory(bytes.data(), bytes.size(), &config, &decoder) != MA_SUCCESS) {
        return std::nullopt;
    }
    const ma_uint32 channels = std::max<ma_uint32>(1, decoder.outputChannels);
    // Длина нужна заранее (столбец — доля файла): у потоковых форматов её может не быть — тогда разбор целиком.
    std::optional<SoundInfo> info = probeSound(bytes);
    if (!info || info->frames == 0) {
        ma_decoder_uninit(&decoder);
        return std::nullopt;
    }
    Waveform wave;
    wave.info = *info;
    const auto count = static_cast<std::size_t>(columns);
    wave.low.assign(count, 0.0f);
    wave.high.assign(count, 0.0f);
    std::vector<float> buffer(std::size_t{4096} * channels);
    std::uint64_t frame = 0;
    ma_uint64 read = 0;
    while (ma_decoder_read_pcm_frames(&decoder, buffer.data(), 4096, &read) == MA_SUCCESS && read > 0) {
        for (ma_uint64 i = 0; i < read; ++i, ++frame) {
            float sum = 0.0f;
            for (ma_uint32 c = 0; c < channels; ++c) {
                sum += buffer[static_cast<std::size_t>(i) * channels + c];
            }
            const float value = sum / static_cast<float>(channels);
            const std::size_t column = std::min<std::size_t>(
                count - 1, static_cast<std::size_t>(frame * count / std::max<std::uint64_t>(1, info->frames)));
            wave.low[column] = std::min(wave.low[column], value);
            wave.high[column] = std::max(wave.high[column], value);
        }
    }
    ma_decoder_uninit(&decoder);
    return wave;
}

std::optional<DecodedSound> decodeSound(std::span<const std::uint8_t> bytes) {
    const ma_decoder_config config = ma_decoder_config_init(ma_format_f32, 0, 0);
    ma_decoder decoder;
    if (ma_decoder_init_memory(bytes.data(), bytes.size(), &config, &decoder) != MA_SUCCESS) {
        return std::nullopt;
    }
    DecodedSound sound;
    sound.info.channels = static_cast<int>(std::max<ma_uint32>(1, decoder.outputChannels));
    sound.info.sampleRate = static_cast<int>(decoder.outputSampleRate);
    const auto channels = static_cast<std::size_t>(sound.info.channels);
    ma_uint64 length = 0;
    if (ma_decoder_get_length_in_pcm_frames(&decoder, &length) == MA_SUCCESS && length > 0) {
        sound.samples.reserve(static_cast<std::size_t>(length) * channels);
    }
    // Порциями до конца: длина из заголовка у потоковых форматов бывает неточной или неизвестной.
    std::vector<float> buffer(std::size_t{4096} * channels);
    ma_uint64 read = 0;
    while (ma_decoder_read_pcm_frames(&decoder, buffer.data(), 4096, &read) == MA_SUCCESS && read > 0) {
        sound.samples.insert(sound.samples.end(), buffer.begin(),
                             buffer.begin() + static_cast<std::ptrdiff_t>(static_cast<std::size_t>(read) * channels));
    }
    ma_decoder_uninit(&decoder);
    sound.info.frames = sound.samples.size() / channels;
    return sound;
}

std::vector<float> readLooped(std::span<const std::uint8_t> bytes, const SoundTuning& tuning, std::uint64_t startFrame,
                              std::uint64_t frames, std::uint64_t chunk, bool serviceSpareStep) {
    const ma_decoder_config config = ma_decoder_config_init(ma_format_f32, 0, 0);
    ma_decoder decoders[2];
    if (ma_decoder_init_memory(bytes.data(), bytes.size(), &config, &decoders[0]) != MA_SUCCESS) {
        return {};
    }
    VoiceSource source;
    source.decoders = {&decoders[0], nullptr};
    source.channels = std::max<ma_uint32>(1, decoders[0].outputChannels);
    ma_decoder_get_length_in_pcm_frames(&decoders[0], &source.length);
    source.loop = true;
    source.loopEnd = ~ma_uint64{0};
    if (tuning.loopLength > 0) {
        source.loopStart = tuning.loopStart;
        source.loopEnd = tuning.loopStart + tuning.loopLength;
    }
    const bool spare =
        source.loopStart > 0 && ma_decoder_init_memory(bytes.data(), bytes.size(), &config, &decoders[1]) == MA_SUCCESS;
    if (spare) {
        source.decoders[1] = &decoders[1];
        ma_decoder_seek_to_pcm_frame(&decoders[1], source.loopStart);
        source.spare.store(kSpareReady1);
    }
    sourceSeek(&source.base, startFrame);
    std::vector<float> out(static_cast<std::size_t>(frames) * source.channels);
    ma_uint64 done = 0;
    while (done < frames) {
        ma_uint64 read = 0;
        const ma_uint64 want = std::min<ma_uint64>(std::max<ma_uint64>(1, chunk), frames - done);
        sourceRead(&source.base, out.data() + done * source.channels, want, &read);
        if (read == 0) {
            out.resize(static_cast<std::size_t>(done) * source.channels);
            break;
        }
        done += read;
        if (serviceSpareStep) {
            serviceSpare(source);
        }
    }
    if (spare) {
        ma_decoder_uninit(&decoders[1]);
    }
    ma_decoder_uninit(&decoders[0]);
    return out;
}

} // namespace rccfrg::audio
