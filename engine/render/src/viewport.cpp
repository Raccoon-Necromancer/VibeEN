#include <rccfrg/render/viewport.hpp>

#include <algorithm>
#include <cassert>
#include <cmath>

namespace rccfrg::render {

Viewport computeViewport(int pixelWidth, int pixelHeight, const ViewportSettings& settings) {
    if (settings.fillWindow) {
        Viewport viewport;
        if (pixelWidth > 0 && pixelHeight > 0) {
            viewport.output = {0, 0, pixelWidth, pixelHeight};
            viewport.scale = 1.0;
            viewport.visibleWidth = pixelWidth;
            viewport.visibleHeight = pixelHeight;
            viewport.pixelArtPrescale = 1;
        }
        return viewport;
    }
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

float UiArea::px(float logical) const noexcept {
    return std::round(logical * unit);
}

UiArea computeUiArea(const Viewport& viewport, const UiMetrics& metrics, double safeWidth, double safeHeight) {
    UiArea area;
    if (viewport.isEmpty() || viewport.scale <= 0.0) {
        return area;
    }
    const double scale = viewport.scale;
    const double width = std::min(safeWidth, viewport.visibleWidth);
    const double height = std::min(safeHeight, viewport.visibleHeight);
    double left = (viewport.visibleWidth - width) / 2.0 * scale;
    double top = (viewport.visibleHeight - height) / 2.0 * scale;
    double right = left + width * scale;
    double bottom = top + height * scale;
    if (metrics.deviceSafeArea && metrics.deviceSafeArea->width > 0 && metrics.deviceSafeArea->height > 0) {
        // Системная область — в пикселях окна, а проход UI начинается от угла области вывода.
        const PixelRect& safe = *metrics.deviceSafeArea;
        left = std::max(left, static_cast<double>(safe.x - viewport.output.x));
        right = std::min(right, static_cast<double>(safe.x + safe.width - viewport.output.x));
        // На вытянутом телефоне в альбомной ориентации система сообщает сверху и снизу зоны жестов
        // (шторка, «домой»), а не то, что закрывает экран: вырез камеры здесь сбоку. Окна их не
        // избегают — иначе интерфейс отодвигается от краёв безопасной области. На планшетах камера
        // бывает на длинной стороне — там отступы сверху и снизу учитываются.
        const double aspect = static_cast<double>(viewport.output.width) / std::max(1, viewport.output.height);
        if (aspect < kWidePhoneAspect) {
            top = std::max(top, static_cast<double>(safe.y - viewport.output.y));
            bottom = std::min(bottom, static_cast<double>(safe.y + safe.height - viewport.output.y));
        }
    }
    area.x = static_cast<float>(std::round(left));
    area.y = static_cast<float>(std::round(top));
    area.width = static_cast<float>(std::max(0.0, std::round(right) - std::round(left)));
    area.height = static_cast<float>(std::max(0.0, std::round(bottom) - std::round(top)));
    area.unit = static_cast<float>(scale * std::clamp(metrics.scale, 0.5, 3.0));
    return area;
}

double defaultUiScale(double viewportScale, double dpi, double targetLogical, double minMillimeters,
                      double maxScale) noexcept {
    if (dpi <= 0.0 || viewportScale <= 0.0 || targetLogical <= 0.0) {
        return 1.0;
    }
    const double millimeters = targetLogical * viewportScale / dpi * 25.4;
    const double needed = minMillimeters / millimeters;
    // Шаг 0,05: масштаб не «дрожит» от мелких отличий плотности.
    const double rounded = std::ceil(needed * 20.0 - 1e-9) / 20.0;
    return std::clamp(rounded, 1.0, std::max(1.0, maxScale));
}

} // namespace rccfrg::render
