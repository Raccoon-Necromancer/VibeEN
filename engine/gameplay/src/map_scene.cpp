#include <rccfrg/gameplay/map_scene.hpp>

#include <rccfrg/anim/sprite_sheet.hpp>
#include <rccfrg/audio/audio.hpp>
#include <rccfrg/core/log.hpp>
#include <rccfrg/core/profiler.hpp>

#include <algorithm>
#include <cmath>
#include <utility>

namespace rccfrg::gameplay {

namespace {

using render::RectF;

constexpr float kSafeWidth = 1280.0f;
constexpr float kSafeHeight = 720.0f;

RectF toRect(const anim::FrameRect& rect) {
    return {static_cast<float>(rect.x), static_cast<float>(rect.y), static_cast<float>(rect.width),
            static_cast<float>(rect.height)};
}

} // namespace

data::LoadResult<std::unique_ptr<MapScene>> MapScene::create(MapContext& context, const Start& start) {
    using Result = data::LoadResult<std::unique_ptr<MapScene>>;
    const core::ScopedTiming timing("map-load");
    const GameData& game = context.game;
    ResourceCache& resources = context.resources;

    auto map = loadMap(game, start.mapId);
    if (!map) {
        return Result::failure(map.error);
    }
    const data::TilesetDef& tileset = *game.tilesets.find(map.value->tileset);

    auto tilesetTexture = resources.texture(tileset.image);
    if (!tilesetTexture) {
        return Result::failure(tilesetTexture.error);
    }
    const int step = tileset.tileSize + tileset.spacing;
    const int needWidth = tileset.margin * 2 + tileset.columns * step - tileset.spacing;
    const int needHeight = tileset.margin * 2 + tileset.rows * step - tileset.spacing;
    if (tilesetTexture.value->width < needWidth || tilesetTexture.value->height < needHeight) {
        return Result::failure(game.paths.resolve(tileset.image) + ": для тайлсета \"" + tileset.id + "\" (" +
                               std::to_string(tileset.columns) + "×" + std::to_string(tileset.rows) +
                               " тайлов) изображение должно быть не меньше " + std::to_string(needWidth) + "×" +
                               std::to_string(needHeight));
    }

    if (!map.value->contains(start.x, start.y)) {
        return Result::failure("Стартовая клетка (" + std::to_string(start.x) + ", " + std::to_string(start.y) +
                               ") за пределами карты \"" + start.mapId + "\"");
    }

    // Листы персонажей всех страниц грузятся сразу: смена страницы не обращается к диску.
    std::map<std::string, const CharacterSheet*, std::less<>> sheets;
    for (const data::MapEventDef& event : map.value->events) {
        for (const data::EventPage& page : event.pages) {
            const std::string& name = page.graphic.sheet;
            if (name.empty() || sheets.contains(name)) {
                continue;
            }
            auto loaded = resources.characterSheet(name);
            if (!loaded) {
                return Result::failure(loaded.error);
            }
            sheets.emplace(name, *loaded.value);
        }
    }

    auto world = std::make_unique<MapWorld>(std::move(*map.value), tileset);

    auto playerSheet = resources.characterSheet(game.project.playerSheet);
    if (!playerSheet) {
        return Result::failure(playerSheet.error);
    }
    if (world->collision().grid().blockedSides({start.x, start.y}) == physics::kAllSides) {
        RCCFRG_LOG_WARN("game", "Стартовая клетка (%d, %d) непроходима", start.x, start.y);
    }

    std::string mapName = game.text(world->map().name);
    auto scene =
        std::unique_ptr<MapScene>(new MapScene(context, std::move(world), *tilesetTexture.value, std::move(mapName)));
    scene->m_sheets = std::move(sheets);
    // Якорь кадра — внутри кадра: спрайт выходит за клетку не дальше размера кадра.
    const auto widenMargin = [&scene](const CharacterSheet& sheet) {
        scene->m_spriteMargin = std::max({scene->m_spriteMargin, static_cast<float>(sheet.def.frameWidth),
                                          static_cast<float>(sheet.def.frameHeight)});
    };
    scene->m_spriteMargin = static_cast<float>(scene->m_world->tileSize());
    widenMargin(**playerSheet.value);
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
        {start.x, start.y, start.direction, *playerSheet.value, data::EventPriority::Same, false, 0});
    sceneWorld.registry().emplace<PlayerTag>(scene->m_player);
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
        }
        scene->m_restoredMusic = start.restore->music;
    }
    scene->buildTileLayers(resources.renderer());

    // Параллельные общие события живут вместе с картой.
    for (const auto& [id, common] : game.commonEvents) {
        if (common.trigger == data::CommonTrigger::Parallel) {
            CommonRunner runner;
            runner.def = &common;
            runner.interpreter = std::make_unique<EventInterpreter>(
                context.state, scene->m_messages, static_cast<EventHost*>(scene.get()), &game.database);
            scene->m_commonParallel.push_back(std::move(runner));
        }
    }

    // Зерно встреч — от ID карты и числа шагов (FNV-1a: одинаково на всех платформах).
    std::uint32_t seed = 2166136261u;
    for (const char c : sceneWorld.map().id) {
        seed = (seed ^ static_cast<std::uint8_t>(c)) * 16777619u;
    }
    scene->m_encounterRandom = core::Random(seed ^ static_cast<std::uint32_t>(context.state.steps()));

    RCCFRG_LOG_INFO("game", "Карта \"%s\" %d×%d, событий: %zu", sceneWorld.map().id.c_str(), sceneWorld.map().width,
                    sceneWorld.map().height, sceneWorld.map().events.size());
    return Result::success(std::move(scene));
}

