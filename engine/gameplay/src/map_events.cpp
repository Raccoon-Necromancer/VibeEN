// События карты: страницы, триггеры, параллельные и общие события, перенос, звук.

#include <rccfrg/gameplay/map_scene.hpp>
#include <rccfrg/gameplay/party.hpp>

#include <rccfrg/audio/audio.hpp>
#include <rccfrg/core/log.hpp>
#include <rccfrg/gameplay/events.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace rccfrg::gameplay {

const data::EventPage* MapScene::activePageOf(std::size_t index) const {
    const int page = m_events[index].page;
    return page < 0 ? nullptr : &m_world->map().events[index].pages[static_cast<std::size_t>(page)];
}

std::optional<std::size_t> MapScene::eventIndex(int eventId) const {
    const auto& events = m_world->map().events;
    for (std::size_t i = 0; i < events.size(); ++i) {
        if (events[i].id == eventId) {
            return i;
        }
    }
    return std::nullopt;
}

scene::Entity MapScene::eventEntity(int eventId) const noexcept {
    const auto index = eventIndex(eventId);
    return index ? m_events[*index].entity : scene::kNoEntity;
}

int MapScene::eventPage(int eventId) const noexcept {
    const auto index = eventIndex(eventId);
    return index ? m_events[*index].page : -1;
}

std::optional<std::size_t> MapScene::findEvent(physics::Cell cell, bool same,
                                               std::initializer_list<data::EventTrigger> triggers) const {
    for (std::size_t i = 0; i < m_events.size(); ++i) {
        const data::EventPage* page = activePageOf(i);
        if (page == nullptr || (page->priority == data::EventPriority::Same) != same) {
            continue;
        }
        if (std::find(triggers.begin(), triggers.end(), page->trigger) == triggers.end()) {
            continue;
        }
        const auto& grid = m_world->registry().get<scene::GridPosition>(m_events[i].entity);
        if (grid.x == cell.x && grid.y == cell.y) {
            return i;
        }
    }
    return std::nullopt;
}

void MapScene::startEvent(std::size_t index, bool faceHero) {
    const data::EventPage* page = activePageOf(index);
    if (page == nullptr || page->commands.empty() || m_interpreter.running()) {
        return;
    }
    EventSlot& slot = m_events[index];
    if (faceHero && !page->directionFix) {
        // Житель поворачивается к герою, после разговора — обратно.
        auto& grid = m_world->registry().get<scene::GridPosition>(slot.entity);
        slot.prelockDirection = grid.direction;
        grid.direction = directionToPlayer(slot.entity, false);
    }
    const data::MapEventDef& event = m_world->map().events[index];
    m_interpreter.start(page->commands, m_world->map().id, event.id);
    m_interpreter.setProfileSource(
        {core::ProfileSource::Kind::MapEvent, m_world->map().id, event.id, slot.page, {}, {}});
    m_runningEvent = index;
}

void MapScene::finishEvent() {
    if (!m_runningEvent) {
        return;
    }
    EventSlot& slot = m_events[*m_runningEvent];
    if (slot.prelockDirection) {
        m_world->registry().get<scene::GridPosition>(slot.entity).direction = *slot.prelockDirection;
        slot.prelockDirection.reset();
    }
    m_runningEvent.reset();
}

void MapScene::startAutorun() {
    // Событие карты с автозапуском повторяется, пока его страница активна (как в RPG Maker).
    for (std::size_t i = 0; i < m_events.size(); ++i) {
        const data::EventPage* page = activePageOf(i);
        if (page != nullptr && page->trigger == data::EventTrigger::Autorun && !page->commands.empty()) {
            startEvent(i, false);
            return;
        }
    }
    for (const auto& [id, common] : m_context.game.commonEvents) {
        if (common.trigger == data::CommonTrigger::Autorun && m_context.state.switchValue(common.switchId) &&
            !common.commands.empty()) {
            m_interpreter.start(common.commands, m_world->map().id, 0);
            m_interpreter.setProfileSource({core::ProfileSource::Kind::CommonEvent, {}, id, -1, {}, {}});
            return;
        }
    }
}

void MapScene::updateParallel() {
    const data::MapDef& map = m_world->map();
    for (std::size_t i = 0; i < m_events.size(); ++i) {
        EventSlot& slot = m_events[i];
        if (!slot.parallel) {
            continue;
        }
        if (!slot.parallel->running()) {
            slot.parallel->start(activePageOf(i)->commands, map.id, map.events[i].id);
            slot.parallel->setProfileSource(
                {core::ProfileSource::Kind::MapEvent, map.id, map.events[i].id, slot.page, {}, {}});
        }
        slot.parallel->update();
    }
    for (CommonRunner& runner : m_commonParallel) {
        if (!m_context.state.switchValue(runner.def->switchId)) {
            runner.interpreter->stop();
            continue;
        }
        if (!runner.interpreter->running() && !runner.def->commands.empty()) {
            runner.interpreter->start(runner.def->commands, map.id, 0);
            runner.interpreter->setProfileSource(
                {core::ProfileSource::Kind::CommonEvent, {}, runner.def->id, -1, {}, {}});
        }
        runner.interpreter->update();
    }
}

void MapScene::refreshPages(bool force) {
    if (!force && m_context.state.revision() == m_seenRevision) {
        return;
    }
    m_seenRevision = m_context.state.revision();
    const data::MapDef& map = m_world->map();
    for (std::size_t i = 0; i < m_events.size(); ++i) {
        const int page = activePage(map.events[i], m_context.state, map.id);
        if (force || page != m_events[i].page) {
            applyPage(i, page);
        }
    }
}

