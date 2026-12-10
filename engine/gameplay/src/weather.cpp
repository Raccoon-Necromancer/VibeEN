#include <rccfrg/gameplay/weather.hpp>

#include <rccfrg/core/log.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <utility>

namespace rccfrg::gameplay {

namespace {

constexpr double kStep = 1.0 / 60.0;
// Вход на карту и загрузка: погода сразу «идёт» — частицы прожили столько секунд (шагами по 0,1 с).
constexpr int kPrewarmSteps = 30;
constexpr double kPrewarmStep = 0.1;
// Капля дождя: ширина к длине (штрих текстуры занимает её середину).
constexpr float kRainAspect = 0.2f;
constexpr std::uint64_t kDefaultSeed = 0x5EED2026u;

// "#rrggbbaa" (строка короче буфера малых строк — без выделения памяти).
std::string hexColor(int r, int g, int b, double alpha) {
    const int a = static_cast<int>(std::lround(std::clamp(alpha, 0.0, 1.0) * 255.0));
    std::array<char, 16> text{};
    std::snprintf(text.data(), text.size(), "#%02x%02x%02x%02x", r & 255, g & 255, b & 255, a & 255);
    return text.data();
}

// Затемнение грозы силы power при полной грозе.
float stormDarkness(int power) noexcept {
    return 0.18f + 0.03f * static_cast<float>(data::clampWeatherPower(power));
}

// Затемнение дождя: пасмурно, но не сумрак (сила 5 — 0,1).
float rainDarkness(int power) noexcept {
    return 0.05f + 0.01f * static_cast<float>(data::clampWeatherPower(power));
}

// Яркость вспышки молнии на шаге age (0 — удар): вспышка, провал, вторая вспышка, затухание.
float flashEnvelope(int age) noexcept {
    if (age < 3) {
        return 1.0f;
    }
    if (age < 6) {
        return 0.3f;
    }
    if (age < 9) {
        return 0.8f;
    }
    return 0.8f * std::exp(-static_cast<float>(age - 9) / 7.0f);
}
constexpr int kFlashSteps = 40;

} // namespace

std::uint64_t weatherSeed(std::uint64_t playFrames) noexcept {
    return (playFrames + 1u) * std::uint64_t{0x9E3779B97F4A7C15u} ^ kDefaultSeed;
}

Weather::Weather() : m_random(kDefaultSeed) {}

scene::ParticleSystem& Weather::particles() {
    if (!m_particles) {
        m_particles = std::make_unique<scene::ParticleSystem>(kCapacity);
        m_particles->setDensity(m_density);
    }
    return *m_particles;
}

void Weather::setDensity(double density) noexcept {
    m_density = density;
    if (m_particles) {
        m_particles->setDensity(density);
    }
}

void Weather::bind(Sources sources) {
    m_sources = std::move(sources);
}

void Weather::setSeed(std::uint64_t seed) noexcept {
    m_random = seed != 0 ? seed : kDefaultSeed;
}

float Weather::nextUnit() noexcept {
    // splitmix64, как у частиц: 24 старших бита — дробь [0, 1).
    m_random += std::uint64_t{0x9E3779B97F4A7C15u};
    std::uint64_t z = m_random;
    z = (z ^ (z >> 30u)) * std::uint64_t{0xBF58476D1CE4E5B9u};
    z = (z ^ (z >> 27u)) * std::uint64_t{0x94D049BB133111EBu};
    z ^= z >> 31u;
    return static_cast<float>(z >> 40u) * (1.0f / 16777216.0f);
}

data::ParticleEmitter Weather::rainEmitter(int power, bool storm, float width, float height) {
    const double p = data::clampWeatherPower(power);
    data::ParticleEmitter e;
    // Живых капель — около count: частота = count / средняя жизнь.
    const double count = storm ? 60.0 + 55.0 * p : 40.0 + 45.0 * p;
    e.life = {0.45, 0.65};
    e.rate = count / 0.55;
    e.maxParticles = static_cast<int>(count * 1.4) + 8;
    e.shape = data::ParticleShape::Rect;
    e.width = width + 2.0 * kMargin;
    e.height = height + 2.0 * kMargin;
    // Наклон — по часовой стрелке от «вниз»: капли летят влево-вниз, тем косее, чем сильнее.
    const double slant = 6.0 + 2.0 * p + (storm ? 8.0 : 0.0);
    e.angle = 90.0 + slant;
    e.spread = 1.5;
    e.speed = {700.0 + 25.0 * p, 860.0 + 30.0 * p};
    e.rotation = {slant, slant};
    const double alpha = 0.38 + 0.05 * p;
    const double length = 24.0 + 2.0 * p;
    e.start = {length, hexColor(200, 216, 255, 0.0)};
    e.key1 = {true, 0.12, length, hexColor(200, 216, 255, alpha)};
    e.end = {length * 0.9, hexColor(200, 216, 255, alpha * 0.5)};
    e.blend = data::ParticleBlend::Normal;
    e.texture = data::ParticleTexture::Drop;
    e.space = data::ParticleSpace::Screen;
    e.fullScreen = true;
    return e;
}

data::ParticleEmitter Weather::snowEmitter(int power, int layer, float width, float height) {
    const double p = data::clampWeatherPower(power);
    const bool near = layer == 0;
    data::ParticleEmitter e;
    const double count = near ? 12.0 + 14.0 * p : 18.0 + 20.0 * p;
    e.life = {4.0, 6.0};
    e.rate = count / 5.0;
    e.maxParticles = static_cast<int>(count * 1.4) + 8;
    e.shape = data::ParticleShape::Rect;
    e.width = width + 2.0 * kMargin;
    e.height = height + 2.0 * kMargin;
    e.angle = 90.0 + 8.0 + 1.5 * p;
    e.spread = 18.0;
    e.speed = near ? data::ParticleRange{40.0 + 4.0 * p, 70.0 + 6.0 * p}
                   : data::ParticleRange{20.0 + 2.0 * p, 35.0 + 3.0 * p};
    e.rotation = {0.0, 360.0};
    e.spin = {-120.0, 120.0};
    const double alpha = (near ? 0.75 : 0.55) + 0.025 * p;
    const double size = near ? 10.0 + 0.3 * p : 5.0 + 0.2 * p;
    e.start = {size, hexColor(255, 255, 255, 0.0)};
    e.key1 = {true, 0.15, size, hexColor(255, 255, 255, alpha)};
    e.key2 = {true, 0.85, size, hexColor(255, 255, 255, alpha)};
    e.end = {size, hexColor(255, 255, 255, 0.0)};
    e.blend = data::ParticleBlend::Normal;
    e.texture = data::ParticleTexture::Snowflake;
    e.space = data::ParticleSpace::Screen;
    e.fullScreen = true;
    return e;
}

float Weather::areaScale() const noexcept {
    return std::clamp(m_width * m_height / (kReferenceWidth * kReferenceHeight), kMinAreaScale, kMaxAreaScale);
}

void Weather::start(Layer& layer) {
    const auto play = [&](data::ParticleEmitter emitter, float aspect, std::size_t slot) {
        // Предел живых частиц — с запасом на самый большой вид: частоту рождения задаёт applyScale.
        emitter.maxParticles =
            std::min(static_cast<int>(std::ceil(static_cast<double>(emitter.maxParticles) * kMaxAreaScale)),
                     data::kMaxParticlesPerEffect);
        const render::Texture texture = m_sources.texture ? m_sources.texture(emitter) : render::Texture{};
        layer.handles[slot] = particles().play(emitter, m_width / 2.0f, m_height / 2.0f, texture);
        m_particles->setAspect(layer.handles[slot], aspect);
    };
    const data::WeatherSetting& setting = layer.setting;
    switch (setting.kind) {
    case data::WeatherKind::Rain:
    case data::WeatherKind::Storm:
        play(rainEmitter(setting.power, setting.kind == data::WeatherKind::Storm, m_width, m_height), kRainAspect, 0);
        break;
    case data::WeatherKind::Snow:
        play(snowEmitter(setting.power, 1, m_width, m_height), 1.0f, 0); // дальний слой — под ближним
        play(snowEmitter(setting.power, 0, m_width, m_height), 1.0f, 1);
        break;
    case data::WeatherKind::Effect: {
        const data::ParticleEmitter* found = m_sources.effect ? m_sources.effect(setting.effect) : nullptr;
        if (found == nullptr) {
            RCCFRG_LOG_WARN("weather", "Погода: эффекта частиц %d нет в particles.json", setting.effect);
            break;
        }
        if (!found->fullScreen) {
            RCCFRG_LOG_WARN("weather", "Погода: у эффекта частиц %d нет флажка «на весь экран»", setting.effect);
            break;
        }
        // Сила 5 — как задано в эффекте, 1 — пятая часть частиц, 9 — почти вдвое больше.
        data::ParticleEmitter emitter = *found;
        const double scale = static_cast<double>(data::clampWeatherPower(setting.power)) / 5.0;
        emitter.rate *= scale;
        emitter.burst = 0;
        emitter.maxParticles =
            std::clamp(static_cast<int>(std::lround(emitter.maxParticles * scale)), 1, data::kMaxParticlesPerEffect);
        emitter.shape = data::ParticleShape::Rect;
        emitter.width = m_width + 2.0 * kMargin;
        emitter.height = m_height + 2.0 * kMargin;
        emitter.offsetX = 0.0;
        emitter.offsetY = 0.0;
        emitter.space = data::ParticleSpace::Screen;
        emitter.duration = 0.0;
        play(emitter, 1.0f, 0);
        break;
    }
    case data::WeatherKind::None:
        break;
    }
}

void Weather::stop(Layer& layer) noexcept {
    for (scene::ParticleHandle& handle : layer.handles) {
        if (m_particles) {
            m_particles->stop(handle);
        }
        handle = {};
    }
}

void Weather::applyScale(Layer& layer) noexcept {
    if (!m_particles) {
        return;
    }
    const float area = areaScale();
    for (const scene::ParticleHandle& handle : layer.handles) {
        m_particles->setRateScale(handle, layer.scale * area);
    }
}

void Weather::set(const data::WeatherSetting& setting, int frames) {
    data::WeatherSetting target = setting;
    target.power = data::clampWeatherPower(target.power);
    if (target == m_current.setting) {
        return; // та же погода (или переход к ней уже идёт)
    }
    m_prewarmed = false;
    // Прежняя гаснущая перестаёт рождать частицы сразу, нынешняя гаснет с того, что набрала.
    stop(m_previous);
    m_previous = m_current;
    m_previous.from = m_previous.scale;
    m_previous.to = 0.0f;
    m_current = Layer{};
    m_current.setting = target;
    m_current.to = 1.0f;
    m_frames = std::max(0, frames);
    m_step = 0;
    if (m_frames == 0) {
        stop(m_previous);
        m_previous = Layer{};
        m_current.scale = 1.0f;
    }
    start(m_current);
    applyScale(m_current);
    applyScale(m_previous);
}

void Weather::reset(const data::WeatherSetting& setting) {
    if (m_particles) {
        m_particles->clear();
    }
    m_previous = Layer{};
    m_current = Layer{};
    m_current.setting = setting;
    m_current.setting.power = data::clampWeatherPower(setting.power);
    m_current.scale = 1.0f;
    m_current.from = m_current.to = 1.0f;
    m_frames = m_step = 0;
    m_hasView = false;
    m_lightningIn = -1;
    m_flashAge = -1;
    m_flash = 0.0f;
    m_thunderIn = -1;
    m_thunder = false;
    start(m_current);
    applyScale(m_current);
    prewarm();
}

void Weather::prewarm() {
    m_prewarmed = !m_current.setting.none();
    if (!m_prewarmed || !m_particles) {
        return;
    }
    for (int i = 0; i < kPrewarmSteps; ++i) {
        m_particles->update(kPrewarmStep);
    }
}

void Weather::setViewSize(float width, float height) {
    if (!(width > 0.0f && height > 0.0f) || (width == m_width && height == m_height)) {
        return;
    }
    m_width = width;
    m_height = height;
    if (m_prewarmed && !m_hasView) {
        // После reset ещё не рисовали: частицы набраны на прежний размер — набрать заново на этот, иначе край
        // широкого экрана пуст, пока не родятся новые.
        if (m_particles) {
            m_particles->clear();
        }
        m_current.handles = {};
        start(m_current);
        applyScale(m_current);
        prewarm();
        return;
    }
    for (Layer* layer : {&m_current, &m_previous}) {
        for (const scene::ParticleHandle& handle : layer->handles) {
            if (!m_particles) {
                break;
            }
            m_particles->setArea(handle, width + 2.0f * kMargin, height + 2.0f * kMargin);
            m_particles->move(handle, width / 2.0f, height / 2.0f);
        }
        applyScale(*layer);
    }
}

float Weather::darkness() const noexcept {
    float total = 0.0f;
    for (const Layer* layer : {&m_current, &m_previous}) {
        if (layer->setting.kind == data::WeatherKind::Storm) {
            total += layer->scale * stormDarkness(layer->setting.power);
        } else if (layer->setting.kind == data::WeatherKind::Rain) {
            total += layer->scale * rainDarkness(layer->setting.power);
        }
    }
    return std::min(total, 0.6f);
}

int Weather::nextLightning() noexcept {
    const auto power = static_cast<float>(m_current.setting.power);
    return static_cast<int>((180.0f + nextUnit() * 420.0f) * (1.45f - 0.08f * power));
}

void Weather::updateStorm() {
    if (m_flashAge >= 0) {
        ++m_flashAge;
        if (m_flashAge >= kFlashSteps) {
            m_flashAge = -1;
            m_flash = 0.0f;
        } else {
            m_flash = flashEnvelope(m_flashAge) * (0.55f + 0.05f * static_cast<float>(m_current.setting.power));
        }
    }
    if (m_thunderIn > 0) {
        --m_thunderIn;
        if (m_thunderIn == 0) {
            m_thunderIn = -1;
            m_thunder = true;
        }
    }
    // Молнии — пока гроза набрала хотя бы половину силы.
    if (m_current.setting.kind != data::WeatherKind::Storm || m_current.scale < 0.5f) {
        m_lightningIn = -1;
        return;
    }
    if (m_lightningIn < 0) {
        m_lightningIn = 60 + static_cast<int>(nextUnit() * 180.0f); // первая — через 1–4 с
    }
    if (--m_lightningIn <= 0) {
        m_flashAge = 0;
        m_flash = flashEnvelope(0) * (0.55f + 0.05f * static_cast<float>(m_current.setting.power));
        m_thunderIn = 15 + static_cast<int>(nextUnit() * 45.0f); // гром — через 0,25–1 с
        m_lightningIn = nextLightning();
    }
}

void Weather::update() {
    if (m_step < m_frames) {
        ++m_step;
        const float t = static_cast<float>(m_step) / static_cast<float>(m_frames);
        m_current.scale = m_current.from + (m_current.to - m_current.from) * t;
        m_previous.scale = m_previous.from + (m_previous.to - m_previous.from) * t;
        if (m_step == m_frames) {
            stop(m_previous);
            m_previous = Layer{};
        }
    }
    applyScale(m_current);
    applyScale(m_previous);
    updateStorm();
    if (m_particles) {
        m_particles->update(kStep);
    }
}

void Weather::draw(render::Renderer& renderer, const render::RectF& view, const render::Color& tint) {
    setViewSize(view.width, view.height);
    float dx = 0.0f;
    float dy = 0.0f;
    if (m_hasView) {
        dx = view.x - m_viewX;
        dy = view.y - m_viewY;
    }
    m_hasView = true;
    m_prewarmed = false;
    m_viewX = view.x;
    m_viewY = view.y;
    if (!m_particles || m_particles->alive() == 0) {
        return;
    }
    // Камера ушла на dx — частицы на экране уходят на −dx; вышедшие за запас — с другой стороны.
    m_particles->scroll(-dx, -dy, {-kMargin, -kMargin, m_width + 2.0f * kMargin, m_height + 2.0f * kMargin});
    m_particles->draw(renderer, data::ParticleSpace::Screen, view.x, view.y, tint);
}

render::ColorMatrix Weather::colorMatrix() const noexcept {
    render::ColorMatrix matrix;
    if (const float dark = darkness(); dark > 0.0f) {
        // Дождь чуть, а гроза заметно темнит и синит мир.
        matrix.m[0] = 1.0f - dark;
        matrix.m[6] = 1.0f - dark * 0.92f;
        matrix.m[12] = 1.0f - dark * 0.75f;
    }
    if (m_flash > 0.0f) {
        matrix = matrix.then(render::flashMatrix({0.9f, 0.93f, 1.0f, std::min(m_flash, 1.0f) * 0.7f}));
    }
    return matrix;
}

bool Weather::takeThunder() noexcept {
    return std::exchange(m_thunder, false);
}

} // namespace rccfrg::gameplay
