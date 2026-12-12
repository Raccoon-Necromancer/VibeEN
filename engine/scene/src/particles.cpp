#include <rccfrg/scene/particles.hpp>

#include <rccfrg/core/jobs.hpp>
#include <rccfrg/core/log.hpp>
#include <rccfrg/data/window_skin.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <span>

namespace rccfrg::scene {

namespace {

constexpr float kDegrees = std::numbers::pi_v<float> / 180.0f;
constexpr std::size_t kParallelGrain = 1024;

std::array<float, 4> colorOf(const std::string& text) {
    const data::Rgba8 color = data::parseHexColor(text).value_or(data::Rgba8{});
    return {static_cast<float>(color.r) / 255.0f, static_cast<float>(color.g) / 255.0f,
            static_cast<float>(color.b) / 255.0f, static_cast<float>(color.a) / 255.0f};
}

std::uint32_t packColor(const std::array<float, 4>& c) noexcept {
    const auto channel = [](float value) {
        return static_cast<std::uint32_t>(std::lround(std::clamp(value, 0.0f, 1.0f) * 255.0f));
    };
    return channel(c[0]) | (channel(c[1]) << 8) | (channel(c[2]) << 16) | (channel(c[3]) << 24);
}

float lerp(float a, float b, float t) noexcept {
    return a + (b - a) * t;
}

} // namespace

render::DefaultTexture defaultTextureFor(data::ParticleTexture texture) noexcept {
    switch (texture) {
    case data::ParticleTexture::Drop:
        return render::DefaultTexture::Drop;
    case data::ParticleTexture::Snowflake:
        return render::DefaultTexture::Snowflake;
    case data::ParticleTexture::Light:
        return render::DefaultTexture::Light;
    case data::ParticleTexture::Spark:
        return render::DefaultTexture::Spark;
    case data::ParticleTexture::SoftDot:
    case data::ParticleTexture::Image:
        break;
    }
    return render::DefaultTexture::SoftDot;
}

render::BlendMode blendFor(data::ParticleBlend blend) noexcept {
    switch (blend) {
    case data::ParticleBlend::Add:
        return render::BlendMode::Add;
    case data::ParticleBlend::Multiply:
        return render::BlendMode::Multiply;
    case data::ParticleBlend::Screen:
        return render::BlendMode::Screen;
    case data::ParticleBlend::Normal:
        break;
    }
    return render::BlendMode::Normal;
}

ParticleSystem::ParticleSystem(int capacity) : m_capacity(std::clamp(capacity, 1, kSceneLimit)) {
    const auto size = static_cast<std::size_t>(m_capacity);
    for (std::vector<float>* field : {&m_x, &m_y, &m_vx, &m_vy, &m_age, &m_life, &m_rotation, &m_spin}) {
        field->resize(size);
    }
    m_effect.resize(size);
    m_order.resize(size);
    m_vertices.resize(size * 4);
    m_indices.resize(size * 6);
    for (std::size_t i = 0; i < size; ++i) {
        const auto first = static_cast<std::uint32_t>(i * 4);
        std::uint32_t* quad = &m_indices[i * 6];
        quad[0] = first;
        quad[1] = first + 1;
        quad[2] = first + 2;
        quad[3] = first;
        quad[4] = first + 2;
        quad[5] = first + 3;
    }
}

ParticleSystem::Effect* ParticleSystem::find(ParticleHandle handle) noexcept {
    if (!handle.valid() || handle.index >= m_effects.size()) {
        return nullptr;
    }
    Effect& effect = m_effects[handle.index];
    return effect.used && effect.generation == handle.generation ? &effect : nullptr;
}

const ParticleSystem::Effect* ParticleSystem::find(ParticleHandle handle) const noexcept {
    return const_cast<ParticleSystem*>(this)->find(handle);
}

float ParticleSystem::nextUnit(Effect& effect) noexcept {
    // splitmix64: короткое состояние, хорошее перемешивание; 24 старших бита — дробь [0, 1).
    effect.random += std::uint64_t{0x9E3779B97F4A7C15u};
    std::uint64_t z = effect.random;
    z = (z ^ (z >> 30u)) * std::uint64_t{0xBF58476D1CE4E5B9u};
    z = (z ^ (z >> 27u)) * std::uint64_t{0x94D049BB133111EBu};
    z ^= z >> 31u;
    return static_cast<float>(z >> 40u) * (1.0f / 16777216.0f);
}

int ParticleSystem::limit() const noexcept {
    return std::max(1, static_cast<int>(std::lround(static_cast<double>(m_capacity) * m_density)));
}

int ParticleSystem::effectLimit(const Effect& effect) const noexcept {
    return std::max(1, static_cast<int>(std::lround(static_cast<double>(effect.maxParticles) * m_density)));
}

void ParticleSystem::setDensity(double density) noexcept {
    m_density = std::clamp(density, 0.05, 1.0);
}

ParticleHandle ParticleSystem::play(const data::ParticleEmitter& emitter, float x, float y,
                                    const render::Texture& texture) {
    const auto free = std::find_if(m_effects.begin(), m_effects.end(), [](const Effect& e) { return !e.used; });
    if (free == m_effects.end()) {
        RCCFRG_LOG_WARN("particles", "эффектов частиц больше %d — новый не запущен", kMaxEffects);
        return {};
    }
    Effect& effect = *free;
    const std::uint32_t generation = effect.generation + 1 == 0 ? 1 : effect.generation + 1;
    effect = Effect{};
    effect.generation = generation;
    effect.used = true;
    effect.emitting = true;
    effect.texture = texture;
    effect.blend = blendFor(emitter.blend);
    effect.space = emitter.space;
    effect.shape = emitter.shape;
    effect.x = x;
    effect.y = y;
    effect.rate = static_cast<float>(std::max(0.0, emitter.rate));
    effect.duration = static_cast<float>(std::max(0.0, emitter.duration));
    effect.maxParticles = std::clamp(emitter.maxParticles, 1, data::kMaxParticlesPerEffect);
    effect.lifeMin = static_cast<float>(std::max(0.001, emitter.life.min));
    effect.lifeMax = std::max(effect.lifeMin, static_cast<float>(emitter.life.max));
    effect.width = static_cast<float>(emitter.width);
    effect.height = static_cast<float>(emitter.height);
    effect.offsetX = static_cast<float>(emitter.offsetX);
    effect.offsetY = static_cast<float>(emitter.offsetY);
    effect.angle = static_cast<float>(emitter.angle) * kDegrees;
    effect.spread = static_cast<float>(emitter.spread) * kDegrees;
    effect.speedMin = static_cast<float>(emitter.speed.min);
    effect.speedMax = std::max(effect.speedMin, static_cast<float>(emitter.speed.max));
    effect.gravityX = static_cast<float>(emitter.gravityX);
    effect.gravityY = static_cast<float>(emitter.gravityY);
    effect.drag = static_cast<float>(std::clamp(emitter.drag, 0.0, 10.0));
    effect.rotationMin = static_cast<float>(emitter.rotation.min) * kDegrees;
    effect.rotationMax = std::max(effect.rotationMin, static_cast<float>(emitter.rotation.max) * kDegrees);
    effect.spinMin = static_cast<float>(emitter.spin.min) * kDegrees;
    effect.spinMax = std::max(effect.spinMin, static_cast<float>(emitter.spin.max) * kDegrees);
    // Ключи вида: начало, включённые промежуточные (по доле жизни), конец.
    std::size_t keys = 0;
    effect.keys[keys++] = {0.0f, static_cast<float>(emitter.start.size), colorOf(emitter.start.color)};
    std::array<const data::ParticleKey*, 2> middle{&emitter.key1, &emitter.key2};
    if (middle[1]->at < middle[0]->at) {
        std::swap(middle[0], middle[1]);
    }
    for (const data::ParticleKey* key : middle) {
        if (key->enabled) {
            effect.keys[keys++] = {static_cast<float>(std::clamp(key->at, 0.0, 1.0)), static_cast<float>(key->size),
                                   colorOf(key->color)};
        }
    }
    effect.keys[keys++] = {1.0f, static_cast<float>(emitter.end.size), colorOf(emitter.end.color)};
    effect.keyCount = static_cast<int>(keys);
    // Зерно 0 — номер запуска: эффекты различаются, а сценарий повторяется.
    constexpr std::uint64_t kLaunchMix = 0x5DEECE66Du;
    effect.random = emitter.seed != 0 ? static_cast<std::uint64_t>(emitter.seed) : kLaunchMix * ++m_launches + 11u;
    ++m_effectCount;

    const auto index = static_cast<std::uint16_t>(free - m_effects.begin());
    const int burst = static_cast<int>(std::lround(static_cast<double>(std::max(0, emitter.burst)) * m_density));
    for (int i = 0; i < burst; ++i) {
        if (!spawn(index, effect, 0.0f)) {
            break;
        }
    }
    return {index, generation};
}

void ParticleSystem::move(ParticleHandle handle, float x, float y) noexcept {
    if (Effect* effect = find(handle)) {
        effect->x = x;
        effect->y = y;
    }
}

void ParticleSystem::setRateScale(ParticleHandle handle, float scale) noexcept {
    if (Effect* effect = find(handle)) {
        effect->rateScale = std::max(0.0f, scale);
    }
}

void ParticleSystem::setArea(ParticleHandle handle, float width, float height) noexcept {
    if (Effect* effect = find(handle)) {
        effect->shape = data::ParticleShape::Rect;
        effect->width = std::max(0.0f, width);
        effect->height = std::max(0.0f, height);
    }
}

void ParticleSystem::setAspect(ParticleHandle handle, float aspect) noexcept {
    if (Effect* effect = find(handle)) {
        effect->aspect = std::clamp(aspect, 0.01f, 100.0f);
    }
}

void ParticleSystem::scroll(float dx, float dy, const render::RectF& wrap) noexcept {
    const auto count = static_cast<std::size_t>(m_count);
    const bool wrapX = wrap.width > 0.0f;
    const bool wrapY = wrap.height > 0.0f;
    for (std::size_t i = 0; i < count; ++i) {
        float x = m_x[i] + dx;
        float y = m_y[i] + dy;
        if (wrapX && (x < wrap.x || x >= wrap.x + wrap.width)) {
            x = wrap.x + std::fmod(std::fmod(x - wrap.x, wrap.width) + wrap.width, wrap.width);
        }
        if (wrapY && (y < wrap.y || y >= wrap.y + wrap.height)) {
            y = wrap.y + std::fmod(std::fmod(y - wrap.y, wrap.height) + wrap.height, wrap.height);
        }
        m_x[i] = x;
        m_y[i] = y;
    }
}

void ParticleSystem::stop(ParticleHandle handle, bool immediately) noexcept {
    Effect* effect = find(handle);
    if (effect == nullptr) {
        return;
    }
    effect->emitting = false;
    if (immediately) {
        for (std::size_t i = static_cast<std::size_t>(m_count); i-- > 0;) {
            if (m_effect[i] == handle.index) {
                removeAt(i);
            }
        }
    }
    if (effect->count == 0) {
        release(static_cast<std::uint16_t>(handle.index));
    }
}

void ParticleSystem::clear() noexcept {
    m_count = 0;
    for (std::size_t i = 0; i < m_effects.size(); ++i) {
        if (m_effects[i].used) {
            m_effects[i].count = 0;
            release(static_cast<std::uint16_t>(i));
        }
    }
}

bool ParticleSystem::active(ParticleHandle handle) const noexcept {
    return find(handle) != nullptr;
}

bool ParticleSystem::emitting(ParticleHandle handle) const noexcept {
    const Effect* effect = find(handle);
    return effect != nullptr && effect->emitting;
}

int ParticleSystem::countOf(ParticleHandle handle) const noexcept {
    const Effect* effect = find(handle);
    return effect != nullptr ? effect->count : 0;
}

bool ParticleSystem::particlePosition(ParticleHandle handle, int i, float& x, float& y) const noexcept {
    if (find(handle) == nullptr) {
        return false;
    }
    int seen = 0;
    for (int p = 0; p < m_count; ++p) {
        const auto index = static_cast<std::size_t>(p);
        if (m_effect[index] == handle.index && seen++ == i) {
            x = m_x[index];
            y = m_y[index];
            return true;
        }
    }
    return false;
}

bool ParticleSystem::spawn(std::uint16_t index, Effect& effect, float age) noexcept {
    if (m_count >= limit()) {
        if (!m_limitWarned) {
            m_limitWarned = true;
            RCCFRG_LOG_WARN("particles", "частиц на сцене больше %d — новые не рождаются", limit());
        }
        return false;
    }
    if (effect.count >= effectLimit(effect)) {
        return false;
    }
    float x = effect.x + effect.offsetX;
    float y = effect.y + effect.offsetY;
    switch (effect.shape) {
    case data::ParticleShape::Rect:
        x += (nextUnit(effect) - 0.5f) * effect.width;
        y += (nextUnit(effect) - 0.5f) * effect.height;
        break;
    case data::ParticleShape::Circle: {
        const float radius = effect.width * std::sqrt(nextUnit(effect));
        const float turn = nextUnit(effect) * 2.0f * std::numbers::pi_v<float>;
        x += radius * std::cos(turn);
        y += radius * std::sin(turn);
        break;
    }
    case data::ParticleShape::Point:
        break;
    }
    const float direction = effect.angle + (nextUnit(effect) * 2.0f - 1.0f) * effect.spread;
    const float speed = lerp(effect.speedMin, effect.speedMax, nextUnit(effect));
    float vx = std::cos(direction) * speed;
    float vy = std::sin(direction) * speed;
    const float life = lerp(effect.lifeMin, effect.lifeMax, nextUnit(effect));
    float rotation = lerp(effect.rotationMin, effect.rotationMax, nextUnit(effect));
    const float spin = lerp(effect.spinMin, effect.spinMax, nextUnit(effect));
    if (age > 0.0f) {
        // Родилась внутри шага: уже пролетела age секунд.
        x += vx * age + 0.5f * effect.gravityX * age * age;
        y += vy * age + 0.5f * effect.gravityY * age * age;
        vx += effect.gravityX * age;
        vy += effect.gravityY * age;
        rotation += spin * age;
    }
    const auto i = static_cast<std::size_t>(m_count);
    m_x[i] = x;
    m_y[i] = y;
    m_vx[i] = vx;
    m_vy[i] = vy;
    m_age[i] = age;
    m_life[i] = life;
    m_rotation[i] = rotation;
    m_spin[i] = spin;
    m_effect[i] = index;
    ++m_count;
    ++effect.count;
    return true;
}

void ParticleSystem::integrate(std::size_t begin, std::size_t end, float seconds) noexcept {
    for (std::size_t i = begin; i < end; ++i) {
        const Effect& effect = m_effects[m_effect[i]];
        float vx = m_vx[i] + effect.gravityX * seconds;
        float vy = m_vy[i] + effect.gravityY * seconds;
        if (effect.drag > 0.0f) {
            const float keep = std::max(0.0f, 1.0f - effect.drag * seconds);
            vx *= keep;
            vy *= keep;
        }
        m_vx[i] = vx;
        m_vy[i] = vy;
        m_x[i] += vx * seconds;
        m_y[i] += vy * seconds;
        m_rotation[i] += m_spin[i] * seconds;
        m_age[i] += seconds;
    }
}

void ParticleSystem::removeAt(std::size_t i) noexcept {
    --m_effects[m_effect[i]].count;
    const auto last = static_cast<std::size_t>(m_count - 1);
    if (i != last) {
        m_x[i] = m_x[last];
        m_y[i] = m_y[last];
        m_vx[i] = m_vx[last];
        m_vy[i] = m_vy[last];
        m_age[i] = m_age[last];
        m_life[i] = m_life[last];
        m_rotation[i] = m_rotation[last];
        m_spin[i] = m_spin[last];
        m_effect[i] = m_effect[last];
    }
    --m_count;
}

void ParticleSystem::release(std::uint16_t index) noexcept {
    Effect& effect = m_effects[index];
    if (effect.used) {
        effect.used = false;
        effect.emitting = false;
        --m_effectCount;
    }
}

void ParticleSystem::update(double seconds) {
    if (!(seconds > 0.0)) {
        return;
    }
    const auto dt = static_cast<float>(seconds);
    // Полёт: частицы независимы — при большом числе куски идут на рабочих потоках.
    if (m_count >= kParallelThreshold) {
        core::jobs().parallelFor(static_cast<std::size_t>(m_count), kParallelGrain,
                                 [this, dt](std::size_t begin, std::size_t end) { integrate(begin, end, dt); });
    } else {
        integrate(0, static_cast<std::size_t>(m_count), dt);
    }
    // Умершие — заменяются последними.
    for (std::size_t i = 0; i < static_cast<std::size_t>(m_count);) {
        if (m_age[i] >= m_life[i]) {
            removeAt(i);
        } else {
            ++i;
        }
    }
    // Рождение: частота копит долю частицы; родившиеся за шаг распределены по нему.
    for (std::size_t e = 0; e < m_effects.size(); ++e) {
        Effect& effect = m_effects[e];
        if (!effect.used) {
            continue;
        }
        if (effect.emitting) {
            float emitTime = dt;
            effect.elapsed += dt;
            if (effect.duration > 0.0f && effect.elapsed >= effect.duration) {
                emitTime = std::max(0.0f, dt - (effect.elapsed - effect.duration));
                effect.emitting = false;
            }
            effect.debt += effect.rate * effect.rateScale * static_cast<float>(m_density) * emitTime;
            const int born = static_cast<int>(effect.debt);
            effect.debt -= static_cast<float>(born);
            for (int k = 0; k < born; ++k) {
                const float age = emitTime * (1.0f - (static_cast<float>(k) + 0.5f) / static_cast<float>(born));
                if (!spawn(static_cast<std::uint16_t>(e), effect, age)) {
                    effect.debt = 0.0f; // предел: не копить долг
                    break;
                }
            }
        }
        if (!effect.emitting && effect.count == 0) {
            release(static_cast<std::uint16_t>(e));
        }
    }
}

void ParticleSystem::draw(render::Renderer& renderer, data::ParticleSpace space, float originX, float originY,
                          const render::Color& tint) {
    if (m_count == 0) {
        return;
    }
    // Порядок по эффектам (подсчётом): частицы эффекта идут подряд — один вызов рисования на эффект.
    std::array<std::uint32_t, kMaxEffects + 1> start{};
    for (std::size_t i = 0; i < static_cast<std::size_t>(m_count); ++i) {
        const std::uint16_t effect = m_effect[i];
        if (m_effects[effect].space == space) {
            ++start[effect + 1u];
        }
    }
    for (std::size_t e = 0; e < kMaxEffects; ++e) {
        start[e + 1] += start[e];
    }
    const std::uint32_t total = start[kMaxEffects];
    if (total == 0) {
        return;
    }
    std::array<std::uint32_t, kMaxEffects> next{};
    std::copy_n(start.begin(), kMaxEffects, next.begin());
    for (std::size_t i = 0; i < static_cast<std::size_t>(m_count); ++i) {
        const std::uint16_t effect = m_effect[i];
        if (m_effects[effect].space == space) {
            m_order[next[effect]++] = static_cast<std::uint32_t>(i);
        }
    }
    // Квадраты: размер и цвет — по ключам вида, поворот — вокруг середины.
    for (std::uint32_t j = 0; j < total; ++j) {
        const std::size_t i = m_order[j];
        const Effect& effect = m_effects[m_effect[i]];
        const float t = std::clamp(m_age[i] / m_life[i], 0.0f, 1.0f);
        int k = 0;
        while (k + 2 < effect.keyCount && t > effect.keys[static_cast<std::size_t>(k) + 1].at) {
            ++k;
        }
        const Key& from = effect.keys[static_cast<std::size_t>(k)];
        const Key& to = effect.keys[static_cast<std::size_t>(k) + 1];
        const float span = to.at - from.at;
        const float local = span > 0.0f ? std::clamp((t - from.at) / span, 0.0f, 1.0f) : 1.0f;
        const float half = 0.5f * lerp(from.size, to.size, local);
        const float halfWidth = half * effect.aspect;
        const std::array<float, 4> color{
            lerp(from.color[0], to.color[0], local) * tint.r, lerp(from.color[1], to.color[1], local) * tint.g,
            lerp(from.color[2], to.color[2], local) * tint.b, lerp(from.color[3], to.color[3], local) * tint.a};
        const std::uint32_t packed = packColor(color);
        const float cosine = std::cos(m_rotation[i]);
        const float sine = std::sin(m_rotation[i]);
        const float cw = cosine * halfWidth;
        const float sw = sine * halfWidth;
        const float ch = cosine * half;
        const float sh = sine * half;
        const float cx = m_x[i] + originX;
        const float cy = m_y[i] + originY;
        // Углы (−w,−h), (w,−h), (w,h), (−w,h), повёрнутые.
        render::Vertex2D* quad = &m_vertices[static_cast<std::size_t>(j) * 4];
        quad[0] = {cx - cw + sh, cy - sw - ch, 0.0f, 0.0f, packed};
        quad[1] = {cx + cw + sh, cy + sw - ch, 1.0f, 0.0f, packed};
        quad[2] = {cx + cw - sh, cy + sw + ch, 1.0f, 1.0f, packed};
        quad[3] = {cx - cw - sh, cy - sw + ch, 0.0f, 1.0f, packed};
    }
    const render::GeometryRange geometry =
        renderer.uploadGeometry(std::span(m_vertices.data(), static_cast<std::size_t>(total) * 4),
                                std::span(m_indices.data(), static_cast<std::size_t>(total) * 6));
    if (!geometry.valid()) {
        return;
    }
    // Вызовы: подряд идущие эффекты с той же текстурой и смешиванием — один.
    const render::Texture white = renderer.whiteTexture();
    std::uint32_t runStart = 0;
    std::uint32_t runEnd = 0;
    render::Texture runTexture;
    render::BlendMode runBlend = render::BlendMode::Normal;
    const auto flush = [&] {
        if (runEnd > runStart) {
            renderer.drawGeometry(runTexture, geometry, runStart * 6, (runEnd - runStart) * 6, runBlend);
        }
    };
    for (std::size_t e = 0; e < kMaxEffects; ++e) {
        if (start[e + 1] == start[e]) {
            continue;
        }
        const Effect& effect = m_effects[e];
        const render::Texture texture = effect.texture.valid() ? effect.texture : white;
        if (runEnd == start[e] && runEnd > runStart && texture.id == runTexture.id && effect.blend == runBlend) {
            runEnd = start[e + 1];
            continue;
        }
        flush();
        runStart = start[e];
        runEnd = start[e + 1];
        runTexture = texture;
        runBlend = effect.blend;
    }
    flush();
}

} // namespace rccfrg::scene