void MapScene::applyPage(std::size_t index, int page) {
    EventSlot& slot = m_events[index];
    const data::EventPage* previous = activePageOf(index);
    slot.page = page;
    const data::EventPage* current = activePageOf(index);

    // Параллельная страница идёт своим интерпретатором; со сменой страницы он останавливается.
    slot.parallel.reset();
    slot.pageRouteDone = false;
    slot.pageRouteThrough = false;
    slot.suspendedRoute.reset();
    if (slot.route && !slot.route->forced) {
        slot.route.reset();
    }
    // Постоянный эффект частиц страницы (M13a): сменился — прежний гаснет (живые частицы долетают), новый начинается.
    const int particlesEffect = current != nullptr ? current->particles : 0;
    if (m_particles && (particlesEffect != slot.particlesEffect || !m_particles->active(slot.particles))) {
        m_particles->stop(slot.particles);
        slot.particles = {};
        slot.particlesEffect = particlesEffect;
        if (particlesEffect != 0) {
            const auto& motion = m_world->registry().get<scene::Motion>(slot.entity);
            const float half = static_cast<float>(m_world->tileSize()) / 2.0f;
            slot.particles = startParticles(particlesEffect, motion.x + half, motion.y + half);
        }
    }
    m_litEventsDirty = true; // свет страницы (M13d)
    if (current == nullptr) {
        // Ни одна страница не подходит: события на карте как будто нет.
        m_world->reconfigureCharacter(slot.entity, nullptr, data::EventPriority::Below, true);
        refreshMaterial(index);
        return;
    }
    if (current->trigger == data::EventTrigger::Parallel && !current->commands.empty()) {
        slot.parallel = std::make_unique<EventInterpreter>(m_context.state, m_messages, static_cast<EventHost*>(this),
                                                           &m_context.game.database, &m_context.game.project.features);
    }
    slot.stepTicks = data::stepTicksForSpeed(current->movement.speed);
    slot.idle = data::idleTicksForFrequency(current->movement.frequency);

    const CharacterSheet* sheet = nullptr;
    if (!current->graphic.sheet.empty()) {
        const auto found = m_sheets.find(current->graphic.sheet);
        sheet = found == m_sheets.end() ? nullptr : found->second.get();
    }
    m_world->reconfigureCharacter(slot.entity, sheet, current->priority, current->through,
                                  m_world->tileTable().eventTile(current->graphic.tile));
    m_world->registry().get<CharacterGraphic>(slot.entity).shadow = current->castsShadow();
    refreshMaterial(index); // материал страницы (M13e), если плагин не задал свой
    // Направление меняется, только если у новой страницы оно другое: житель, у которого
    // посреди разговора сменилась страница, продолжает смотреть на героя.
    if (previous == nullptr || previous->graphic.direction != current->graphic.direction) {
        m_world->registry().get<scene::GridPosition>(slot.entity).direction = current->graphic.direction;
        slot.prelockDirection.reset();
    }
}

void MapScene::performTransfer() {
    const data::TransferCommand command = *m_pendingTransfer;
    m_pendingTransfer.reset();
    m_playerRoute.reset();
    const Direction facing =
        command.direction.value_or(m_world->registry().get<scene::GridPosition>(m_player).direction);

    if (command.map == m_world->map().id) {
        // Та же карта: герой просто оказывается в новой клетке.
        if (!m_world->map().contains(command.x, command.y)) {
            RCCFRG_LOG_ERROR("event", "Перенос: клетка (%d, %d) за пределами карты \"%s\"", command.x, command.y,
                             command.map.c_str());
            return;
        }
        m_world->teleport(m_player, command.x, command.y, facing);
        jumpCamera();
        return;
    }

    Start start{command.map, command.x, command.y, facing};
    start.autosave = true;
    RCCFRG_LOG_INFO("event", "Перенос: \"%s\" → \"%s\" (%d, %d)", m_world->map().id.c_str(), command.map.c_str(),
                    command.x, command.y);
    core::events().publish(MapLeft{m_world->map().id, command.map});
    // Новая карта готовится в фоне, пока экран гаснет (шаг M12b); эта карта стоит до замены. Не вышло — экран
    // проявляется на этой карте, событие идёт дальше.
    m_transferring = true;
    // Растворение выключено (M14b) — переход затемнением.
    const bool dissolve = command.transition == data::Transition::Dissolve && m_context.game.project.features.dissolve;
    const scene::Transition transition = dissolve                                       ? scene::Transition::Dissolve
                                         : command.transition == data::Transition::None ? scene::Transition::None
                                                                                        : scene::Transition::Fade;
    scenes().goTo(load(m_context, start), transition, [this, map = command.map](const std::string& error) {
        RCCFRG_LOG_ERROR("event", "Перенос на карту \"%s\" не удался: %s", map.c_str(), error.c_str());
        m_transferring = false;
    });
}

// ---------------------------------------------------------------------------------------------
// EventHost

void MapScene::transfer(const data::TransferCommand& command) {
    if (!m_pendingTransfer && !m_transferring) {
        m_pendingTransfer = command;
    }
}

