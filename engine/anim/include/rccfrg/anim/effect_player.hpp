#pragma once

#include <rccfrg/data/animation.hpp>

#include <vector>

namespace rccfrg::anim {

// Проигрыватель анимации эффекта — таймлайн (docs/architecture/06-animation.md): кадры листа
// эффекта и события кадров (звук, вспышки, тряска). Без графики: экран боя спрашивает текущие
// ячейки и забирает события. Время — логические шаги (60 в секунду), ускорение — несколько шагов
// за раз, события пропущенных кадров не теряются.
class EffectPlayer {
public:
    // Начать анимацию (nullptr — остановить). Кадр 0 и его события наступают на первом advance().
    void play(const data::AnimationDef* animation);
    void stop() noexcept;

    // steps логических шагов (ускорение боя ×2 — два шага за кадр экрана).
    void advance(int steps = 1);

    [[nodiscard]] const data::AnimationDef* animation() const noexcept { return m_animation; }
    // Анимация играет (кадры, вспышки или тряска ещё не закончились).
    [[nodiscard]] bool playing() const noexcept { return m_animation != nullptr && !m_finished; }
    [[nodiscard]] bool finished() const noexcept { return m_finished; }
    // Текущий кадр (-1 — ещё не начат или кадры кончились, а события ещё идут).
    [[nodiscard]] int frame() const noexcept { return m_frame; }
    // Ячейки текущего кадра (пусто — ничего не рисуется).
    [[nodiscard]] const std::vector<data::AnimationCell>& cells() const noexcept;
    // Кадр удара наступил в последнем advance() — пора показать цифры урона.
    [[nodiscard]] bool hitNow() const noexcept { return m_hitNow; }
    // Кадр удара уже был.
    [[nodiscard]] bool hitReached() const noexcept { return m_hitReached; }
    // События кадров, наступивших в последнем advance() (по порядку кадров).
    [[nodiscard]] const std::vector<const data::AnimationEvent*>& events() const noexcept { return m_events; }

private:
    const data::AnimationDef* m_animation = nullptr;
    int m_step = 0; // сколько шагов прошло
    int m_frame = -1;
    int m_duration = 0;
    bool m_finished = false;
    bool m_hitNow = false;
    bool m_hitReached = false;
    std::vector<const data::AnimationEvent*> m_events;
};

// Вспышка — цвет поверх цели или экрана, гаснет линейно за steps шагов.
class Flash {
public:
    void start(data::Rgba8 color, int steps) noexcept;
    void advance(int steps = 1) noexcept;
    [[nodiscard]] bool active() const noexcept { return m_left > 0; }
    // Цвет с текущей прозрачностью (a = 0, когда вспышки нет).
    [[nodiscard]] data::Rgba8 color() const noexcept;

private:
    data::Rgba8 m_color{};
    int m_steps = 0;
    int m_left = 0;
};

// Тряска — затухающее смещение по горизонтали (в пикселях интерфейса), туда-обратно с периодом
// kPeriod шагов. Одинакова на всех платформах (без случайности).
class Shake {
public:
    static constexpr int kPeriod = 6;

    void start(int power, int steps) noexcept;
    void advance(int steps = 1) noexcept;
    [[nodiscard]] bool active() const noexcept { return m_left > 0; }
    [[nodiscard]] float offset() const noexcept;

private:
    int m_power = 0;
    int m_steps = 0;
    int m_left = 0;
    int m_time = 0;
};

} // namespace rccfrg::anim
