#include <rccfrg/gameplay/sound_sources.hpp>

#include <rccfrg/core/log.hpp>

#include <algorithm>
#include <array>
#include <cmath>

namespace rccfrg::gameplay {

namespace {

// Разница координат по оси длиной size (0 — не зациклена): до ближайшей копии.
float axisDelta(float from, float to, float size) noexcept {
    float delta = to - from;
    if (size > 0.0f) {
        delta = std::remainder(delta, size);
    }
    return delta;
}

} // namespace

PositionalMix positionalMix(float listenerX, float listenerY, float sourceX, float sourceY, float radius,
                            float wrapWidth, float wrapHeight) noexcept {
    const float dx = axisDelta(listenerX, sourceX, wrapWidth);
    const float dy = axisDelta(listenerY, sourceY, wrapHeight);
    PositionalMix mix;
    mix.distance = std::sqrt(dx * dx + dy * dy);
    if (radius <= 0.0f || mix.distance >= radius) {
        return mix;
    }
    mix.volume = 1.0f - mix.distance / radius;
    // Направление по горизонтали; вблизи (меньше клетки) — к середине: источник «под ногами» звучит с обеих сторон.
    mix.pan = std::clamp(dx / std::max(mix.distance, 1.0f), -1.0f, 1.0f) * kMaxPositionalPan;
    return mix;
}

SoundSources::~SoundSources() {
    stopAll();
}

void SoundSources::bind(audio::AudioSystem* audio, const data::ProjectPaths* paths) noexcept {
    m_audio = audio;
    m_paths = paths;
}

bool SoundSources::isPlaying(int key) const noexcept {
    return std::any_of(m_playing.begin(), m_playing.end(), [&](const Playing& p) { return p.key == key; });
}

float SoundSources::volumeOf(int key) const noexcept {
    const auto it = std::find_if(m_playing.begin(), m_playing.end(), [&](const Playing& p) { return p.key == key; });
    return it != m_playing.end() ? it->volume : 0.0f;
}

void SoundSources::log(const Playing& playing, float pan) const {
    RCCFRG_LOG_INFO("audio", "Источник звука события %d (%s): громкость %.1f, панорама %.2f", playing.key,
                    playing.sound->file.c_str(), static_cast<double>(playing.loggedStep) / 10.0,
                    static_cast<double>(pan));
}

void SoundSources::update(std::span<const Source> sources, float listenerX, float listenerY, float wrapWidth,
                          float wrapHeight) {
    // Слышные источники, ближние — первыми; голосов — не больше kMaxEmitters (массив на стеке: без выделений).
    struct Heard {
        const Source* source = nullptr;
        PositionalMix mix;
    };
    std::array<Heard, audio::kMaxEmitters> heard{};
    std::size_t count = 0;
    for (const Source& source : sources) {
        if (source.sound == nullptr || source.sound->file.empty() || (source.sound->onScreen && !source.visible)) {
            continue;
        }
        const PositionalMix mix = positionalMix(listenerX, listenerY, source.x, source.y,
                                                static_cast<float>(source.sound->radius), wrapWidth, wrapHeight);
        if (mix.volume <= 0.0f) {
            continue; // за радиусом — без голоса
        }
        // Вставка по расстоянию в короткий список; дальний за его концом отпадает.
        std::size_t at = count;
        while (at > 0 && heard[at - 1].mix.distance > mix.distance) {
            --at;
        }
        if (at >= heard.size()) {
            continue;
        }
        for (std::size_t i = std::min(count, heard.size() - 1); i > at; --i) {
            heard[i] = heard[i - 1];
        }
        heard[at] = {&source, mix};
        count = std::min(count + 1, heard.size());
    }

    const auto matches = [](const Playing& playing, const Source& source) {
        return playing.key == source.key && playing.sound != nullptr && *playing.sound == *source.sound;
    };
    // Сначала затихают ушедшие за радиус, вытесненные ближними, сменившие звук или страницу: их голоса нужны новым.
    std::erase_if(m_playing, [&](const Playing& playing) {
        for (std::size_t i = 0; i < count; ++i) {
            if (matches(playing, *heard[i].source)) {
                return false;
            }
        }
        if (m_audio != nullptr && playing.emitter != 0) {
            m_audio->stopEmitter(playing.emitter, 0.3f);
        }
        RCCFRG_LOG_INFO("audio", "Источник звука события %d затихает", playing.key);
        return true;
    });
    for (std::size_t i = 0; i < count; ++i) {
        const Source& source = *heard[i].source;
        const PositionalMix& mix = heard[i].mix;
        const float volume = static_cast<float>(source.sound->volume) / 100.0f * mix.volume;
        auto it =
            std::find_if(m_playing.begin(), m_playing.end(), [&](const Playing& p) { return matches(p, source); });
        if (it == m_playing.end()) {
            Playing playing;
            playing.key = source.key;
            playing.sound = source.sound;
            if (m_audio != nullptr) {
                const std::string path = m_paths != nullptr ? m_paths->resolve(source.sound->file) : source.sound->file;
                playing.emitter =
                    m_audio->startEmitter(path, {volume, static_cast<float>(source.sound->pitch) / 100.0f, mix.pan});
            }
            m_playing.push_back(playing); // не больше kMaxEmitters: место зарезервировано
            it = m_playing.end() - 1;
        } else if (m_audio != nullptr && it->emitter != 0) {
            m_audio->moveEmitter(it->emitter, volume, mix.pan);
        }
        it->sound = source.sound; // страница та же, но адрес мог смениться (перезагрузка карты)
        it->volume = volume;
        const int step = static_cast<int>(std::lround(volume * 10.0f));
        if (step != it->loggedStep) {
            it->loggedStep = step;
            log(*it, mix.pan);
        }
    }
}

void SoundSources::stopAll(float fadeSeconds) {
    for (const Playing& playing : m_playing) {
        if (m_audio != nullptr && playing.emitter != 0) {
            m_audio->stopEmitter(playing.emitter, fadeSeconds);
        }
    }
    m_playing.clear();
}

} // namespace rccfrg::gameplay