bool MapScene::screenCommand(const data::EventCommand& command) {
    ScreenEffects& screen = m_context.screen;
    if (const auto* tone = std::get_if<data::ScreenToneCommand>(&command.body)) {
        screen.setTone({static_cast<float>(tone->red), static_cast<float>(tone->green), static_cast<float>(tone->blue),
                        static_cast<float>(tone->gray)},
                       tone->frames);
    } else if (const auto* flash = std::get_if<data::ScreenFlashCommand>(&command.body)) {
        screen.flash({static_cast<float>(flash->red) / 255.0f, static_cast<float>(flash->green) / 255.0f,
                      static_cast<float>(flash->blue) / 255.0f, static_cast<float>(flash->strength) / 255.0f},
                     flash->frames);
    } else if (const auto* effect = std::get_if<data::ScreenEffectCommand>(&command.body)) {
        screen.setEffect(effect->effect, static_cast<float>(effect->strength), effect->frames);
    } else if (const auto* weather = std::get_if<data::WeatherCommand>(&command.body)) {
        changeWeather(weather->weather, weather->frames);
    } else if (const auto* filter = std::get_if<data::ScreenFilterCommand>(&command.body)) {
        // Фильтр плагина (M13e): шейдера нет — команда пропущена (в логе), "wait" не ждёт.
        return m_context.shaders != nullptr && m_context.shaders->command(*filter);
    }
    return true;
}

void MapScene::changeWeather(const data::WeatherSetting& setting, int frames) {
    if (!m_context.game.project.features.weather) {
        return; // погода выключена (M14b): команду пропускает интерпретатор, функции плагинов — таблица API
    }
    Weather& weather = m_context.weather;
    const data::WeatherSetting before = weather.current();
    if (setting.kind == data::WeatherKind::Storm && before.kind != data::WeatherKind::Storm) {
        weather.setSeed(weatherSeed(m_context.state.playFrames()));
    }
    weather.set(setting, frames);
    const data::WeatherSetting& now = weather.current();
    if (now != before) {
        core::events().publish(WeatherChanged{now.kind, now.power, now.effect, std::max(0, frames)});
    }
}

bool MapScene::pluginCommand(const data::EventCommand& command) {
    if (const auto* sound = std::get_if<data::PlaySoundCommand>(&command.body)) {
        playSound(*sound, 0); // audio.playSoundAt (M15b): звук с позицией
        return true;
    }
    if (const auto* particles = std::get_if<data::ParticlesCommand>(&command.body)) {
        const int target = particles->target == data::kRouteThisEvent ? data::kRoutePlayer : particles->target;
        return playParticles(particles->effect, target, particles->x, particles->y, particles->mode);
    }
    if (std::holds_alternative<data::ScrollMapCommand>(command.body) ||
        std::holds_alternative<data::CameraCommand>(command.body) ||
        std::holds_alternative<data::CameraZoomCommand>(command.body) ||
        std::holds_alternative<data::ScreenShakeCommand>(command.body) ||
        std::holds_alternative<data::ParallaxCommand>(command.body)) {
        return cameraCommand(command, 0); // "this" у плагина — герой
    }
    return screenCommand(command);
}

void MapScene::applyMaterial(scene::Entity entity, const data::MaterialSetting* setting) {
    scene::World& registry = m_world->registry();
    std::optional<PluginShaders::MaterialRef> material;
    // Шейдеры плагинов выключены (M14b) — без материалов, молча: библиотека пуста.
    if (setting != nullptr && !setting->shader.empty() && m_context.shaders != nullptr &&
        data::featureEnabled(m_context.game.project.features, "pluginShaders")) {
        material = m_context.shaders->material(*setting);
    }
    if (material) {
        registry.emplace_or_replace<PluginShaders::MaterialRef>(entity, *material);
    } else {
        registry.remove<PluginShaders::MaterialRef>(entity);
    }
}

void MapScene::refreshMaterial(std::size_t index) {
    const EventSlot& slot = m_events[index];
    const data::EventPage* page = activePageOf(index);
    const data::MaterialSetting* setting = slot.commandMaterial                ? &*slot.commandMaterial
                                           : page != nullptr && page->material ? &*page->material
                                                                               : nullptr;
    const bool had = m_world->registry().all_of<PluginShaders::MaterialRef>(slot.entity);
    applyMaterial(slot.entity, setting);
    // Сценарии CI (M13e) проверяют по этим строкам, что материал у события есть и снимается со сменой страницы.
    const int id = m_world->map().events[index].id;
    if (m_world->registry().all_of<PluginShaders::MaterialRef>(slot.entity)) {
        if (!had) {
            RCCFRG_LOG_DEBUG("game", "Событие %d: материал «%s»", id, setting->shader.c_str());
        }
    } else if (had) {
        RCCFRG_LOG_DEBUG("game", "Событие %d: материал снят", id);
    }
}

bool MapScene::setMaterial(int target, const std::optional<data::MaterialSetting>& material) {
    if (target == data::kRoutePlayer || target == data::kRouteThisEvent) {
        m_context.heroMaterial = material;
        applyMaterial(m_player, material ? &*material : nullptr);
        return true;
    }
    const std::optional<std::size_t> index = eventIndex(target);
    if (!index) {
        return false;
    }
    m_events[*index].commandMaterial = material;
    refreshMaterial(*index);
    return true;
}

const data::LightSource* MapScene::eventLight(std::size_t index) const {
    const EventSlot& slot = m_events[index];
    if (slot.commandLight) {
        return &*slot.commandLight;
    }
    const data::EventPage* page = activePageOf(index);
    if (page == nullptr) {
        return nullptr;
    }
    if (page->light) {
        return &*page->light;
    }
    // Тайловая графика страницы со светом тайла (фонарь-событие).
    const auto& graphic = m_world->registry().get<CharacterGraphic>(slot.entity);
    if (graphic.sheet == nullptr && graphic.tile >= 0) {
        if (const data::TableTile* tile = m_world->tileTable().tile(graphic.tile);
            tile != nullptr && tile->props.light) {
            return &*tile->props.light;
        }
    }
    return nullptr;
}

