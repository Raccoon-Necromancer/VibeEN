#include <rccfrg/gameplay/map_world.hpp>

#include <algorithm>
#include <cmath>
#include <tuple>
#include <utility>

namespace rccfrg::gameplay {

float wrapShift(float position, float size) noexcept {
    if (position < 0.0f) {
        return size * std::ceil(-position / size);
    }
    if (position >= size) {
        return -size * std::floor(position / size);
    }
    return 0.0f;
}

bool operator<(const DrawKey& a, const DrawKey& b) noexcept {
    return std::tie(a.priority, a.groundY, a.stableId) < std::tie(b.priority, b.groundY, b.stableId);
}

MapWorld::MapWorld(data::MapDef map, const data::TilemapDatabase& tilemaps, data::MapTileTable::Scope scope)
    : m_map(std::move(map)), m_table(m_map, tilemaps, scope),
      m_collision(physics::PassabilityGrid::build(m_map, m_table)) {
    m_shadowtiles.build(m_map, m_table, static_cast<float>(tileSize()));
}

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
    // Зацикленная карта (M13c): шаг через край идёт за край, а в конце шага положение переводится на карту — вместе с
    // положением прошлого шага, чтобы интерполяция не «пролетала» карту обратно.
    const float loopWidth = m_map.loopsX() ? pixelWidth() : 0.0f;
    const float loopHeight = m_map.loopsY() ? pixelHeight() : 0.0f;
    m_registry.view<scene::Motion, StepMovement>().each(
        [loopWidth, loopHeight](scene::Motion& motion, StepMovement& step) {
            if (!step.moving) {
                return;
            }
            ++step.elapsed;
            if (step.elapsed >= step.length) {
                step.moving = false;
                motion.x = step.toX;
                motion.y = step.toY;
                const float shiftX = loopWidth > 0.0f ? wrapShift(motion.x, loopWidth) : 0.0f;
                const float shiftY = loopHeight > 0.0f ? wrapShift(motion.y, loopHeight) : 0.0f;
                motion.x += shiftX;
                motion.previousX += shiftX;
                motion.y += shiftY;
                motion.previousY += shiftY;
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
    // На зацикленной карте клетка за краем — с другой стороны карты, а шаг идёт за край (advanceMovement вернёт
    // положение на карту в конце шага).
    const physics::Cell target = m_collision.grid().next({grid.x, grid.y}, direction);
    m_collision.moveBody(body, target); // клетка занята с начала шага
    grid.x = target.x;
    grid.y = target.y;

    const auto& motion = m_registry.get<scene::Motion>(entity);
    const auto tile = static_cast<float>(tileSize());
    step.moving = true;
    step.fromX = motion.x;
    step.fromY = motion.y;
    step.toX = motion.x + static_cast<float>(data::directionDx(direction)) * tile;
    step.toY = motion.y + static_cast<float>(data::directionDy(direction)) * tile;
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
    m_footsteps.clear();
    m_registry.view<CharacterGraphic, StepMovement>().each(
        [this](scene::Entity entity, CharacterGraphic& graphic, const StepMovement& step) {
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
            if (const std::string* event = graphic.clip.event(); event != nullptr && *event == "footstep") {
                m_footsteps.push_back(entity);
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

core::FrameVector<MapWorld::CharacterDraw> MapWorld::charactersInDrawOrder(double alpha, const render::RectF* area,
                                                                           const render::WorldCopies& copies) const {
    // Списки — в кадровой арене (M12d): отрисовка карты каждый кадр без выделений памяти.
    struct Item {
        DrawKey key;
        CharacterDraw draw;
    };
    core::FrameVector<Item> items(&core::frameArena());
    items.reserve(m_registry.view<CharacterGraphic>().size() * static_cast<std::size_t>(copies.count()));
    // Части тенетайлов (доработка M13d): в каждой копии — те, что задевают область (без области — все).
    if (!m_shadowtiles.empty()) {
        for (int copyY = copies.firstY; copyY <= copies.lastY; ++copyY) {
            for (int copyX = copies.firstX; copyX <= copies.lastX; ++copyX) {
                const float offsetX = static_cast<float>(copyX) * pixelWidth();
                const float offsetY = static_cast<float>(copyY) * pixelHeight();
                const render::RectF local =
                    area != nullptr ? render::RectF{area->x - offsetX, area->y - offsetY, area->width, area->height}
                                    : render::RectF{0.0f, 0.0f, pixelWidth(), pixelHeight()};
                m_shadowtiles.forEachIn(local, [&](std::size_t index) {
                    const ShadowtilePiece& piece = m_shadowtiles[index];
                    items.push_back({DrawKey{data::EventPriority::Same, piece.footY + offsetY, 0},
                                     {scene::kNoEntity, offsetX, offsetY, static_cast<int>(index)}});
                });
            }
        }
    }
    const auto view = m_registry.view<scene::Motion, CharacterGraphic, scene::StableId>();
    const auto tile = static_cast<float>(tileSize());
    const float width = pixelWidth();
    const float height = pixelHeight();
    for (auto [entity, motion, graphic, id] : view.each()) {
        if (!graphic.visible()) {
            continue;
        }
        const float x = motion.interpolatedX(alpha);
        const float top = motion.interpolatedY(alpha);
        for (int copyY = copies.firstY; copyY <= copies.lastY; ++copyY) {
            for (int copyX = copies.firstX; copyX <= copies.lastX; ++copyX) {
                const float offsetX = static_cast<float>(copyX) * width;
                const float offsetY = static_cast<float>(copyY) * height;
                if (area != nullptr && (x + offsetX + tile <= area->x || x + offsetX >= area->x + area->width ||
                                        top + offsetY + tile <= area->y || top + offsetY >= area->y + area->height)) {
                    continue;
                }
                items.push_back(
                    {DrawKey{graphic.priority, top + offsetY + tile, id.value}, {entity, offsetX, offsetY}});
            }
        }
    }
    // Копии одного персонажа в одном ряду копий — с одинаковым ключом: между ними — слева направо (std::stable_sort
    // выделял бы память под буфер). При равной линии ног часть тенетайла — раньше персонажа: герой рядом с камнем
    // рисуется поверх него.
    std::sort(items.begin(), items.end(), [](const Item& a, const Item& b) {
        if (a.key < b.key) {
            return true;
        }
        if (b.key < a.key) {
            return false;
        }
        if ((a.draw.piece >= 0) != (b.draw.piece >= 0)) {
            return a.draw.piece >= 0;
        }
        return a.draw.offsetX < b.draw.offsetX || (a.draw.offsetX == b.draw.offsetX && a.draw.piece < b.draw.piece);
    });
    core::FrameVector<CharacterDraw> result(&core::frameArena());
    result.reserve(items.size());
    for (const Item& item : items) {
        result.push_back(item.draw);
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
