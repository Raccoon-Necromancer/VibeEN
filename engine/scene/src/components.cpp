#include <rccfrg/scene/components.hpp>

namespace rccfrg::scene {

void registerTypes() {
    core::types().add<StableId>();
    core::types().add<GridPosition>();
    core::types().add<Motion>();
}

std::vector<ComponentView> inspectEntity(const World& world, Entity entity) {
    std::vector<ComponentView> views;
    if (!world.valid(entity)) {
        return views;
    }
    const auto add = [&]<class C>(const C* component) {
        if (component != nullptr) {
            views.push_back({&core::typeInfo<C>(), component});
        }
    };
    add(world.try_get<StableId>(entity));
    add(world.try_get<GridPosition>(entity));
    add(world.try_get<Motion>(entity));
    return views;
}

Entity entityAt(const World& world, int x, int y, Entity except) {
    for (const auto [entity, grid] : world.view<const GridPosition>().each()) {
        if (entity != except && grid.x == x && grid.y == y) {
            return entity;
        }
    }
    return kNoEntity;
}

std::string describeComponent(const ComponentView& view) {
    std::string text(view.type->name);
    text += ':';
    for (const core::FieldInfo& field : view.type->fields) {
        if (field.get == nullptr || field.attributes.hidden) {
            continue;
        }
        core::Value value = field.get(view.object);
        // Дробные — до шага поля (положение в пикселях — до сотых).
        if (const double* real = std::get_if<double>(&value); real != nullptr && field.attributes.step > 0.0) {
            value = std::round(*real / field.attributes.step) * field.attributes.step;
        }
        text += ' ';
        text += field.publicName();
        text += ' ';
        text += core::toText(value);
    }
    return text;
}

} // namespace rccfrg::scene
