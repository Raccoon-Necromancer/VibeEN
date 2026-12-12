#pragma once

// Общие компоненты сущностей мира (docs/architecture/05-scene-entities.md, 5.2).
// Хранение и выборки — EnTT: мир — это entt::registry.

#include <rccfrg/core/reflect.hpp>
#include <rccfrg/data/direction.hpp>

#include <entt/entity/registry.hpp>

#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace rccfrg::scene {

using World = entt::registry;
using Entity = entt::entity;
inline constexpr Entity kNoEntity = entt::null;

// Стабильный ID объекта: «событие №5 на карте» остаётся им между запусками, на него ссылаются
// сохранения и команды событий. Внутренний идентификатор EnTT для этого не годится.
struct StableId {
    std::uint32_t value = 0;
};
RCCFRG_REFLECT(StableId, RCCFRG_FIELD(value))

// Клетка на карте и направление взгляда.
struct GridPosition {
    int x = 0;
    int y = 0;
    data::Direction direction = data::Direction::Down;
};
RCCFRG_REFLECT(GridPosition, RCCFRG_FIELD(x), RCCFRG_FIELD(y), RCCFRG_FIELD(direction))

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
RCCFRG_REFLECT(Motion, RCCFRG_FIELD(x, core::step(0.01)), RCCFRG_FIELD(y, core::step(0.01)),
               RCCFRG_FIELD(previousX, core::step(0.01)), RCCFRG_FIELD(previousY, core::step(0.01)))

// Описания компонентов — в реестр (core::types()) при запуске.
void registerTypes();

// Компонент сущности для инспектора (панель отладки F3): описание и объект.
struct ComponentView {
    const core::TypeInfo* type = nullptr;
    const void* object = nullptr;
};

// Описанные компоненты сущности по порядку: StableId, GridPosition, Motion (каких нет — пропускаются).
[[nodiscard]] std::vector<ComponentView> inspectEntity(const World& world, Entity entity);
// Сущность на клетке (x, y) с GridPosition, кроме except (герой); нет — kNoEntity. Панель отладки: кто перед героем.
[[nodiscard]] Entity entityAt(const World& world, int x, int y, Entity except = kNoEntity);
// Строкой: "GridPosition: x 3 y 4 direction left".
[[nodiscard]] std::string describeComponent(const ComponentView& view);

} // namespace rccfrg::scene
