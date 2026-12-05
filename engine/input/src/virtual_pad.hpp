#pragma once

#include <rccfrg/input/input.hpp>

#include <cstdint>
#include <vector>

namespace rccfrg::input::detail {

// Набор действий битами: бит номер Action.
using ActionMask = std::uint32_t;

[[nodiscard]] constexpr ActionMask actionBit(Action action) noexcept {
    return ActionMask{1} << static_cast<unsigned>(action);
}

// Пальцы на экранном геймпаде: какой палец какой элемент держит. Координаты — пиксели окна.
//
// Палец держит элемент, на котором коснулся экрана. Кнопка нажата, пока палец на ней (с запасом,
// чтобы палец, чуть съехавший с кнопки, её не отпускал); ушёл с кнопки — отпустил, вернулся —
// снова нажал. Крестовину палец ведёт, не отрывая: направление — от её середины, в любую из
// восьми сторон, даже за её краем. Касание мимо элементов ничего не нажимает.
class VirtualPad {
public:
    void setLayout(const PadLayout& layout) noexcept { m_layout = layout; }
    [[nodiscard]] const PadLayout& layout() const noexcept { return m_layout; }

    // Палец коснулся экрана, сдвинулся, поднялся. Возвращают действия, нажатые этим событием
    // (для коротких нажатий между шагами).
    ActionMask touch(std::uint64_t touchId, std::uint64_t fingerId, float x, float y);
    ActionMask move(std::uint64_t touchId, std::uint64_t fingerId, float x, float y);
    void lift(std::uint64_t touchId, std::uint64_t fingerId);
    // Забыть все пальцы: те, что ещё на экране, больше ничего не нажимают.
    void clear() noexcept { m_fingers.clear(); }

    // Действия, которые держат пальцы сейчас.
    [[nodiscard]] ActionMask held() const noexcept;
    [[nodiscard]] bool pressed(PadElement element) const noexcept;
    // Направление крестовины: -1, 0 или 1 по осям (вниз — плюс).
    [[nodiscard]] Vec2 direction() const noexcept;

private:
    struct Finger {
        std::uint64_t touch = 0;
        std::uint64_t id = 0;
        PadElement element = PadElement::Count; // Count — касание мимо элементов
        float x = 0.0f;
        float y = 0.0f;
    };

    [[nodiscard]] PadElement hit(float x, float y) const noexcept;
    [[nodiscard]] ActionMask actions(const Finger& finger) const noexcept;
    Finger* find(std::uint64_t touchId, std::uint64_t fingerId) noexcept;

    std::vector<Finger> m_fingers;
    PadLayout m_layout{};
};

} // namespace rccfrg::input::detail
