#include <rccfrg/gameplay/map_world.hpp>

#include <algorithm>
#include <cmath>
#include <tuple>
#include <utility>

namespace rccfrg::gameplay {

bool operator<(const DrawKey& a, const DrawKey& b) noexcept {
    return std::tie(a.priority, a.groundY, a.stableId) < std::tie(b.priority, b.groundY, b.stableId);
}

MapWorld::MapWorld(data::MapDef map, const data::TilemapDatabase& tilemaps, data::MapTileTable::Scope scope)
    : m_map(std::move(map)), m_table(m_map, tilemaps, scope),
      m_collision(physics::PassabilityGrid::build(m_map, m_table)) {}

scene::Entity MapWorld::spawnCharacter(const CharacterSpawn& spawn) {
    const scene::Entity entity = m_registry.create();
    const auto tile = static_cast<float>(tileSize());
    const float x = static_cast<float>(spawn.x) * tile;
    const float y = static_cast<float>(spawn.y) * tile;

    m_registry.emplace<scene::StableId>(entity, spawn.stableId);
    m_registry.emplace<scene::GridPosition>(entity, spawn.x, spawn.y, spawn.direction);
    m_registry.emplace<scene::Motion>(entity, x, y, x, y);
    m_registry.emplace<StepMovement>(entity);

    physics::BodyDesc body;
    body.cell = {spawn.x, spawn.y};
    body.solid = spawn.priority == data::EventPriority::Same;
    body.through = spawn.through;
    m_registry.emplace<Body>(entity, m_collision.addBody(body), spawn.through);

    CharacterGraphic& graphic = m_registry.emplace<CharacterGraphic>(entity);
    graphic.sheet = spawn.sheet;
    graphic.priority = spawn.priority;
    if (spawn.sheet != nullptr) {
        graphic.clip.play(spawn.sheet->def.clip("idle"));
    }
    return entity;
}

void MapWorld::reconfigureCharacter(scene::Entity entity, const CharacterSheet* sheet, data::EventPriority priority,
                                    bool through, int tile) {
    if (!m_registry.valid(entity) || !m_registry.all_of<CharacterGraphic, Body, scene::GridPosition>(entity)) {
        return;
    }
    CharacterGraphic& graphic = m_registry.get<CharacterGraphic>(entity);
    if (graphic.sheet != sheet) {
        graphic.sheet = sheet;
        graphic.clip = {};
        if (sheet != nullptr) {
            graphic.clip.play(sheet->def.clip("idle"));
        }
    }
    graphic.tile = sheet == nullptr ? tile : -1;
    graphic.priority = priority;

    // Твёрдость тела задаётся при создании: тело пересоздаётся в той же клетке.
    Body& body = m_registry.get<Body>(entity);
    const auto& grid = m_registry.get<scene::GridPosition>(entity);
    physics::BodyDesc desc;
    desc.cell = {grid.x, grid.y};
    desc.solid = priority == data::EventPriority::Same;
    desc.through = through;
    if (body.id != physics::kNoBody) {
        m_collision.removeBody(body.id);
    }
    body.id = m_collision.addBody(desc);
    body.through = through;
}

void MapWorld::beginStep() {
    m_registry.view<scene::Motion>().each([](scene::Motion& motion) { motion.beginStep(); });
}

void MapWorld::advanceMovement() {
    m_registry.view<scene::Motion, StepMovement>().each([](scene::Motion& motion, StepMovement& step) {
        if (!step.moving) {
            return;
        }
        ++step.elapsed;
        if (step.elapsed >= step.length) {
            step.moving = false;
            motion.x = step.toX;
            motion.y = step.toY;
            return;
        }
        const float t = static_cast<float>(step.elapsed) / static_cast<float>(step.length);
        motion.x = step.fromX + (step.toX - step.fromX) * t;
        motion.y = step.fromY + (step.toY - step.fromY) * t;
    });
}

bool MapWorld::tryStep(scene::Entity entity, Direction direction, bool dash) {
    return tryStep(entity, direction, dash ? kDashStepTicks : kWalkStepTicks);
}

bool MapWorld::tryStep(scene::Entity entity, Direction direction, int stepTicks) {
    if (!m_registry.valid(entity) ||
        !m_registry.all_of<scene::GridPosition, scene::Motion, StepMovement, Body>(entity)) {
        return false;
    }
    auto& step = m_registry.get<StepMovement>(entity);
    if (step.moving) {
        return false;
    }
    auto& grid = m_registry.get<scene::GridPosition>(entity);
    grid.direction = direction;

    const physics::BodyId body = m_registry.get<Body>(entity).id;
    if (!m_collision.canMove(body, direction).ok) {
        return false;
    }
    const physics::Cell target = physics::neighbor({grid.x, grid.y}, direction);
    m_collision.moveBody(body, target); // клетка занята с начала шага
    grid.x = target.x;
    grid.y = target.y;

    const auto& motion = m_registry.get<scene::Motion>(entity);
    const auto tile = static_cast<float>(tileSize());
    step.moving = true;
    step.fromX = motion.x;
    step.fromY = motion.y;
    step.toX = static_cast<float>(target.x) * tile;
    step.toY = static_cast<float>(target.y) * tile;
    step.elapsed = 0;
    step.length = std::max(1, stepTicks);
    step.dash = step.length < kWalkStepTicks;
    return true;
}

bool MapWorld::tryStep(scene::Entity entity, const StepIntent& intent, bool dash) {
    if (intent.secondary && m_registry.valid(entity) && !isMoving(entity)) {
        if (const Body* body = m_registry.try_get<Body>(entity)) {
            if (!m_collision.canMove(body->id, intent.primary).ok &&
                m_collision.canMove(body->id, *intent.secondary).ok) {
                return tryStep(entity, *intent.secondary, dash);
            }
        }
    }
    return tryStep(entity, intent.primary, dash);
}

void MapWorld::updateAnimations() {
    ++m_time;
    m_registry.view<CharacterGraphic, StepMovement>().each([](CharacterGraphic& graphic, const StepMovement& step) {
        if (graphic.sheet == nullptr) {
            return;
        }
        const data::CharacterSheetDef& sheet = graphic.sheet->def;
        if (step.moving) {
            const data::ClipDef* walk = sheet.clip("walk");
            graphic.clip.play(walk != nullptr ? walk : sheet.clip("idle"));
            // Скорость анимации — по скорости шага: при беге ноги двигаются вдвое чаще.
            graphic.clip.advance(kWalkStepTicks * 100 / step.length);
        } else {
            graphic.clip.play(sheet.clip("idle"));
            graphic.clip.advance();
        }
    });
}

void MapWorld::teleport(scene::Entity entity, int x, int y, std::optional<Direction> direction) {
    if (!m_registry.valid(entity) ||
        !m_registry.all_of<scene::GridPosition, scene::Motion, StepMovement, Body>(entity)) {
        return;
    }
    auto& grid = m_registry.get<scene::GridPosition>(entity);
    grid.x = x;
    grid.y = y;
    if (direction) {
        grid.direction = *direction;
    }
    const auto tile = static_cast<float>(tileSize());
    auto& motion = m_registry.get<scene::Motion>(entity);
    motion.x = static_cast<float>(x) * tile;
    motion.y = static_cast<float>(y) * tile;
    motion.beginStep(); // без интерполяции от старого места
    m_registry.get<StepMovement>(entity).moving = false;
    m_collision.moveBody(m_registry.get<Body>(entity).id, {x, y});
}

void MapWorld::setThrough(scene::Entity entity, bool through) {
    if (Body* body = m_registry.try_get<Body>(entity)) {
        m_collision.setThrough(body->id, through);
        body->through = through;
    }
}

bool MapWorld::isThrough(scene::Entity entity) const {
    const Body* body = m_registry.try_get<Body>(entity);
    return body != nullptr && body->through;
}

physics::BodyId MapWorld::bodyOf(scene::Entity entity) const {
    const Body* body = m_registry.try_get<Body>(entity);
    return body == nullptr ? physics::kNoBody : body->id;
}

bool MapWorld::isMoving(scene::Entity entity) const {
    const auto* step = m_registry.try_get<StepMovement>(entity);
    return step != nullptr && step->moving;
}

core::FrameVector<scene::Entity> MapWorld::charactersInDrawOrder(double alpha, const render::RectF* area) const {
    // Списки — в кадровой арене (M12d): отрисовка карты каждый кадр без выделений памяти.
    core::FrameVector<std::pair<DrawKey, scene::Entity>> items(&core::frameArena());
    items.reserve(m_registry.view<CharacterGraphic>().size());
    const auto view = m_registry.view<scene::Motion, CharacterGraphic, scene::StableId>();
    const auto tile = static_cast<float>(tileSize());
    for (auto [entity, motion, graphic, id] : view.each()) {
        if (!graphic.visible()) {
            continue;
        }
        if (area != nullptr) {
            const float x = motion.interpolatedX(alpha);
            const float top = motion.interpolatedY(alpha);
            if (x + tile <= area->x || x >= area->x + area->width || top + tile <= area->y ||
                top >= area->y + area->height) {
                continue;
            }
        }
        const float y = motion.interpolatedY(alpha) + tile;
        items.push_back({DrawKey{graphic.priority, y, id.value}, entity});
    }
    std::sort(items.begin(), items.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    core::FrameVector<scene::Entity> result(&core::frameArena());
    result.reserve(items.size());
    for (const auto& item : items) {
        result.push_back(item.second);
    }
    return result;
}

std::optional<StepIntent> intentFromVector(float x, float y, Direction facing, float deadZone) noexcept {
    const float ax = std::abs(x);
    const float ay = std::abs(y);
    if (std::max(ax, ay) < deadZone) {
        return std::nullopt;
    }
    const Direction horizontal = x < 0.0f ? Direction::Left : Direction::Right;
    const Direction vertical = y < 0.0f ? Direction::Up : Direction::Down;
    // «Почти диагональ»: оси отличаются меньше чем на ~10°.
    const bool diagonal = std::min(ax, ay) > std::max(ax, ay) * 0.84f;
    if (diagonal) {
        return data::isHorizontal(facing) ? StepIntent{vertical, horizontal} : StepIntent{horizontal, vertical};
    }
    return StepIntent{ax > ay ? horizontal : vertical, std::nullopt};
}

} // namespace rccfrg::gameplay
