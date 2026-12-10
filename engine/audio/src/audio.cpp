#include <rccfrg/audio/audio.hpp>
#include <rccfrg/audio/decode.hpp>

#include <rccfrg/core/file.hpp>
#include <rccfrg/core/log.hpp>
#include <rccfrg/core/pool.hpp>
#include <rccfrg/core/resources.hpp>

#include <miniaudio.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <map>
#include <set>
#include <vector>

namespace rccfrg::audio {

namespace {

using Bytes = std::shared_ptr<const std::vector<std::uint8_t>>;

ma_uint64 milliseconds(float seconds) {
    return static_cast<ma_uint64>(std::max(0.0f, seconds) * 1000.0f);
}

// Декодер для miniaudio с позицией в атомарной переменной. Позицию музыки (musicState) спрашивает
// главный поток, а сам декодер её меняет в потоке звука: чтение напрямую из декодера — гонка (TSan).
struct VoiceSource {
    ma_data_source_base base{}; // первым: miniaudio приводит адрес источника к ma_data_source_base
    ma_decoder* decoder = nullptr;
    std::atomic<ma_uint64> cursor{0};
};

VoiceSource& sourceOf(ma_data_source* data) {
    return *static_cast<VoiceSource*>(data);
}

ma_result sourceRead(ma_data_source* data, void* out, ma_uint64 count, ma_uint64* read) {
    VoiceSource& source = sourceOf(data);
    const ma_result result = ma_decoder_read_pcm_frames(source.decoder, out, count, read);
    ma_uint64 cursor = 0;
    if (ma_decoder_get_cursor_in_pcm_frames(source.decoder, &cursor) == MA_SUCCESS) {
        source.cursor.store(cursor, std::memory_order_relaxed);
    }
    return result;
}

ma_result sourceSeek(ma_data_source* data, ma_uint64 frame) {
    VoiceSource& source = sourceOf(data);
    const ma_result result = ma_decoder_seek_to_pcm_frame(source.decoder, frame);
    if (result == MA_SUCCESS) {
        source.cursor.store(frame, std::memory_order_relaxed);
    }
    return result;
}

ma_result sourceFormat(ma_data_source* data, ma_format* format, ma_uint32* channels, ma_uint32* sampleRate,
                       ma_channel* channelMap, size_t channelMapCap) {
    return ma_decoder_get_data_format(sourceOf(data).decoder, format, channels, sampleRate, channelMap, channelMapCap);
}

ma_result sourceCursor(ma_data_source* data, ma_uint64* cursor) {
    *cursor = sourceOf(data).cursor.load(std::memory_order_relaxed);
    return MA_SUCCESS;
}

ma_result sourceLength(ma_data_source* data, ma_uint64* length) {
    return ma_decoder_get_length_in_pcm_frames(sourceOf(data).decoder, length);
}

const ma_data_source_vtable kVoiceSource = {sourceRead, sourceSeek, sourceFormat, sourceCursor, sourceLength,
                                            nullptr,    0};

// Звук, который сейчас играет: байты файла, декодер из памяти и сам звук miniaudio.
// Адрес не должен меняться (miniaudio хранит указатели): голос живёт в блоке пула (M12d) — звук без выделения памяти.
struct Voice {
    Bytes bytes;
    ma_decoder decoder{};
    VoiceSource source;
    ma_sound sound{};
    bool decoderReady = false;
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
        if (decoderReady) {
            ma_decoder_uninit(&decoder);
        }
    }
};

// Без устройства: ничего не играет, но выбор музыки и громкость запоминаются.
class SilentAudio final : public AudioSystem {
public:
    bool available() const override { return false; }
    void playMusic(const std::string& path, float volume, float) override {
        if (path != m_music.path) {
            m_music = {path, volume, 0.0};
        }
        m_music.volume = volume;
    }
    void stopMusic(float) override { m_music = {}; }
    const std::string& currentMusic() const override { return m_music.path; }
    // Без устройства «однократная» музыка сразу закончилась.
    void playMusicOnce(const std::string&, float, float) override { m_music = {}; }
    MusicState musicState() const override { return m_music; }
    void resumeMusic(const MusicState& state, float) override {
        if (state.path != m_music.path) {
            m_music = state;
        }
    }
    void playSound(const std::string&, float, float) override {}
    int activeSounds() const override { return 0; }
    void setVolume(Bus bus, float value) override { m_volumes[static_cast<int>(bus)] = std::clamp(value, 0.0f, 1.0f); }
    float volume(Bus bus) const override { return m_volumes[static_cast<int>(bus)]; }
    void pause() override { m_paused = true; }
    void resume() override { m_paused = false; }
    bool paused() const override { return m_paused; }
    void update() override {}
    void setResources(core::Resources*) override {}
    void forgetFiles() override {}

private:
    MusicState m_music;
    float m_volumes[3] = {1.0f, 1.0f, 1.0f};
    std::atomic<bool> m_paused{false};
};

class MiniaudioSystem final : public AudioSystem {
    using VoicePtr = core::Pool<Voice>::Ptr;
    static constexpr std::size_t kMaxSounds = 32; // звуков сразу