MapScene::MapScene(MapContext& context, std::unique_ptr<MapWorld> world, render::Texture tileset, std::string mapName)
    : m_context(context), m_world(std::move(world)), m_tilesetTexture(tileset), m_mapName(std::move(mapName)),
      m_interpreter(context.state, m_messages, this, &context.game.database) {}

void MapScene::start() {
    m_covered = false;
    m_battleRunning = m_encounterBattle != nullptr || m_encounterStep >= 0; // вернулись — бой закончен
    if (m_entered) {
        // Возврат из меню или магазина: событие, которое его открыло, идёт дальше; тап, закрывший
        // экран, не ведёт героя.
        m_screenOpen = false;
        m_pointerBlocked = true;
        // После боя музыка карты продолжается с того места, где её прервал бой.
        if (m_mapMusic && m_context.audio != nullptr) {
            m_context.audio->resumeMusic(*m_mapMusic, 1.0f);
        }
        m_mapMusic.reset();
        return;
    }
    m_entered = true;
    if (m_context.plugins != nullptr) {
        m_context.plugins->onMapEnter(m_world->map().id);
    }
    // Музыка карты: если у карты её нет, продолжает играть прежняя. После загрузки — та, что
    // играла при сохранении.
    const std::string music = m_restoredMusic.value_or(m_world->map().music);
    if (m_restoredMusic || !music.empty()) {
        m_context.music = music;
        if (m_context.audio != nullptr) {
            if (music.empty()) {
                m_context.audio->stopMusic(1.0f);
            } else {
                m_context.audio->playMusic(m_context.game.paths.resolve(music));
            }
        }
    }
    if (m_autosaveOnEnter && m_context.autosave) {
        m_context.autosave(*this);
    }
}

