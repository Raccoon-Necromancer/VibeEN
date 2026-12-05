#pragma once

// Общие компоненты сущностей мира (docs/architecture/05-scene-entities.md, 5.2).
// Хранение и выборки — EnTT: мир — это entt::registry.

#include <rccfrg/data/direction.hpp>

#include <entt/entity/registry.hpp>

#include <cstdint>

namespace rccfrg::scene {

using World = entt::registry;
using Entity = entt::entity;
inline constexpr Entity kNoEntity = entt::null;

// Стабильный ID объекта: «событие №5 на карте» остаётся им между запусками, на него ссылаются
// сохранения и команды событий. Внутренний идентификатор EnTT для этого не годится.
struct StableId {
    std::uint32_t value = 0;
};

// Клетка на карте и направление взгляда.
struct GridPosition {
    int x = 0;
    int y = 0;
    data::Direction direction = data::Direction::Down;
};

// Точное положение для плавного движения, в логических пикселях мира: левый верхний угол клетки,
// в которой объект «стоит» сейчас (во время шага — между двумя клетками).
// previous — положение на прошлом логическом шаге: отрисовка интерполирует между ними.
struct Motion {
    float x = 0.0f;
    float y = 0.0f;
    float previousX = 0.0f;
    float previousY = 0.0f;

    // Начало логического шага: запомнить положение для интерполяции.
    void beginStep() noexcept {
        previousX = x;
        previousY = y;
    }

    // Положение для отрисовки; alpha — доля следующего шага, [0, 1).
    [[nodiscard]] float interpolatedX(double alpha) const noexcept {
        return previousX + (x - previousX) * static_cast<float>(alpha);
    }
    [[nodiscard]] float interpolatedY(double alpha) const noexcept {
        return previousY + (y - previousY) * static_cast<float>(alpha);
    }
};

} // namespace rccfrg::scene
