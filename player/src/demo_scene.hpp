#pragma once

#include <vibeen/input/input.hpp>
#include <vibeen/render/renderer.hpp>
#include <vibeen/scene/scene_manager.hpp>

#include <array>
#include <cstdint>

namespace vibeen::player {

// Демо-сцена этапа M0: поле тайлов, герой-слайм и камера.
//
// Управление:
//  * клавиатура (стрелки/WASD, Shift — бег), стик или крестовина геймпада (X/□ — бег) — движение;
//  * клик мышью или касание — идти к точке; если держать — герой следует за указателем;
//  * Enter/Пробел/Z, кнопка A геймпада, касание героя — прыжок;
//  * Esc/X, кнопка B, «Назад» на Android — показать или скрыть рамку безопасной области 1280×720.
class DemoScene final : public scene::Scene {
public:
    DemoScene(input::Input& input, render::Texture atlas);

    void update() override;
    void draw(render::Renderer& renderer, double alpha) override;

private:
    struct Vec2 {
        float x = 0.0f;
        float y = 0.0f;
    };

    static constexpr int kMapWidth = 40;
    static constexpr int kMapHeight = 24;
    static constexpr float kTile = 48.0f;

    void generateMap();
    void startHop();
    [[nodiscard]] float hopHeight() const;
    [[nodiscard]] bool screenToWorld(float pixelX, float pixelY, Vec2& world) const;
    [[nodiscard]] Vec2 clampToField(Vec2 point) const;

    input::Input& m_input;
    render::Texture m_atlas;
    std::array<std::uint8_t, kMapWidth * kMapHeight> m_tiles{};

    Vec2 m_position;
    Vec2 m_previousPosition;
    float m_previousHop = 0.0f;
    int m_hopStep = 0;
    int m_direction = 0; // 0 вниз, 1 влево, 2 вправо, 3 вверх
    int m_walkStep = 0;
    bool m_moving = false;
    bool m_hasTarget = false;
    bool m_followPointer = false;
    Vec2 m_target;
    bool m_showSafeArea = true;
    int m_time = 0;

    // Состояние вида с последней отрисовки: нужно, чтобы перевести координаты указателя в мир.
    bool m_haveView = false;
    render::Viewport m_lastViewport;
    Vec2 m_lastCamera;
};

} // namespace vibeen::player
