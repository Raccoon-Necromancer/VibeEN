#include <rccfrg/render/lighting.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace rccfrg::render {

namespace {

// Перемешивание 32 бит (lowbias32): одинаково на всех платформах.
constexpr std::uint32_t mix(std::uint32_t x) noexcept {
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}

// Случайное 0…1 для зерна seed и номера n.
float hash01(std::uint32_t seed, std::int64_t n) noexcept {
    const auto low = static_cast<std::uint32_t>(static_cast<std::uint64_t>(n));
    const auto high = static_cast<std::uint32_t>(static_cast<std::uint64_t>(n) >> 32);
    return static_cast<float>(mix(seed ^ mix(low ^ mix(high + 0x9e3779b9u))) & 0xffffffu) / 16777215.0f;
}

// Плавный шум 0…1: соседние значения по времени смешаны с плавным переходом.
float valueNoise(std::uint32_t seed, double t) noexcept {
    const double whole = std::floor(t);
    const auto index = static_cast<std::int64_t>(whole);
    const auto f = static_cast<float>(t - whole);
    const float smooth = f * f * (3.0f - 2.0f * f);
    const float a = hash01(seed, index);
    const float b = hash01(seed, index + 1);
    return a + (b - a) * smooth;
}

// Сколько пикселей цели — по области вывода и делителю.
std::pair<int, int> targetSize(const Renderer& renderer, int divisor) noexcept {
    const PixelRect& output = renderer.viewport().output;
    const int step = std::max(1, divisor);
    return {std::max(1, (output.width + step - 1) / step), std::max(1, (output.height + step - 1) / step)};
}

RectF whole(const RenderTarget& target) noexcept {
    return {0.0f, 0.0f, static_cast<float>(target.width()), static_cast<float>(target.height())};
}

// Квадрат пятна источника в координатах мира.
RectF lightSquare(const PointLight& light) noexcept {
    return {light.x - light.radius, light.y - light.radius, light.radius * 2.0f, light.radius * 2.0f};
}

// Тон пятна: цвет × яркость, половина света (цель хранит половину).
Color spotTint(const PointLight& light) noexcept {
    const float strength = std::min(light.intensity, kMaxLightIntensity) * 0.5f;
    return {light.color.r * strength, light.color.g * strength, light.color.b * strength, 1.0f};
}

} // namespace

SunShadow sunShadow(float azimuthDegrees, float elevationDegrees) noexcept {
    SunShadow sun;
    const float azimuth = azimuthDegrees * std::numbers::pi_v<float> / 180.0f;
    // Солнце — в направлении (sin, −cos) от предмета, тень — в обратном.
    sun.dirX = -std::sin(azimuth);
    sun.dirY = std::cos(azimuth);
    if (elevationDegrees <= 0.0f) {
        sun.length = 0.0f;
        return sun;
    }
    const float elevation = std::min(elevationDegrees, 90.0f) * std::numbers::pi_v<float> / 180.0f;
    // ctg через cos / sin: в зените cos чуть меньше нуля (π/2 во float), длина — 0.
    sun.length = std::clamp(std::cos(elevation) / std::sin(elevation), 0.0f, kMaxShadowLength);
    if (sun.length < 1e-3f) {
        sun.length = 0.0f;
    }
    return sun;
}

std::array<Vertex2D, 4> shadowSilhouette(const RectF& target, const RectF& uv, float footY, const SunShadow& sun,
                                         std::uint32_t color) noexcept {
    // Доля высоты по вертикали экрана: тень назад (вверх) — не короче kMinShadowRise, солнце сбоку не сплющивает её в
    // черту, она уходит чуть назад, как в видах сверху «три четверти». Тень вперёд (вниз, солнце с севера) растёт от
    // −kMinShadowRise до length плавно, без скачка.
    const float length = std::max(sun.length, 0.001f);
    float rise = sun.dirY * sun.length;
    rise = rise <= 0.0f ? std::min(rise, -kMinShadowRise) : -kMinShadowRise + rise * (length + kMinShadowRise) / length;
    const auto lay = [&](float x, float y, float u, float v) {
        const float height = footY - y;
        return Vertex2D{x + sun.dirX * height * sun.length, footY + rise * height, u, v, color};
    };
    const float right = target.x + target.width;
    const float bottom = target.y + target.height;
    return {lay(target.x, target.y, uv.x, uv.y), lay(right, target.y, uv.x + uv.width, uv.y),
            lay(right, bottom, uv.x + uv.width, uv.y + uv.height), lay(target.x, bottom, uv.x, uv.y + uv.height)};
}

