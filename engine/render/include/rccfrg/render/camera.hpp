#pragma once

namespace rccfrg::render {

// 2D-камера: левый верхний угол видимой области мира в логических пикселях.
struct Camera2D {
    float x = 0.0f;
    float y = 0.0f;
};

// Округлить логическую координату до сетки пикселей при масштабе scale (физических пикселей
// экрана или промежуточной текстуры мира), чтобы пиксель-арт не «дрожал».
[[nodiscard]] float snapToPixels(float value, double scale) noexcept;

// Положение камеры по одной оси: цель по центру, но не за краем мира.
// Мир меньше видимой области — он по центру (камера уходит в минус).
[[nodiscard]] float cameraAxis(float target, float visible, float world) noexcept;

// Камера, следующая за целью (targetX, targetY) в мире worldWidth × worldHeight,
// с привязкой к сетке пикселей при масштабе scale (см. Renderer::worldSnapScale).
[[nodiscard]] Camera2D followCamera(float targetX, float targetY, float visibleWidth, float visibleHeight,
                                    float worldWidth, float worldHeight, double scale) noexcept;

} // namespace rccfrg::render
