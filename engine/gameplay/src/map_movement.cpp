// Движение на карте: маршруты, самостоятельное движение жителей, управление героем
// (клавиши, геймпад, путь по тапу).

#include <rccfrg/gameplay/map_scene.hpp>

#include <rccfrg/ai/pathfinding.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace rccfrg::gameplay {

namespace {

Direction directionBetween(physics::Cell from, physics::Cell to, Direction fallback) {
    const int dx = to.x - from.x;
    const int dy = to.y - from.y;
    if (dx == 0 && dy == 0) {
        return fallback;
    }
    if (std::abs(dx) > std::abs(dy)) {
        return dx < 0 ? Direction::Left : Direction::Right;
    }
    return dy < 0 ? Direction::Up : Direction::Down;
}

} // namespace

Direction MapScene::directionToPlayer(scene::Entity entity, bool away) {
    const auto& registry = m_world->registry();
    const auto& self = registry.get<scene::GridPosition>(entity);
    const auto& hero = registry.get<scene::GridPosition>(m_player);
    const Direction toward = directionBetween({self.x, self.y}, {hero.x, hero.y}, self.direction);
    return away ? data::opposite(toward) : toward;
}

Direction MapScene::resolveDirection(scene::Entity entity, data::RouteDirection direction) {
    switch (direction) {
    case data::RouteDirection::Down:
        return Direction::Down;
    case data::RouteDirection::Left:
        return Direction::Left;
    case data::RouteDirection::Right:
        return Direction::Right;
    case data::RouteDirection::Up:
        return Direction::Up;
    case data::RouteDirection::Forward:
        return m_world->registry().get<scene::GridPosition>(entity).direction;
    case data::RouteDirection::Random:
        return static_cast<Direction>(m_random() % 4u);
    case data::RouteDirection::TowardPlayer:
        return directionToPlayer(entity, false);
    case data::RouteDirection::AwayFromPlayer:
        return directionToPlayer(entity, true);
    }
    return Direction::Down;
}

bool MapScene::stepCharacter(scene::Entity entity, Direction direction, int stepTicks) {
    const physics::BodyId body = m_world->bodyOf(entity);
    const physics::MoveCheck check = m_world->collision().canMove(body, direction);
    if (m_world->tryStep(entity, direction, stepTicks)) {
        return true;
    }
    // Житель шагнул в героя: триггер event-touch.
    if (entity != m_player && check.reason == physics::BlockReason::Body &&
        check.blocker == m_world->bodyOf(m_player) && !m_interpreter.running()) {
        for (std::size_t i = 0; i < m_events.size(); ++i) {
            const data::EventPage* page = activePageOf(i);
            if (m_events[i].entity == entity && page != nullptr && page->trigger == data::EventTrigger::EventTouch) {
                startEvent(i, false);
                break;
            }
        }
    }
    return false;
}

bool MapScene::runRoute(scene::Entity entity, RouteRunner& runner) {
    if (runner.wait > 0) {
        --runner.wait;
        return false;
    }
    const std::vector<data::RouteStep>& steps = runner.route.steps;
    // Повороты, скорость и «сквозь» выполняются сразу, шаг и ожидание заканчивают ход.
    for (std::size_t guard = 0; guard <= steps.size(); ++guard) {
        if (runner.index >= steps.size()) {
            if (!runner.route.repeat) {
                return true;
            }
            runner.index = 0;
        }
        const data::RouteStep& step = steps[runner.index];
        switch (step.kind) {
        case data::RouteStepKind::Move:
            if (stepCharacter(entity, resolveDirection(entity, step.direction), runner.stepTicks) ||
                runner.route.skip) {
                ++runner.index;
            }
            return false;
        case data::RouteStepKind::Wait:
            ++runner.index;
            runner.wait = step.value - 1;
            return false;
        case data::RouteStepKind::Turn:
            m_world->registry().get<scene::GridPosition>(entity).direction = resolveDirection(entity, step.direction);
            break;
        case data::RouteStepKind::Speed:
            runner.stepTicks = data::stepTicksForSpeed(step.value);
            break;
        case data::RouteStepKind::Through:
            m_world->setThrough(entity, step.value != 0);
            // Чей шаг: «сквозь» маршрута страницы после загрузки — только с тем же маршрутом, из команды — остаётся.
            for (EventSlot& slot : m_events) {
                if (slot.entity == entity) {
                    slot.pageRouteThrough = !runner.forced;
                }
            }
            break;
        }
        ++runner.index;
    }
    return false;
}

