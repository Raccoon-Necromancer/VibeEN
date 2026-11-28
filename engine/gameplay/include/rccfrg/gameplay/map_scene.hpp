#pragma once

#include <rccfrg/gameplay/event_interpreter.hpp>
#include <rccfrg/gameplay/game_data.hpp>
#include <rccfrg/gameplay/game_state.hpp>
#include <rccfrg/gameplay/map_world.hpp>
#include <rccfrg/gameplay/message.hpp>
#include <rccfrg/input/input.hpp>
#include <rccfrg/render/camera.hpp>
#include <rccfrg/render/renderer.hpp>
#include <rccfrg/render/text.hpp>
#include <rccfrg/render/tilemap.hpp>
#include <rccfrg/scene/scene_manager.hpp>

#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace rccfrg::gameplay {

// Экран карты: герой ходит по клеткам, камера следует за ним, события карты запускаются
// триггерами и выполняются интерпретатором; пока событие идёт, герой стоит.
//
// Управление:
//  * стрелки/WASD, стик или крестовина — шаг в сторону; Shift или X/□ — бег;
//  * Enter/Пробел/Z, кнопка A — действие: заговорить с тем, кто стоит перед героем;
//  * мышь или палец (пока нажаты) — шаг в сторону указателя относительно героя;
//    тап по соседней клетке с жителем — действие;
//  * Esc/X, кнопка B, «Назад» на Android — рамка безопасной области 1280×720 и панель отладки.
//
// Интерфейс (проход UI, физические пиксели): название карты при входе, окно сообщений
// (через MessageView), рамка и панель отладки.
class MapScene final : public scene::Scene {
public:
    struct Start {
        std::string mapId;
        int x = 0;
        int y = 0;
        Direction direction = Direction::Down;
    };

    // Ошибка загрузки — в тексте результата. text может быть nullptr (у проекта нет шрифта) —
    // тогда надписи не рисуются. TextRenderer должен жить дольше сцены.
    // state — состояние игры (переключатели, переменные), оно живёт дольше карты.
    [[nodiscard]] static data::LoadResult<std::unique_ptr<MapScene>> create(const GameData& game,
                                                                            ResourceCache& resources,
                                                                            input::Input& input, GameState& state,
                                                                            const Start& start,
                                                                            render::TextRenderer* text = nullptr);

    void update() override;
    void draw(render::Renderer& renderer, double alpha) override;

    [[nodiscard]] const MapWorld& world() const noexcept { return *m_world; }
    [[nodiscard]] scene::Entity player() const noexcept { return m_player; }
    // Для заголовка окна: название карты и клетка героя.
    [[nodiscard]] std::string statusText() const;

    // Панель отладки включена (Esc / B / «Назад»).
    [[nodiscard]] bool debugVisible() const noexcept { return m_showSafeArea; }
    void setDebugVisible(bool visible) noexcept { m_showSafeArea = visible; }
    // Текст панели отладки (строки через '\n'), его собирает плеер.
    void setDebugText(std::string text) { m_debugText = std::move(text); }

    // Окно сообщений (реализует модуль ui). nullptr — сообщения сразу считаются прочитанными,
    // а в выборе берётся первый вариант. Должно жить дольше сцены.
    void setMessageView(MessageView* view) noexcept { m_messageView = view; }
    [[nodiscard]] const MessageModel& messages() const noexcept { return m_messages; }
    [[nodiscard]] bool eventRunning() const noexcept { return m_interpreter.running(); }
    // Сущность события по ID (kNoEntity — нет такого).
    [[nodiscard]] scene::Entity eventEntity(int eventId) const noexcept;
    // Активная страница события (-1 — нет).
    [[nodiscard]] int eventPage(int eventId) const noexcept;

private:
    // Событие карты во время игры: сущность, активная страница и направление до разговора.
    struct EventSlot {
        scene::Entity entity = scene::kNoEntity;
        int page = -1;
        std::optional<Direction> prelockDirection;
    };

    MapScene(input::Input& input, GameState& state, std::unique_ptr<MapWorld> world, render::Texture tileset,
             std::string mapName);

    // Пересчитать активные страницы, если состояние игры изменилось (force — всегда).
    void refreshPages(bool force);
    void applyPage(std::size_t index, int page);
    [[nodiscard]] const data::EventPage* activePageOf(std::size_t index) const;
    // События в клетке, у которых активная страница с триггером из списка и приоритетом:
    // same == true — «на уровне персонажей», false — «ниже» или «выше».
    [[nodiscard]] std::optional<std::size_t> findEvent(physics::Cell cell, bool same,
                                                       std::initializer_list<data::EventTrigger> triggers) const;
    void startEvent(std::size_t index, bool faceHero);
    void finishEvent();
    void controlPlayer(bool finishedStep);
    // Тап по клетке рядом с героем, в которой стоит житель. true — тап обработан.
    bool handleTap();

    [[nodiscard]] std::optional<StepIntent> playerIntent() const;
    [[nodiscard]] bool screenToWorld(float pixelX, float pixelY, float& worldX, float& worldY) const;
    void buildTileLayers(render::Renderer& renderer);
    void drawTiles(render::Renderer& renderer, bool above, const render::RectF& view);
    void drawCharacters(render::Renderer& renderer, double alpha, double scale);
    void drawUi(render::Renderer& renderer);
    void drawMapBanner(render::Renderer& renderer);
    void drawSafeArea(render::Renderer& renderer);
    void drawDebugPanel(render::Renderer& renderer);

    input::Input& m_input;
    GameState& m_state;
    std::unique_ptr<MapWorld> m_world;
    render::Texture m_tilesetTexture;

    // Графика слоя карты: статичные тайлы — чанками в памяти GPU, анимированные (вода) —
    // списком клеток, они рисуются каждый кадр поверх чанков своего слоя.
    struct AnimatedCell {
        int x = 0;
        int y = 0;
        int tile = 0;
    };
    struct TileLayerGraphics {
        render::ChunkedTileLayer chunks[2]; // [0] — под персонажами, [1] — над ними
        std::vector<AnimatedCell> animated[2];
    };
    std::vector<TileLayerGraphics> m_tileLayers;
    scene::Entity m_player = scene::kNoEntity;
    std::string m_mapName;
    bool m_showSafeArea = false;
    render::TextRenderer* m_text = nullptr;
    std::string m_debugText;

    // События: слоты по порядку map().events, листы персонажей всех страниц (загружены заранее).
    std::vector<EventSlot> m_events;
    std::map<std::string, const CharacterSheet*, std::less<>> m_sheets;
    std::uint64_t m_seenRevision = 0;
    MessageModel m_messages;
    EventInterpreter m_interpreter;
    MessageView* m_messageView = nullptr;
    std::optional<std::size_t> m_runningEvent;
    // Палец или кнопка мыши нажаты во время события или тапа по жителю: до отпускания
    // указатель не ведёт героя.
    bool m_pointerBlocked = false;

    // Вид с последней отрисовки: нужен, чтобы перевести координаты указателя в мир.
    bool m_haveView = false;
    render::Viewport m_lastViewport;
    render::Camera2D m_lastCamera;
    double m_lastAlpha = 0.0;
};

} // namespace rccfrg::gameplay