SunShadow lightShadow(float lightX, float lightY, float height, float footX, float footY) noexcept {
    SunShadow shadow;
    const float dx = footX - lightX;
    const float dy = footY - lightY;
    const float distance = std::sqrt(dx * dx + dy * dy);
    if (distance < 0.5f || height <= 0.0f) {
        return shadow; // источник у самых ног: тени нет
    }
    shadow.dirX = dx / distance;
    shadow.dirY = dy / distance;
    shadow.length = std::clamp(distance / height, kMinLightShadowLength, kMaxShadowLength);
    return shadow;
}

float flicker(std::uint32_t seed, double seconds, float amount) noexcept {
    if (amount <= 0.0f) {
        return 1.0f;
    }
    // Две частоты: медленное колыхание и быстрая дрожь, как у пламени.
    const float slow = valueNoise(seed, seconds * 3.0);
    const float fast = valueNoise(mix(seed + 1u), seconds * 11.0);
    const float noise = 0.65f * slow + 0.35f * fast;
    return 1.0f - std::clamp(amount, 0.0f, 1.0f) * noise;
}

float frameFlicker(std::uint32_t seed, int frame) noexcept {
    return 1.0f - 0.15f * hash01(seed, frame);
}

std::uint32_t packColor(Color color) noexcept {
    const auto channel = [](float value) {
        return static_cast<std::uint32_t>(std::lround(std::clamp(value, 0.0f, 1.0f) * 255.0f));
    };
    return channel(color.r) | (channel(color.g) << 8) | (channel(color.b) << 16) | (channel(color.a) << 24);
}

bool LightingTarget::ensure(Renderer& renderer, int width, int height, TargetFormat format) {
    if (m_target.valid() && m_target.width() == width && m_target.height() == height && m_format == format) {
        return true;
    }
    release(renderer);
    m_target = renderer.createRenderTarget(width, height, format);
    m_format = format;
    return m_target.valid();
}

void LightingTarget::release(Renderer& renderer) {
    if (m_target.valid()) {
        renderer.destroyRenderTarget(m_target);
    }
    m_target = {};
}

bool LightMap::begin(Renderer& renderer, const RectF& view, Color ambient, int divisor) {
    const auto [width, height] = targetSize(renderer, divisor);
    if (!m_target.ensure(renderer, width, height, TargetFormat::Rgba16F)) {
        return false;
    }
    // Цель хранит половину света (BlendMode::Light умножает вдвое).
    const Color half{std::clamp(ambient.r, 0.0f, 2.0f) * 0.5f, std::clamp(ambient.g, 0.0f, 2.0f) * 0.5f,
                     std::clamp(ambient.b, 0.0f, 2.0f) * 0.5f, 1.0f};
    if (!renderer.beginPass(m_target.target(), half)) {
        return false;
    }
    renderer.setView(view);
    return true;
}

void LightMap::add(Renderer& renderer, const Texture& spot, const PointLight& light) const {
    if (light.radius <= 0.0f || light.intensity <= 0.0f) {
        return;
    }
    renderer.drawSprite(spot, {0.0f, 0.0f, static_cast<float>(spot.width), static_cast<float>(spot.height)},
                        lightSquare(light), spotTint(light), BlendMode::Add);
}

void LightMap::end(Renderer& renderer) {
    renderer.endPass();
}

void LightMap::apply(Renderer& renderer, const RectF& view) const {
    if (m_target.valid()) {
        renderer.drawSprite(m_target.target().texture, whole(m_target.target()), view, {}, BlendMode::Light);
    }
}

void SilhouetteBatch::clear() noexcept {
    m_quads.clear();
}

void SilhouetteBatch::add(const Texture& texture, const std::array<Vertex2D, 4>& quad) {
    if (texture.valid()) {
        m_quads.push_back({texture, quad});
    }
}

void SilhouetteBatch::flush(Renderer& renderer, BlendMode blend) {
    if (m_quads.empty()) {
        return;
    }
    // «Максимум» и стирание чёрным не зависят от порядка: силуэты одной текстуры — подряд, одним вызовом рисования.
    std::sort(m_quads.begin(), m_quads.end(), [](const Quad& a, const Quad& b) { return a.texture.id < b.texture.id; });
    m_vertices.clear();
    m_indices.clear();
    for (std::size_t i = 0; i < m_quads.size(); ++i) {
        const auto base = static_cast<std::uint32_t>(i * 4);
        m_vertices.insert(m_vertices.end(), m_quads[i].vertices.begin(), m_quads[i].vertices.end());
        for (const std::uint32_t index : {0u, 1u, 2u, 0u, 2u, 3u}) {
            m_indices.push_back(base + index);
        }
    }
    const GeometryRange range = renderer.uploadGeometry(m_vertices, m_indices);
    if (range.valid()) {
        std::size_t first = 0;
        while (first < m_quads.size()) {
            std::size_t last = first + 1;
            while (last < m_quads.size() && m_quads[last].texture.id == m_quads[first].texture.id) {
                ++last;
            }
            renderer.drawGeometry(m_quads[first].texture, range, static_cast<std::uint32_t>(first * 6),
                                  static_cast<std::uint32_t>((last - first) * 6), blend);
            first = last;
        }
    }
    m_quads.clear();
}

