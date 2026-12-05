#include <rccfrg/render/camera.hpp>

#include <algorithm>
#include <cmath>

namespace rccfrg::render {

float snapToPixels(float value, double scale) noexcept {
    if (scale <= 0.0) {
        return value;
    }
    return static_cast<float>(std::round(static_cast<double>(value) * scale) / scale);
}

float cameraAxis(float target, float visible, float world) noexcept {
    if (world <= visible) {
        return (world - visible) / 2.0f;
    }
    return std::clamp(target - visible / 2.0f, 0.0f, world - visible);
}

Camera2D followCamera(float targetX, float targetY, float visibleWidth, float visibleHeight, float worldWidth,
                      float worldHeight, double scale) noexcept {
    return {snapToPixels(cameraAxis(targetX, visibleWidth, worldWidth), scale),
            snapToPixels(cameraAxis(targetY, visibleHeight, worldHeight), scale)};
}

} // namespace rccfrg::render