    static std::vector<VoicePtr> reserved(std::size_t count) {
        std::vector<VoicePtr> list;
        list.reserve(count);
        return list;
    }

public:
    ~MiniaudioSystem() override {
        m_sounds.clear();
        m_fading.clear();
        m_music.reset();
        if (m_groupsReady) {
            ma_sound_group_uninit(&m_soundGroup);
            ma_sound_group_uninit(&m_musicGroup);
        }
        if (m_engineReady) {
            ma_engine_uninit(&m_engine);
        }
    }

    bool init() {
        ma_engine_config config = ma_engine_config_init();
        if (ma_engine_init(&config, &m_engine) != MA_SUCCESS) {
            return false;
        }
        m_engineReady = true;
        if (ma_sound_group_init(&m_engine, 0, nullptr, &m_musicGroup) != MA_SUCCESS) {
            return false;
        }
        if (ma_sound_group_init(&m_engine, 0, nullptr, &m_soundGroup) != MA_SUCCESS) {
            ma_sound_group_uninit(&m_musicGroup);
            return false;
        }
        m_groupsReady = true;
        if (ma_device* device = ma_engine_get_device(&m_engine)) {
            const ma_backend backend = device->pContext->backend;
            RCCFRG_LOG_INFO("audio", "Звук: %s, %u Гц, каналов: %u%s", ma_get_backend_name(backend),
                            ma_engine_get_sample_rate(&m_engine), ma_engine_get_channels(&m_engine),
                            backend == ma_backend_null ? " — устройства вывода нет, звук не слышен" : "");
        }
        return true;
    }

    bool available() const override { return true; }

    void playMusic(const std::string& path, float volume, float fadeSeconds) override {
        if (path.empty()) {
            stopMusic(fadeSeconds);
            return;
        }
        if (path == m_musicPath && m_music) {
            ma_sound_set_volume(&m_music->sound, volume);
            m_musicVolume = volume;
            return;
        }
        startMusic(path, volume, fadeSeconds, true, 0.0);
    }

    void stopMusic(float fadeSeconds) override {
        fadeOutMusic(fadeSeconds);
        m_musicPath.clear();
    }

    const std::string& currentMusic() const override { return m_musicPath; }

    void playMusicOnce(const std::string& path, float volume, float fadeSeconds) override {
        if (path.empty()) {
            stopMusic(fadeSeconds);
            return;
        }
        startMusic(path, volume, fadeSeconds, false, 0.0);
    }

    MusicState musicState() const override {
        MusicState state{m_musicPath, m_musicVolume, 0.0};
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
            ma_sound_set_volume(&m_music->sound, state.volume);
            m_musicVolume = state.volume;
            return;
        }
        startMusic(state.path, state.volume, fadeSeconds, true, state.seconds);
    }

    void playSound(const std::string& path, float volume, float pitch) override {
        // Предохранитель: десятки одинаковых звуков в одном кадре только искажают звук (kMaxSounds).
        if (m_sounds.size() >= kMaxSounds) {
            return;
        }
        auto voice = makeVoice(path, &m_soundGroup);
        if (!voice) {
            return;
        }
        ma_sound_set_volume(&voice->sound, volume);
        ma_sound_set_pitch(&voice->sound, pitch);
        ma_sound_start(&voice->sound);
        m_sounds.push_back(std::move(voice));
    }