GameSnapshot MapScene::snapshot() const {
    GameSnapshot snapshot;
    snapshot.state = m_context.state;
    const auto& registry = m_world->registry();
    const auto& hero = registry.get<scene::GridPosition>(m_player);
    snapshot.mapId = m_world->map().id;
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
    snapshot.music = m_context.music;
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
    if (m_transferring) {
        return; // ждём затемнения: сцена вот-вот сменится
    }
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
    if (m_context.input.isTriggered(input::Action::Debug)) {
        m_context.showDebug = !m_context.showDebug;
    }
    if (!eventBusy && !messageBusy) {
        if (m_haveView && buttonTapped(debugButtonRect(m_lastViewport)) && m_context.debugButton) {
            m_context.showDebug = !m_context.showDebug;
            m_pointerBlocked = true; // тап по кнопке не ведёт героя
        }
        const bool menuTapped = m_haveView && menuButtonVisible() && buttonTapped(menuButtonRect(m_lastViewport));
        if (menuTapped) {
            m_pointerBlocked = true;
        }
        if ((m_context.input.isTriggered(input::Action::Menu) || menuTapped) && !m_pendingTransfer) {
            if (!m_context.state.menuEnabled()) {
                RCCFRG_LOG_INFO("map", "Меню запрещено (menu-access)");
            } else if (m_context.screens != nullptr) {
                m_walk.reset();
                // Меню, открытое игроком, никто не ждёт.
                openMenu();
                m_screenOpen = false;
                return;
            }
        }
    }

    ++m_context.frame;
    m_context.state.addPlayFrame();
    if (m_context.plugins != nullptr) {
        const auto& grid = m_world->registry().get<scene::GridPosition>(m_player);
        m_context.plugins->onFrame({m_context.frame, m_world->map().id, grid.x, grid.y});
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

    if (eventBusy || m_pendingTransfer) {
        m_pointerBlocked = m_pointerBlocked || m_context.input.pointer().pressed;
        m_walk.reset();
    } else if (!m_interpreter.running()) {
        controlPlayer(playerWasMoving && !m_world->isMoving(m_player), messageBusy);
    }
    m_world->updateAnimations();
    if (playerWasMoving && !m_world->isMoving(m_player)) {
        m_context.state.addStep();
        afterHeroStep();
    }
    if (m_flash > 0) {
        --m_flash;
    }

    if (m_pendingTransfer) {
        performTransfer();
    }
}

void MapScene::draw(render::Renderer& renderer, double alpha) {
    const render::Viewport& viewport = renderer.viewport();
    const auto visibleWidth = static_cast<float>(viewport.visibleWidth);
    const auto visibleHeight = static_cast<float>(viewport.visibleHeight);
    const auto tile = static_cast<float>(m_world->tileSize());

    // Камера следует за серединой клетки героя (с интерполяцией между логическими шагами).
    const auto& motion = m_world->registry().get<scene::Motion>(m_player);
    const float heroX = motion.interpolatedX(alpha) + tile / 2.0f;
    const float heroY = motion.interpolatedY(alpha) + tile / 2.0f;
    // Сетка привязки — пиксели промежуточной текстуры мира (или экрана в гладком режиме).
    const double snapScale = renderer.worldSnapScale();
    const render::Camera2D camera = render::followCamera(heroX, heroY, visibleWidth, visibleHeight,
                                                         m_world->pixelWidth(), m_world->pixelHeight(), snapScale);
    RectF view{camera.x, camera.y, visibleWidth, visibleHeight};
    // Переход к бою: вид сужается к герою — он остаётся на месте, мир вокруг приближается.
    if (const float zoom = encounterZoom(); zoom > 1.0f) {
        view = {heroX - (heroX - camera.x) / zoom, heroY - (heroY - camera.y) / zoom, visibleWidth / zoom,
                visibleHeight / zoom};
    }
    renderer.setView(view);

    // Карта меньше экрана — камера в минусе, чанки и клетки за краем отсекаются.
    m_tiles.draw(renderer, view, false, m_world->time());
    drawWalkMarker(renderer);
    drawCharacters(renderer, view, alpha, snapScale);
    m_tiles.draw(renderer, view, true, m_world->time());

    m_haveView = true;
    m_lastViewport = viewport;
    m_lastCamera = camera;

    renderer.beginUi();
    drawUi(renderer, alpha);
}

void MapScene::buildTileLayers(render::Renderer& renderer) {
    m_tiles.build(renderer, m_tilesetTexture, m_world->map(), m_world->tileset(),
                  static_cast<float>(m_world->tileSize()));
    RCCFRG_LOG_INFO("game", "Тайлы карты: чанков %d, анимированных клеток %zu", m_tiles.meshCount(),
                    m_tiles.animatedCount());
}

void MapScene::drawCharacters(render::Renderer& renderer, const RectF& view, double alpha, double scale) {
    const scene::World& registry = m_world->registry();
    const auto tile = static_cast<float>(m_world->tileSize());
    // Только у видимой области (M7b): на большой карте рисовались все жители — вызов рисования на каждого.
    const float margin = m_spriteMargin;
    const RectF area{view.x - margin, view.y - margin, view.width + 2.0f * margin, view.height + 2.0f * margin};
    for (const scene::Entity entity : m_world->charactersInDrawOrder(alpha, &area)) {
        const auto& graphic = registry.get<CharacterGraphic>(entity);
        const auto& motion = registry.get<scene::Motion>(entity);
        const auto& grid = registry.get<scene::GridPosition>(entity);
        if (graphic.sheet == nullptr) {
            // Тайл тайлсета карты в клетке события (с анимацией тайла, как на карте).
            const data::TilesetDef& tileset = m_world->tileset();
            const int frameTile = anim::animatedTile(graphic.tile, tileset.props(graphic.tile), m_world->time());
            const float left = render::snapToPixels(motion.interpolatedX(alpha), scale);
            const float top = render::snapToPixels(motion.interpolatedY(alpha), scale);
            renderer.drawSprite(m_tilesetTexture, toRect(anim::tileRect(tileset, frameTile)), {left, top, tile, tile});
            continue;
        }
        const data::CharacterSheetDef& sheet = graphic.sheet->def;

        // Точка на земле — середина нижнего края клетки; в ней стоит якорь кадра.
        const float groundX = motion.interpolatedX(alpha) + tile / 2.0f;
        const float groundY = motion.interpolatedY(alpha) + tile;
        // Привязка к сетке физических пикселей: пиксель-арт не «дрожит» при движении.
        const float left = render::snapToPixels(groundX - static_cast<float>(sheet.anchorX), scale);
        const float top = render::snapToPixels(groundY - static_cast<float>(sheet.anchorY), scale);
        const anim::FrameRect frame = anim::characterFrame(sheet, grid.direction, graphic.clip.frame());
        renderer.drawSprite(graphic.sheet->texture, toRect(frame),
                            {left, top, static_cast<float>(frame.width), static_cast<float>(frame.height)});
    }
}

// ---------------------------------------------------------------------------------------------
// Интерфейс: координаты — физические пиксели области вывода, размеры задаются в логических
// пикселях и умножаются на масштаб, поэтому текст чёткий и одного видимого размера на любом экране.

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
        return; // сверху меню или магазин: кнопки под ним не нужны
    }
    if (m_context.debugButton) {
        drawDebugButton(renderer);
    }
    if (menuButtonVisible()) {
        drawMenuButton(renderer);
    }
    drawFlash(renderer);
    drawEncounter(renderer);
}