bool MapScene::lightCommand(const data::LightCommand& command, int eventId) {
    std::optional<data::LightSource> light;
    if (command.on) {
        light = command.light;
    }
    // «Это событие» в общем событии (ID 0) — герой, как у частиц.
    const int target = command.target == data::kRouteThisEvent ? eventId : command.target;
    if (target == data::kRoutePlayer || target == data::kRouteThisEvent) {
        if (light) {
            RCCFRG_LOG_DEBUG("event", "Событие %d: свет героя — радиус %d, цвет %s", eventId, light->radius,
                             light->color.c_str());
        } else {
            RCCFRG_LOG_DEBUG("event", "Событие %d: свет героя выключен", eventId);
        }
        m_context.heroLight = std::move(light);
        return true;
    }
    const std::optional<std::size_t> index = eventIndex(target);
    if (!index) {
        RCCFRG_LOG_WARN("event", "Свет: события %d нет на карте \"%s\"", target, m_world->map().id.c_str());
        return false;
    }
    RCCFRG_LOG_DEBUG("event", "Событие %d: свет события %d — %s", eventId, target,
                     light ? ("радиус " + std::to_string(light->radius)).c_str() : "выключен");
    m_events[*index].commandLight = std::move(light);
    m_litEventsDirty = true;
    return true;
}

int MapScene::addLight(float cellX, float cellY, const data::LightSource& light) {
    if (m_pluginLights.size() >= kMaxPluginLights) {
        RCCFRG_LOG_WARN("plugin", "lights.add: источников плагинов уже %zu — новый не добавлен", kMaxPluginLights);
        return 0;
    }
    const int id = m_nextPluginLight++;
    const auto tile = static_cast<float>(m_world->tileSize());
    m_pluginLights.push_back({id, (cellX + 0.5f) * tile, (cellY + 0.5f) * tile, light});
    return id;
}

bool MapScene::removeLight(int id) {
    const auto found = std::find_if(m_pluginLights.begin(), m_pluginLights.end(),
                                    [id](const PluginLight& light) { return light.id == id; });
    if (found == m_pluginLights.end()) {
        return false;
    }
    m_pluginLights.erase(found);
    return true;
}

bool MapScene::cameraCommand(const data::EventCommand& command, int eventId) {
    const auto tile = static_cast<float>(m_world->tileSize());
    if (const auto* scroll = std::get_if<data::ScrollMapCommand>(&command.body)) {
        // Скорость — как у персонажа с этой скоростью: клетка за stepTicksForSpeed шагов.
        const float speed = tile / static_cast<float>(data::stepTicksForSpeed(scroll->speed));
        float x = 0.0f;
        float y = 0.0f;
        if (scroll->mode == data::ScrollMode::By) {
            x = m_camera.scrollTargetX() +
                static_cast<float>(data::directionDx(scroll->direction) * scroll->distance) * tile;
            y = m_camera.scrollTargetY() +
                static_cast<float>(data::directionDy(scroll->direction) * scroll->distance) * tile;
        } else if (scroll->mode == data::ScrollMode::To) {
            const auto [targetX, targetY] = cameraTarget();
            x = (static_cast<float>(scroll->x) + 0.5f) * tile - targetX;
            y = (static_cast<float>(scroll->y) + 0.5f) * tile - targetY;
            // Зацикленная ось: к ближайшей копии клетки.
            if (m_world->map().loopsX()) {
                x -= m_world->pixelWidth() * std::round(x / m_world->pixelWidth());
            }
            if (m_world->map().loopsY()) {
                y -= m_world->pixelHeight() * std::round(y / m_world->pixelHeight());
            }
        }
        m_camera.scrollTo(x, y, speed);
        RCCFRG_LOG_DEBUG("event", "Событие %d: прокрутка карты — сдвиг камеры (%.0f, %.0f) лп", eventId,
                         static_cast<double>(x), static_cast<double>(y));
        return true;
    }
    if (const auto* camera = std::get_if<data::CameraCommand>(&command.body)) {
        int target = camera->target == data::kRouteThisEvent ? eventId : camera->target;
        if (target == data::kCameraStay) {
            // Стоит, где сейчас: точка — центр камеры без сдвига прокрутки.
            m_cameraPointX = m_camera.centerX() - m_camera.scrollX();
            m_cameraPointY = m_camera.centerY() - m_camera.scrollY();
            m_cameraTarget = kCameraPoint;
            return true;
        }
        if (target > 0 && eventEntity(target) == scene::kNoEntity) {
            RCCFRG_LOG_WARN("event", "Событие %d: камера — нет события %d, следит за героем", eventId, target);
            target = data::kRoutePlayer;
        }
        m_cameraTarget = target > 0 ? target : data::kRoutePlayer;
        return true;
    }
    if (const auto* zoom = std::get_if<data::CameraZoomCommand>(&command.body)) {
        m_camera.zoomTo(static_cast<float>(zoom->zoom), zoom->frames);
        RCCFRG_LOG_DEBUG("event", "Событие %d: масштаб камеры %.2f за %d кадров", eventId, zoom->zoom, zoom->frames);
        return true;
    }
    if (const auto* shake = std::get_if<data::ScreenShakeCommand>(&command.body)) {
        m_camera.shake(shake->power, shake->speed, shake->frames);
        RCCFRG_LOG_DEBUG("event", "Событие %d: тряска экрана — сила %d, скорость %d, %d кадров", eventId, shake->power,
                         shake->speed, shake->frames);
        return true;
    }
    if (const auto* parallax = std::get_if<data::ParallaxCommand>(&command.body)) {
        const auto index = static_cast<std::size_t>(parallax->layer - 1);
        if (index >= data::kMaxParallaxLayers) {
            return false;
        }
        // Место, повтор, прозрачность и смешивание — как у слоя сейчас (у скрытого — по умолчанию).
        data::ParallaxLayer layer = m_parallax.layers()[index];
        if (layer.image.empty()) {
            layer = {};
        }
        layer.image = parallax->image;
        layer.scrollX = parallax->scrollX;
        layer.scrollY = parallax->scrollY;
        layer.autoX = parallax->autoX;
        layer.autoY = parallax->autoY;
        m_parallax.set(m_context.resources, index, layer);
        return true;
    }
    return false;
}

