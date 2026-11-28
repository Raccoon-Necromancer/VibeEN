#include <rccfrg/render/viewport.hpp>

#include <algorithm>
#include <cassert>
#include <cmath>

namespace rccfrg::render {

Viewport computeViewport(int pixelWidth, int pixelHeight, const ViewportSettings& settings) {
    assert(settings.safeWidth > 0.0 && settings.safeHeight > 0.0);
    assert(settings.minAspect > 0.0 && settings.minAspect <= settings.maxAspect);
    assert(settings.safeWidth / settings.safeHeight >= settings.minAspect - 1e-9 &&
           settings.safeWidth / settings.safeHeight <= settings.maxAspect + 1e-9 &&
           "пропорции безопасной области должны входить в допустимый диапазон");

    Viewport viewport;
    if (pixelWidth <= 0 || pixelHeight <= 0) {
        return viewport;
    }

    const double screenWidth = pixelWidth;
    const double screenHeight = pixelHeight;
    const double aspect = screenWidth / screenHeight;
    const double clampedAspect = std::clamp(aspect, settings.minAspect, settings.maxAspect);

    // Обрезаем экран до допустимых пропорций: лишнее уходит в поля.
    double outputWidth = screenWidth;
    double outputHeight = screenHeight;
    if (aspect > clampedAspect) {
        outputWidth = screenHeight * clampedAspect;
    } else if (aspect < clampedAspect) {
        outputHeight = screenWidth / clampedAspect;
    }

    viewport.output.width = std::max(1, static_cast<int>(std::lround(outputWidth)));
    viewport.output.height = std::max(1, static_cast<int>(std::lround(outputHeight)));
    viewport.output.x = (pixelWidth - viewport.output.width) / 2;
    viewport.output.y = (pixelHeight - viewport.output.height) / 2;

    // Безопасная область должна поместиться целиком, поэтому берём меньший из масштабов.
    viewport.scale = std::min(viewport.output.width / settings.safeWidth, viewport.output.height / settings.safeHeight);
    viewport.visibleWidth = viewport.output.width / viewport.scale;
    viewport.visibleHeight = viewport.output.height / viewport.scale;

    // Небольшой допуск, чтобы масштаб 2.0000000001 из-за округления не превращался в 3.
    viewport.pixelArtPrescale = std::max(1, static_cast<int>(std::ceil(viewport.scale - 1e-6)));

    return viewport;
}

WorldTarget pixelArtTarget(const Viewport& viewport, int maxDimension) {
    WorldTarget target;
    if (viewport.isEmpty() || viewport.visibleWidth <= 0.0 || viewport.visibleHeight <= 0.0) {
        return target;
    }
    for (int prescale = std::max(1, viewport.pixelArtPrescale); prescale >= 1; --prescale) {
        const double usedWidth = viewport.visibleWidth * prescale;
        const double usedHeight = viewport.visibleHeight * prescale;
        // Допуск: 1280,0000001 × 2 не должно превращаться в 2561.
        const int width = static_cast<int>(std::ceil(usedWidth - 1e-6));
        const int height = static_cast<int>(std::ceil(usedHeight - 1e-6));
        if (width <= maxDimension && height <= maxDimension) {
            target.width = width;
            target.height = height;
            target.prescale = prescale;
            target.usedWidth = usedWidth;
            target.usedHeight = usedHeight;
            return target;
        }
    }
    return target;
}

} // namespace rccfrg::render
