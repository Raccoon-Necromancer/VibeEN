#include "demo_scene.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace vibeen::player {

namespace {

using input::Action;
using render::Color;
using render::RectF;

// Раскладка атласа — см. tools/make_m0_assets.py.
constexpr float kFrame = 48.0f;
constexpr float kTileCell = 50.0f;
constexpr float kTileRowY = 193.0f;
constexpr RectF kShadow{192.0f, 0.0f, 40.0f, 14.0f};
constexpr RectF kMarker{192.0f, 16.0f, 24.0f, 24.0f};

enum Tile : std::uint8_t { Grass = 0, GrassAlt = 1, Flowers = 2, Path = 3, Wall = 4 };

constexpr float kWalkSpeed = 3.0f; // логических пикселей за шаг: 180 лп/с ≈ 3,75 тайла в секунду
constexpr float kDashSpeed = 6.0f;
constexpr int kHopSteps = 24;
constexpr float kHopHeight = 22.0f;
constexpr int kStepsPerWalkFrame = 8;

// Простой детерминированный генератор, чтобы карта была одинаковой на всех платформах.
std::uint32_t nextRandom(std::uint32_t& state) {
    state = state * 1664525u + 1013904223u;
    return state >> 8;
}

float snap(float value, double scale) {
    return static_cast<float>(std::round(static_cast<double>(value) * scale) / scale);
}

} // namespace

DemoScene::DemoScene(input::Input& input, render::Texture atlas) : m_input(input), m_atlas(atlas) {
    generateMap();
    m_position = {kMapWidth * kTile / 2.0f, kMapHeight * kTile / 2.0f + kTile / 2.0f};
    m_previousPosition = m_position;
}

void DemoScene::generateMap() {
    std::uint32_t seed = 2026;
    for (int y = 0; y < kMapHeight; ++y) {
        for (int x = 0; x < kMapWidth; ++x) {
            std::uint8_t tile = Grass;
            const std::uint32_t roll = nextRandom(seed) % 100;
            if (roll < 8) {
                tile = Flowers;
            } else if (roll < 40) {
                tile = GrassAlt;
            }
            if (x == kMapWidth / 2 || y == kMapHeight / 2) {
                tile = Path;
            }
            if (x == 0 || y == 0 || x == kMapWidth - 1 || y == kMapHeight - 1) {
                tile = Wall;
            }
            m_tiles[static_cast<std::size_t>(y * kMapWidth + x)] = tile;
        }
    }
}

void DemoScene::startHop() {
    if (m_hopStep == 0) {
        m_hopStep = kHopSteps;
    }
}

float DemoScene::hopHeight() const {
    if (m_hopStep == 0) {
        return 0.0f;
    }
    const float t = 1.0f - static_cast<float>(m_hopStep) / static_cast<float>(kHopSteps);
    return std::sin(t * std::numbers::pi_v<float>) * kHopHeight;
}

DemoScene::Vec2 DemoScene::clampToField(Vec2 point) const {
    // Стены по краю карты: герой (половина ширины ~18 лп) остаётся внутри.
    point.x = std::clamp(point.x, kTile + 18.0f, kMapWidth * kTile - kTile - 18.0f);
    point.y = std::clamp(point.y, kTile + 30.0f, kMapHeight * kTile - kTile - 2.0f);
    return point;
}

bool DemoScene::screenToWorld(float pixelX, float pixelY, Vec2& world) const {
    if (!m_haveView || m_lastViewport.isEmpty()) {
        return false;
    }
    const render::PixelRect& out = m_lastViewport.output;
    const auto scale = static_cast<float>(m_lastViewport.scale);
    world.x = m_lastCamera.x + (pixelX - static_cast<float>(out.x)) / scale;
    world.y = m_lastCamera.y + (pixelY - static_cast<float>(out.y)) / scale;
    return true;
}