    int activeSounds() const override { return static_cast<int>(m_sounds.size()); }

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
        const auto finished = [](const VoicePtr& voice) {
            return !ma_sound_is_playing(&voice->sound) || ma_sound_at_end(&voice->sound);
        };
        if (!m_paused) {
            std::erase_if(m_sounds, finished);
            std::erase_if(m_fading, finished);
            // Однократная музыка (фанфары) доиграла — тишина.
            if (m_music && !m_musicLoops && ma_sound_at_end(&m_music->sound)) {
                m_music.reset();
                m_musicPath.clear();
            }
        }
    }

private:
    void startMusic(const std::string& path, float volume, float fadeSeconds, bool loop, double seconds) {
        fadeOutMusic(fadeSeconds);
        m_musicPath = path;
        m_musicVolume = volume;
        m_musicLoops = loop;
        m_music = makeVoice(path, &m_musicGroup);
        if (!m_music) {
            return;
        }
        if (seconds > 0.0) {
            ma_uint32 sampleRate = 0;
            if (ma_sound_get_data_format(&m_music->sound, nullptr, nullptr, &sampleRate, nullptr, 0) == MA_SUCCESS &&
                sampleRate > 0) {
                ma_uint64 length = 0;
                ma_uint64 frame = static_cast<ma_uint64>(seconds * static_cast<double>(sampleRate));
                if (ma_sound_get_length_in_pcm_frames(&m_music->sound, &length) == MA_SUCCESS && length > 0) {
                    frame %= length;
                }
                ma_sound_seek_to_pcm_frame(&m_music->sound, frame);
            }
        }
        ma_sound_set_looping(&m_music->sound, loop ? MA_TRUE : MA_FALSE);
        ma_sound_set_volume(&m_music->sound, volume);
        ma_sound_set_fade_in_milliseconds(&m_music->sound, 0.0f, 1.0f, milliseconds(fadeSeconds));
        ma_sound_start(&m_music->sound);
    }

    void fadeOutMusic(float fadeSeconds) {
        if (!m_music) {
            return;
        }
        ma_sound_stop_with_fade_in_milliseconds(&m_music->sound, milliseconds(fadeSeconds));
        m_fading.push_back(std::move(m_music));
    }

    void setResources(core::Resources* resources) override {
        m_resources = resources;
        m_files.clear();
    }

    void forgetFiles() override {
        m_files.clear();
        m_missing.clear();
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

    VoicePtr makeVoice(const std::string& path, ma_sound_group* group) {
        Bytes bytes = load(path);
        if (!bytes) {
            return nullptr;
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
        ma_data_source_config source = ma_data_source_config_init();
        source.vtable = &kVoiceSource;
        if (ma_data_source_init(&source, &voice->source.base) != MA_SUCCESS) {
            return nullptr;
        }
        voice->source.decoder = &voice->decoder;
        voice->sourceReady = true;
        if (ma_sound_init_from_data_source(&m_engine, &voice->source, MA_SOUND_FLAG_NO_SPATIALIZATION, group,
                                           &voice->sound) != MA_SUCCESS) {
            RCCFRG_LOG_WARN("audio", "%s: не удалось начать звук", path.c_str());
            return nullptr;
        }
        voice->soundReady = true;
        return voice;
    }

    ma_engine m_engine{};
    ma_sound_group m_musicGroup{};
    ma_sound_group m_soundGroup{};
    bool m_engineReady = false;
    bool m_groupsReady = false;
    // pause() и resume() можно звать из наблюдателя событий SDL — не обязательно из главного потока.
    std::atomic<bool> m_paused{false};
    float m_volumes[3] = {1.0f, 1.0f, 1.0f};

    core::Resources* m_resources = nullptr;
    std::map<std::string, Bytes, std::less<>> m_files; // без реестра
    std::set<std::string, std::less<>> m_missing; // о каких файлах уже предупредили
    std::string m_musicPath;
    float m_musicVolume = 1.0f;
    bool m_musicLoops = true;
    // Пул голосов — раньше голосов: удаляется после них.
    core::Pool<Voice> m_voices{"audio.voices", kMaxSounds + 8};
    VoicePtr m_music;
    std::vector<VoicePtr> m_fading; // прежняя музыка затихает
    std::vector<VoicePtr> m_sounds = reserved(kMaxSounds);
};

} // namespace

std::unique_ptr<AudioSystem> AudioSystem::create(const AudioConfig& config) {
    if (config.device) {
        auto system = std::make_unique<MiniaudioSystem>();
        if (system->init()) {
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

} // namespace rccfrg::audio
