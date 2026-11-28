#include <rccfrg/gameplay/map_scene.hpp>

#include <rccfrg/anim/sprite_sheet.hpp>
#include <rccfrg/core/log.hpp>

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

data::LoadResult<std::unique_ptr<MapScene>> MapScene::create(const GameData& game, ResourceCache& resources,
                                                            input::Input& input, GameState& state, const Start& start,
                                                            render::TextRenderer* text) {
    using Result = data::LoadResult<std::unique_ptr<MapScene>>;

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
    auto scene = std::unique_ptr<MapScene>(
        new MapScene(input, state, std::move(world), *tilesetTexture.value, std::move(mapName)));
    scene->m_sheets = std::move(sheets);

    // События появляются без страницы, затем получают активную по состоянию игры.
    MapWorld& sceneWorld = *scene->m_world;
    for (const data::MapEventDef& event : sceneWorld.map().events) {
        EventSlot slot;
        slot.entity = sceneWorld.spawnCharacter({event.x, event.y, Direction::Down, nullptr, data::EventPriority::Below,
                                                 true, static_cast<std::uint32_t>(event.id)});
        scene->m_events.push_back(slot);
    }
    scene->refreshPages(true);

    // ID 0 — герой: у событий карты ID начинаются с 1.
    scene->m_player = sceneWorld.spawnCharacter(
        {start.x, start.y, start.direction, *playerSheet.value, data::EventPriority::Same, false, 0});
    sceneWorld.registry().emplace<PlayerTag>(scene->m_player);
    scene->buildTileLayers(resources.renderer());
    scene->m_text = text;

    RCCFRG_LOG_INFO("game", "Карта \"%s\" %d×%d, событий: %zu", sceneWorld.map().id.c_str(), sceneWorld.map().width,
                    sceneWorld.map().height, sceneWorld.map().events.size());
    return Result::success(std::move(scene));
}

MapScene::MapScene(input::Input& input, GameState& state, std::unique_ptr<MapWorld> world, render::Texture tileset,
                   std::string mapName)
    : m_input(input), m_state(state), m_world(std::move(world)), m_tilesetTexture(tileset),
      m_mapName(std::move(mapName)), m_interpreter(state, m_messages) {}

std::string MapScene::statusText() const {
    const auto& grid = m_world->registry().get<scene::GridPosition>(m_player);
    return m_mapName + " (" + std::to_string(grid.x) + ", " + std::to_string(grid.y) + ")";
}

