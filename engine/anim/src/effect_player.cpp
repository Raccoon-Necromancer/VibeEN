#include <rccfrg/anim/effect_player.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace rccfrg::anim {

namespace {

const std::vector<data::AnimationCell> kNoCells;

} // namespace

void EffectPlayer::play(const data::AnimationDef* animation) {
    m_animation = animation;
    m_step = 0;
    m_frame = -1;
    m_duration = animation != nullptr ? std::max(1, animation->durationSteps()) : 0;
    m_finished = animation == nullptr;
    m_hitNow = false;
    m_hitReached = false;
    m_events.clear();
}

void EffectPlayer::stop() noexcept {
    m_animation = nullptr;
    m_frame = -1;
    m_finished = true;
    m_hitNow = false;
    m_events.clear();
}

void EffectPlayer::advance(int steps) {
    m_events.clear();
    m_hitNow = false;
    if (m_animation == nullptr || m_finished) {
        return;
    }
    const data::AnimationDef& animation = *m_animation;
    const int frameSteps = std::max(1, animation.frameSteps);
    const int frames = static_cast<int>(animation.frames.size());
    const int hit = animation.hitFrame();
    for (int i = 0; i < std::max(1, steps); ++i) {
        // Последний кадр виден все свои шаги: конец — на следующем шаге после длительности.
        if (m_step >= m_duration) {
            m_finished = true;
            m_frame = -1;
            // Кадр удара не теряется, даже если его не было (анимация без кадра удара).
            if (!m_hitReached) {
                m_hitReached = true;
                m_hitNow = true;
            }
            break;
        }
        if (m_step % frameSteps == 0) {
            const int frame = m_step / frameSteps;
            if (frame < frames) {
                for (const data::AnimationEvent& event : animation.events) {
                    if (event.frame == frame) {
                        m_events.push_back(&event);
                    }
                }
                if (frame == hit && !m_hitReached) {
                    m_hitReached = true;
                    m_hitNow = true;
                }
            }
        }
        const int frame = m_step / frameSteps;
        m_frame = frame < frames ? frame : -1;
        ++m_step;
    }
}

const std::vector<data::AnimationCell>& EffectPlayer::cells() const noexcept {
    if (m_animation == nullptr || m_frame < 0 || m_frame >= static_cast<int>(m_animation->frames.size())) {
        return kNoCells;
    }
    return m_animation->frames[static_cast<std::size_t>(m_frame)];
}

void Flash::start(data::Rgba8 color, int steps) noexcept {
    m_color = color;
    m_steps = std::max(1, steps);
    m_left = m_steps;
}

void Flash::advance(int steps) noexcept {
    m_left = std::max(0, m_left - std::max(1, steps));
}

data::Rgba8 Flash::color() const noexcept {
    data::Rgba8 color = m_color;
    if (m_left <= 0) {
        color.a = 0;
        return color;
    }
    color.a = static_cast<std::uint8_t>(static_cast<int>(m_color.a) * m_left / m_steps);
    return color;
}

void Shake::start(int power, int steps) noexcept {
    m_power = std::max(0, power);
    m_steps = std::max(1, steps);
    m_left = m_steps;
    m_time = 0;
}

void Shake::advance(int steps) noexcept {
    const int count = std::max(1, steps);
    m_left = std::max(0, m_left - count);
    m_time += count;
}

float Shake::offset() const noexcept {
    if (m_left <= 0) {
        return 0.0f;
    }
    // Треугольная волна: 0 → +1 → 0 → −1 → 0 за kPeriod шагов, амплитуда затухает к концу.
    const int phase = m_time % kPeriod;
    const float quarter = static_cast<float>(kPeriod) / 4.0f;
    float wave = static_cast<float>(phase) / quarter; // 0…4
    if (wave <= 1.0f) {
        // 0 → 1
    } else if (wave <= 3.0f) {
        wave = 2.0f - wave; // 1 → −1
    } else {
        wave = wave - 4.0f; // −1 → 0
    }
    const float fade = static_cast<float>(m_left) / static_cast<float>(m_steps);
    return static_cast<float>(m_power) * fade * wave;
}

} // namespace rccfrg::anim
