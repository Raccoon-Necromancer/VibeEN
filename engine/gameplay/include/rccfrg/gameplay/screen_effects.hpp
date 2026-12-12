#pragma once

// Эффекты экрана карты (шаг M13a): тон, вспышка, размытие и волна. Команды "screen-tone", "screen-flash",
// "screen-effect" и API плагинов меняют их плавно за заданное число шагов логики; filters() отдаёт фильтры мира
// для Renderer::setWorldFilters. Нейтральное состояние (тон 0, без вспышки и эффектов) — ни одного фильтра: мир
// рисуется сразу на экран, без цели (решение 4 плана M13).
//
// Тон и эффекты — состояние игры: они переживают переход между картами и лежат в снимке сохранения (Saved).
// Вспышка — нет: после загрузки её не видно.

#include <rccfrg/data/event.hpp>
#include <rccfrg/data/save_file.hpp>
#include <rccfrg/render/filters.hpp>

#include <array>
#include <cstddef>
#include <span>

namespace rccfrg::gameplay {

class ScreenEffects {
public:
    // Состояние для снимка: цели уже достигнуты.
    struct Saved {
        render::Tone tone;
        float blur = 0.0f; // радиус, пиксели мира
        float wave = 0.0f; // размах, пиксели мира

        [[nodiscard]] bool neutral() const noexcept { return tone.isNeutral() && blur <= 0.0f && wave <= 0.0f; }
        friend bool operator==(const Saved&, const Saved&) = default;
    };

    // Тон к target за frames шагов (0 — сразу).
    void setTone(const render::Tone& target, int frames) noexcept;
    // Вспышка цвета color (color.a — сила) гаснет за frames шагов.
    void flash(render::Color color, int frames) noexcept;
    // Размытие или волна к силе strength (пиксели мира, 0 — снять) за frames шагов.
    void setEffect(data::ScreenEffectKind kind, float strength, int frames) noexcept;
    // Один шаг логики.
    void update() noexcept;
    // Всё нейтрально (новая игра, титул).
    void reset() noexcept;

    [[nodiscard]] const render::Tone& tone() const noexcept { return m_tone; }
    [[nodiscard]] const render::Tone& toneTarget() const noexcept { return m_toneTarget; }
    [[nodiscard]] render::Color flashColor() const noexcept;
    [[nodiscard]] float blur() const noexcept { return m_blur.value; }
    [[nodiscard]] float wave() const noexcept { return m_wave.value; }
    // Что-то ещё меняется (команда с "wait" ждёт его конца сама — по числу шагов).
    [[nodiscard]] bool changing() const noexcept;

    // Фильтры мира: scale — пикселей цели мира на пиксель мира (Renderer::worldSnapScale), quality — качество
    // эффектов (уже без «авто»): на низком размытия нет, на среднем — в четверть разрешения. weather — затемнение
    // грозы и молнии (Weather::colorMatrix): после тона и вспышки, в той же матрице. Массив внутри объекта — без
    // выделений памяти; действует до следующего вызова.
    [[nodiscard]] std::span<const render::ScreenFilter> filters(double scale, data::EffectsQuality quality,
                                                                const render::ColorMatrix& weather = {}) noexcept;

    [[nodiscard]] Saved saved() const noexcept;
    void restore(const Saved& saved) noexcept;

private:
    struct Ramp {
        float value = 0.0f;
        float from = 0.0f;
        float target = 0.0f;
        int frames = 0;
        int step = 0;

        void start(float to, int duration) noexcept;
        void update() noexcept;
        [[nodiscard]] bool changing() const noexcept { return step < frames; }
    };

    render::Tone m_tone;
    render::Tone m_toneFrom;
    render::Tone m_toneTarget;
    int m_toneFrames = 0;
    int m_toneStep = 0;
    render::Color m_flash{1.0f, 1.0f, 1.0f, 0.0f};
    int m_flashFrames = 0;
    int m_flashLeft = 0;
    Ramp m_blur;
    Ramp m_wave;
    float m_wavePhase = 0.0f;
    std::array<render::ScreenFilter, 3> m_filters{};
};

} // namespace rccfrg::gameplay