std::optional<StepIntent> MapScene::playerIntent() const {
    const Direction facing = m_world->registry().get<scene::GridPosition>(m_player).direction;
    const input::Vec2 move = m_input.moveVector();
    if (auto intent = intentFromVector(move.x, move.y, facing)) {
        return intent;
    }

    // Указатель: шаг в его сторону относительно героя, пока кнопка или палец нажаты.
    const input::PointerState& pointer = m_input.pointer();
    float worldX = 0.0f;
    float worldY = 0.0f;
    if (!pointer.pressed || !screenToWorld(pointer.x, pointer.y, worldX, worldY)) {
        return std::nullopt;
    }
    const auto& motion = m_world->registry().get<scene::Motion>(m_player);
    const auto tile = static_cast<float>(m_world->tileSize());
    const float dx = (worldX - (motion.x + tile / 2.0f)) / tile;
    const float dy = (worldY - (motion.y + tile / 2.0f)) / tile;
    return intentFromVector(dx, dy, facing, 0.5f); // палец над героем (полклетки) — стоим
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

void MapScene::update() {
    // Событие, которое шло в начале шага, забирает ввод на весь шаг: кнопка, закрывшая последнее
    // сообщение, не должна тут же начать разговор заново.
    const bool busy = m_interpreter.running();
    if (!busy && m_input.isTriggered(input::Action::Cancel)) {
        m_showSafeArea = !m_showSafeArea;
    }

    m_world->beginStep();
    const bool playerWasMoving = m_world->isMoving(m_player);
    m_world->advanceMovement();

    if (m_messageView != nullptr) {
        m_messageView->update(m_messages);
    } else if (m_messages.isOpen()) {
        m_messages.answer(m_messages.request().hasChoices() ? 0 : -1);
    }
    m_interpreter.update();
    if (m_runningEvent && !m_interpreter.running()) {
        finishEvent();
    }
    refreshPages(false);

    if (busy) {
        m_pointerBlocked = m_pointerBlocked || m_input.pointer().pressed;
    } else {
        controlPlayer(playerWasMoving && !m_world->isMoving(m_player));
    }
    m_world->updateAnimations();
}

void MapScene::controlPlayer(bool finishedStep) {
    if (m_pointerBlocked && !m_input.pointer().pressed) {
        m_pointerBlocked = false;
    }
    const auto& grid = m_world->registry().get<scene::GridPosition>(m_player);
    const physics::Cell here{grid.x, grid.y};

    // Наступил на событие «ниже» или «выше персонажей» с триггером «касание».
    if (finishedStep) {
        if (const auto index = findEvent(here, false, {data::EventTrigger::Touch, data::EventTrigger::EventTouch})) {
            startEvent(*index, false);
            return;
        }
    }
    if (m_world->isMoving(m_player)) {
        return;
    }

    if (m_input.isTriggered(input::Action::Ok)) {
        // Сначала тот, кто стоит перед героем, затем событие под ногами.
        const physics::Cell front = physics::neighbor(here, grid.direction);
        if (const auto index = findEvent(front, true, {data::EventTrigger::Action})) {
            startEvent(*index, true);
            return;
        }
        if (const auto index = findEvent(here, false, {data::EventTrigger::Action})) {
            startEvent(*index, false);
            return;
        }
    }
    if (handleTap()) {
        return;
    }

    if (const std::optional<StepIntent> intent = playerIntent()) {
        if (!m_world->tryStep(m_player, *intent, m_input.isPressed(input::Action::Dash))) {
            // Упёрся в жителя с триггером «касание».
            const auto& turned = m_world->registry().get<scene::GridPosition>(m_player);
            const physics::Cell front = physics::neighbor(here, turned.direction);
            if (const auto index =
                    findEvent(front, true, {data::EventTrigger::Touch, data::EventTrigger::EventTouch})) {
                startEvent(*index, false);
            }
        }
    }
}

bool MapScene::handleTap() {
    const input::PointerState& pointer = m_input.pointer();
    float worldX = 0.0f;
    float worldY = 0.0f;
    if (!pointer.triggered || m_pointerBlocked || !screenToWorld(pointer.x, pointer.y, worldX, worldY)) {
        return false;
    }
    const auto tile = static_cast<float>(m_world->tileSize());
    const physics::Cell cell{static_cast<int>(std::floor(worldX / tile)), static_cast<int>(std::floor(worldY / tile))};
    const auto& grid = m_world->registry().get<scene::GridPosition>(m_player);
    const int dx = cell.x - grid.x;
    const int dy = cell.y - grid.y;
    if (std::abs(dx) + std::abs(dy) != 1) {
        return false;
    }
    const auto index = findEvent(cell, true, {data::EventTrigger::Action});
    if (!index) {
        return false;
    }
    // Тап по соседу = повернуться к нему и нажать «действие».
    m_world->registry().get<scene::GridPosition>(m_player).direction =
        dx < 0 ? Direction::Left : dx > 0 ? Direction::Right : dy < 0 ? Direction::Up : Direction::Down;
    m_pointerBlocked = true;
    startEvent(*index, true);
    return true;
}

const data::EventPage* MapScene::activePageOf(std::size_t index) const {
    const int page = m_events[index].page;
    return page < 0 ? nullptr : &m_world->map().events[index].pages[static_cast<std::size_t>(page)];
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
    if (page == nullptr || page->commands.empty()) {
        return;
    }
    EventSlot& slot = m_events[index];
    if (faceHero) {
        // Житель поворачивается к герою, после разговора — обратно.
        auto& grid = m_world->registry().get<scene::GridPosition>(slot.entity);
        const Direction heroFacing = m_world->registry().get<scene::GridPosition>(m_player).direction;
        slot.prelockDirection = grid.direction;
        grid.direction = data::opposite(heroFacing);
    }
    const data::MapEventDef& event = m_world->map().events[index];
    m_interpreter.start(page->commands, m_world->map().id, event.id);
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

void MapScene::refreshPages(bool force) {
    if (!force && m_state.revision() == m_seenRevision) {
        return;
    }
    m_seenRevision = m_state.revision();
    const data::MapDef& map = m_world->map();
    for (std::size_t i = 0; i < m_events.size(); ++i) {
        const int page = activePage(map.events[i], m_state, map.id);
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
    if (current == nullptr) {
        // Ни одна страница не подходит: события на карте как будто нет.
        m_world->reconfigureCharacter(slot.entity, nullptr, data::EventPriority::Below, true);
        return;
    }
    const CharacterSheet* sheet = nullptr;
    if (!current->graphic.sheet.empty()) {
        const auto found = m_sheets.find(current->graphic.sheet);
        sheet = found == m_sheets.end() ? nullptr : found->second;
    }
    m_world->reconfigureCharacter(slot.entity, sheet, current->priority, current->through);
    // Направление меняется, только если у новой страницы оно другое: житель, у которого
    // посреди разговора сменилась страница, продолжает смотреть на героя.
    if (previous == nullptr || previous->graphic.direction != current->graphic.direction) {
        m_world->registry().get<scene::GridPosition>(slot.entity).direction = current->graphic.direction;
        slot.prelockDirection.reset();
    }
}

scene::Entity MapScene::eventEntity(int eventId) const noexcept {
    const auto& events = m_world->map().events;
    for (std::size_t i = 0; i < events.size(); ++i) {
        if (events[i].id == eventId) {
            return m_events[i].entity;
        }
    }
    return scene::kNoEntity;
}

int MapScene::eventPage(int eventId) const noexcept {
    const auto& events = m_world->map().events;
    for (std::size_t i = 0; i < events.size(); ++i) {
        if (events[i].id == eventId) {
            return m_events[i].page;
        }
    }
    return -1;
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
    const RectF view{camera.x, camera.y, visibleWidth, visibleHeight};
    renderer.setView(view);

    // Карта меньше экрана — камера в минусе, чанки и клетки за краем отсекаются.
    drawTiles(renderer, false, view);
    drawCharacters(renderer, alpha, snapScale);
    drawTiles(renderer, true, view);

    m_haveView = true;
    m_lastViewport = viewport;
    m_lastCamera = camera;
    m_lastAlpha = alpha;

    renderer.beginUi();
    drawUi(renderer);
}

void MapScene::buildTileLayers(render::Renderer& renderer) {
    const data::MapDef& map = m_world->map();
    const data::TilesetDef& tileset = m_world->tileset();
    const auto tile = static_cast<float>(m_world->tileSize());
    m_tileLayers.clear();
    m_tileLayers.resize(map.layers.size());
    int meshes = 0;
    std::size_t animated = 0;
    for (std::size_t layer = 0; layer < map.layers.size(); ++layer) {
        TileLayerGraphics& graphics = m_tileLayers[layer];
        for (int pass = 0; pass < 2; ++pass) {
            const bool above = pass == 1;
            const auto source = [&](int x, int y) -> std::optional<RectF> {
                const int index = map.tileAt(layer, x, y);
                if (index == data::kNoTile) {
                    return std::nullopt;
                }
                const data::TileProps& props = tileset.props(index);
                if ((props.passage == data::Passage::Above) != above) {
                    return std::nullopt;
                }
                if (props.animation.frames > 1) {
                    graphics.animated[pass].push_back({x, y, index});
                    return std::nullopt;
                }
                return toRect(anim::tileRect(tileset, index));
            };
            graphics.chunks[pass].build(renderer, m_tilesetTexture, map.width, map.height, tile, source);
            meshes += graphics.chunks[pass].meshCount();
            animated += graphics.animated[pass].size();
        }
    }
    RCCFRG_LOG_INFO("game", "Тайлы карты: чанков %d, анимированных клеток %zu", meshes, animated);
}

void MapScene::drawTiles(render::Renderer& renderer, bool above, const render::RectF& view) {
    const data::TilesetDef& tileset = m_world->tileset();
    const auto tile = static_cast<float>(m_world->tileSize());
    const int pass = above ? 1 : 0;
    // Видимые клетки для анимированных тайлов: за краем вида они не рисуются.
    const render::CellRange cells = render::visibleCells(view, tile, m_world->map().width, m_world->map().height);
    for (TileLayerGraphics& graphics : m_tileLayers) {
        graphics.chunks[pass].draw(renderer, view);
        for (const AnimatedCell& cell : graphics.animated[pass]) {
            if (cell.x < cells.firstX || cell.x > cells.lastX || cell.y < cells.firstY || cell.y > cells.lastY) {
                continue;
            }
            const int frame = anim::animatedTile(cell.tile, tileset.props(cell.tile), m_world->time());
            renderer.drawSprite(m_tilesetTexture, toRect(anim::tileRect(tileset, frame)),
                                {static_cast<float>(cell.x) * tile, static_cast<float>(cell.y) * tile, tile, tile});
        }
    }
}

void MapScene::drawCharacters(render::Renderer& renderer, double alpha, double scale) {
    const scene::World& registry = m_world->registry();
    const auto tile = static_cast<float>(m_world->tileSize());
    for (const scene::Entity entity : m_world->charactersInDrawOrder(alpha)) {
        const auto& graphic = registry.get<CharacterGraphic>(entity);
        const auto& motion = registry.get<scene::Motion>(entity);
        const auto& grid = registry.get<scene::GridPosition>(entity);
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

void MapScene::drawUi(render::Renderer& renderer) {
    if (m_showSafeArea) {
        drawSafeArea(renderer);
    }
    drawMapBanner(renderer);
    if (m_messageView != nullptr) {
        m_messageView->draw(renderer, m_messages, m_lastAlpha);
    }
    if (m_showSafeArea) {
        drawDebugPanel(renderer);
    }
}

void MapScene::drawMapBanner(render::Renderer& renderer) {
    if (m_text == nullptr || m_mapName.empty()) {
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
    const render::TextSize size = m_text->measure(m_mapName, style.pixelSize);

    const float padX = px(28.0);
    const float padY = px(10.0);
    const RectF plate{std::round(centerX - size.width / 2.0f - padX), top, std::round(size.width + padX * 2.0f),
                      std::round(size.height + padY * 2.0f)};
    renderer.drawRect(plate, {0.08f, 0.1f, 0.14f, 0.6f * alpha});
    const float line = std::max(1.0f, px(2.0));
    const render::Color accent{1.0f, 0.86f, 0.3f, 0.9f * alpha};
    renderer.drawRect({plate.x + padX / 2.0f, plate.y + plate.height - line * 2.0f, plate.width - padX, line}, accent);
    m_text->draw(m_mapName, centerX, top + padY, style);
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

    if (m_text != nullptr) {
        render::TextStyle style;
        style.pixelSize = render::TextRenderer::pixelSizeFor(16.0f, scale);
        style.align = render::TextAlign::Right;
        style.color = frameColor;
        style.shadow = true;
        const std::string_view label = "Безопасная область 1280×720 лп";
        const render::TextSize size = m_text->measure(label, style.pixelSize);
        const float pad = px(6.0);
        const float right = x + w - thickness - px(8.0);
        const float bottom = y + h - thickness - px(8.0);
        renderer.drawRect({std::round(right - size.width - pad * 2.0f), std::round(bottom - size.height - pad * 2.0f),
                           std::round(size.width + pad * 2.0f), std::round(size.height + pad * 2.0f)},
                          {0.05f, 0.06f, 0.09f, 0.6f});
        m_text->draw(label, right - pad, bottom - pad - size.height, style);
    }
}

void MapScene::drawDebugPanel(render::Renderer& renderer) {
    if (m_text == nullptr || m_debugText.empty()) {
        return;
    }
    const render::Viewport& viewport = renderer.viewport();
    const double scale = viewport.scale;
    const auto px = [scale](double logical) { return static_cast<float>(std::round(logical * scale)); };

    render::TextStyle style;
    style.pixelSize = render::TextRenderer::pixelSizeFor(16.0f, scale);
    style.color = {0.95f, 0.97f, 1.0f, 1.0f};
    const render::TextSize size = m_text->measure(m_debugText, style.pixelSize);
    const float pad = px(10.0);
    // Левый верхний угол безопасной области — панель видна на любом экране.
    const float x = px((viewport.visibleWidth - kSafeWidth) / 2.0 + 16.0);
    const float y = px((viewport.visibleHeight - kSafeHeight) / 2.0 + 16.0);
    renderer.drawRect({x, y, std::round(size.width + pad * 2.0f), std::round(size.height + pad * 2.0f)},
                      {0.05f, 0.06f, 0.09f, 0.75f});
    m_text->draw(m_debugText, x + pad, y + pad, style);
}

} // namespace rccfrg::gameplay