void DemoScene::update() {
    ++m_time;
    m_previousPosition = m_position;
    m_previousHop = hopHeight();

    if (m_input.isTriggered(Action::Cancel)) {
        m_showSafeArea = !m_showSafeArea;
    }
    if (m_input.isTriggered(Action::Ok)) {
        startHop();
    }

    const input::PointerState& pointer = m_input.pointer();
    Vec2 pointerWorld;
    if (pointer.triggered && screenToWorld(pointer.x, pointer.y, pointerWorld)) {
        const float dx = pointerWorld.x - m_position.x;
        const float dy = pointerWorld.y - (m_position.y - 20.0f);
        if (std::hypot(dx, dy) < 28.0f) {
            startHop(); // нажали на героя
        } else {
            m_target = clampToField(pointerWorld);
            m_hasTarget = true;
            m_followPointer = true;
        }
    } else if (pointer.pressed && m_followPointer && screenToWorld(pointer.x, pointer.y, pointerWorld)) {
        m_target = clampToField(pointerWorld);
        m_hasTarget = true;
    }
    if (pointer.released || !pointer.pressed) {
        m_followPointer = false;
    }

    const float speed = m_input.isPressed(Action::Dash) ? kDashSpeed : kWalkSpeed;
    const input::Vec2 move = m_input.moveVector();
    Vec2 velocity;
    if (move.x != 0.0f || move.y != 0.0f) {
        m_hasTarget = false;
        velocity = {move.x * speed, move.y * speed};
    } else if (m_hasTarget) {
        const float dx = m_target.x - m_position.x;
        const float dy = m_target.y - m_position.y;
        const float distance = std::hypot(dx, dy);
        if (distance <= speed) {
            velocity = {dx, dy};
            m_hasTarget = m_followPointer;
        } else {
            velocity = {dx / distance * speed, dy / distance * speed};
        }
    }

    m_position = clampToField({m_position.x + velocity.x, m_position.y + velocity.y});
    m_moving = std::hypot(velocity.x, velocity.y) > 0.05f;
    if (m_moving) {
        if (std::abs(velocity.x) > std::abs(velocity.y)) {
            m_direction = velocity.x < 0.0f ? 1 : 2;
        } else {
            m_direction = velocity.y < 0.0f ? 3 : 0;
        }
        m_walkStep += speed > kWalkSpeed ? 2 : 1;
    } else {
        m_walkStep = 0;
    }
    if (m_hopStep > 0) {
        --m_hopStep;
    }
}

