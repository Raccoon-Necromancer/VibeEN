#pragma once

// Позиционный звук (шаг M15b, решение 7 плана M15): громкость и панорама источника — своими формулами по расстоянию от
// слушателя (центра камеры) до источника, а не пространственным звуком miniaudio: одинаково на всех платформах.
// Громкость падает линейно до нуля на радиусе, панорама — по горизонтали (источник слева — слева), на зацикленной карте
// расстояние считается до ближайшей копии источника — через край.
//
// SoundSources — источники звука страниц событий карты: каждый шаг карта даёт список (событие, звук, клетка), здесь
// решается, какие звучат. Источник за радиусом не держит голоса; голосов меньше, чем источников в радиусе, — звучат
// ближние. Голоса — источники модуля звука (audio::AudioSystem::startEmitter).

#include <rccfrg/audio/audio.hpp>
#include <rccfrg/data/event.hpp>
#include <rccfrg/data/project.hpp>

#include <span>
#include <string>
#include <vector>

namespace rccfrg::gameplay {

// Панорама источника сбоку: не до самого края — звук одним ухом звучит неестественно.
inline constexpr float kMaxPositionalPan = 0.8f;

struct PositionalMix {
    float volume = 0.0f; // 0–1
    float pan = 0.0f; // −kMaxPositionalPan…kMaxPositionalPan
    float distance = 0.0f; // клетки
};

// Координаты и радиус — в клетках (дробные: середина клетки, шаг — по пути). wrapWidth и wrapHeight больше 0 — ось
// зациклена, её длина в клетках: расстояние — через край, если так ближе.
[[nodiscard]] PositionalMix positionalMix(float listenerX, float listenerY, float sourceX, float sourceY, float radius,
                                          float wrapWidth = 0.0f, float wrapHeight = 0.0f) noexcept;

class SoundSources {
public:
    struct Source {
        int key = 0; // событие (ID)
        const data::SoundSource* sound = nullptr; // источник страницы: живёт, пока загружена карта
        float x = 0.0f; // середина события, клетки
        float y = 0.0f;
        bool visible = true; // событие на экране ("onScreen")
    };

    SoundSources() = default;
    SoundSources(const SoundSources&) = delete;
    SoundSources& operator=(const SoundSources&) = delete;
    ~SoundSources();

    // audio — nullptr: без звука (выбор источников всё равно идёт — тесты). paths — для путей файлов.
    void bind(audio::AudioSystem* audio, const data::ProjectPaths* paths) noexcept;

    // Шаг карты: какие источники звучат и как. Слушатель — центр камеры, клетки.
    void update(std::span<const Source> sources, float listenerX, float listenerY, float wrapWidth = 0.0f,
                float wrapHeight = 0.0f);
    // Все затихают (бой, уход с карты, выключенный позиционный звук).
    void stopAll(float fadeSeconds = 0.3f);

    // Сколько источников звучит и какие (ID событий) — для отладки и тестов.
    [[nodiscard]] int playing() const noexcept { return static_cast<int>(m_playing.size()); }
    [[nodiscard]] bool isPlaying(int key) const noexcept;
    // Громкость источника в последнем шаге (без громкости метаданных); 0 — не звучит.
    [[nodiscard]] float volumeOf(int key) const noexcept;

private:
    struct Playing {
        int key = 0;
        const data::SoundSource* sound = nullptr;
        int emitter = 0; // номер источника модуля звука; 0 — без звука (нет системы или голоса)
        float volume = 0.0f;
        int loggedStep = -1; // громкость в логе, десятые доли (проверки CI)
    };

    void log(const Playing& playing, float pan) const;

    audio::AudioSystem* m_audio = nullptr;
    const data::ProjectPaths* m_paths = nullptr;
    std::vector<Playing> m_playing = [] {
        std::vector<Playing> list;
        list.reserve(audio::kMaxEmitters);
        return list;
    }();
};

} // namespace rccfrg::gameplay