void MapScene::particles(const data::ParticlesCommand& command, int eventId) {
    const int target = command.target == data::kRouteThisEvent ? eventId : command.target;
    if (!playParticles(command.effect, target, command.x, command.y, command.mode)) {
        RCCFRG_LOG_WARN("event", "Событие %d: частицы %d — нет эффекта или цели %d", eventId, command.effect, target);
    }
}

std::optional<std::pair<float, float>> MapScene::particleAnchor(int target, int x, int y) const {
    const float tile = static_cast<float>(m_world->tileSize());
    if (target == data::kParticlesAtCell) {
        return std::pair{(static_cast<float>(x) + 0.5f) * tile, (static_cast<float>(y) + 0.5f) * tile};
    }
    scene::Entity entity = m_player;
    if (target != data::kRoutePlayer) {
        const auto index = eventIndex(target);
        if (!index) {
            return std::nullopt;
        }
        entity = m_events[*index].entity;
    }
    const auto& motion = m_world->registry().get<scene::Motion>(entity);
    return std::pair{motion.x + tile / 2.0f, motion.y + tile / 2.0f};
}

scene::ParticleHandle MapScene::startParticles(int effect, float x, float y) {
    if (!m_particles) {
        return {}; // возможность «Частицы» выключена (M14b)
    }
    const data::ParticleEffectDef* def = m_context.game.database.particleEffect(effect);
    if (def == nullptr) {
        RCCFRG_LOG_WARN("map", "Эффекта частиц %d нет в particles.json", effect);
        return {};
    }
    return m_particles->play(def->emitter, x, y, m_context.resources.particleTexture(def->emitter));
}

bool MapScene::playParticles(int effect, int target, int x, int y, data::ParticlesMode mode) {
    if (mode == data::ParticlesMode::Stop) {
        bool found = false;
        for (ParticleRun& run : m_particleRuns) {
            const bool sameTarget =
                run.target == target && (target != data::kParticlesAtCell || (run.x == x && run.y == y));
            if (sameTarget && (effect == 0 || run.effect == effect) && m_particles) {
                m_particles->stop(run.handle);
                found = true;
            }
        }
        return found || effect == 0;
    }
    const std::optional<std::pair<float, float>> anchor = particleAnchor(target, x, y);
    if (!anchor) {
        return false;
    }
    ParticleRun run;
    run.handle = startParticles(effect, anchor->first, anchor->second);
    if (!run.handle.valid()) {
        return false;
    }
    run.effect = effect;
    run.target = target;
    run.x = x;
    run.y = y;
    if (mode == data::ParticlesMode::Once) {
        const data::ParticleEffectDef* def = m_context.game.database.particleEffect(effect);
        const double seconds = def->emitter.duration > 0.0 ? def->emitter.duration : 1.0;
        run.stopIn = std::max(1, static_cast<int>(std::lround(seconds * 60.0)));
    }
    m_particleRuns.push_back(run);
    return true;
}

void MapScene::updateParticles() {
    if (m_particles) {
        // Эффекты следуют за целью: герой и события ходят.
        for (ParticleRun& run : m_particleRuns) {
            if (run.target != data::kParticlesAtCell) {
                if (const auto anchor = particleAnchor(run.target, run.x, run.y)) {
                    m_particles->move(run.handle, anchor->first, anchor->second);
                }
            }
            if (run.stopIn > 0) {
                --run.stopIn;
                if (run.stopIn == 0) {
                    m_particles->stop(run.handle);
                }
            }
        }
        std::erase_if(m_particleRuns, [this](const ParticleRun& run) { return !m_particles->active(run.handle); });
        const float half = static_cast<float>(m_world->tileSize()) / 2.0f;
        for (const EventSlot& slot : m_events) {
            if (slot.particles.valid()) {
                const auto& motion = m_world->registry().get<scene::Motion>(slot.entity);
                m_particles->move(slot.particles, motion.x + half, motion.y + half);
            }
        }
        m_particles->setDensity(data::particleDensity(m_context.effectsQuality));
        m_particles->update(1.0 / 60.0);
    }
    // Погода (M13b): идёт только с шагами карты; молния — гром из «Системы».
    Weather& weather = m_context.weather;
    weather.setDensity(data::particleDensity(m_context.effectsQuality));
    weather.update();
    if (weather.struck()) {
        RCCFRG_LOG_DEBUG("weather", "Молния: шаг игры %llu",
                         static_cast<unsigned long long>(m_context.state.playFrames()));
    }
    if (weather.takeThunder()) {
        const std::string& thunder = m_context.game.database.system.sounds.thunder;
        RCCFRG_LOG_DEBUG("weather", "Гром: шаг игры %llu",
                         static_cast<unsigned long long>(m_context.state.playFrames()));
        if (!thunder.empty() && m_context.audio != nullptr) {
            m_context.audio->playSound(m_context.game.paths.resolve(thunder));
        }
    }
}

