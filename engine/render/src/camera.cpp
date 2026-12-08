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

int pixelArtDensity(double scale, double zoom, int prescale) noexcept {
    prescale = std::max(1, prescale);
    if (std::abs(zoom - 1.0) < 1e-6 || scale <= 0.0 || zoom <= 0.0) {
        return prescale;
    }
    // Допуск: 1,5 × 2 = 3,0000001 не должно становиться 4.
    const double exact = scale * zoom;
    int density = std::max(1, static_cast<int>(std::ceil(exact - 1e-6)));
    if (static_cast<double>(density) / zoom > static_cast<double>(prescale) + 1e-6) {
        density = std::max(1, static_cast<int>(std::floor(exact + 1e-6)));
    }
    return density;
}

WorldViewLayout worldViewLayout(const RectF& view, double density) noexcept {
    WorldViewLayout layout;
    if (density <= 0.0) {
        layout.view = view;
        return layout;
    }
    const double x = static_cast<double>(view.x) * density;
    const double y = static_cast<double>(view.y) * density;
    // Почти целое — целое: вид на сетке не должен давать сдвиг 0,999.
    const double left = std::floor(x + 1e-4);
    const double top = std::floor(y + 1e-4);
    layout.shiftX = static_cast<float>(std::max(0.0, x - left));
    layout.shiftY = static_cast<float>(std::max(0.0, y - top));
    layout.usedWidth = static_cast<double>(view.width) * density;
    layout.usedHeight = static_cast<double>(view.height) * density;
    layout.view = {static_cast<float>(left / density), static_cast<float>(top / density),
                   static_cast<float>((layout.usedWidth + 1.0) / density),
                   static_cast<float>((layout.usedHeight + 1.0) / density)};
    return layout;
}

float smoothDamp(float value, float target, float& velocity, float smoothTime, float dt) noexcept {
    if (smoothTime <= 0.0f || dt <= 0.0f) {
        velocity = 0.0f;
        return target;
    }
    // Game Programming Gems 4, 1.10: точное решение критически демпфированной пружины с приближённой экспонентой.
    const float omega = 2.0f / smoothTime;
    const float x = omega * dt;
    const float decay = 1.0f / (1.0f + x + 0.48f * x * x + 0.235f * x * x * x);
    const float change = value - target;
    const float temp = (velocity + omega * change) * dt;
    velocity = (velocity - omega * temp) * decay;
    float result = target + (change + temp) * decay;
    // Без перелёта: пружина не уходит за цель.
    if ((target - value > 0.0f) == (result > target)) {
        result = target;
        velocity = 0.0f;
    }
    return result;
}

WorldCopies worldCopies(const RectF& view, float width, float height, bool loopX, bool loopY) noexcept {
    WorldCopies copies;
    if (loopX && width > 0.0f) {
        copies.firstX = static_cast<int>(std::floor(view.x / width));
        copies.lastX = std::max(copies.firstX, static_cast<int>(std::ceil((view.x + view.width) / width)) - 1);
    }
    if (loopY && height > 0.0f) {
        copies.firstY = static_cast<int>(std::floor(view.y / height));
        copies.lastY = std::max(copies.firstY, static_cast<int>(std::ceil((view.y + view.height) / height)) - 1);
    }
    return copies;
}

namespace {

// Ближе этого центр считается в цели: пружина дальше только «ползёт».
constexpr float kRestDistance = 0.01f; // лп
constexpr float kRestVelocity = 0.5f; // лп/с

} // namespace

void Camera::setSmoothing(float smoothTime, float deadZone) noexcept {
    m_smoothTime = std::max(0.0f, smoothTime);
    m_deadZone = std::max(0.0f, deadZone);
}

void Camera::jumpTo(float x, float y) noexcept {
    m_x = {x + m_scrollX, x + m_scrollX, 0.0f};
    m_y = {y + m_scrollY, y + m_scrollY, 0.0f};
    if (m_bounds.loopX) {
        wrap(m_x, m_bounds.width, m_wrapsX);
    }
    if (m_bounds.loopY) {
        wrap(m_y, m_bounds.height, m_wrapsY);
    }
    m_zoomPrevious = m_zoom;
    m_shakePrevious = m_shake;
    m_settled = !zooming() && !scrolling() && !shaking();
}

void Camera::follow(Axis& axis, float target, float size) const noexcept {
    if (size > 0.0f) {
        // Ближайшая копия цели: через край — ближе, чем через всю карту.
        target += size * std::round((axis.value - target) / size);
    }
    float goal = target;
    const float distance = target - axis.value;
    if (m_deadZone > 0.0f) {
        goal = std::abs(distance) <= m_deadZone ? axis.value : target - std::copysign(m_deadZone, distance);
    }
    if (m_smoothTime <= 0.0f) {
        axis.value = goal;
        axis.velocity = 0.0f;
        return;
    }
    axis.value = smoothDamp(axis.value, goal, axis.velocity, m_smoothTime, kStep);
    if (std::abs(axis.value - goal) < kRestDistance && std::abs(axis.velocity) < kRestVelocity) {
        axis.value = goal;
        axis.velocity = 0.0f;
    }
}

void Camera::wrap(Axis& axis, float size, std::int64_t& wraps) noexcept {
    if (size <= 0.0f) {
        return;
    }
    const float turns = std::floor(axis.value / size);
    if (turns != 0.0f) {
        const float shift = turns * size;
        axis.value -= shift;
        axis.previous -= shift;
        wraps += static_cast<std::int64_t>(turns);
    }
}

