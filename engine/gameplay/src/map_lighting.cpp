#include <rccfrg/gameplay/map_lighting.hpp>

#include <rccfrg/data/window_skin.hpp>

#include <algorithm>
#include <cmath>
#include <utility>

namespace rccfrg::gameplay {

namespace {

// Солнце ниже этой высоты (градусы) — у горизонта: силуэты бледнеют, круглые пятна проявляются.
constexpr float kSunFadeDegrees = 8.0f;
// Яркость источников на улице — по темноте окружения: при яркости окружения kLightsOffLuminance и выше источники не
// светят (день), ниже — разгораются и на kLightsFadeSpan темнее светят полностью (вечер, ночь).
constexpr float kLightsOffLuminance = 0.85f;
constexpr float kLightsFadeSpan = 0.5f;
// Запас вида целей (лп): проход мира бывает шире вида на пиксель (дробная камера), у края не должно быть полосы без
// света и теней.
constexpr float kTargetPad = 8.0f;
// Размытие маски теней (высокое качество), пиксели цели: край чуть мягче, пиксель-арт не расплывается.
constexpr float kSoftShadowRadius = 1.5f;
constexpr int kChunkSize = render::ChunkedTileLayer::kDefaultChunkSize;

render::RectF whole(const render::Texture& texture) {
    return {0.0f, 0.0f, static_cast<float>(texture.width), static_cast<float>(texture.height)};
}

std::array<render::Vertex2D, 4> quad(const render::RectF& target, const render::RectF& uv, std::uint32_t color) {
    const float right = target.x + target.width;
    const float bottom = target.y + target.height;
    const float uvRight = uv.x + uv.width;
    const float uvBottom = uv.y + uv.height;
    return {render::Vertex2D{target.x, target.y, uv.x, uv.y, color},
            render::Vertex2D{right, target.y, uvRight, uv.y, color},
            render::Vertex2D{right, bottom, uvRight, uvBottom, color},
            render::Vertex2D{target.x, bottom, uv.x, uvBottom, color}};
}

} // namespace

LightingSetup lightingSetup(const data::MapLightingDef& map, const data::DayTimeDef& time, double hour) noexcept {
    LightingSetup setup;
    setup.mode = map.mode;
    switch (map.mode) {
    case data::LightingMode::None:
        break;
    case data::LightingMode::Outdoor: {
        const data::DaySample sample = data::sampleDayCurve(time.curve, hour);
        setup.ambient = {sample.red, sample.green, sample.blue, 1.0f};
        setup.shadowStrength = std::clamp(sample.shadow, 0.0f, 1.0f);
        setup.sun = render::sunShadow(sample.sunAzimuth, sample.sunElevation);
        setup.sunWeight = setup.sun.none() ? 0.0f : std::clamp(sample.sunElevation / kSunFadeDegrees, 0.0f, 1.0f);
        const float luminance = 0.299f * sample.red + 0.587f * sample.green + 0.114f * sample.blue;
        setup.lightScale = std::clamp((kLightsOffLuminance - luminance) / kLightsFadeSpan, 0.0f, 1.0f);
        break;
    }
    case data::LightingMode::Indoor:
        setup.ambient = hexColor(map.ambient);
        setup.shadowStrength = std::clamp(static_cast<float>(map.shadow), 0.0f, 1.0f);
        break;
    }
    return setup;
}

int lightingDivisor(data::EffectsQuality quality) noexcept {
    switch (quality) {
    case data::EffectsQuality::Medium:
        return 2;
    case data::EffectsQuality::Low:
        return 4;
    case data::EffectsQuality::Auto:
    case data::EffectsQuality::High:
        break;
    }
    return 1;
}

render::Color hexColor(std::string_view hex) noexcept {
    const std::optional<data::Rgba8> parsed = data::parseHexColor(hex);
    if (!parsed) {
        return {1.0f, 1.0f, 1.0f, 1.0f};
    }
    return {static_cast<float>(parsed->r) / 255.0f, static_cast<float>(parsed->g) / 255.0f,
            static_cast<float>(parsed->b) / 255.0f, 1.0f};
}

std::uint32_t cellSeed(int x, int y) noexcept {
    return (static_cast<std::uint32_t>(x) * 73856093u) ^ (static_cast<std::uint32_t>(y) * 19349663u) ^ 0x5bd1e995u;
}

void MapLighting::build(const data::MapDef& map, const data::MapTileTable& table, float tileSize) {
    clear();
    m_table = &table;
    m_tileSize = tileSize;
    m_chunksX = (map.width + kChunkSize - 1) / kChunkSize;
    m_chunksY = (map.height + kChunkSize - 1) / kChunkSize;
    m_chunks.resize(static_cast<std::size_t>(m_chunksX) * static_cast<std::size_t>(m_chunksY));
    const float half = tileSize / 2.0f;
    for (std::size_t layer = 0; layer < map.layers.size(); ++layer) {
        for (int y = 0; y < map.height; ++y) {
            for (int x = 0; x < map.width; ++x) {
                const int index = table.tileOf(layer, map.tileAt(layer, x, y));
                const data::TableTile* tile = table.tile(index);
                if (tile == nullptr || !tile->props.light) {
                    continue;
                }
                const data::LightSource& light = *tile->props.light;
                const std::size_t chunk =
                    static_cast<std::size_t>(y / kChunkSize) * static_cast<std::size_t>(m_chunksX) +
                    static_cast<std::size_t>(x / kChunkSize);
                m_chunks[chunk].push_back({static_cast<float>(x) * tileSize + half,
                                           static_cast<float>(y) * tileSize + half, index,
                                           cellSeed(x, y) ^ static_cast<std::uint32_t>(layer)});
                m_maxRadius = std::max(
                    m_maxRadius, static_cast<float>(light.radius) +
                                     static_cast<float>(std::max(std::abs(light.offsetX), std::abs(light.offsetY))));
                ++m_tileLightCount;
            }
        }
    }
}

void MapLighting::clear() {
    m_table = nullptr;
    m_chunks.clear();
    m_chunksX = 0;
    m_chunksY = 0;
    m_maxRadius = 0.0f;
    m_tileLightCount = 0;
}

void MapLighting::beginFrame(const LightingSetup& setup, const render::RectF& view, double seconds,
                             std::uint64_t time) {
    m_setup = setup;
    m_view = view;
    m_targetView = {view.x - kTargetPad, view.y - kTargetPad, view.width + 2.0f * kTargetPad,
                    view.height + 2.0f * kTargetPad};
    m_seconds = seconds;
    m_time = time;
    m_lights.clear();
    m_blobs.clear();
    m_silhouettes.clear();
    m_shadowCasters = 0;
}

void MapLighting::push(const render::PointLight& light) {
    const float right = m_targetView.x + m_targetView.width;
    const float bottom = m_targetView.y + m_targetView.height;
    if (light.intensity <= 0.001f || light.x + light.radius < m_targetView.x || light.x - light.radius > right ||
        light.y + light.radius < m_targetView.y || light.y - light.radius > bottom) {
        return;
    }
    m_lights.push_back({light, light.radius * light.intensity});
}

void MapLighting::addLight(const data::LightSource& light, float x, float y, std::uint32_t seed) {
    if (!enabled()) {
        return;
    }
    const float intensity = static_cast<float>(light.intensity) * m_setup.lightScale *
                            render::flicker(seed, m_seconds, static_cast<float>(light.flicker));
    push({x + static_cast<float>(light.offsetX), y + static_cast<float>(light.offsetY),
          static_cast<float>(light.radius), hexColor(light.color), intensity});
}

void MapLighting::addTileLights(const render::WorldCopies& copies, float mapWidth, float mapHeight) {
    if (!enabled() || m_tileLightCount == 0 || m_table == nullptr || m_setup.lightScale <= 0.0f) {
        return;
    }
    const float chunkPixels = static_cast<float>(kChunkSize) * m_tileSize;
    const auto chunkIndex = [chunkPixels](float position, int count) {
        return std::clamp(static_cast<int>(std::floor(position / chunkPixels)), 0, count - 1);
    };
    for (int copyY = copies.firstY; copyY <= copies.lastY; ++copyY) {
        for (int copyX = copies.firstX; copyX <= copies.lastX; ++copyX) {
            const float offsetX = static_cast<float>(copyX) * mapWidth;
            const float offsetY = static_cast<float>(copyY) * mapHeight;
            // Чанки, источники которых могут достать до вида (у этой копии — вид минус её сдвиг).
            const float left = m_targetView.x - offsetX - m_maxRadius;
            const float top = m_targetView.y - offsetY - m_maxRadius;
            const float right = left + m_targetView.width + 2.0f * m_maxRadius;
            const float bottom = top + m_targetView.height + 2.0f * m_maxRadius;
            if (right < 0.0f || bottom < 0.0f || left > static_cast<float>(m_chunksX) * chunkPixels ||
                top > static_cast<float>(m_chunksY) * chunkPixels) {
                continue;
            }
            const int firstX = chunkIndex(left, m_chunksX);
            const int lastX = chunkIndex(right, m_chunksX);
            const int firstY = chunkIndex(top, m_chunksY);
            const int lastY = chunkIndex(bottom, m_chunksY);
            for (int chunkY = firstY; chunkY <= lastY; ++chunkY) {
                for (int chunkX = firstX; chunkX <= lastX; ++chunkX) {
                    const std::size_t chunk = static_cast<std::size_t>(chunkY) * static_cast<std::size_t>(m_chunksX) +
                                              static_cast<std::size_t>(chunkX);
                    for (const TileLight& entry : m_chunks[chunk]) {
                        const data::TableTile* tile = m_table->tile(entry.tile);
                        if (tile == nullptr || !tile->props.light) {
                            continue;
                        }
                        const data::LightSource& light = *tile->props.light;
                        // Анитайл: свет общий на все кадры, яркость — по кадру.
                        const float frame =
                            tile->frames > 1 ? render::frameFlicker(entry.seed, tile->frameAt(m_time)) : 1.0f;
                        const float intensity =
                            static_cast<float>(light.intensity) * m_setup.lightScale * frame *
                            render::flicker(entry.seed, m_seconds, static_cast<float>(light.flicker));
                        push({entry.x + offsetX + static_cast<float>(light.offsetX),
                              entry.y + offsetY + static_cast<float>(light.offsetY), static_cast<float>(light.radius),
                              hexColor(light.color), intensity});
                    }
                }
            }
        }
    }
}

void MapLighting::addCharacterShadow(const render::Texture& texture, const render::RectF& target,
                                     const render::RectF& uv, float footX, float footY) {
    if (!enabled() || m_setup.shadowStrength <= 0.0f) {
        return;
    }
    ++m_shadowCasters;
    if (m_setup.sunWeight > 0.0f) {
        m_silhouettes.add(texture, render::shadowSilhouette(target, uv, footY, m_setup.sun,
                                                            render::packColor({0.0f, 0.0f, 0.0f, m_setup.sunWeight})));
    }
    if (m_setup.sunWeight < 1.0f) {
        // Круглое пятно под ногами: шире кадра не бывает, у мелкого спрайта — не меньше полклетки.
        const float width = std::clamp(target.width * 0.7f, m_tileSize * 0.5f, m_tileSize);
        const float height = width * 0.4f;
        m_blobs.push_back({{footX - width / 2.0f, footY - height * 0.65f, width, height}, 1.0f - m_setup.sunWeight});
    }
}

void MapLighting::addTileShadow(const render::Texture& texture, const render::RectF& target, const render::RectF& uv) {
    if (!enabled() || m_setup.shadowStrength <= 0.0f) {
        return;
    }
    ++m_shadowCasters;
    if (m_setup.sunWeight > 0.0f) {
        const auto [shiftX, shiftY] = render::tileShadowShift(m_setup.sun, m_tileSize * kTileShadowHeight);
        m_silhouettes.add(texture, quad({target.x + shiftX, target.y + shiftY, target.width, target.height}, uv,
                                        render::packColor({0.0f, 0.0f, 0.0f, m_setup.sunWeight})));
    }
    if (m_setup.sunWeight < 1.0f) {
        const float width = target.width * 0.8f;
        const float height = width * 0.4f;
        m_blobs.push_back(
            {{target.x + (target.width - width) / 2.0f, target.y + target.height - height * 0.65f, width, height},
             1.0f - m_setup.sunWeight});
    }
}

void MapLighting::render(render::Renderer& renderer, const render::Texture& spot, const render::Texture& blob,
                         int divisor, bool soft,
                         const std::function<int(const render::MeshDrawParams&)>& drawShadowLayers) {
    m_lightReady = false;
    m_shadowsReady = false;
    m_lightsDrawn = 0;
    m_shadowsDrawn = 0;
    if (!enabled()) {
        m_silhouettes.clear();
        return;
    }
    renderer.beginGpuSection();
    // Маска теней: слои с флажком (только при солнце), силуэты персонажей и пятна — «максимумом».
    const bool layers = drawShadowLayers && m_setup.sunWeight > 0.0f;
    const bool anyShadow = m_silhouettes.size() > 0 || !m_blobs.empty() || layers;
    if (m_setup.shadowStrength > 0.0f && anyShadow && m_shadowMask.begin(renderer, m_targetView, divisor)) {
        int layerShadows = 0;
        if (layers) {
            const auto [shiftX, shiftY] = render::tileShadowShift(m_setup.sun, m_tileSize * kTileShadowHeight);
            layerShadows = drawShadowLayers({.colorMul = {0.0f, 0.0f, 0.0f, m_setup.sunWeight},
                                             .offsetX = shiftX,
                                             .offsetY = shiftY,
                                             .blend = render::BlendMode::Max});
        }
        m_silhouettes.flush(renderer);
        for (const Blob& shadow : m_blobs) {
            renderer.drawSprite(blob, whole(blob), shadow.rect, {0.0f, 0.0f, 0.0f, shadow.alpha},
                                render::BlendMode::Max);
        }
        m_shadowMask.end(renderer);
        if (soft) {
            m_shadowMask.soften(renderer, kSoftShadowRadius);
        }
        m_shadowsReady = true;
        m_shadowsDrawn = m_shadowCasters + layerShadows;
    }
    m_silhouettes.clear();
    // Карта освещения: окружение и источники; сверх предела — без самых слабых.
    if (m_lights.size() > kMaxVisibleLights) {
        std::nth_element(m_lights.begin(), m_lights.begin() + static_cast<std::ptrdiff_t>(kMaxVisibleLights),
                         m_lights.end(), [](const Lit& a, const Lit& b) { return a.weight > b.weight; });
        m_lights.resize(kMaxVisibleLights);
    }
    if (m_lightMap.begin(renderer, m_targetView, m_setup.ambient, divisor)) {
        for (const Lit& lit : m_lights) {
            m_lightMap.add(renderer, spot, lit.light);
        }
        m_lightMap.end(renderer);
        m_lightReady = true;
        m_lightsDrawn = static_cast<int>(m_lights.size());
    }
    renderer.endGpuSection();
}

void MapLighting::applyShadows(render::Renderer& renderer) const {
    if (m_shadowsReady) {
        m_shadowMask.apply(renderer, m_targetView, m_setup.shadowStrength);
    }
}

void MapLighting::applyLight(render::Renderer& renderer) const {
    if (m_lightReady) {
        m_lightMap.apply(renderer, m_targetView);
    }
}

void MapLighting::release(render::Renderer& renderer) {
    m_lightMap.release(renderer);
    m_shadowMask.release(renderer);
    m_lightReady = false;
    m_shadowsReady = false;
}

} // namespace rccfrg::gameplay