bool MapScene::startRoute(int target, int eventId, const data::MoveRoute& route) {
    RouteRunner runner;
    runner.route = route;
    runner.forced = true;
    if (target == data::kRoutePlayer) {
        m_playerRoute = std::move(runner);
        return true;
    }
    const auto index = eventIndex(target == data::kRouteThisEvent ? eventId : target);
    if (!index) {
        return false;
    }
    EventSlot& slot = m_events[*index];
    runner.stepTicks = slot.stepTicks;
    // Маршрут страницы откладывается и потом идёт дальше с того же шага. Раньше маршрут из команды его заменял, и
    // он начинался снова с первого шага: житель проходил лишний путь, а маршрут без повтора, у которого шёл
    // последний шаг, — весь заново.
    if (slot.route && !slot.route->forced) {
        slot.suspendedRoute = std::move(slot.route);
    }
    slot.route = std::move(runner);
    return true;
}

bool MapScene::routeRunning(int target, int eventId) const {
    if (target == data::kRoutePlayer) {
        return m_playerRoute.has_value();
    }
    const auto index = eventIndex(target == data::kRouteThisEvent ? eventId : target);
    return index && m_events[*index].route && m_events[*index].route->forced;
}

const data::CommonEventDef* MapScene::commonEvent(int id) const {
    const auto it = m_context.game.commonEvents.find(id);
    return it == m_context.game.commonEvents.end() ? nullptr : &it->second;
}

void MapScene::playMusic(const data::PlayMusicCommand& command) {
    m_context.gameAudio.playMusic({command.file, command.volume, command.pitch, command.pan}, command.fadeFrames);
}

void MapScene::playSound(const data::PlaySoundCommand& command, int eventId) {
    // Звук с позицией (M15b): громкость и панорама — по расстоянию от центра камеры. Позиционный звук выключен (M14b)
    // или цели нет — звук без позиции.
    if (!command.positional() || !m_context.game.project.features.positionalSound) {
        m_context.gameAudio.playSound({command.file, command.volume, command.pitch, command.pan});
        return;
    }
    const int target = command.target == data::kRouteThisEvent ? eventId : command.target;
    const std::optional<std::pair<float, float>> anchor =
        target == data::kRouteThisEvent ? std::nullopt : particleAnchor(target, command.x, command.y);
    if (!anchor) {
        RCCFRG_LOG_WARN("event", "Звук %s: цели %d на карте нет — звук без позиции", command.file.c_str(), target);
        m_context.gameAudio.playSound({command.file, command.volume, command.pitch, command.pan});
        return;
    }
    const auto tile = static_cast<float>(m_world->tileSize());
    const auto [listenerX, listenerY] = listener();
    const data::MapDef& map = m_world->map();
    const PositionalMix mix = positionalMix(
        listenerX, listenerY, anchor->first / tile, anchor->second / tile, static_cast<float>(command.radius),
        map.loopsX() ? static_cast<float>(map.width) : 0.0f, map.loopsY() ? static_cast<float>(map.height) : 0.0f);
    RCCFRG_LOG_DEBUG("audio", "Звук %s с позицией: расстояние %.1f, громкость %.2f, панорама %.2f",
                     command.file.c_str(), static_cast<double>(mix.distance), static_cast<double>(mix.volume),
                     static_cast<double>(mix.pan));
    if (mix.volume <= 0.0f || m_context.audio == nullptr) {
        return; // за радиусом — тишина
    }
    m_context.audio->playSound(m_context.game.paths.resolve(command.file),
                               static_cast<float>(command.volume) / 100.0f * mix.volume,
                               static_cast<float>(command.pitch) / 100.0f, mix.pan);
}

std::pair<float, float> MapScene::listener() const {
    const auto tile = static_cast<float>(m_world->tileSize());
    return {m_camera.centerX() / tile, m_camera.centerY() / tile};
}

void MapScene::updateSoundSources() {
    // Позиционный звук выключен (M14b), бой (переход к нему), уход с карты — источники затихают.
    if (!m_context.game.project.features.positionalSound || m_transferring || m_encounterStep >= 0 || m_battleRunning) {
        m_soundSources.stopAll(0.5f);
        return;
    }
    const auto tile = static_cast<float>(m_world->tileSize());
    const data::MapDef& map = m_world->map();
    const float wrapWidth = map.loopsX() ? static_cast<float>(map.width) : 0.0f;
    const float wrapHeight = map.loopsY() ? static_cast<float>(map.height) : 0.0f;
    const auto [listenerX, listenerY] = listener();
    // На экране ли событие (для "onScreen"): вид — из последнего кадра, на зацикленной карте — через край.
    const auto onScreen = [&](float x, float y) {
        if (m_viewWidth <= 0.0f || m_viewHeight <= 0.0f) {
            return true;
        }
        const float dx = wrapWidth > 0.0f ? std::remainder(x - listenerX, wrapWidth) : x - listenerX;
        const float dy = wrapHeight > 0.0f ? std::remainder(y - listenerY, wrapHeight) : y - listenerY;
        return std::abs(dx) <= m_viewWidth / tile / 2.0f + 0.5f && std::abs(dy) <= m_viewHeight / tile / 2.0f + 0.5f;
    };
    m_soundSourceList.clear();
    for (std::size_t i = 0; i < m_events.size(); ++i) {
        const data::EventPage* page = activePageOf(i);
        if (page == nullptr || !page->sound || m_events[i].entity == scene::kNoEntity) {
            continue;
        }
        const auto& motion = m_world->registry().get<scene::Motion>(m_events[i].entity);
        const float x = motion.x / tile + 0.5f;
        const float y = motion.y / tile + 0.5f;
        m_soundSourceList.push_back({map.events[i].id, &*page->sound, x, y, onScreen(x, y)});
    }
    m_soundSources.update(m_soundSourceList, listenerX, listenerY, wrapWidth, wrapHeight);
}