void MapScene::drawFlash(render::Renderer& renderer) {
    if (m_flash <= 0) {
        return;
    }
    // Урон «каждый ход» (яд): экран коротко вспыхивает красным.
    const render::Viewport& viewport = renderer.viewport();
    const float strength = static_cast<float>(m_flash) / static_cast<float>(kFlashSteps);
    renderer.drawRect(
        {0.0f, 0.0f, static_cast<float>(viewport.output.width), static_cast<float>(viewport.output.height)},
        {0.85f, 0.15f, 0.25f, 0.4f * strength});
}

void MapScene::drawWalkMarker(render::Renderer& renderer) {
    if (!m_walk || (m_walk->steps.empty() && !m_walk->talkTo)) {
        return;
    }
    // Цель пути по тапу: светлая рамка в клетке, слегка «дышит».
    const auto tile = static_cast<float>(m_world->tileSize());
    const float pulse = 0.5f + 0.25f * static_cast<float>(std::sin(static_cast<double>(m_world->time()) * 0.2));
    const float x = static_cast<float>(m_walk->cell.x) * tile;
    const float y = static_cast<float>(m_walk->cell.y) * tile;
    const float inset = 6.0f;
    const float line = 3.0f;
    const render::Color color{1.0f, 0.95f, 0.7f, pulse};
    renderer.drawRect({x + inset, y + inset, tile - inset * 2.0f, line}, color);
    renderer.drawRect({x + inset, y + tile - inset - line, tile - inset * 2.0f, line}, color);
    renderer.drawRect({x + inset, y + inset, line, tile - inset * 2.0f}, color);
    renderer.drawRect({x + tile - inset - line, y + inset, line, tile - inset * 2.0f}, color);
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
    const render::TextSize size = m_context.text->measure(m_mapName, style.pixelSize);

    const float padX = px(28.0);
    const float padY = px(10.0);
    const RectF plate{std::round(centerX - size.width / 2.0f - padX), top, std::round(size.width + padX * 2.0f),
                      std::round(size.height + padY * 2.0f)};
    renderer.drawRect(plate, {0.08f, 0.1f, 0.14f, 0.6f * alpha});
    const float line = std::max(1.0f, px(2.0));
    const render::Color accent{1.0f, 0.86f, 0.3f, 0.9f * alpha};
    renderer.drawRect({plate.x + padX / 2.0f, plate.y + plate.height - line * 2.0f, plate.width - padX, line}, accent);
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
    // Левый верхний угол безопасной области — панель видна на любом экране; с кнопкой «≡» —
    // правее неё.
    float x = px((viewport.visibleWidth - kSafeWidth) / 2.0 + 16.0);
    if (m_context.menuButton) {
        const RectF button = menuButtonRect(viewport);
        x = std::max(x, button.x + button.width + px(12.0));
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
        const std::string label(other ? std::string_view("прочее")
                                      : core::profilePhaseLabel(static_cast<core::ProfilePhase>(i)));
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

namespace {

// Кнопки на экране: 64×44 лп интерфейса — не меньше ≈7 мм на телефоне, отступ 12 лп.
constexpr float kButtonWidth = 64.0f;
constexpr float kButtonHeight = 44.0f;
constexpr float kButtonMargin = 12.0f;

render::UiArea uiArea(const render::Viewport& viewport, const render::UiMetrics* metrics) {
    return render::computeUiArea(viewport, metrics != nullptr ? *metrics : render::UiMetrics{}, kSafeWidth,
                                 kSafeHeight);
}

void drawButtonFrame(render::Renderer& renderer, const RectF& rect, bool on, float unit) {
    renderer.drawRect(rect, on ? render::Color{0.55f, 0.42f, 0.08f, 0.8f} : render::Color{0.05f, 0.06f, 0.09f, 0.55f});
    const float line = std::max(1.0f, std::round(unit * 2.0f));
    const render::Color frame{1.0f, 0.86f, 0.3f, 0.85f};
    renderer.drawRect({rect.x, rect.y, rect.width, line}, frame);
    renderer.drawRect({rect.x, rect.y + rect.height - line, rect.width, line}, frame);
    renderer.drawRect({rect.x, rect.y, line, rect.height}, frame);
    renderer.drawRect({rect.x + rect.width - line, rect.y, line, rect.height}, frame);
}

} // namespace

render::RectF MapScene::menuButtonRect(const render::Viewport& viewport) const {
    // Левый верхний угол области интерфейса.
    const render::UiArea area = uiArea(viewport, m_context.uiMetrics);
    return {area.x + area.px(kButtonMargin), area.y + area.px(kButtonMargin), area.px(kButtonWidth),
            area.px(kButtonHeight)};
}

render::RectF MapScene::debugButtonRect(const render::Viewport& viewport) const {
    // Левый край области интерфейса, посередине по высоте.
    const render::UiArea area = uiArea(viewport, m_context.uiMetrics);
    const float height = area.px(kButtonHeight);
    return {area.x + area.px(kButtonMargin), std::round(area.y + (area.height - height) / 2.0f), area.px(kButtonWidth),
            height};
}

bool MapScene::buttonTapped(const RectF& rect) const {
    const input::PointerState& pointer = m_context.input.pointer();
    if (!pointer.triggered || !m_haveView || m_lastViewport.isEmpty()) {
        return false;
    }
    const float x = pointer.x - static_cast<float>(m_lastViewport.output.x);
    const float y = pointer.y - static_cast<float>(m_lastViewport.output.y);
    return x >= rect.x && y >= rect.y && x < rect.x + rect.width && y < rect.y + rect.height;
}

bool MapScene::menuButtonVisible() const {
    return m_context.menuButton && m_context.screens != nullptr && m_context.state.menuEnabled() &&
           !m_interpreter.running() && !m_messages.isOpen() && !m_transferring && m_encounterStep < 0;
}

void MapScene::drawMenuButton(render::Renderer& renderer) {
    const RectF rect = menuButtonRect(renderer.viewport());
    const float unit = uiArea(renderer.viewport(), m_context.uiMetrics).unit;
    drawButtonFrame(renderer, rect, false, unit);
    // «≡»: три полоски.
    const float barWidth = std::round(rect.width * 0.45f);
    const float barHeight = std::max(2.0f, std::round(unit * 3.5f));
    const float gap = std::round(unit * 6.0f);
    const float x = std::round(rect.x + (rect.width - barWidth) / 2.0f);
    const float top = std::round(rect.y + rect.height / 2.0f - barHeight * 1.5f - gap);
    for (int i = 0; i < 3; ++i) {
        renderer.drawRect({x, top + static_cast<float>(i) * (barHeight + gap), barWidth, barHeight},
                          {1.0f, 0.95f, 0.8f, 1.0f});
    }
}

void MapScene::drawDebugButton(render::Renderer& renderer) {
    const RectF rect = debugButtonRect(renderer.viewport());
    const float unit = uiArea(renderer.viewport(), m_context.uiMetrics).unit;
    drawButtonFrame(renderer, rect, m_context.showDebug, unit);
    if (m_context.text == nullptr) {
        return;
    }
    render::TextStyle style;
    style.pixelSize = render::TextRenderer::pixelSizeFor(18.0f, unit);
    style.align = render::TextAlign::Center;
    style.color = {1.0f, 0.95f, 0.8f, 1.0f};
    const render::TextSize size = m_context.text->measure("dbg", style.pixelSize);
    m_context.text->draw("dbg", rect.x + rect.width / 2.0f, std::round(rect.y + (rect.height - size.height) / 2.0f),
                         style);
}

} // namespace rccfrg::gameplay