void MapScene::restorePageState(std::size_t index, const SavedEvent& saved) {
    EventSlot& slot = m_events[index];
    const data::EventPage* page = activePageOf(index);
    if (page == nullptr) {
        return;
    }
    // «Сквозь» из маршрута команды держится до смены страницы — после загрузки тоже, если номер страницы тот же.
    if (saved.through && saved.page == slot.page) {
        m_world->setThrough(slot.entity, *saved.through);
    }
    // Состояние маршрута — только маршруту с тем же отпечатком, какой бы ни был номер страницы: проект могли изменить
    // после сохранения, вставить или удалить страницу перед ней. Другой или изменённый маршрут идёт с первого шага, как
    // и без отпечатка в снимке (версии 1 и 2, ранний снимок версии 3).
    if (page->movement.type != data::MovementType::Route || !saved.routeHash ||
        *saved.routeHash != routeFingerprint(page->movement.route)) {
        return;
    }
    // «Сквозь» из шага "through" этого маршрута — и у пройденного маршрута: держится до смены страницы.
    if (saved.routeThrough) {
        m_world->setThrough(slot.entity, *saved.routeThrough);
        slot.pageRouteThrough = true;
    }
    // Маршрут тот же, что при сохранении; проверки ниже — от испорченного или собранного вручную файла.
    const data::MoveRoute& route = page->movement.route;
    const std::size_t size = route.steps.size();
    // Шаг за концом маршрута — маршрут пройден (без повтора) или идёт сначала (с повтором).
    std::size_t step = static_cast<std::size_t>(std::max(saved.routeStep, 0));
    const bool done = !route.repeat && (saved.routeDone || step >= size);
    if (done) {
        slot.pageRouteDone = true;
        return;
    }
    if (step >= size) {
        step = 0;
    }
    RouteRunner runner;
    runner.route = route;
    runner.index = step;
    // Скорость из шага "speed" — из снимка: шаг мог быть и в прошлом круге маршрута с повтором. Только скорость одного
    // из шагов "speed" маршрута, иначе — скорость страницы.
    runner.stepTicks = slot.stepTicks;
    if (saved.routeStepTicks &&
        std::any_of(route.steps.begin(), route.steps.end(), [&saved](const data::RouteStep& candidate) {
            return candidate.kind == data::RouteStepKind::Speed &&
                   data::stepTicksForSpeed(candidate.value) == *saved.routeStepTicks;
        })) {
        runner.stepTicks = *saved.routeStepTicks;
    }
    // Остаток ожидания: шаг перед сохранённым — "wait" (runRoute переходит за него сразу, а кадры ждёт потом). Не
    // дольше самого ожидания; перед шагом не ожидание — остатка нет.
    if (saved.routeWait > 0) {
        const data::RouteStep& before = route.steps[(step > 0 ? step : size) - 1];
        if (before.kind == data::RouteStepKind::Wait) {
            runner.wait = std::min(saved.routeWait, before.value - 1);
        }
    }
    slot.route = std::move(runner);
}

void MapScene::selfMove(std::size_t index) {
    EventSlot& slot = m_events[index];
    const data::EventPage* page = activePageOf(index);
    if (page == nullptr || page->movement.type == data::MovementType::Fixed) {
        return;
    }
    if (slot.idle > 0) {
        --slot.idle;
        return;
    }
    slot.idle = data::idleTicksForFrequency(page->movement.frequency);
    switch (page->movement.type) {
    case data::MovementType::Random:
        (void)stepCharacter(slot.entity, static_cast<Direction>(m_random() % 4u), slot.stepTicks);
        break;
    case data::MovementType::TowardPlayer:
    case data::MovementType::AwayFromPlayer: {
        const bool away = page->movement.type == data::MovementType::AwayFromPlayer;
        const Direction primary = directionToPlayer(slot.entity, away);
        if (stepCharacter(slot.entity, primary, slot.stepTicks)) {
            break;
        }
        // Мешают по главной оси — попробовать по второй.
        const auto& self = m_world->registry().get<scene::GridPosition>(slot.entity);
        const auto& hero = m_world->registry().get<scene::GridPosition>(m_player);
        const int along = data::isHorizontal(primary) ? hero.y - self.y : hero.x - self.x;
        if (along != 0) {
            Direction secondary = data::isHorizontal(primary) ? (along < 0 ? Direction::Up : Direction::Down)
                                                              : (along < 0 ? Direction::Left : Direction::Right);
            if (away) {
                secondary = data::opposite(secondary);
            }
            (void)stepCharacter(slot.entity, secondary, slot.stepTicks);
            m_world->registry().get<scene::GridPosition>(slot.entity).direction = secondary;
        }
        break;
    }
    case data::MovementType::Fixed:
    case data::MovementType::Route:
        break;
    }
}