void Camera::update(float targetX, float targetY) noexcept {
    m_x.previous = m_x.value;
    m_y.previous = m_y.value;
    m_zoomPrevious = m_zoom;
    m_shakePrevious = m_shake;

    // Прокрутка — по прямой к сдвигу с постоянной скоростью.
    if (scrolling()) {
        const float dx = m_scrollToX - m_scrollX;
        const float dy = m_scrollToY - m_scrollY;
        const float distance = std::hypot(dx, dy);
        if (m_scrollSpeed <= 0.0f || distance <= m_scrollSpeed) {
            m_scrollX = m_scrollToX;
            m_scrollY = m_scrollToY;
        } else {
            m_scrollX += dx / distance * m_scrollSpeed;
            m_scrollY += dy / distance * m_scrollSpeed;
        }
    }

    follow(m_x, targetX + m_scrollX, m_bounds.loopX ? m_bounds.width : 0.0f);
    follow(m_y, targetY + m_scrollY, m_bounds.loopY ? m_bounds.height : 0.0f);
    if (m_bounds.loopX) {
        wrap(m_x, m_bounds.width, m_wrapsX);
    }
    if (m_bounds.loopY) {
        wrap(m_y, m_bounds.height, m_wrapsY);
    }

    if (m_zoomLeft > 0) {
        --m_zoomLeft;
        const float t = 1.0f - static_cast<float>(m_zoomLeft) / static_cast<float>(std::max(1, m_zoomFrames));
        const float eased = t * t * (3.0f - 2.0f * t);
        m_zoom = m_zoomLeft == 0 ? m_zoomTo : m_zoomFrom + (m_zoomTo - m_zoomFrom) * eased;
    }

    // Тряска — как в RPG Maker: смещение ходит туда-обратно в пределах 2 × силы, после конца доходит до нуля.
    if (m_shakeLeft > 0 || m_shake != 0.0f) {
        const float delta = m_shakePower * m_shakeSpeed * m_shakeDirection / 10.0f;
        if (m_shakeLeft <= 1 && m_shake * (m_shake + delta) < 0.0f) {
            m_shake = 0.0f;
        } else {
            m_shake += delta;
        }
        if (m_shake > m_shakePower * 2.0f) {
            m_shakeDirection = -1.0f;
        }
        if (m_shake < -m_shakePower * 2.0f) {
            m_shakeDirection = 1.0f;
        }
        if (m_shakeLeft > 0) {
            --m_shakeLeft;
        }
        if (m_shakeLeft == 0 && m_shakePower <= 0.0f) {
            m_shake = 0.0f;
        }
    }

    m_settled = m_x.velocity == 0.0f && m_y.velocity == 0.0f && m_x.value == m_x.previous &&
                m_y.value == m_y.previous && !zooming() && !scrolling() && !shaking() && m_zoom == m_zoomPrevious &&
                m_shakePrevious == 0.0f;
}

void Camera::zoomTo(float zoom, int frames) noexcept {
    zoom = std::clamp(zoom, kMinZoom, kMaxZoom);
    m_zoomFrom = m_zoom;
    m_zoomTo = zoom;
    m_zoomFrames = std::max(0, frames);
    m_zoomLeft = m_zoomFrames;
    if (m_zoomLeft == 0) {
        m_zoom = zoom;
        m_zoomPrevious = zoom;
    }
    m_settled = false;
}

float Camera::zoom(double alpha) const noexcept {
    return m_zoomPrevious + (m_zoom - m_zoomPrevious) * static_cast<float>(alpha);
}

void Camera::scrollTo(float x, float y, float speed) noexcept {
    m_scrollToX = x;
    m_scrollToY = y;
    m_scrollSpeed = speed;
    if (speed <= 0.0f) {
        m_scrollX = x;
        m_scrollY = y;
    }
    m_settled = false;
}

void Camera::shake(int power, int speed, int frames) noexcept {
    m_shakePower = static_cast<float>(std::clamp(power, 0, 9));
    m_shakeSpeed = static_cast<float>(std::clamp(speed, 1, 9));
    m_shakeLeft = m_shakePower > 0.0f ? std::max(0, frames) : 0;
    m_shakeDirection = 1.0f;
    if (m_shakeLeft == 0) {
        m_shake = 0.0f;
        m_shakePrevious = 0.0f;
    }
    m_settled = false;
}

float Camera::shakeOffset(double alpha) const noexcept {
    return m_shakePrevious + (m_shake - m_shakePrevious) * static_cast<float>(alpha);
}

float Camera::centerX(double alpha) const noexcept {
    return m_x.previous + (m_x.value - m_x.previous) * static_cast<float>(alpha);
}

float Camera::centerY(double alpha) const noexcept {
    return m_y.previous + (m_y.value - m_y.previous) * static_cast<float>(alpha);
}

RectF Camera::view(double alpha, float visibleWidth, float visibleHeight) const noexcept {
    const float scale = zoom(alpha);
    const float width = visibleWidth / scale;
    const float height = visibleHeight / scale;
    const float cx = centerX(alpha);
    const float cy = centerY(alpha);
    const float x = m_bounds.loopX ? cx - width / 2.0f : cameraAxis(cx, width, m_bounds.width);
    const float y = m_bounds.loopY ? cy - height / 2.0f : cameraAxis(cy, height, m_bounds.height);
    return {x + shakeOffset(alpha), y, width, height};
}

bool Camera::settled() const noexcept {
    return m_settled;
}

} // namespace rccfrg::render