bool ShadowMask::begin(Renderer& renderer, const RectF& view, int divisor) {
    m_softened = false;
    const auto [width, height] = targetSize(renderer, divisor);
    if (!m_target.ensure(renderer, width, height, TargetFormat::Rgba8)) {
        return false;
    }
    if (!renderer.beginPass(m_target.target(), Color{0.0f, 0.0f, 0.0f, 0.0f})) {
        return false;
    }
    renderer.setView(view);
    return true;
}

void ShadowMask::end(Renderer& renderer) {
    renderer.endPass();
}

void ShadowMask::soften(Renderer& renderer, float radius) {
    const RenderTarget& mask = m_target.target();
    // Мягкая маска — вдвое меньше: края и так размыты, а два прохода размытия в полном разрешении — самая дорогая часть
    // освещения на высоком качестве. Радиус — в пикселях маски, на мир она ложится с линейной выборкой.
    const int width = std::max(1, (mask.width() + 1) / 2);
    const int height = std::max(1, (mask.height() + 1) / 2);
    if (!mask.valid() || radius <= 0.0f || !m_soft.ensure(renderer, width, height, TargetFormat::Rgba8)) {
        return;
    }
    renderer.blurTexture(mask.texture, m_soft.target(), radius / 2.0f, 1);
    m_softened = true;
}

void ShadowMask::apply(Renderer& renderer, const RectF& view, float strength) const {
    const RenderTarget& mask = m_softened ? m_soft.target() : m_target.target();
    if (mask.valid() && strength > 0.0f) {
        renderer.drawSprite(mask.texture, whole(mask), view, {0.0f, 0.0f, 0.0f, std::min(strength, 1.0f)},
                            BlendMode::Normal);
    }
}

void ShadowMask::release(Renderer& renderer) {
    m_target.release(renderer);
    m_soft.release(renderer);
    m_softened = false;
}

PixelRect LightShadowAtlas::cell(int index) const noexcept {
    return {(index % kAtlasColumns) * m_cellSize, (index / kAtlasColumns) * m_cellSize, m_cellSize, m_cellSize};
}

bool LightShadowAtlas::begin(Renderer& renderer, int count, int cellSize) {
    if (count <= 0 || cellSize <= 0) {
        return false;
    }
    m_cellSize = cellSize;
    const int rows = (count + kAtlasColumns - 1) / kAtlasColumns;
    // Размер — под число ячеек кадра, но не меньше прежнего по рядам: цель не пересоздаётся, когда источников то
    // больше, то меньше (ширина — всегда kAtlasColumns ячеек).
    const RenderTarget& current = m_target.target();
    const int width = kAtlasColumns * cellSize;
    int height = rows * cellSize;
    if (current.valid() && current.width() == width && current.height() >= height) {
        height = current.height();
    }
    if (!m_target.ensure(renderer, width, height, TargetFormat::Rgba16F)) {
        return false;
    }
    return renderer.beginPass(m_target.target(), Color{0.0f, 0.0f, 0.0f, 1.0f});
}

void LightShadowAtlas::beginCell(Renderer& renderer, int index, const Texture& spot, const PointLight& light) const {
    const PixelRect area = cell(index);
    const RenderTarget& atlas = m_target.target();
    // Вид, в котором квадрат источника ложится ровно на ячейку: k лп мира на пиксель атласа.
    const RectF square = lightSquare(light);
    const float k = square.width / static_cast<float>(m_cellSize);
    renderer.setClip(area);
    renderer.setView({square.x - static_cast<float>(area.x) * k, square.y - static_cast<float>(area.y) * k,
                      static_cast<float>(atlas.width()) * k, static_cast<float>(atlas.height()) * k});
    renderer.drawSprite(spot, {0.0f, 0.0f, static_cast<float>(spot.width), static_cast<float>(spot.height)}, square,
                        spotTint(light), BlendMode::Add);
}

void LightShadowAtlas::end(Renderer& renderer) {
    renderer.resetClip();
    renderer.endPass();
}

void LightShadowAtlas::add(Renderer& renderer, int index, const PointLight& light) const {
    const RenderTarget& atlas = m_target.target();
    if (!atlas.valid()) {
        return;
    }
    // Источник — на полпикселя внутрь: линейная выборка у края не захватывает соседнюю ячейку.
    const PixelRect area = cell(index);
    renderer.drawSprite(atlas.texture,
                        {static_cast<float>(area.x) + 0.5f, static_cast<float>(area.y) + 0.5f,
                         static_cast<float>(area.width) - 1.0f, static_cast<float>(area.height) - 1.0f},
                        lightSquare(light), {}, BlendMode::Add);
}

} // namespace rccfrg::render
