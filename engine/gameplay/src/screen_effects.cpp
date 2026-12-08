#include <rccfrg/gameplay/screen_effects.hpp>

#include <algorithm>
#include <numbers>

namespace rccfrg::gameplay {

namespace {

// Волна: полный оборот фазы за 2 секунды, 3 волны на высоту экрана.
constexpr float kWavePhaseStep = 2.0f * std::numbers::pi_v<float> / 120.0f;
constexpr float kWaveFrequency = 3.0f;

} // namespace

void ScreenEffects::Ramp::start(float to, int duration) noexcept {
    from = value;
    target = to;
    frames = std::max(0, duration);
    step = 0;
    if (frames == 0) {
        value = target;
    }
}

void ScreenEffects::Ramp::update() noexcept {
    if (step >= frames) {
        return;
    }
    ++step;
    const float t = static_cast<float>(step) / static_cast<float>(frames);
    value = from + (target - from) * t;
}

void ScreenEffects::setTone(const render::Tone& target, int frames) noexcept {
    m_toneFrom = m_tone;
    m_toneTarget = target;
    m_toneFrames = std::max(0, frames);
    m_toneStep = 0;
    if (m_toneFrames == 0) {
        m_tone = target;
    }
}

void ScreenEffects::flash(render::Color color, int frames) noexcept {
    m_flash = color;
    m_flashFrames = std::max(1, frames);
    m_flashLeft = m_flashFrames;
}

void ScreenEffects::setEffect(data::ScreenEffectKind kind, float strength, int frames) noexcept {
    const float value = std::clamp(strength, 0.0f, static_cast<float>(data::kMaxScreenEffectStrength));
    (kind == data::ScreenEffectKind::Blur ? m_blur : m_wave).start(value, frames);
}

void ScreenEffects::update() noexcept {
    if (m_toneStep < m_toneFrames) {
        ++m_toneStep;
        m_tone = render::Tone::lerp(m_toneFrom, m_toneTarget,
                                    static_cast<float>(m_toneStep) / static_cast<float>(m_toneFrames));
    }
    if (m_flashLeft > 0) {
        --m_flashLeft;
    }
    m_blur.update();
    m_wave.update();
    if (m_wave.value > 0.0f) {
        m_wavePhase += kWavePhaseStep;
        if (m_wavePhase > 2.0f * std::numbers::pi_v<float>) {
            m_wavePhase -= 2.0f * std::numbers::pi_v<float>;
        }
    }
}

void ScreenEffects::reset() noexcept {
    *this = ScreenEffects{};
}

render::Color ScreenEffects::flashColor() const noexcept {
    render::Color color = m_flash;
    color.a = m_flashLeft > 0 ? m_flash.a * static_cast<float>(m_flashLeft) / static_cast<float>(m_flashFrames) : 0.0f;
    return color;
}

bool ScreenEffects::changing() const noexcept {
    return m_toneStep < m_toneFrames || m_flashLeft > 0 || m_blur.changing() || m_wave.changing();
}

std::span<const render::ScreenFilter> ScreenEffects::filters(double scale, data::EffectsQuality quality,
                                                             const render::ColorMatrix& weather) noexcept {
    std::size_t count = 0;
    // Тон, погода и вспышка — одна матрица цвета.
    render::ColorMatrix color = render::toneMatrix(m_tone);
    if (!weather.isIdentity()) {
        color = color.then(weather);
    }
    if (const render::Color flash = flashColor(); flash.a > 0.0f) {
        color = color.then(render::flashMatrix(flash));
    }
    if (!color.isIdentity()) {
        m_filters[count++] = render::ScreenFilter::colorMatrix(color);
    }
    const auto pixels = static_cast<float>(std::max(scale, 1.0));
    if (m_wave.value > 0.0f) {
        m_filters[count++] = render::ScreenFilter::wave(m_wave.value * pixels, kWaveFrequency, m_wavePhase);
    }
    if (m_blur.value > 0.0f && quality != data::EffectsQuality::Low) {
        m_filters[count++] =
            render::ScreenFilter::blur(m_blur.value * pixels, quality == data::EffectsQuality::Medium ? 4 : 2);
    }
    return {m_filters.data(), count};
}

ScreenEffects::Saved ScreenEffects::saved() const noexcept {
    return {m_toneTarget, m_blur.target, m_wave.target};
}

void ScreenEffects::restore(const Saved& saved) noexcept {
    reset();
    m_tone = saved.tone;
    m_toneTarget = saved.tone;
    m_toneFrom = saved.tone;
    m_blur.value = m_blur.from = m_blur.target = std::max(0.0f, saved.blur);
    m_wave.value = m_wave.from = m_wave.target = std::max(0.0f, saved.wave);
}

} // namespace rccfrg::gameplay