void MapScene::playFootsteps() {
    const data::SystemDef& system = m_context.game.database.system;
    if (system.footsteps.empty() || m_context.audio == nullptr) {
        return;
    }
    for (const scene::Entity entity : m_world->footsteps()) {
        if (entity != m_player) {
            continue; // шаги жителей молчат: десятки шагов по карте — только шум
        }
        const auto& grid = m_world->registry().get<scene::GridPosition>(entity);
        const int tag = m_world->collision().grid().terrainTag({grid.x, grid.y});
        const data::FootstepSound* step = system.footstep(tag);
        if (step == nullptr) {
            continue;
        }
        // Высота каждого шага чуть другая (±4 %, по кругу) — шаги не звучат одинаково.
        constexpr float kPitchSteps[] = {1.0f, 0.96f, 1.04f, 0.98f};
        const float pitch = static_cast<float>(step->pitch) / 100.0f * kPitchSteps[m_footstepCount++ % 4];
        m_context.audio->playSound(m_context.game.paths.resolve(step->file), static_cast<float>(step->volume) / 100.0f,
                                   pitch);
        RCCFRG_LOG_DEBUG("audio", "Шаг героя (%d, %d): тег местности %d — %s", grid.x, grid.y, tag, step->file.c_str());
    }
}

bool MapScene::audioCommand(const data::EventCommand& command) {
    return m_context.gameAudio.run(command);
}

bool MapScene::jinglePlaying() const {
    return m_context.gameAudio.jinglePlaying();
}

std::optional<std::string> MapScene::pluginCommand(const data::PluginCommand& command, int eventId) {
    if (m_context.plugins == nullptr) {
        RCCFRG_LOG_WARN("event", "Команда плагина \"%s\": плагины не загружены", command.id.c_str());
        return std::nullopt;
    }
    return m_context.plugins->runCommand(command.id, command.argsJson, {m_world->map().id, eventId});
}

void MapScene::script(const data::ScriptCommand& command, int eventId) {
    if (m_context.plugins == nullptr) {
        RCCFRG_LOG_WARN("event", "Команда script: JavaScript не загружен");
        return;
    }
    m_context.plugins->runScript(command.code, {m_world->map().id, eventId});
}

bool MapScene::openShop(const data::ShopCommand& command) {
    if (m_context.screens == nullptr) {
        RCCFRG_LOG_WARN("event", "Команда shop: экранов нет — магазин пропущен");
        return false;
    }
    std::unique_ptr<scene::Scene> shop = m_context.screens->createShop(command);
    if (!shop) {
        return false;
    }
    m_screenOpen = true;
    scenes().push(std::move(shop));
    return true;
}

bool MapScene::openMenu() {
    if (m_context.screens == nullptr) {
        RCCFRG_LOG_WARN("event", "Команда open-menu: экранов нет — меню пропущено");
        return false;
    }
    std::unique_ptr<scene::Scene> menu = m_context.screens->createMenu();
    if (!menu) {
        return false;
    }
    m_screenOpen = true;
    scenes().push(std::move(menu));
    RCCFRG_LOG_INFO("map", "Открыто меню");
    return true;
}

bool MapScene::openSaveMenu() {
    if (m_context.screens == nullptr) {
        RCCFRG_LOG_WARN("event", "Команда save-menu: экранов нет — пропущена");
        return false;
    }
    std::unique_ptr<scene::Scene> screen = m_context.screens->createSaveMenu();
    if (!screen) {
        return false;
    }
    m_screenOpen = true;
    scenes().push(std::move(screen));
    return true;
}

bool MapScene::openNameInput(const data::NameInputCommand& command) {
    if (m_context.screens == nullptr) {
        RCCFRG_LOG_WARN("event", "Команда name-input: экранов нет — пропущена");
        return false;
    }
    std::unique_ptr<scene::Scene> screen = m_context.screens->createNameInput(command);
    if (!screen) {
        return false;
    }
    m_screenOpen = true;
    scenes().push(std::move(screen));
    return true;
}

bool MapScene::openBattle(const data::BattleCommand& command) {
    if (m_context.screens == nullptr) {
        RCCFRG_LOG_WARN("event", "Команда battle: экранов нет — бой пропущен");
        return false;
    }
    m_battleOutcome.reset();
    std::unique_ptr<scene::Scene> battle = m_context.screens->createBattle(
        command, [this](BattleOutcome outcome) { m_battleOutcome = outcome; }, m_world->map().battleBackground);
    if (!battle) {
        return false;
    }
    m_screenOpen = true;
    RCCFRG_LOG_INFO("map", "Бой с группой %d", command.troop);
    beginEncounter(std::move(battle), command.troop);
    return true;
}

void MapScene::beginEncounter(std::unique_ptr<scene::Scene> battle, int troop) {
    m_battleRunning = true;
    m_soundSources.stopAll(0.5f); // источники звука карты затихают вместе с фоном (M15b)
    m_encounterBattle = std::move(battle);
    m_encounterStep = 0;
    m_context.screen.flash({1.0f, 1.0f, 1.0f, 0.85f}, kEncounterFlashSteps / 2); // первая из двух вспышек
    const data::BattleSystemDef& system = m_context.game.database.system.battle;
    // Музыка карты запоминается с местом, фон затихает (M15a); музыка боя (у группы или в системе) — сразу.
    const data::TroopDef* def = m_context.game.database.troop(troop);
    m_context.gameAudio.beginBattle(def != nullptr && !def->music.empty() ? def->music : system.music);
    m_context.gameAudio.playSound({.file = system.sounds.start});
}