void MapScene::updateMovement(bool eventBusy) {
    if (m_playerRoute && !m_world->isMoving(m_player) && runRoute(m_player, *m_playerRoute)) {
        m_playerRoute.reset();
    }
    for (std::size_t i = 0; i < m_events.size(); ++i) {
        EventSlot& slot = m_events[i];
        const data::EventPage* page = activePageOf(i);
        if (page == nullptr) {
            continue;
        }
        if (!slot.route && !slot.pageRouteDone && page->movement.type == data::MovementType::Route) {
            RouteRunner runner;
            runner.route = page->movement.route;
            runner.stepTicks = slot.stepTicks;
            slot.route = std::move(runner);
        }
        if (m_world->isMoving(slot.entity)) {
            continue;
        }
        // Своё движение жителя стоит, пока идёт событие или с ним разговаривают;
        // маршрут из команды выполняется всегда.
        const bool paused = eventBusy || slot.prelockDirection.has_value();
        if (slot.route) {
            if (slot.route->forced || !paused) {
                if (runRoute(slot.entity, *slot.route)) {
                    if (slot.route->forced) {
                        // Маршрут из команды кончился: прерванный им маршрут страницы идёт дальше с того же
                        // шага (если он был на последнем — на следующем кадре закончится), пройденный остаётся
                        // пройденным.
                        slot.route = std::move(slot.suspendedRoute);
                        slot.suspendedRoute.reset();
                    } else {
                        // "repeat": false — маршрут страницы пройден один раз; заново его начинает только смена
                        // страницы (applyPage).
                        slot.pageRouteDone = true;
                        slot.route.reset();
                    }
                }
            }
            continue;
        }
        if (!paused) {
            selfMove(i);
        }
    }
}

// ---------------------------------------------------------------------------------------------
// Герой

std::optional<StepIntent> MapScene::keyboardIntent() const {
    const Direction facing = m_world->registry().get<scene::GridPosition>(m_player).direction;
    const input::Vec2 move = m_context.input.moveVector();
    return intentFromVector(move.x, move.y, facing);
}

bool MapScene::screenToWorld(float pixelX, float pixelY, float& worldX, float& worldY) const {
    if (!m_haveView || m_lastViewport.isEmpty()) {
        return false;
    }
    const render::PixelRect& out = m_lastViewport.output;
    const auto scale = static_cast<float>(m_lastViewport.scale);
    worldX = m_lastCamera.x + (pixelX - static_cast<float>(out.x)) / scale;
    worldY = m_lastCamera.y + (pixelY - static_cast<float>(out.y)) / scale;
    return true;
}

void MapScene::controlPlayer(bool finishedStep, bool inputBlocked) {
    const input::Input& input = m_context.input;
    if (inputBlocked) {
        m_pointerBlocked = m_pointerBlocked || input.pointer().pressed;
        m_walk.reset();
    } else if (m_pointerBlocked && !input.pointer().pressed) {
        m_pointerBlocked = false;
    }
    const auto& grid = m_world->registry().get<scene::GridPosition>(m_player);
    const physics::Cell here{grid.x, grid.y};

    // Наступил на событие «ниже» или «выше персонажей» с триггером «касание». Это не ввод: срабатывает и
    // при открытом сообщении параллельного события (как в RPG Maker) — иначе дверь, на которую герой
    // пришёл, пока висела подсказка, не срабатывала, пока он не сойдёт с неё и не вернётся.
    if (finishedStep) {
        if (const auto index = findEvent(here, false, {data::EventTrigger::Touch, data::EventTrigger::EventTouch})) {
            startEvent(*index, false);
            return;
        }
    }
    if (inputBlocked || m_world->isMoving(m_player)) {
        return;
    }

    if (input.isTriggered(input::Action::Ok)) {
        // Сначала тот, кто стоит перед героем, затем событие под ногами. Перед героем срабатывает и
        // «касание» (как в RPG Maker): на телефоне упереться в событие без стрелок нельзя.
        const physics::Cell front = physics::neighbor(here, grid.direction);
        if (const auto index = findEvent(
                front, true, {data::EventTrigger::Action, data::EventTrigger::Touch, data::EventTrigger::EventTouch})) {
            startEvent(*index, facesHero(*index));
            return;
        }
        if (const auto index = findEvent(here, false, {data::EventTrigger::Action})) {
            startEvent(*index, false);
            return;
        }
    }

    if (const std::optional<StepIntent> intent = keyboardIntent()) {
        m_walk.reset(); // клавиши и стик отменяют путь по тапу
        if (!m_world->tryStep(m_player, *intent, input.isPressed(input::Action::Dash) != m_context.alwaysDash)) {
            // Упёрся в жителя с триггером «касание».
            const auto& turned = m_world->registry().get<scene::GridPosition>(m_player);
            if (const auto index = findEvent(physics::neighbor(here, turned.direction), true,
                                             {data::EventTrigger::Touch, data::EventTrigger::EventTouch})) {
                startEvent(*index, false);
            }
        }
        return;
    }

    handlePointer();
    followWalkTarget();
}

