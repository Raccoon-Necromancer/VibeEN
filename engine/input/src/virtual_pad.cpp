#include "virtual_pad.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace rccfrg::input::detail {

namespace {

constexpr float kHitSlop = 1.15f; // касание чуть мимо круга элемента ещё попадает в него
constexpr float kHoldSlop = 1.4f; // палец, съехавший с кнопки, держит её до этого края
constexpr float kDPadDeadZone = 0.25f; // доля радиуса крестовины: ближе к середине — ни одно направление

Action buttonAction(PadElement element) noexcept {
    switch (element) {
    case PadElement::Ok:
        return Action::Ok;
    case PadElement::Cancel:
        return Action::Cancel;
    case PadElement::Dash:
        return Action::Dash;
    default:
        return Action::Menu;
    }
}

const PadCircle& circle(const PadLayout& layout, PadElement element) noexcept {
    return layout[static_cast<std::size_t>(element)];
}

} // namespace

VirtualPad::Finger* VirtualPad::find(std::uint64_t touchId, std::uint64_t fingerId) noexcept {
    const auto it = std::find_if(m_fingers.begin(), m_fingers.end(), [&](const Finger& finger) {
        return finger.touch == touchId && finger.id == fingerId;
    });
    return it == m_fingers.end() ? nullptr : &*it;
}

PadElement VirtualPad::hit(float x, float y) const noexcept {
    // Ближайший по доле радиуса: элементы могут касаться друг друга запасами.
    PadElement best = PadElement::Count;
    float bestRatio = kHitSlop;
    for (std::size_t i = 0; i < kPadElementCount; ++i) {
        const PadCircle& c = m_layout[i];
        if (c.radius <= 0.0f) {
            continue;
        }
        const float ratio = std::hypot(x - c.x, y - c.y) / c.radius;
        if (ratio <= bestRatio) {
            bestRatio = ratio;
            best = static_cast<PadElement>(i);
        }
    }
    return best;
}

ActionMask VirtualPad::actions(const Finger& finger) const noexcept {
    if (finger.element == PadElement::Count) {
        return 0;
    }
    const PadCircle& c = circle(m_layout, finger.element);
    if (c.radius <= 0.0f) {
        return 0; // элемент исчез с экрана («≡», когда меню не открыть)
    }
    const float dx = finger.x - c.x;
    const float dy = finger.y - c.y;
    const float distance = std::hypot(dx, dy);
    if (finger.element != PadElement::DPad) {
        return distance <= c.radius * kHoldSlop ? actionBit(buttonAction(finger.element)) : 0;
    }
    if (distance < c.radius * kDPadDeadZone) {
        return 0;
    }
    // Восемь секторов по 45°: 0 — вправо, дальше по часовой стрелке (y вниз).
    const float sector = std::round(std::atan2(dy, dx) / (std::numbers::pi_v<float> / 4.0f));
    const int index = (static_cast<int>(sector) + 8) % 8;
    static constexpr ActionMask kSectors[8] = {
        actionBit(Action::Right), actionBit(Action::Right) | actionBit(Action::Down),
        actionBit(Action::Down),  actionBit(Action::Down) | actionBit(Action::Left),
        actionBit(Action::Left),  actionBit(Action::Left) | actionBit(Action::Up),
        actionBit(Action::Up),    actionBit(Action::Up) | actionBit(Action::Right),
    };
    return kSectors[index];
}

ActionMask VirtualPad::touch(std::uint64_t touchId, std::uint64_t fingerId, float x, float y) {
    Finger* finger = find(touchId, fingerId);
    if (finger == nullptr) {
        m_fingers.push_back({touchId, fingerId});
        finger = &m_fingers.back();
    }
    finger->x = x;
    finger->y = y;
    finger->element = hit(x, y);
    return actions(*finger);
}

ActionMask VirtualPad::move(std::uint64_t touchId, std::uint64_t fingerId, float x, float y) {
    Finger* finger = find(touchId, fingerId);
    if (finger == nullptr) {
        return 0;
    }
    const ActionMask before = actions(*finger);
    finger->x = x;
    finger->y = y;
    return actions(*finger) & ~before;
}

void VirtualPad::lift(std::uint64_t touchId, std::uint64_t fingerId) {
    std::erase_if(m_fingers, [&](const Finger& finger) { return finger.touch == touchId && finger.id == fingerId; });
}

ActionMask VirtualPad::held() const noexcept {
    ActionMask mask = 0;
    for (const Finger& finger : m_fingers) {
        mask |= actions(finger);
    }
    return mask;
}

bool VirtualPad::pressed(PadElement element) const noexcept {
    return std::any_of(m_fingers.begin(), m_fingers.end(),
                       [&](const Finger& finger) { return finger.element == element && actions(finger) != 0; });
}

Vec2 VirtualPad::direction() const noexcept {
    ActionMask mask = 0;
    for (const Finger& finger : m_fingers) {
        if (finger.element == PadElement::DPad) {
            mask |= actions(finger);
        }
    }
    const auto has = [mask](Action action) { return (mask & actionBit(action)) != 0 ? 1.0f : 0.0f; };
    return {has(Action::Right) - has(Action::Left), has(Action::Down) - has(Action::Up)};
}

} // namespace rccfrg::input::detail
