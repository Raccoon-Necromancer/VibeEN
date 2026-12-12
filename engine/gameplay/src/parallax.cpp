#include <rccfrg/gameplay/parallax.hpp>

#include <rccfrg/core/log.hpp>
#include <rccfrg/gameplay/resource_cache.hpp>
#include <rccfrg/render/camera.hpp>
#include <rccfrg/scene/particles.hpp>

#include <algorithm>
#include <cmath>

namespace rccfrg::gameplay {

namespace {

// Повторяющийся прямоугольник выходит за вид на столько лп с каждой стороны: край промежуточной текстуры мира
// (дробный сдвиг вида) не остаётся пустым.
constexpr float kRepeatMargin = 2.0f;
constexpr double kTicksPerSecond = 60.0; // логика — 60 шагов в секунду

} // namespace

core::Handle<render::Texture> parallaxTexture(ResourceCache& resources, const data::ParallaxLayer& layer) {
    if (layer.image.empty()) {
        return {};
    }
    return layer.repeatX || layer.repeatY ? resources.repeatingTexture(layer.image) : resources.texture(layer.image);
}

ParallaxSpan parallaxSpan(float viewStart, double unwrapped, float viewLength, double factor, double drift, float size,
                          bool repeat, double snapScale) noexcept {
    if (size <= 0.0f) {
        return {};
    }
    // Экранный сдвиг картинки: на столько лп её начало левее края вида.
    double shift = factor * unwrapped - drift;
    if (repeat) {
        shift = std::fmod(shift, static_cast<double>(size));
        if (shift < 0.0) {
            shift += size;
        }
    }
    // Начало картинки в мире — на сетке привязки.
    const float origin = render::snapToPixels(static_cast<float>(static_cast<double>(viewStart) - shift), snapScale);
    if (repeat) {
        const float start = viewStart - kRepeatMargin;
        return {start, start - origin, viewLength + 2.0f * kRepeatMargin};
    }
    if (origin + size <= viewStart || origin >= viewStart + viewLength) {
        return {};
    }
    return {origin, 0.0f, size};
}

void Parallax::reset(ResourceCache& resources, std::span<const data::ParallaxLayer> layers) {
    Layers next{};
    std::copy_n(layers.begin(), std::min(layers.size(), next.size()), next.begin());
    reset(resources, next);
}

void Parallax::reset(ResourceCache& resources, const Layers& layers) {
    for (std::size_t i = 0; i < m_layers.size(); ++i) {
        set(resources, i, layers[i]);
    }
}

void Parallax::set(ResourceCache& resources, std::size_t index, const data::ParallaxLayer& layer) {
    if (index >= m_layers.size()) {
        return;
    }
    const bool sameTexture = m_textures[index].valid() && m_layers[index].image == layer.image &&
                             (m_layers[index].repeatX || m_layers[index].repeatY) == (layer.repeatX || layer.repeatY);
    m_layers[index] = layer;
    if (!sameTexture) {
        m_textures[index] = parallaxTexture(resources, layer);
        m_reported[index] = false;
    }
}

bool Parallax::empty() const noexcept {
    return std::all_of(m_layers.begin(), m_layers.end(),
                       [](const data::ParallaxLayer& layer) { return layer.image.empty(); });
}

bool Parallax::loading() const noexcept {
    return std::any_of(m_textures.begin(), m_textures.end(),
                       [](const core::Handle<render::Texture>& texture) { return texture.loading(); });
}

void Parallax::draw(render::Renderer& renderer, data::ParallaxPlace place, const ParallaxFrame& frame) {
    for (std::size_t i = 0; i < m_layers.size(); ++i) {
        const data::ParallaxLayer& layer = m_layers[i];
        if (layer.image.empty() || layer.place != place || layer.opacity <= 0) {
            continue;
        }
        const core::Handle<render::Texture>& texture = m_textures[i];
        if (!texture.ready()) {
            if (texture.failed() && !m_reported[i]) {
                m_reported[i] = true;
                RCCFRG_LOG_WARN("game", "Слой параллакса %zu не рисуется: %s", i + 1, texture.error().c_str());
            }
            continue;
        }
        const render::Texture& image = *texture;
        const double seconds = frame.ticks / kTicksPerSecond;
        const ParallaxSpan x =
            parallaxSpan(frame.view.x, frame.unwrappedX, frame.view.width, layer.scrollX, layer.autoX * seconds,
                         static_cast<float>(image.width), layer.repeatX, frame.snapScale);
        const ParallaxSpan y =
            parallaxSpan(frame.view.y, frame.unwrappedY, frame.view.height, layer.scrollY, layer.autoY * seconds,
                         static_cast<float>(image.height), layer.repeatY, frame.snapScale);
        if (x.length <= 0.0f || y.length <= 0.0f) {
            continue;
        }
        renderer.drawSprite(image, {x.source, y.source, x.length, y.length}, {x.start, y.start, x.length, y.length},
                            {1.0f, 1.0f, 1.0f, static_cast<float>(std::clamp(layer.opacity, 0, 255)) / 255.0f},
                            scene::blendFor(layer.blend));
    }
}

} // namespace rccfrg::gameplay