void DemoScene::draw(render::Renderer& renderer, double alpha) {
    const render::Viewport& viewport = renderer.viewport();
    const auto visibleWidth = static_cast<float>(viewport.visibleWidth);
    const auto visibleHeight = static_cast<float>(viewport.visibleHeight);
    const auto t = static_cast<float>(alpha);

    // Интерполяция между двумя последними логическими шагами — плавность на экранах 120–144 Гц.
    const Vec2 hero{m_previousPosition.x + (m_position.x - m_previousPosition.x) * t,
                    m_previousPosition.y + (m_position.y - m_previousPosition.y) * t};
    const float hop = m_previousHop + (hopHeight() - m_previousHop) * t;

    // Камера следует за героем и не выходит за край карты (маленькая карта — по центру).
    const float mapWidth = kMapWidth * kTile;
    const float mapHeight = kMapHeight * kTile;
    const auto cameraAxis = [](float center, float visible, float map) {
        if (map <= visible) {
            return (map - visible) / 2.0f;
        }
        return std::clamp(center - visible / 2.0f, 0.0f, map - visible);
    };
    Vec2 camera{cameraAxis(hero.x, visibleWidth, mapWidth), cameraAxis(hero.y - 24.0f, visibleHeight, mapHeight)};
    // Привязка к сетке физических пикселей, чтобы пиксель-арт не «дрожал».
    camera.x = snap(camera.x, viewport.scale);
    camera.y = snap(camera.y, viewport.scale);

    renderer.setView({camera.x, camera.y, visibleWidth, visibleHeight});

    // Тайлы — только видимые.
    const int firstX = std::max(0, static_cast<int>(std::floor(camera.x / kTile)));
    const int firstY = std::max(0, static_cast<int>(std::floor(camera.y / kTile)));
    const int lastX = std::min(kMapWidth - 1, static_cast<int>(std::floor((camera.x + visibleWidth) / kTile)));
    const int lastY = std::min(kMapHeight - 1, static_cast<int>(std::floor((camera.y + visibleHeight) / kTile)));
    for (int y = firstY; y <= lastY; ++y) {
        for (int x = firstX; x <= lastX; ++x) {
            const std::uint8_t tile = m_tiles[static_cast<std::size_t>(y * kMapWidth + x)];
            const RectF source{static_cast<float>(tile) * kTileCell + 1.0f, kTileRowY, kTile, kTile};
            renderer.drawSprite(m_atlas, source, {static_cast<float>(x) * kTile, static_cast<float>(y) * kTile, kTile, kTile});
        }
    }

    // Маркер цели.
    if (m_hasTarget) {
        const float pulse = 1.0f + 0.15f * std::sin(static_cast<float>(m_time) * 0.2f);
        const float size = kMarker.width * pulse;
        renderer.drawSprite(m_atlas, kMarker, {m_target.x - size / 2.0f, m_target.y - size / 2.0f, size, size},
                            {1.0f, 1.0f, 1.0f, 0.8f});
    }

    // Тень и герой.
    const float heroX = snap(hero.x, viewport.scale);
    const float heroY = snap(hero.y, viewport.scale);
    const float shadowScale = 1.0f - hop / (kHopHeight * 3.0f);
    renderer.drawSprite(m_atlas, kShadow,
                        {heroX - 20.0f * shadowScale, heroY - 8.0f, 40.0f * shadowScale, 14.0f * shadowScale});
    const int frame = m_moving ? (m_walkStep / kStepsPerWalkFrame) % 4 : 0;
    const RectF heroSource{static_cast<float>(frame) * kFrame, static_cast<float>(m_direction) * kFrame, kFrame, kFrame};
    renderer.drawSprite(m_atlas, heroSource, {heroX - kFrame / 2.0f, snap(heroY - 46.0f - hop, viewport.scale), kFrame, kFrame});

    // Рамка безопасной области 1280×720 по центру видимой области (ADR-0002).
    if (m_showSafeArea) {
        renderer.setView({0.0f, 0.0f, visibleWidth, visibleHeight});
        const float x = (visibleWidth - 1280.0f) / 2.0f;
        const float y = (visibleHeight - 720.0f) / 2.0f;
        const float thickness = 3.0f;
        const Color frameColor{1.0f, 0.86f, 0.3f, 0.85f};
        renderer.drawRect({x, y, 1280.0f, thickness}, frameColor);
        renderer.drawRect({x, y + 720.0f - thickness, 1280.0f, thickness}, frameColor);
        renderer.drawRect({x, y, thickness, 720.0f}, frameColor);
        renderer.drawRect({x + 1280.0f - thickness, y, thickness, 720.0f}, frameColor);
        // Затемнение того, что видно сверх безопасной области.
        const Color outside{0.0f, 0.0f, 0.0f, 0.25f};
        renderer.drawRect({0.0f, 0.0f, visibleWidth, y}, outside);
        renderer.drawRect({0.0f, y + 720.0f, visibleWidth, visibleHeight - y - 720.0f}, outside);
        renderer.drawRect({0.0f, y, x, 720.0f}, outside);
        renderer.drawRect({x + 1280.0f, y, visibleWidth - x - 1280.0f, 720.0f}, outside);
    }

    m_haveView = true;
    m_lastViewport = viewport;
    m_lastCamera = camera;
}

} // namespace vibeen::player