bool MapScene::facesHero(std::size_t index) const {
    // К герою поворачивается тот, с кем говорят («действие»); событие с «касанием» — как при упоре.
    const data::EventPage* page = activePageOf(index);
    return page != nullptr && page->trigger == data::EventTrigger::Action;
}

void MapScene::planWalk(WalkTarget& target) {
    const auto& grid = m_world->registry().get<scene::GridPosition>(m_player);
    ai::PathOptions options;
    options.stopNextToGoal = target.talkTo.has_value();
    const ai::Path path =
        ai::findPath(m_world->collision(), m_world->bodyOf(m_player), {grid.x, grid.y}, target.cell, options);
    target.steps.assign(path.steps.begin(), path.steps.end());
    if (target.talkTo && !path.reachesGoal) {
        target.talkTo.reset(); // до жителя не добраться — просто подойти поближе
    }
}

void MapScene::handlePointer() {
    const input::PointerState& pointer = m_context.input.pointer();
    float worldX = 0.0f;
    float worldY = 0.0f;
    if (!pointer.pressed || m_pointerBlocked || !screenToWorld(pointer.x, pointer.y, worldX, worldY)) {
        return;
    }
    const auto tile = static_cast<float>(m_world->tileSize());
    const physics::Cell cell{static_cast<int>(std::floor(worldX / tile)), static_cast<int>(std::floor(worldY / tile))};
    if (!m_world->map().contains(cell.x, cell.y)) {
        return;
    }
    // Палец ведут по экрану — цель меняется вместе с клеткой под ним.
    if (!pointer.triggered && m_walk && m_walk->cell == cell) {
        return;
    }
    WalkTarget target;
    target.cell = cell;
    // Тап по жителю с «действием» или по событию с «касанием» (враг на карте) — подойти и запустить.
    target.talkTo =
        findEvent(cell, true, {data::EventTrigger::Action, data::EventTrigger::Touch, data::EventTrigger::EventTouch});
    planWalk(target);
    m_walk = std::move(target);
}

void MapScene::followWalkTarget() {
    if (!m_walk) {
        return;
    }
    const auto& grid = m_world->registry().get<scene::GridPosition>(m_player);
    const physics::Cell here{grid.x, grid.y};
    if (m_walk->steps.empty()) {
        if (m_walk->talkTo) {
            const std::size_t index = *m_walk->talkTo;
            const auto& npc = m_world->registry().get<scene::GridPosition>(m_events[index].entity);
            const physics::Cell npcCell{npc.x, npc.y};
            if (std::abs(npcCell.x - here.x) + std::abs(npcCell.y - here.y) == 1) {
                // Пришли к жителю: повернуться к нему и заговорить.
                m_world->registry().get<scene::GridPosition>(m_player).direction =
                    directionBetween(here, npcCell, grid.direction);
                m_pointerBlocked = m_context.input.pointer().pressed;
                const std::size_t talk = index;
                m_walk.reset();
                startEvent(talk, facesHero(talk));
                return;
            }
            if (!m_walk->replanned) {
                // Житель отошёл — пойти за ним ещё раз.
                m_walk->replanned = true;
                m_walk->cell = npcCell;
                planWalk(*m_walk);
                return;
            }
        }
        m_walk.reset();
        return;
    }
    const Direction direction = m_walk->steps.front();
    if (m_world->tryStep(m_player, direction, m_context.input.isPressed(input::Action::Dash) != m_context.alwaysDash)) {
        m_walk->steps.pop_front();
        return;
    }
    // Путь перегородили: упёрлись в жителя с «касанием» или ищем путь заново (один раз).
    if (const auto index = findEvent(physics::neighbor(here, direction), true,
                                     {data::EventTrigger::Touch, data::EventTrigger::EventTouch})) {
        m_walk.reset();
        startEvent(*index, false);
        return;
    }
    if (m_walk->replanned) {
        m_walk.reset();
        return;
    }
    m_walk->replanned = true;
    planWalk(*m_walk);
}

} // namespace rccfrg::gameplay