void MapScene::updateEncounter() {
    if (++m_encounterStep == kEncounterFlashSteps / 2) {
        m_context.screen.flash({1.0f, 1.0f, 1.0f, 0.85f}, kEncounterFlashSteps / 2); // вторая вспышка
    }
    if (m_encounterStep < kEncounterSteps) {
        return;
    }
    m_encounterStep = -1;
    if (m_encounterBattle) {
        scenes().push(std::move(m_encounterBattle));
    }
}

float MapScene::encounterZoom() const noexcept {
    if (m_encounterStep < kEncounterFlashSteps) {
        return 1.0f;
    }
    const float t = static_cast<float>(m_encounterStep - kEncounterFlashSteps) /
                    static_cast<float>(kEncounterSteps - kEncounterFlashSteps);
    return 1.0f + 1.2f * t * t; // разгоняется к концу
}

void MapScene::drawEncounter(render::Renderer& renderer) {
    if (m_encounterStep < 0) {
        return;
    }
    const render::Viewport& viewport = renderer.viewport();
    const render::RectF screen{0.0f, 0.0f, static_cast<float>(viewport.output.width),
                               static_cast<float>(viewport.output.height)};
    if (m_encounterStep < kEncounterFlashSteps) {
        return; // две вспышки по 9 шагов — вспышка экрана (ScreenEffects), фильтр мира
    }
    const float t = static_cast<float>(m_encounterStep - kEncounterFlashSteps) /
                    static_cast<float>(kEncounterSteps - kEncounterFlashSteps - 4);
    renderer.drawRect(screen, {0.0f, 0.0f, 0.0f, std::clamp(t, 0.0f, 1.0f)});
}

void MapScene::afterHeroStep() {
    const Party::MapStep step = Party(m_context.state, m_context.game.database).onMapStep();
    if (step.slip) {
        // Урон «каждый ход» (яд): мир коротко вспыхивает красным.
        m_context.screen.flash({0.85f, 0.15f, 0.25f, 0.4f}, kFlashSteps);
    }
    // Вся партия «Без сил» на карте (только при slipDeathOnMap) — поражение.
    const auto& party = m_context.state.party();
    const bool allDown = !party.empty() && std::all_of(party.begin(), party.end(), [this](int id) {
        const ActorState* actor = m_context.state.actor(id);
        return actor == nullptr || Party::knockedOut(*actor);
    });
    if (allDown) {
        if (m_context.screens != nullptr) {
            if (std::unique_ptr<scene::Scene> over = m_context.screens->createGameOver()) {
                RCCFRG_LOG_INFO("map", "Вся партия без сил — поражение");
                scenes().push(std::move(over));
                return;
            }
        }
        return;
    }
    if (!m_interpreter.running() && !m_pendingTransfer && !m_transferring) {
        (void)checkEncounter();
    }
}

void MapScene::resetEncounter() {
    const int steps = std::max(1, m_world->map().encounterSteps);
    // Как в RPG Maker: сумма двух бросков — чаще около среднего.
    m_encounterCount = m_encounterRandom.range(0, steps - 1) + m_encounterRandom.range(0, steps - 1) + 1;
}

bool MapScene::checkEncounter() {
    const data::MapDef& map = m_world->map();
    // Встречи или бой выключены (M14b) — встреч нет, шаги до них не считаются.
    const data::Features& features = m_context.game.project.features;
    if (map.encounters.empty() || m_context.screens == nullptr || !features.battle || !features.encounters) {
        return false;
    }
    const auto& grid = m_world->registry().get<scene::GridPosition>(m_player);
    const int region = map.regionAt(grid.x, grid.y);
    // Группы, которые встречаются в этой клетке; шаги считаются только там, где встреча возможна.
    std::vector<const data::EncounterDef*> candidates;
    int total = 0;
    for (const data::EncounterDef& encounter : map.encounters) {
        const bool here = encounter.regions.empty() || std::find(encounter.regions.begin(), encounter.regions.end(),
                                                                 region) != encounter.regions.end();
        if (here) {
            candidates.push_back(&encounter);
            total += encounter.weight;
        }
    }
    if (candidates.empty()) {
        return false;
    }
    if (m_encounterCount < 0) {
        resetEncounter();
    }
    if (--m_encounterCount > 0) {
        return false;
    }
    resetEncounter();
    int roll = m_encounterRandom.range(1, total);
    const data::EncounterDef* chosen = candidates.back();
    for (const data::EncounterDef* encounter : candidates) {
        roll -= encounter->weight;
        if (roll <= 0) {
            chosen = encounter;
            break;
        }
    }
    data::BattleCommand command;
    command.troop = chosen->troop;
    command.canEscape = true;
    std::unique_ptr<scene::Scene> battle = m_context.screens->createBattle(command, {}, map.battleBackground);
    if (!battle) {
        return false;
    }
    RCCFRG_LOG_INFO("map", "Случайная встреча: группа %d (регион %d)", chosen->troop, region);
    beginEncounter(std::move(battle), chosen->troop);
    return true;
}

void MapScene::startReservedCommon() {
    std::vector<int>& reserved = m_context.reservedCommonEvents;
    while (!reserved.empty() && !m_interpreter.running()) {
        const int id = reserved.front();
        reserved.erase(reserved.begin());
        if (const data::CommonEventDef* common = commonEvent(id); common != nullptr && !common->commands.empty()) {
            m_interpreter.start(common->commands, m_world->map().id, 0);
            m_interpreter.setProfileSource({core::ProfileSource::Kind::CommonEvent, {}, id, -1, {}, {}});
        } else {
            RCCFRG_LOG_WARN("event", "Общего события %d нет — эффект предмета пропущен", id);
        }
    }
}

} // namespace rccfrg::gameplay
