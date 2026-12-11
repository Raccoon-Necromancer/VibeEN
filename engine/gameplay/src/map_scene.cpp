#include <rccfrg/gameplay/map_scene.hpp>

#include <rccfrg/anim/sprite_sheet.hpp>
#include <rccfrg/audio/audio.hpp>
#include <rccfrg/core/log.hpp>
#include <rccfrg/core/profiler.hpp>
#include <rccfrg/gameplay/day_time.hpp>
#include <rccfrg/gameplay/events.hpp>
#include <rccfrg/render/canvas.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <stdexcept>
#include <utility>

namespace rccfrg::gameplay {

namespace {

using render::RectF;

constexpr float kSafeWidth = 1280.0f;
constexpr float kSafeHeight = 720.0f;

std::string startOutside(const MapScene::Start& start) {
    return "Стартовая клетка (" + std::to_string(start.x) + ", " + std::to_string(start.y) + ") за пределами карты \"" +
           start.mapId + "\"";
}

RectF toRect(const anim::FrameRect& rect) {
    return {static_cast<float>(rect.x), static_cast<float>(rect.y), static_cast<float>(rect.width),
            static_cast<float>(rect.height)};
}

} // namespace

data::LoadResult<std::unique_ptr<MapScene>> MapScene::create(MapContext& context, const Start& start) {
    using Result = data::LoadResult<std::unique_ptr<MapScene>>;
    const core::ScopedTiming timing("map-load");
    const data::MapIndexEntry* entry = context.game.maps.find(start.mapId);
    if (entry == nullptr) {
        return Result::failure(noMap(start.mapId));
    }
    PreparedMap prepared;
    prepared.document = context.resources.mapNow(*entry);
    if (std::string error = context.resources.mapDocumentError(prepared.document, *entry); !error.empty()) {
        return Result::failure(std::move(error));
    }
    const data::MapDef& map = *prepared.document->def;
    if (!map.contains(start.x, start.y)) {
        return Result::failure(startOutside(start));
    }
    prepared.world = std::make_shared<MapWorld>(data::MapDef(map), context.game.tilemaps);
    return create(context, start, std::move(prepared));
}

namespace {

// Лист персонажа или атлас готов — готово; ошибка — его текст.
template <typename T> core::Future<core::Done> settled(core::Future<core::Handle<T>> loaded) {
    return loaded.then([](core::Future<core::Handle<T>>& done) {
        if (done.failed()) {
            throw std::runtime_error(done.error());
        }
    });
}

// Листы всех страниц событий карты и героя.
std::vector<std::string> sheetsOf(const MapWorld& world, const GameData& game) {
    std::vector<std::string> names;
    for (const data::MapEventDef& event : world.map().events) {
        for (const data::EventPage& page : event.pages) {
            if (!page.graphic.sheet.empty()) {
                names.push_back(page.graphic.sheet);
            }
        }
    }
    names.push_back(game.project.playerSheet);
    return names;
}

} // namespace

core::Future<PreparedMap> MapScene::prepare(MapContext& context, const std::string& mapId) {
    using core::Future;
    const GameData* game = &context.game;
    const data::MapIndexEntry* entry = game->maps.find(mapId);
    if (entry == nullptr) {
        return Future<PreparedMap>::failure(noMap(mapId));
    }
    ResourceCache* resources = &context.resources;
    PreparedMap prepared;
    prepared.document = resources->map(*entry);
    return resources->registry()
        .whenLoaded(prepared.document)
        .then([game, resources, entry = *entry, prepared](Future<core::Handle<MapDocument>>& loaded) mutable {
            const std::string error =
                loaded.failed() ? loaded.error() : resources->mapDocumentError(prepared.document, entry);
            if (!error.empty()) {
                return Future<PreparedMap>::failure(error);
            }
            // Мир карты — в фоне: документ — общим указателем, данные игры только читаются (горячая перезагрузка ждёт
            // конца перехода).
            return core::runInBackground([game, def = prepared.document->def] {
                       return std::make_shared<MapWorld>(data::MapDef(*def), game->tilemaps);
                   })
                .then([game, resources, prepared](Future<std::shared_ptr<MapWorld>>& done) mutable {
                    if (done.failed()) {
                        return Future<PreparedMap>::failure(done.error());
                    }
                    prepared.world = done.take();
                    // Листы и атлас — в реестре (атлас — по таблице тайлов мира: её держит и сборка атласа).
                    std::vector<Future<core::Done>> parts;
                    for (const std::string& name : sheetsOf(*prepared.world, *game)) {
                        if (!prepared.sheets.contains(name)) {
                            core::Handle<CharacterSheet> sheet = resources->sheet(name);
                            parts.push_back(settled(resources->registry().whenLoaded(sheet)));
                            prepared.sheets.emplace(name, std::move(sheet));
                        }
                    }
                    // Картинки параллакса: ошибка не мешает карте (слой не рисуется, текст — в журнале). Параллакс
                    // выключен (M14b) — не грузятся.
                    const bool parallaxOn = game->project.features.parallax;
                    for (const data::ParallaxLayer& layer : parallaxOn ? std::span(prepared.world->map().parallax)
                                                                       : std::span<const data::ParallaxLayer>{}) {
                        core::Handle<render::Texture> texture = parallaxTexture(*resources, layer);
                        parts.push_back(resources->registry().whenLoaded(texture).then(
                            [](Future<core::Handle<render::Texture>>&) {}));
                        prepared.parallax.push_back(std::move(texture));
                    }
                    const std::shared_ptr<MapWorld>& world = prepared.world;
                    prepared.atlas = resources->tileAtlas(
                        world->map().id, std::shared_ptr<const data::MapTileTable>(world, &world->tileTable()));
                    parts.push_back(settled(resources->registry().whenLoaded(prepared.atlas)));
                    return core::whenAll(std::move(parts)).then([prepared](Future<std::vector<core::Done>>& ready) {
                        return ready.failed() ? Future<PreparedMap>::failure(ready.error())
                                              : Future<PreparedMap>::resolved(prepared);
                    });
                });
        });
}

core::Future<scene::SceneManager::SceneBuilder> MapScene::load(MapContext& context, const Start& start) {
    using core::Future;
    using Builder = scene::SceneManager::SceneBuilder;
    const auto began = core::Profiler::Clock::now();
    return prepare(context, start.mapId).then([&context, start, began](Future<PreparedMap>& done) {
        if (done.failed()) {
            return Future<Builder>::failure(done.error());
        }
        // Время перехода до готовой карты: от запроса до конца подготовки (главный поток всё это время рисует кадры).
        if (core::timingLog()) {
            core::logTiming("map-load",
                            std::chrono::duration<double, std::milli>(core::Profiler::Clock::now() - began).count());
        }
        auto prepared = std::make_shared<PreparedMap>(done.take());
        return Future<Builder>::resolved(
            [&context, start, prepared](std::string& error) -> std::unique_ptr<scene::Scene> {
                auto scene = create(context, start, std::move(*prepared));
                if (!scene) {
                    error = scene.error;
                    return nullptr;
                }
                return std::move(*scene.value);
            });
    });
}

data::LoadResult<std::unique_ptr<MapScene>> MapScene::create(MapContext& context, const Start& start,
                                                             PreparedMap prepared) {
    using Result = data::LoadResult<std::unique_ptr<MapScene>>;
    const core::ScopedTiming timing("map-create");
    const GameData& game = context.game;
    ResourceCache& resources = context.resources;
    std::shared_ptr<MapWorld> world = std::move(prepared.world);
    if (!world->map().contains(start.x, start.y)) {
        return Result::failure(startOutside(start));
    }

    // Листы персонажей всех страниц и героя — сразу: смена страницы не обращается к диску (после prepare они уже
    // готовы).
    std::map<std::string, core::Handle<CharacterSheet>, std::less<>> sheets = std::move(prepared.sheets);
    for (const std::string& name : sheetsOf(*world, game)) {
        core::Handle<CharacterSheet>& sheet = sheets[name];
        if (!sheet.ready()) {
            sheet = resources.sheetNow(name);
        }
        if (!sheet.ready()) {
            return Result::failure(sheet.error());
        }
    }

    core::Handle<MapAtlas> atlas = std::move(prepared.atlas);
    if (!atlas.ready()) {
        atlas = resources.tileAtlasNow(world->map().id, world->tileTable());
    }
    if (!atlas.ready()) {
        return Result::failure(atlas.error());
    }
    const CharacterSheet* playerSheet = sheets.at(game.project.playerSheet).get();
    if (world->collision().grid().blockedSides({start.x, start.y}) == physics::kAllSides) {
        RCCFRG_LOG_WARN("game", "Стартовая клетка (%d, %d) непроходима", start.x, start.y);
    }

    std::string mapName = game.text(world->map().name);
    auto scene =
        std::unique_ptr<MapScene>(new MapScene(context, std::move(world), std::move(atlas), std::move(mapName)));
    scene->m_document = std::move(prepared.document);
    scene->m_sheets = std::move(sheets);
    // Якорь кадра — внутри кадра: спрайт выходит за клетку не дальше размера кадра.
    const auto widenMargin = [&scene](const CharacterSheet& sheet) {
        scene->m_spriteMargin = std::max({scene->m_spriteMargin, static_cast<float>(sheet.def.frameWidth),
                                          static_cast<float>(sheet.def.frameHeight)});
    };
    scene->m_spriteMargin = static_cast<float>(scene->m_world->tileSize());
    for (const auto& [name, sheet] : scene->m_sheets) {
        widenMargin(*sheet);
    }

    // События появляются без страницы, затем получают активную по состоянию игры.
    MapWorld& sceneWorld = *scene->m_world;
    for (const data::MapEventDef& event : sceneWorld.map().events) {
        EventSlot slot;
        slot.entity = sceneWorld.spawnCharacter({event.x, event.y, Direction::Down, nullptr, data::EventPriority::Below,
                                                 true, static_cast<std::uint32_t>(event.id)});
        scene->m_events.push_back(std::move(slot));
    }

    // ID 0 — герой: у событий карты ID начинаются с 1.
    scene->m_player = sceneWorld.spawnCharacter(
        {start.x, start.y, start.direction, playerSheet, data::EventPriority::Same, false, 0});
    sceneWorld.registry().emplace<PlayerTag>(scene->m_player);
    if (start.restore != nullptr) {
        context.screen.restore(start.restore->screen); // тон и эффекты экрана — как при сохранении
        if (context.shaders != nullptr) {
            context.shaders->restore(start.restore->shaders); // фильтры плагинов (M13e)
        }
        context.heroMaterial = start.restore->heroMaterial;
    }
    // Звук игры (M15a): пути данных — от корня проекта; пресеты эффектов и их выключатель (M15c).
    context.gameAudio.bind(context.audio, &game.paths);
    context.gameAudio.bindEffects(&game.database.system.audio, game.project.features.soundEffects);
    context.gameAudio.bindMidi(game.database.system.audio.soundFont, game.project.features.midi); // SoundFont (M15d)
    // Выключенные возможности (M14b): их системы не создаются и данные карты о них не читаются.
    const data::Features& features = game.project.features;
    if (features.particles) {
        scene->m_particles = std::make_unique<scene::ParticleSystem>();
    }
    // Погода берёт эффекты «на весь экран» из базы данных и текстуры частиц из кэша ресурсов (без частиц — их нет).
    context.weather.bind({[&game = context.game](int id) -> const data::ParticleEmitter* {
                              const data::ParticleEffectDef* def =
                                  game.project.features.particles ? game.database.particleEffect(id) : nullptr;
                              return def != nullptr ? &def->emitter : nullptr;
                          },
                          [&resources = context.resources](const data::ParticleEmitter& emitter) {
                              return resources.particleTexture(emitter);
                          }});
    // Погода (M13b): после загрузки — как при сохранении, при входе — погода карты (команда действовала до перехода).
    // Та же погода не начинается заново: частицы идут дальше. Погода выключена (M14b) — её нет и после загрузки.
    if (features.weather) {
        const data::WeatherSetting& wanted =
            start.restore != nullptr ? start.restore->weather : sceneWorld.map().weather;
        if (context.weather.current() != wanted) {
            context.weather.setSeed(weatherSeed(context.state.playFrames()));
            context.weather.reset(wanted);
            scene->m_weatherEntered = true;
        }
    }
    // Параллакс — слои карты, после загрузки — как при сохранении (если их меняла команда). Выключен (M14b) — слоёв
    // нет.
    if (!features.parallax) {
        scene->m_parallax.reset(resources, std::span<const data::ParallaxLayer>{});
    } else if (start.restore != nullptr && start.restore->parallax) {
        scene->m_parallax.reset(resources, *start.restore->parallax);
    } else {
        scene->m_parallax.reset(resources, sceneWorld.map().parallax);
    }
    scene->m_particleRuns.reserve(scene::ParticleSystem::kMaxEffects);
    // Материал героя (M13e) — переживает переход.
    scene->applyMaterial(scene->m_player, context.heroMaterial ? &*context.heroMaterial : nullptr);
    scene->refreshPages(true);
    scene->m_autosaveOnEnter = start.autosave;
    if (start.restore != nullptr) {
        // Загрузка: события стоят там, где были при сохранении (сохранённое посреди шага — в клетке, куда шло:
        // остаток шага теряется); маршрут страницы идёт дальше с сохранённого шага, с той же скоростью и «сквозь»,
        // пройденный без повтора заново не начинается (если у активной страницы тот же маршрут), «сквозь» из
        // маршрута команды — как при сохранении (restorePageState).
        for (const SavedEvent& saved : start.restore->events) {
            const auto index = scene->eventIndex(saved.id);
            if (!index) {
                continue;
            }
            const scene::Entity entity = scene->m_events[*index].entity;
            if (sceneWorld.map().contains(saved.x, saved.y)) {
                sceneWorld.teleport(entity, saved.x, saved.y, saved.direction);
            }
            scene->restorePageState(*index, saved);
            scene->m_events[*index].commandLight = saved.light; // свет из команды «Свет» (M13d)
            if (saved.material) {
                scene->m_events[*index].commandMaterial = saved.material; // материал плагина (M13e)
                scene->refreshMaterial(*index);
            }
        }
        scene->m_restoredAudio = start.restore->audio;
        context.heroLight = start.restore->heroLight;
        // Камера (M13c): цель, сдвиг прокрутки и масштаб — сразу на месте.
        const SavedCamera& camera = start.restore->camera;
        if (camera.target == data::kCameraStay) {
            scene->m_cameraTarget = kCameraPoint;
            scene->m_cameraPointX = camera.pointX;
            scene->m_cameraPointY = camera.pointY;
        } else if (camera.target > 0 && scene->eventEntity(camera.target) != scene::kNoEntity) {
            scene->m_cameraTarget = camera.target;
        }
        scene->m_camera.scrollTo(camera.scrollX, camera.scrollY, 0.0f);
        scene->m_camera.zoomTo(camera.zoom, 0);
    }
    scene->buildTileLayers(resources.renderer());
    // Освещение (M13d): источники тайлов — по чанкам. Свет и тени выключены (M14b) — не строится.
    if (features.lighting) {
        scene->m_lighting.build(sceneWorld.map(), sceneWorld.tileTable(), static_cast<float>(sceneWorld.tileSize()));
    }
    if (features.lighting && sceneWorld.map().lighting.mode != data::LightingMode::None) {
        RCCFRG_LOG_DEBUG("game",
                         "Освещение карты \"%s\": %s, тайлов со светом %zu, клеток тенетайлов %zu, анитайлов с тенью "
                         "%zu, клеток автотайлов с тенью %zu",
                         sceneWorld.map().id.c_str(),
                         sceneWorld.map().lighting.mode == data::LightingMode::Outdoor ? "улица" : "помещение",
                         scene->m_lighting.tileLightCount(), sceneWorld.shadowtileCount(),
                         sceneWorld.shadowtiles().anitileCount(), sceneWorld.shadowtiles().autotileCount());
    }
    scene->jumpCamera();

    // Параллельные общие события живут вместе с картой.
    for (const auto& [id, common] : game.commonEvents) {
        if (common.trigger == data::CommonTrigger::Parallel) {
            CommonRunner runner;
            runner.def = &common;
            runner.interpreter = std::make_unique<EventInterpreter>(
                context.state, scene->m_messages, static_cast<EventHost*>(scene.get()), &game.database, &features);
            scene->m_commonParallel.push_back(std::move(runner));
        }
    }

    // Зерно встреч — от ID карты и числа шагов (FNV-1a: одинаково на всех платформах).
    std::uint32_t seed = 2166136261u;
    for (const char c : sceneWorld.map().id) {
        seed = (seed ^ static_cast<std::uint8_t>(c)) * 16777619u;
    }
    scene->m_encounterRandom = core::Random(seed ^ static_cast<std::uint32_t>(context.state.steps()));
    // Загрузка (M16c): ходьба и встречи продолжают последовательности сохранения.
    if (start.restore != nullptr && start.restore->random) {
        const SavedRandom& random = *start.restore->random;
        scene->m_random.setState(random.walk);
        scene->m_encounterRandom.setState(random.encounter);
        scene->m_encounterCount = std::max(-1, random.encounterSteps);
    }

    RCCFRG_LOG_INFO("game", "Карта \"%s\" %d×%d, событий: %zu", sceneWorld.map().id.c_str(), sceneWorld.map().width,
                    sceneWorld.map().height, sceneWorld.map().events.size());
    return Result::success(std::move(scene));
}

MapScene::MapScene(MapContext& context, std::shared_ptr<MapWorld> world, core::Handle<MapAtlas> atlas,
                   std::string mapName)
    : m_context(context), m_world(std::move(world)), m_atlas(std::move(atlas)), m_mapName(std::move(mapName)),
      m_interpreter(context.state, m_messages, this, &context.game.database, &context.game.project.features) {
    m_soundSources.bind(context.audio, &context.game.paths); // источники звука страниц (M15b)
}

MapScene::~MapScene() {
    if (m_context.plugins != nullptr && m_context.plugins->screen() == static_cast<PluginScreen*>(this)) {
        m_context.plugins->setScreen(nullptr);
    }
    m_lighting.release(m_context.resources.renderer());
}

void MapScene::start() {
    m_covered = false;
    m_inputContext.enter(m_context.input, input::Context::Map); // M16a: ввод читает карта
    // Эффекты экрана и частицы плагинов (API 4) — на этой карте; под меню тоже (карта стоит, эффект виден после).
    if (m_context.plugins != nullptr) {
        m_context.plugins->setScreen(this);
    }
    m_battleRunning = m_encounterBattle != nullptr || m_encounterStep >= 0; // вернулись — бой закончен
    if (m_entered) {
        // Возврат из меню или магазина: событие, которое его открыло, идёт дальше.
        m_screenOpen = false;
        // После боя музыка карты продолжается с того места, где её прервал бой, фон — тот же (M15a).
        m_context.gameAudio.endBattle();
        return;
    }
    m_entered = true;
    // Плагины (mapEnter), панель отладки; вход переходом — ещё и автосохранение (подписка плеера, шаг M12e).
    // Музыка карты — до события: подписчик сохраняет снимок с ней.
    const bool transfer = m_autosaveOnEnter;
    // Музыка и фон карты: если у карты их нет, звучат прежние. После загрузки — то, что звучало при сохранении.
    GameAudio& sound = m_context.gameAudio;
    const data::MapDef& map = m_world->map();
    if (m_restoredAudio) {
        sound.restore(*m_restoredAudio);
        if (!m_restoredAudio->effects) {
            sound.enterMap(map.acoustics, 0); // сохранение до M15c: эффекты — акустика карты
        }
    } else {
        if (!map.music.empty()) {
            sound.playMusic({.file = map.music}, 60);
        }
        if (map.ambience) {
            sound.setAmbience(*map.ambience, 60);
        }
        sound.enterMap(map.acoustics, 30); // акустика (M15c): своя у карты или проекта
    }
    if (std::exchange(m_weatherEntered, false)) {
        const data::WeatherSetting& weather = m_context.weather.current();
        core::events().publish(WeatherChanged{weather.kind, weather.power, weather.effect, 0});
    }
    core::events().publish(MapEntered{m_world->map().id, transfer});
}

void MapScene::hashWorld(StateHasher& hasher) const {
    const auto& registry = m_world->registry();
    const auto hashEntity = [&](scene::Entity entity) {
        if (const auto* grid = registry.try_get<scene::GridPosition>(entity)) {
            hasher.add(*grid);
        }
        if (const auto* motion = registry.try_get<scene::Motion>(entity)) {
            hasher.add(motion->x);
            hasher.add(motion->y);
        }
        hasher.add(m_world->isThrough(entity));
    };
    hasher.add(m_world->map().id);
    hashEntity(m_player);
    hasher.add(m_playerRoute.has_value());
    hasher.add(static_cast<std::uint64_t>(m_events.size()));
    for (const EventSlot& slot : m_events) {
        hashEntity(slot.entity);
        hasher.add(slot.page);
        hasher.add(slot.pageRouteDone);
        hasher.add(slot.idle);
        hasher.add(slot.route.has_value());
        if (slot.route) {
            hasher.add(static_cast<std::uint64_t>(slot.route->index));
            hasher.add(slot.route->wait);
            hasher.add(slot.route->stepTicks);
        }
        hasher.add(slot.parallel != nullptr && slot.parallel->running());
    }
    hasher.add(m_interpreter.running());
    hasher.add(m_interpreter.eventId());
    hasher.add(m_pendingTransfer.has_value());
    hasher.add(m_encounterStep);
}

void MapScene::hashRandom(StateHasher& hasher) const {
    hasher.add(m_random.state());
    hasher.add(m_encounterRandom.state());
    hasher.add(m_encounterCount);
}

GameSnapshot MapScene::snapshot() const {
    GameSnapshot snapshot;
    snapshot.state = m_context.state;
    const auto& registry = m_world->registry();
    const auto& hero = registry.get<scene::GridPosition>(m_player);
    snapshot.mapId = m_world->map().id;
    snapshot.screen = m_context.screen.saved();
    snapshot.weather = m_context.weather.current();
    // Камера (M13c): прокрутка и масштаб — те, к которым она идёт.
    snapshot.camera.target = m_cameraTarget;
    if (m_cameraTarget == kCameraPoint) {
        snapshot.camera.pointX = m_cameraPointX;
        snapshot.camera.pointY = m_cameraPointY;
    }
    snapshot.camera.scrollX = m_camera.scrollTargetX();
    snapshot.camera.scrollY = m_camera.scrollTargetY();
    snapshot.camera.zoom = m_camera.targetZoom();
    // Слои параллакса — если команда «Параллакс» их изменила.
    {
        Parallax::Layers mapLayers{};
        const std::vector<data::ParallaxLayer>& defined = m_world->map().parallax;
        std::copy_n(defined.begin(), std::min(defined.size(), mapLayers.size()), mapLayers.begin());
        if (m_context.game.project.features.parallax && m_parallax.layers() != mapLayers) {
            snapshot.parallax = m_parallax.layers();
        }
    }
    snapshot.heroLight = m_context.heroLight; // фонарь героя (M13d)
    if (m_context.shaders != nullptr) {
        snapshot.shaders = m_context.shaders->saved(); // фильтры плагинов (M13e)
    }
    snapshot.heroMaterial = m_context.heroMaterial;
    snapshot.random = SavedRandom{m_random.state(), m_encounterRandom.state(), m_encounterCount}; // M16c
    snapshot.x = hero.x;
    snapshot.y = hero.y;
    snapshot.direction = hero.direction;
    const data::MapDef& map = m_world->map();
    for (std::size_t i = 0; i < m_events.size(); ++i) {
        const EventSlot& slot = m_events[i];
        const auto& grid = registry.get<scene::GridPosition>(slot.entity);
        SavedEvent& saved = snapshot.events.emplace_back();
        saved.id = map.events[i].id;
        saved.x = grid.x;
        saved.y = grid.y;
        // Направление до разговора, а не «лицом к герою».
        saved.direction = slot.prelockDirection.value_or(grid.direction);
        saved.routeDone = slot.pageRouteDone;
        saved.page = slot.page;
        saved.light = slot.commandLight;
        saved.material = slot.commandMaterial;
        if (const data::EventPage* page = activePageOf(i); page != nullptr) {
            // «Сквозь», которое включил или выключил шаг маршрута, — до смены страницы. Из маршрута страницы — часть
            // его состояния (после загрузки — только с тем же маршрутом), из команды — само по себе.
            if (const bool through = m_world->isThrough(slot.entity); through != page->through) {
                (slot.pageRouteThrough ? saved.routeThrough : saved.through) = through;
            }
            // По отпечатку после загрузки состояние маршрута узнаёт свою страницу.
            if (page->movement.type == data::MovementType::Route) {
                saved.routeHash = routeFingerprint(page->movement.route);
            }
        }
        // Маршрут страницы — идущий или прерванный маршрутом из команды. Последний шаг маршрута без повтора уже
        // начат — маршрут пройден: иначе после загрузки он шёл бы заново от своей последней клетки.
        const RouteRunner* pageRoute = nullptr;
        if (slot.route && !slot.route->forced) {
            pageRoute = &*slot.route;
        } else if (slot.suspendedRoute) {
            pageRoute = &*slot.suspendedRoute;
        }
        if (pageRoute != nullptr) {
            const bool atEnd = pageRoute->index >= pageRoute->route.steps.size();
            if (atEnd && !pageRoute->route.repeat) {
                saved.routeDone = true;
            } else {
                // Маршрут с повтором в конце идёт снова с первого шага (runRoute переходит к нему сам).
                saved.routeStep = atEnd ? 0 : static_cast<int>(pageRoute->index);
                // Шаг "wait" перед ним уже пройден, а его кадры ещё идут: без остатка после загрузки житель
                // шагал бы сразу.
                saved.routeWait = pageRoute->wait;
                // Скорость из шага "speed" — она держится и в следующих кругах маршрута с повтором.
                if (pageRoute->stepTicks != slot.stepTicks) {
                    saved.routeStepTicks = pageRoute->stepTicks;
                }
            }
        }
    }
    snapshot.audio = m_context.gameAudio.snapshot();
    return snapshot;
}

bool MapScene::canSnapshot() const noexcept {
    // Бой поверх карты: фоновое автосохранение (уход в фон на телефоне) записало бы боевые HP, состояния
    // и потраченные предметы, как будто бой уже был.
    return !m_interpreter.running() && !m_pendingTransfer && !m_transferring && !m_battleRunning;
}

bool MapScene::idle() const noexcept {
    return canSnapshot() && !m_messages.isOpen() && m_encounterStep < 0 && !m_encounterBattle && !m_screenOpen &&
           !m_covered && m_context.reservedCommonEvents.empty();
}

void MapScene::stop() {
    m_covered = true;
    m_inputContext.leave();
}

std::uint32_t MapScene::entityCount() const noexcept {
    const auto* entities = std::as_const(m_world->registry()).storage<scene::Entity>();
    return entities != nullptr ? static_cast<std::uint32_t>(entities->free_list()) : 0u;
}

std::string MapScene::statusText() const {
    const auto& grid = m_world->registry().get<scene::GridPosition>(m_player);
    return m_mapName + " (" + std::to_string(grid.x) + ", " + std::to_string(grid.y) + ")";
}

void MapScene::update() {
    updateMap();
    updateCamera();
    updateSoundSources(); // слушатель — центр камеры после её шага (M15b)
}

void MapScene::updateMap() {
    const data::Features& features = m_context.game.project.features;
    if (m_transferring) {
        return; // ждём затемнения: сцена вот-вот сменится
    }
    // Тон, вспышка, эффекты экрана и частицы идут и во время перехода к бою.
    m_context.screen.update();
    if (m_context.shaders != nullptr) {
        m_context.shaders->update(); // фильтры плагинов (M13e): появление, угасание, параметры
    }
    updateParticles();
    if (m_encounterStep >= 0) {
        updateEncounter(); // переход к бою: карта стоит
        return;
    }
    // Событие, которое шло в начале шага, забирает ввод на весь шаг: кнопка, закрывшая последнее
    // сообщение, не должна тут же начать разговор заново.
    const bool eventBusy = m_interpreter.running() || m_playerRoute.has_value();
    // Окно сообщения параллельного события — тоже: иначе ↑/↓ двигали и курсор выбора, и героя, а «действие»
    // отвечало и сразу начинало разговор. Оно забирает только ввод: клетку, на которую пришёл герой,
    // controlPlayer проверяет и при нём.
    const bool messageBusy = m_messages.busy();
    if (m_context.input.isTriggered(input::Action::Debug) && m_context.debugAllowed) {
        m_context.showDebug = !m_context.showDebug;
    }
    if (!eventBusy && !messageBusy) {
        if (m_context.input.isTriggered(input::Action::Menu) && !m_pendingTransfer) {
            if (!m_context.state.menuEnabled()) {
                RCCFRG_LOG_INFO("map", "Меню запрещено (menu-access)");
            } else if (m_context.screens != nullptr) {
                // Меню, открытое игроком, никто не ждёт.
                openMenu();
                m_screenOpen = false;
                return;
            }
        }
    }

    ++m_context.frame;
    m_context.state.addPlayFrame();
    // Часы игры (M13d) идут с шагом карты; пока открыто сообщение — стоят (в меню и бою карта не идёт вовсе). С
    // выключенным временем суток (M14b) часы стоят на начале игры.
    if (!m_messages.isOpen() && features.dayTime) {
        tickClock(m_context.state, m_context.game.database.system.time);
    }
    // Шаг карты — событие шины (обработчики frame плагинов); без подписчиков — без сборки события.
    if (core::events().hasSubscribers<FrameInfo>()) {
        const auto& grid = m_world->registry().get<scene::GridPosition>(m_player);
        core::events().publish(FrameInfo{m_context.frame, m_world->map().id, grid.x, grid.y});
    }

    m_world->beginStep();
    const bool playerWasMoving = m_world->isMoving(m_player);
    m_world->advanceMovement();

    if (m_context.messageView != nullptr) {
        m_context.messageView->update(m_messages);
    } else if (m_messages.isOpen()) {
        m_messages.answer(m_messages.request().hasChoices() ? 0 : -1);
    }
    m_interpreter.update();
    if (m_runningEvent && !m_interpreter.running()) {
        finishEvent();
    }
    updateParallel();
    refreshPages(false);
    if (!m_interpreter.running() && !m_pendingTransfer) {
        startReservedCommon();
    }
    if (!m_interpreter.running() && !m_pendingTransfer) {
        startAutorun();
    }
    updateMovement(m_interpreter.running());

    if (!eventBusy && !m_pendingTransfer && !m_interpreter.running()) {
        controlPlayer(playerWasMoving && !m_world->isMoving(m_player), messageBusy);
    }
    m_world->updateAnimations();
    playFootsteps();
    if (playerWasMoving && !m_world->isMoving(m_player)) {
        m_context.state.addStep();
        afterHeroStep();
    }
    if (m_pendingTransfer) {
        performTransfer();
    }
}

std::pair<float, float> MapScene::cameraTarget() const {
    const auto tile = static_cast<float>(m_world->tileSize());
    if (m_cameraTarget == kCameraPoint) {
        return {m_cameraPointX, m_cameraPointY};
    }
    scene::Entity entity = m_player;
    if (m_cameraTarget > 0) {
        if (const scene::Entity event = eventEntity(m_cameraTarget); event != scene::kNoEntity) {
            entity = event;
        }
    }
    // Середина клетки цели.
    const auto& motion = m_world->registry().get<scene::Motion>(entity);
    return {motion.x + tile / 2.0f, motion.y + tile / 2.0f};
}

void MapScene::jumpCamera() {
    const data::MapDef& map = m_world->map();
    m_camera.setBounds({m_world->pixelWidth(), m_world->pixelHeight(), map.loopsX(), map.loopsY()});
    const data::SystemDef::Camera& settings = m_context.game.database.system.camera;
    m_camera.setSmoothing(static_cast<float>(settings.smoothTime) / 1000.0f, static_cast<float>(settings.deadZone));
    const auto [x, y] = cameraTarget();
    m_camera.jumpTo(x, y);
    m_drawnWrapsX = m_camera.wrapsX();
    m_drawnWrapsY = m_camera.wrapsY();
}

void MapScene::updateCamera() {
    const auto [x, y] = cameraTarget();
    const std::int64_t wrapsX = m_camera.wrapsX();
    const std::int64_t wrapsY = m_camera.wrapsY();
    m_camera.update(x, y);
    if (m_camera.wrapsX() != wrapsX || m_camera.wrapsY() != wrapsY) {
        // Сценарии CI (M13c) проверяют по этой строке, что герой или прокрутка прошли через край.
        RCCFRG_LOG_DEBUG("game", "Камера прошла через край карты \"%s\": переходов по X %lld, по Y %lld",
                         m_world->map().id.c_str(), static_cast<long long>(m_camera.wrapsX()),
                         static_cast<long long>(m_camera.wrapsY()));
    }
}

void MapScene::draw(render::Renderer& renderer, double alpha) {
    const render::Viewport& viewport = renderer.viewport();
    const auto visibleWidth = static_cast<float>(viewport.visibleWidth);
    const auto visibleHeight = static_cast<float>(viewport.visibleHeight);
    const auto tile = static_cast<float>(m_world->tileSize());

    // Вид — от камеры (с интерполяцией между логическими шагами): масштаб, тряска, край мира.
    RectF view = m_camera.view(alpha, visibleWidth, visibleHeight);
    m_viewWidth = view.width; // для источников звука «только на экране» (M15b)
    m_viewHeight = view.height;
    float zoom = m_camera.zoom(alpha);
    // Переход к бою: вид сужается к герою — он остаётся на месте, мир вокруг приближается (множитель масштаба камеры).
    const float encounter = encounterZoom();
    if (encounter > 1.0f) {
        const auto& motion = m_world->registry().get<scene::Motion>(m_player);
        float heroX = motion.interpolatedX(alpha) + tile / 2.0f;
        float heroY = motion.interpolatedY(alpha) + tile / 2.0f;
        // Зацикленная карта: копия героя, ближайшая к середине вида.
        if (m_world->map().loopsX()) {
            heroX += m_world->pixelWidth() * std::round((view.x + view.width / 2.0f - heroX) / m_world->pixelWidth());
        }
        if (m_world->map().loopsY()) {
            heroY +=
                m_world->pixelHeight() * std::round((view.y + view.height / 2.0f - heroY) / m_world->pixelHeight());
        }
        view = {heroX - (heroX - view.x) / encounter, heroY - (heroY - view.y) / encounter, view.width / encounter,
                view.height / encounter};
        zoom *= encounter;
    }
    // Сетка привязки — пиксели промежуточной текстуры мира (или экрана в гладком режиме) при масштабе камеры.
    const double snapScale = renderer.worldSnapScale(static_cast<double>(zoom));
    // Камера стоит или держит цель точно (без сглаживания, прокрутки и смены масштаба) — вид на этой сетке: мир и
    // герой сдвигаются вместе ровными шагами, а при целом масштабе мир рисуется сразу на экран. Иначе вид дробный:
    // рендерер сводит мир со сдвигом на дробную часть — прокрутка плавная (M13c).
    if (m_camera.settled() ||
        (m_camera.smoothTime() <= 0.0f && !m_camera.scrolling() && !m_camera.zooming() && encounter <= 1.0f)) {
        view.x = render::snapToPixels(view.x, snapScale);
        view.y = render::snapToPixels(view.y, snapScale);
    }
    // Атлас пересобран (мастер-файл изменился, горячая перезагрузка): меши слоёв ссылались на прежние страницы.
    if (m_atlas.version() != m_atlasVersion) {
        buildTileLayers(renderer);
    }
    // Персонажи у видимой области (M7b) — один список на тени и на рисование. Зацикленная карта (M13c): персонаж у
    // края виден и в копии карты по ту сторону.
    const data::MapDef& map = m_world->map();
    const float mapWidth = m_world->pixelWidth();
    const float mapHeight = m_world->pixelHeight();
    const float margin = m_spriteMargin;
    const RectF area{view.x - margin, view.y - margin, view.width + 2.0f * margin, view.height + 2.0f * margin};
    const core::FrameVector<MapWorld::CharacterDraw> characters = m_world->charactersInDrawOrder(
        alpha, &area, render::worldCopies(area, mapWidth, mapHeight, map.loopsX(), map.loopsY()));
    // Освещение и тени (M13d): маска теней и карта освещения — в свои цели, до прохода мира.
    prepareLighting(renderer, view, alpha, snapScale, characters);
    if (!m_lightingLogged && m_lighting.enabled()) {
        // Первый кадр со светом на карте — для проверок: сколько источников и теней в кадре.
        m_lightingLogged = true;
        RCCFRG_LOG_DEBUG("game", "Первый кадр со светом \"%s\" в %s: источников %d, теней %d, источников с тенями %d",
                         m_world->map().id.c_str(), formatClock(m_context.state.clock()).c_str(),
                         m_lighting.lightsDrawn(), m_lighting.shadowsDrawn(), m_lighting.lightShadowsDrawn());
    }

    renderer.setWorldView(view);
    // Блок кадра шейдеров плагинов (M13e): время игры, час, окружение и солнце освещения карты.
    {
        const data::DayTimeDef& dayTime = m_context.game.database.system.time;
        renderer.setShaderFrame(shaderFrame(static_cast<double>(m_context.state.playFrames()) + alpha,
                                            clockHour(m_context.state.clock(), dayTime),
                                            m_lighting.enabled() ? &m_lighting.setup() : nullptr));
    }
    // Тон, гроза, вспышка и эффекты экрана — фильтры мира (без них мир рисуется сразу на экран), после них — фильтры
    // мира плагинов (M13e) по порядку плагинов.
    {
        const std::span<const render::ScreenFilter> engineFilters =
            m_context.screen.filters(snapScale, m_context.effectsQuality, m_context.weather.colorMatrix());
        m_worldFilters.assign(engineFilters.begin(), engineFilters.end());
        if (m_context.shaders != nullptr) {
            m_context.shaders->appendFilters(data::PluginShaderTarget::World, m_worldFilters);
        }
        renderer.setWorldFilters(m_worldFilters);
    }

    // Карта меньше экрана — камера в минусе, чанки и клетки за краем отсекаются. Зацикленная карта (M13c) — копиями со
    // сдвигом на её размер: только те, что задевает вид.
    const render::WorldCopies copies = render::worldCopies(view, mapWidth, mapHeight, map.loopsX(), map.loopsY());
    const auto forEachCopy = [&copies, mapWidth, mapHeight](const auto& draw) {
        for (int copyY = copies.firstY; copyY <= copies.lastY; ++copyY) {
            for (int copyX = copies.firstX; copyX <= copies.lastX; ++copyX) {
                draw(static_cast<float>(copyX) * mapWidth, static_cast<float>(copyY) * mapHeight);
            }
        }
    };
    const std::uint64_t time = m_world->time();
    // Параллакс (M13c): край вида без переходов камеры через край зацикленной карты — слой от них не прыгает.
    const ParallaxFrame parallax{view, static_cast<double>(view.x) + static_cast<double>(m_camera.wrapsX()) * mapWidth,
                                 static_cast<double>(view.y) + static_cast<double>(m_camera.wrapsY()) * mapHeight,
                                 static_cast<double>(time) + alpha, snapScale};
    m_parallax.draw(renderer, data::ParallaxPlace::Below, parallax);
    // Нижние слои; маска теней (M13d) — после них, перед персонажами и тенетайлами: тень не ложится на сам предмет и на
    // то, что выше.
    forEachCopy([&](float offsetX, float offsetY) {
        m_tiles.draw(renderer, view, false, time, -1, {.colorMul = {}, .offsetX = offsetX, .offsetY = offsetY});
    });
    m_lighting.applyShadows(renderer);
    drawCharacters(renderer, characters, alpha, snapScale);
    forEachCopy([&](float offsetX, float offsetY) {
        m_tiles.draw(renderer, view, true, time, -1, {.colorMul = {}, .offsetX = offsetX, .offsetY = offsetY});
    });
    m_parallax.draw(renderer, data::ParallaxPlace::Above, parallax);
    // Частицы — поверх всего мира (у копий карты — свои копии): привязанные к экрану — от левого верхнего угла вида.
    if (m_particles) {
        forEachCopy([&](float offsetX, float offsetY) {
            m_particles->draw(renderer, data::ParticleSpace::World, offsetX, offsetY);
        });
        m_particles->draw(renderer, data::ParticleSpace::Screen, view.x, view.y);
    }
    // Освещение (M13d) — после персонажей, верхних слоёв и частиц, до погоды.
    m_lighting.applyLight(renderer);
    // Погода — поверх частиц карты, тоже в мире: фильтры мира (тон, гроза) действуют и на неё; источники её не
    // освещают, окружение — да (ночью капли тёмные). Камера перешла через край зацикленной карты — вид перенесён на
    // размер карты, частицы погоды на экране остаются на месте.
    if (m_camera.wrapsX() != m_drawnWrapsX || m_camera.wrapsY() != m_drawnWrapsY) {
        m_context.weather.shiftView(-static_cast<float>(m_camera.wrapsX() - m_drawnWrapsX) * m_world->pixelWidth(),
                                    -static_cast<float>(m_camera.wrapsY() - m_drawnWrapsY) * m_world->pixelHeight());
        m_drawnWrapsX = m_camera.wrapsX();
        m_drawnWrapsY = m_camera.wrapsY();
    }
    render::Color weatherTint{};
    if (m_lighting.enabled()) {
        const render::Color& ambient = m_lighting.setup().ambient;
        weatherTint = {std::min(ambient.r, 1.0f), std::min(ambient.g, 1.0f), std::min(ambient.b, 1.0f), 1.0f};
    }
    m_context.weather.draw(renderer, view, weatherTint);

    renderer.beginUi();
    drawUi(renderer, alpha);
}

int MapScene::pieceSprites(const ShadowtilePiece& piece, std::array<PieceSprite, 4>& out) const {
    const data::TableTile* tileDef = m_world->tileTable().tile(piece.tile);
    return tileDef == nullptr ? 0
                              : gameplay::pieceSprites(m_atlas->atlas, *tileDef, piece, m_world->time(),
                                                       static_cast<float>(m_world->tileSize()), out);
}

std::uint64_t MapScene::ownerOf(scene::Entity entity) {
    return entityOwner(static_cast<std::uint32_t>(entt::to_integral(entity)));
}

void MapScene::prepareLighting(render::Renderer& renderer, const RectF& view, double alpha, double scale,
                               std::span<const MapWorld::CharacterDraw> characters) {
    const data::MapDef& map = m_world->map();
    const std::uint64_t time = m_world->time();
    // Возможность «Свет и тени» выключена (M14b) — как режим «нет».
    if (map.lighting.mode == data::LightingMode::None || !m_context.game.project.features.lighting) {
        m_lighting.beginFrame({}, view, 0.0, time); // режим «нет»: ни целей, ни проходов
        return;
    }
    const data::DayTimeDef& dayTime = m_context.game.database.system.time;
    m_lighting.beginFrame(lightingSetup(map.lighting, dayTime, clockHour(m_context.state.clock(), dayTime)), view,
                          (static_cast<double>(time) + alpha) / 60.0, time);
    const scene::World& registry = m_world->registry();
    const auto tile = static_cast<float>(m_world->tileSize());
    const float half = tile / 2.0f;
    const float mapWidth = m_world->pixelWidth();
    const float mapHeight = m_world->pixelHeight();
    const render::WorldCopies copies =
        render::worldCopies(m_lighting.targetView(), mapWidth, mapHeight, map.loopsX(), map.loopsY());
    // Источник — во всех копиях зацикленной карты (вне вида addLight пропускает).
    const auto addLight = [&](const data::LightSource& light, float x, float y, std::uint32_t seed,
                              std::uint64_t owner) {
        for (int copyY = copies.firstY; copyY <= copies.lastY; ++copyY) {
            for (int copyX = copies.firstX; copyX <= copies.lastX; ++copyX) {
                m_lighting.addLight(light, x + static_cast<float>(copyX) * mapWidth,
                                    y + static_cast<float>(copyY) * mapHeight, seed, owner);
            }
        }
    };
    m_lighting.addTileLights(copies, mapWidth, mapHeight);
    if (m_litEventsDirty) {
        m_litEvents.clear();
        for (std::size_t i = 0; i < m_events.size(); ++i) {
            if (eventLight(i) != nullptr) {
                m_litEvents.push_back(i);
            }
        }
        m_litEventsDirty = false;
    }
    for (const std::size_t index : m_litEvents) {
        if (const data::LightSource* light = eventLight(index)) {
            const auto& motion = registry.get<scene::Motion>(m_events[index].entity);
            addLight(*light, motion.interpolatedX(alpha) + half, motion.interpolatedY(alpha) + half,
                     static_cast<std::uint32_t>(map.events[index].id) * 2654435761u, ownerOf(m_events[index].entity));
        }
    }
    if (m_context.heroLight) {
        const auto& motion = registry.get<scene::Motion>(m_player);
        addLight(*m_context.heroLight, motion.interpolatedX(alpha) + half, motion.interpolatedY(alpha) + half,
                 0x9e3779b9u, ownerOf(m_player));
    }
    for (const PluginLight& light : m_pluginLights) {
        addLight(light.light, light.x, light.y, static_cast<std::uint32_t>(light.id) * 40503u, 0);
    }

    // Тени персонажей и тайловых событий с флажком и частей тенетайлов — то же место, что при рисовании
    // (drawCharacters). Клетка автотайла с тенью — силуэт на четвертинку, пятно — одно.
    std::array<PieceSprite, 4> sprites;
    for (const MapWorld::CharacterDraw& draw : characters) {
        if (draw.piece >= 0) {
            const ShadowtilePiece& piece = m_world->shadowtiles()[static_cast<std::size_t>(draw.piece)];
            const int count = piece.shadow ? pieceSprites(piece, sprites) : 0;
            for (int i = 0; i < count; ++i) {
                const PieceSprite& sprite = sprites[static_cast<std::size_t>(i)];
                const auto width = static_cast<float>(std::max(sprite.texture->width, 1));
                const auto height = static_cast<float>(std::max(sprite.texture->height, 1));
                m_lighting.addShadowtileShadow(*sprite.texture,
                                               {sprite.target.x + draw.offsetX, sprite.target.y + draw.offsetY,
                                                sprite.target.width, sprite.target.height},
                                               {sprite.source.x / width, sprite.source.y / height,
                                                sprite.source.width / width, sprite.source.height / height},
                                               piece, draw.offsetX, draw.offsetY, i == 0);
            }
            continue;
        }
        const auto& graphic = registry.get<CharacterGraphic>(draw.entity);
        if (!graphic.shadow) {
            continue;
        }
        const auto& motion = registry.get<scene::Motion>(draw.entity);
        if (graphic.sheet == nullptr) {
            const data::TableTile* tileDef = m_world->tileTable().tile(graphic.tile);
            const int cell = tileDef == nullptr ? -1 : tileDef->frameCell(tileDef->frameAt(time));
            const TileAtlas& atlas = m_atlas->atlas;
            const int page = atlas.pageOf(cell);
            if (page < 0) {
                continue;
            }
            const render::Texture& texture = atlas.pages[static_cast<std::size_t>(page)];
            const RectF source = atlas.cellRect(cell);
            const auto width = static_cast<float>(std::max(texture.width, 1));
            const auto height = static_cast<float>(std::max(texture.height, 1));
            m_lighting.addTileShadow(
                texture,
                {render::snapToPixels(motion.interpolatedX(alpha) + draw.offsetX, scale),
                 render::snapToPixels(motion.interpolatedY(alpha) + draw.offsetY, scale), tile, tile},
                {source.x / width, source.y / height, source.width / width, source.height / height},
                ownerOf(draw.entity));
            continue;
        }
        const data::CharacterSheetDef& sheet = graphic.sheet->def;
        const auto& grid = registry.get<scene::GridPosition>(draw.entity);
        const float groundX = motion.interpolatedX(alpha) + draw.offsetX + half;
        const float groundY = motion.interpolatedY(alpha) + draw.offsetY + tile;
        const float left = render::snapToPixels(groundX - static_cast<float>(sheet.anchorX), scale);
        const float top = render::snapToPixels(groundY - static_cast<float>(sheet.anchorY), scale);
        const anim::FrameRect frame = anim::characterFrame(sheet, grid.direction, graphic.clip.frame());
        const render::Texture& texture = graphic.sheet->texture();
        const auto width = static_cast<float>(std::max(texture.width, 1));
        const auto height = static_cast<float>(std::max(texture.height, 1));
        m_lighting.addCharacterShadow(
            texture, {left, top, static_cast<float>(frame.width), static_cast<float>(frame.height)},
            {static_cast<float>(frame.x) / width, static_cast<float>(frame.y) / height,
             static_cast<float>(frame.width) / width, static_cast<float>(frame.height) / height},
            groundX, groundY, ownerOf(draw.entity));
    }

    m_lighting.render(renderer, m_context.resources.defaultTexture(render::DefaultTexture::Light),
                      m_context.resources.defaultTexture(render::DefaultTexture::SoftDot),
                      lightingDivisor(m_context.effectsQuality),
                      m_context.effectsQuality == data::EffectsQuality::High);
}

void MapScene::buildTileLayers(render::Renderer& renderer) {
    m_atlasVersion = m_atlas.version();
    m_tiles.build(renderer, m_atlas->atlas, m_world->map(), m_world->tileTable(),
                  static_cast<float>(m_world->tileSize()));
    RCCFRG_LOG_INFO("game", "Тайлы карты: чанков %d, анимированных клеток %zu", m_tiles.meshCount(),
                    m_tiles.animatedCount());
}

void MapScene::drawCharacters(render::Renderer& renderer, std::span<const MapWorld::CharacterDraw> characters,
                              double alpha, double scale) {
    const scene::World& registry = m_world->registry();
    const auto tile = static_cast<float>(m_world->tileSize());
    std::array<PieceSprite, 4> sprites;
    for (const MapWorld::CharacterDraw& draw : characters) {
        if (draw.piece >= 0) {
            // Часть тенетайла (доработка M13d), анитайл или клетка автотайла с тенью — по линии ног среди персонажей.
            const ShadowtilePiece& piece = m_world->shadowtiles()[static_cast<std::size_t>(draw.piece)];
            const int count = pieceSprites(piece, sprites);
            for (int i = 0; i < count; ++i) {
                const PieceSprite& sprite = sprites[static_cast<std::size_t>(i)];
                renderer.drawSprite(*sprite.texture, sprite.source,
                                    {sprite.target.x + draw.offsetX, sprite.target.y + draw.offsetY,
                                     sprite.target.width, sprite.target.height});
            }
            continue;
        }
        const scene::Entity entity = draw.entity;
        const auto& graphic = registry.get<CharacterGraphic>(entity);
        const auto& motion = registry.get<scene::Motion>(entity);
        const auto& grid = registry.get<scene::GridPosition>(entity);
        if (graphic.sheet == nullptr) {
            // Тайл в клетке события (анитайл — с анимацией, как на карте).
            const data::TableTile* tileDef = m_world->tileTable().tile(graphic.tile);
            const int cell = tileDef == nullptr ? -1 : tileDef->frameCell(tileDef->frameAt(m_world->time()));
            const TileAtlas& atlas = m_atlas->atlas;
            const int page = atlas.pageOf(cell);
            if (page < 0) {
                continue;
            }
            const float left = render::snapToPixels(motion.interpolatedX(alpha) + draw.offsetX, scale);
            const float top = render::snapToPixels(motion.interpolatedY(alpha) + draw.offsetY, scale);
            const RectF target{left, top, tile, tile};
            if (const auto* material = registry.try_get<PluginShaders::MaterialRef>(entity);
                material != nullptr && m_context.shaders != nullptr &&
                m_context.shaders->materialParams(*material, m_materialShader, m_materialParams)) {
                renderer.drawMaterial(atlas.pages[static_cast<std::size_t>(page)], atlas.cellRect(cell), target, {},
                                      m_materialShader, m_materialParams);
                continue;
            }
            renderer.drawSprite(atlas.pages[static_cast<std::size_t>(page)], atlas.cellRect(cell), target);
            continue;
        }
        const data::CharacterSheetDef& sheet = graphic.sheet->def;

        // Точка на земле — середина нижнего края клетки; в ней стоит якорь кадра.
        const float groundX = motion.interpolatedX(alpha) + draw.offsetX + tile / 2.0f;
        const float groundY = motion.interpolatedY(alpha) + draw.offsetY + tile;
        // Привязка к сетке физических пикселей: пиксель-арт не «дрожит» при движении.
        const float left = render::snapToPixels(groundX - static_cast<float>(sheet.anchorX), scale);
        const float top = render::snapToPixels(groundY - static_cast<float>(sheet.anchorY), scale);
        const anim::FrameRect frame = anim::characterFrame(sheet, grid.direction, graphic.clip.frame());
        const RectF target{left, top, static_cast<float>(frame.width), static_cast<float>(frame.height)};
        // Материал плагина (M13e): кадр — своим шейдером; не готов или с ошибкой — обычный спрайт.
        if (const auto* material = registry.try_get<PluginShaders::MaterialRef>(entity);
            material != nullptr && m_context.shaders != nullptr &&
            m_context.shaders->materialParams(*material, m_materialShader, m_materialParams)) {
            renderer.drawMaterial(graphic.sheet->texture(), toRect(frame), target, {}, m_materialShader,
                                  m_materialParams);
            continue;
        }
        renderer.drawSprite(graphic.sheet->texture(), toRect(frame), target);
    }
}

// ---------------------------------------------------------------------------------------------
// Интерфейс: координаты — физические пиксели области вывода, размеры задаются в логических
// пикселях и умножаются на масштаб, поэтому текст чёткий и одного видимого размера на любом экране.

void MapScene::drawUi(render::Renderer& renderer, double alpha) {
    if (m_context.showDebug) {
        drawSafeArea(renderer);
    }
    if (!m_covered) {
        drawMapBanner(renderer);
    }
    // Под меню и магазином окно сообщений не рисуется: карта стоит, и закрывающееся окно
    // замерло бы на экране.
    if (m_context.messageView != nullptr && !m_covered) {
        m_context.messageView->draw(renderer, m_messages, alpha);
    }
    if (m_context.showDebug) {
        drawDebugPanel(renderer);
    }
    if (m_covered) {
        return; // сверху меню или магазин
    }
    drawEncounter(renderer);
}

void MapScene::drawMapBanner(render::Renderer& renderer) {
    if (m_context.text == nullptr || m_mapName.empty()) {
        return;
    }
    // Название карты при входе: появляется за 0,3 с, держится 2,5 с, гаснет за 0,5 с.
    constexpr double kFadeIn = 18.0;
    constexpr double kHoldEnd = 168.0;
    constexpr double kFadeOutEnd = 198.0;
    const auto time = static_cast<double>(m_world->time());
    if (time >= kFadeOutEnd) {
        return;
    }
    double opacity = 1.0;
    if (time < kFadeIn) {
        opacity = time / kFadeIn;
    } else if (time > kHoldEnd) {
        opacity = (kFadeOutEnd - time) / (kFadeOutEnd - kHoldEnd);
    }
    const auto alpha = static_cast<float>(opacity);
    // Выплывает с увеличением (M13e): за 0,4 с от 0,6 до своего размера — SDF-текстом, буквы чёткие на всём пути.
    constexpr double kZoomFrames = 24.0;
    const double zoomLeft = std::max(0.0, 1.0 - time / kZoomFrames);
    const auto zoom = static_cast<float>(1.0 - 0.4 * zoomLeft * zoomLeft);

    const render::Viewport& viewport = renderer.viewport();
    const double scale = viewport.scale;
    const auto px = [scale](double logical) { return static_cast<float>(std::round(logical * scale)); };
    const float centerX = static_cast<float>(viewport.output.width) / 2.0f;
    // Верх безопасной области + отступ.
    const float top = px((viewport.visibleHeight - kSafeHeight) / 2.0 + 28.0);

    render::TextStyle style;
    style.pixelSize = render::TextRenderer::pixelSizeFor(30.0f, scale);
    style.align = render::TextAlign::Center;
    style.color = {1.0f, 1.0f, 1.0f, alpha};
    style.shadow = true;
    style.shadowColor = {0.0f, 0.0f, 0.0f, 0.5f * alpha};
    // Обводка (M13b): название читается и на светлом мире.
    style.outline = render::TextRenderer::outlineFor(m_context.titleOutlineWidth, scale);
    style.outlineColor = m_context.titleOutline;
    style.outlineColor.a *= alpha;
    style.sdf = true;
    style.scale = zoom;
    const render::TextSize size = m_context.text->measure(m_mapName, style.pixelSize);

    const float padX = px(28.0);
    const float padY = px(10.0);
    const RectF plate{std::round(centerX - size.width / 2.0f - padX), top, std::round(size.width + padX * 2.0f),
                      std::round(size.height + padY * 2.0f)};
    // Плашка растёт вместе с надписью — вокруг общей середины.
    const auto zoomed = [&](const RectF& rect) {
        const float middleX = plate.x + plate.width / 2.0f;
        const float middleY = plate.y + plate.height / 2.0f;
        return RectF{middleX + (rect.x - middleX) * zoom, middleY + (rect.y - middleY) * zoom, rect.width * zoom,
                     rect.height * zoom};
    };
    renderer.drawRect(zoomed(plate), {0.08f, 0.1f, 0.14f, 0.6f * alpha});
    const float line = std::max(1.0f, px(2.0));
    const render::Color accent{1.0f, 0.86f, 0.3f, 0.9f * alpha};
    renderer.drawRect(zoomed({plate.x + padX / 2.0f, plate.y + plate.height - line * 2.0f, plate.width - padX, line}),
                      accent);
    m_context.text->draw(m_mapName, centerX, top + padY, style);
}

void MapScene::drawSafeArea(render::Renderer& renderer) {
    const render::Viewport& viewport = renderer.viewport();
    const double scale = viewport.scale;
    const auto px = [scale](double logical) { return static_cast<float>(std::round(logical * scale)); };
    const auto outW = static_cast<float>(viewport.output.width);
    const auto outH = static_cast<float>(viewport.output.height);
    const float x = px((viewport.visibleWidth - kSafeWidth) / 2.0);
    const float y = px((viewport.visibleHeight - kSafeHeight) / 2.0);
    const float w = px(kSafeWidth);
    const float h = px(kSafeHeight);

    // Затемнение того, что видно сверх безопасной области.
    const render::Color outside{0.0f, 0.0f, 0.0f, 0.25f};
    renderer.drawRect({0.0f, 0.0f, outW, y}, outside);
    renderer.drawRect({0.0f, y + h, outW, outH - y - h}, outside);
    renderer.drawRect({0.0f, y, x, h}, outside);
    renderer.drawRect({x + w, y, outW - x - w, h}, outside);

    const float thickness = std::max(2.0f, px(3.0));
    const render::Color frameColor{1.0f, 0.86f, 0.3f, 0.85f};
    renderer.drawRect({x, y, w, thickness}, frameColor);
    renderer.drawRect({x, y + h - thickness, w, thickness}, frameColor);
    renderer.drawRect({x, y, thickness, h}, frameColor);
    renderer.drawRect({x + w - thickness, y, thickness, h}, frameColor);

    if (m_context.text != nullptr) {
        render::TextStyle style;
        style.pixelSize = render::TextRenderer::pixelSizeFor(16.0f, scale);
        style.align = render::TextAlign::Right;
        style.color = frameColor;
        style.shadow = true;
        const std::string_view label = "Безопасная область 1280×720 лп";
        const render::TextSize size = m_context.text->measure(label, style.pixelSize);
        const float pad = px(6.0);
        const float right = x + w - thickness - px(8.0);
        const float bottom = y + h - thickness - px(8.0);
        renderer.drawRect({std::round(right - size.width - pad * 2.0f), std::round(bottom - size.height - pad * 2.0f),
                           std::round(size.width + pad * 2.0f), std::round(size.height + pad * 2.0f)},
                          {0.05f, 0.06f, 0.09f, 0.6f});
        m_context.text->draw(label, right - pad, bottom - pad - size.height, style);
    }
}

void MapScene::drawDebugPanel(render::Renderer& renderer) {
    if (m_context.text == nullptr || m_context.debugText.empty()) {
        return;
    }
    const render::Viewport& viewport = renderer.viewport();
    const double scale = viewport.scale;
    const auto px = [scale](double logical) { return static_cast<float>(std::round(logical * scale)); };

    render::TextStyle style;
    style.pixelSize = render::TextRenderer::pixelSizeFor(16.0f, scale);
    style.color = {0.95f, 0.97f, 1.0f, 1.0f};
    const render::TextSize size = m_context.text->measure(m_context.debugText, style.pixelSize);
    const float pad = px(10.0);
    // Под строками — график кадров за 2 с по фазам (профайлер), если он считает.
    const bool graph = !core::profiler().history().empty();
    const float graphWidth = std::max(std::round(size.width), px(360.0));
    const float graphHeight = graph ? px(72.0) : 0.0f;
    const float legendHeight = graph ? std::round(static_cast<float>(style.pixelSize) * 1.4f) : 0.0f;
    const float panelWidth = graph ? graphWidth : std::round(size.width);
    const float panelHeight = std::round(size.height) + (graph ? pad + graphHeight + pad + legendHeight : 0.0f);
    // Левый верхний угол безопасной области — панель видна на любом экране; с кнопкой «≡» экранного
    // геймпада — правее неё.
    float x = px((viewport.visibleWidth - kSafeWidth) / 2.0 + 16.0);
    if (const std::optional<RectF>& button = m_context.menuButton; button && button->y < px(kSafeHeight / 2.0)) {
        x = std::max(x, button->x + button->width + px(12.0));
    }
    const float y = px((viewport.visibleHeight - kSafeHeight) / 2.0 + 16.0);
    renderer.drawRect({x, y, panelWidth + pad * 2.0f, panelHeight + pad * 2.0f}, {0.05f, 0.06f, 0.09f, 0.75f});
    m_context.text->draw(m_context.debugText, x + pad, y + pad, style);
    if (!graph) {
        return;
    }
    const float graphY = y + pad + std::round(size.height) + pad;
    drawProfileGraph(renderer, x + pad, graphY, graphWidth, graphHeight, scale);
    // Подписи фаз их цветами.
    render::TextStyle legend = style;
    float legendX = x + pad;
    const float legendY = graphY + graphHeight + pad;
    const float square = std::round(static_cast<float>(style.pixelSize) * 0.6f);
    for (std::size_t i = 0; i <= core::kProfilePhaseCount; ++i) {
        const bool other = i == core::kProfilePhaseCount;
        const std::uint32_t rgb =
            other ? core::kProfileOtherColor : core::profilePhaseColor(static_cast<core::ProfilePhase>(i));
        const render::Color color = render::Color::rgba8(
            static_cast<int>(rgb >> 16), static_cast<int>((rgb >> 8) & 0xff), static_cast<int>(rgb & 0xff));
        const std::string_view label =
            other ? std::string_view("прочее") : core::profilePhaseLabel(static_cast<core::ProfilePhase>(i));
        renderer.drawRect({legendX, legendY + std::round((legendHeight - square) / 2.0f), square, square}, color);
        legendX += square + px(4.0);
        legend.color = {0.85f, 0.88f, 0.92f, 1.0f};
        m_context.text->draw(label, legendX, legendY, legend);
        legendX += std::round(m_context.text->measure(label, legend.pixelSize).width) + px(10.0);
    }
}

void MapScene::drawProfileGraph(render::Renderer& renderer, float x, float y, float width, float height, double scale) {
    const auto& history = core::profiler().history();
    // Высота графика — 33,3 мс (два кадра при 60 в секунду); линия — 16,7 мс. Дольше — столбик до верха, красный.
    constexpr float kTopMs = 1000.0f / 30.0f;
    renderer.drawRect({x, y, width, height}, {0.0f, 0.0f, 0.0f, 0.35f});
    const float barWidth = width / static_cast<float>(core::Profiler::kHistoryFrames);
    const float start = x + width - barWidth * static_cast<float>(history.size()); // новые кадры — справа
    const auto colorOf = [](std::uint32_t rgb) {
        return render::Color::rgba8(static_cast<int>(rgb >> 16), static_cast<int>((rgb >> 8) & 0xff),
                                    static_cast<int>(rgb & 0xff));
    };
    std::size_t index = 0;
    for (const core::FrameSample& sample : history) {
        const float left = std::round(start + barWidth * static_cast<float>(index));
        const float right = std::round(start + barWidth * static_cast<float>(index + 1));
        ++index;
        const float barW = std::max(1.0f, right - left - (barWidth >= 3.0f ? 1.0f : 0.0f));
        float bottom = y + height;
        float phases = 0.0f;
        const auto stack = [&](float ms, render::Color color) {
            const float h = std::min(bottom - y, ms / kTopMs * height);
            if (h > 0.0f) {
                renderer.drawRect({left, bottom - h, barW, h}, color);
                bottom -= h;
            }
        };
        for (std::size_t phase = 0; phase < core::kProfilePhaseCount; ++phase) {
            stack(sample.phaseMs[phase], colorOf(core::profilePhaseColor(static_cast<core::ProfilePhase>(phase))));
            phases += sample.phaseMs[phase];
        }
        stack(std::max(0.0f, sample.totalMs - phases), colorOf(core::kProfileOtherColor));
        if (sample.totalMs > kTopMs) {
            renderer.drawRect({left, y, barW, std::max(1.0f, std::round(static_cast<float>(2.0 * scale)))},
                              {0.95f, 0.3f, 0.25f, 1.0f});
        }
    }
    const float line = std::max(1.0f, std::round(static_cast<float>(scale)));
    renderer.drawRect({x, std::round(y + height / 2.0f), width, line}, {1.0f, 1.0f, 1.0f, 0.45f});
}

bool MapScene::acceptsMenu() const {
    return m_context.screens != nullptr && m_context.state.menuEnabled() && !m_interpreter.running() &&
           !m_messages.isOpen() && !m_transferring && !m_pendingTransfer && m_encounterStep < 0;
}

} // namespace rccfrg::gameplay
