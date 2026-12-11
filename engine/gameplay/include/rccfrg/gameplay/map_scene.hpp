#pragma once

#include <rccfrg/audio/audio.hpp>
#include <rccfrg/core/random.hpp>
#include <rccfrg/gameplay/event_interpreter.hpp>
#include <rccfrg/gameplay/game_audio.hpp>
#include <rccfrg/gameplay/game_data.hpp>
#include <rccfrg/gameplay/game_state.hpp>
#include <rccfrg/gameplay/map_lighting.hpp>
#include <rccfrg/gameplay/map_tiles.hpp>
#include <rccfrg/gameplay/map_world.hpp>
#include <rccfrg/gameplay/message.hpp>
#include <rccfrg/gameplay/parallax.hpp>
#include <rccfrg/gameplay/plugin_host.hpp>
#include <rccfrg/gameplay/plugin_shaders.hpp>
#include <rccfrg/gameplay/save_game.hpp>
#include <rccfrg/gameplay/screen_effects.hpp>
#include <rccfrg/gameplay/sound_sources.hpp>
#include <rccfrg/gameplay/state_hash.hpp>
#include <rccfrg/gameplay/weather.hpp>
#include <rccfrg/input/input.hpp>
#include <rccfrg/render/camera.hpp>
#include <rccfrg/render/renderer.hpp>
#include <rccfrg/render/text.hpp>
#include <rccfrg/render/tilemap.hpp>
#include <rccfrg/scene/particles.hpp>
#include <rccfrg/scene/scene_manager.hpp>

#include <array>
#include <functional>
#include <initializer_list>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace rccfrg::gameplay {

// Экраны поверх карты (главное меню, магазин) — их делает модуль UI, карта только открывает.
class ScreenFactory {
public:
    virtual ~ScreenFactory() = default;
    [[nodiscard]] virtual std::unique_ptr<scene::Scene> createMenu() = 0;
    [[nodiscard]] virtual std::unique_ptr<scene::Scene> createShop(const data::ShopCommand& command) = 0;
    // Экран сохранения (команда "save-menu"); nullptr — сохранений нет.
    [[nodiscard]] virtual std::unique_ptr<scene::Scene> createSaveMenu() { return nullptr; }
    // Экран «Ввод имени» (команда "name-input", M16a); nullptr — нет.
    [[nodiscard]] virtual std::unique_ptr<scene::Scene> createNameInput(const data::NameInputCommand& /*command*/) {
        return nullptr;
    }
    // Экран боя (команда "battle"); onFinish получает исход, когда экран закрывается сам (после
    // поражения с переходом на титул или загрузку — не вызывается). mapBackground — фон боя карты
    // ("battleBackground"; фон группы важнее). nullptr — боя нет.
    [[nodiscard]] virtual std::unique_ptr<scene::Scene> createBattle(
        const data::BattleCommand& /*command*/,
        // NOLINTNEXTLINE(performance-unnecessary-value-param): параметр-приёмник, реализации забирают его std::move
        std::function<void(BattleOutcome)> /*onFinish*/, const std::string& /*mapBackground*/) {
        return nullptr;
    }
    // Окно «Поражение» вне боя: вся партия «Без сил» на карте (яд при slipDeathOnMap). nullptr — нет.
    [[nodiscard]] virtual std::unique_ptr<scene::Scene> createGameOver() { return nullptr; }
};

class MapScene;

// Карта, подготовленная в фоне (MapScene::prepare): мир карты и хэндлы её ресурсов — документа, атласа тайлов,
// листов персонажей всех страниц событий и героя и картинок параллакса. Пока он жив, ресурсы не выгружаются.
struct PreparedMap {
    std::shared_ptr<MapWorld> world;
    core::Handle<MapDocument> document;
    core::Handle<MapAtlas> atlas;
    std::map<std::string, core::Handle<CharacterSheet>, std::less<>> sheets;
    std::vector<core::Handle<render::Texture>> parallax; // картинки слоёв параллакса (M13c)
};

// Всё, что карта берёт у игры и что переживает переход между картами. Принадлежит плееру;
// карта держит ссылку. text, messageView, audio, screens и uiMetrics могут быть nullptr.
struct MapContext {
    const GameData& game;
    ResourceCache& resources;
    input::Input& input;
    GameState& state;
    render::TextRenderer* text = nullptr;
    MessageView* messageView = nullptr; // окно сообщений; без него сообщения пропускаются
    audio::AudioSystem* audio = nullptr;
    PluginHost* plugins = nullptr; // плагины JavaScript; nullptr — без плагинов
    std::uint64_t frame = 0; // логических шагов с начала игры (для событий плагинов)
    ScreenFactory* screens = nullptr; // nullptr — меню и магазина нет
    // Общие события, которые нужно выполнить на карте (эффект предмета из меню), по очереди.
    std::vector<int> reservedCommonEvents;
    // Звук игры (M15a): музыка, фон и запомненная музыка в путях от корня проекта (для снимка), команды звука, бой.
    // Привязывается к audio при создании карты (MapScene::create).
    GameAudio gameAudio;
    // «Всегда бежать» (настройка): Shift и кнопка бега тогда переводят на шаг.
    bool alwaysDash = false;
    // Тон, вспышка и эффекты мира (M13a): переживают переход между картами, тон и эффекты — в снимке.
    ScreenEffects screen;
    // Погода (M13b): переживает переход и бой; при входе на карту — погода карты, в снимке — нынешняя.
    Weather weather;
    // Качество эффектов (настройка, уже без «авто»): число частиц и размытие, разрешение освещения и мягкие тени.
    data::EffectsQuality effectsQuality = data::EffectsQuality::High;
    // Фонарь героя — команда «Свет» (M13d): переживает переход, в снимке.
    std::optional<data::LightSource> heroLight;
    // Шейдеры плагинов (M13e): библиотека и включённые фильтры — переживают переход и бой, фильтры в снимке; nullptr —
    // без шейдеров. Материал героя (shaders.material) — тоже переживает переход и лежит в снимке.
    PluginShaders* shaders = nullptr;
    std::optional<data::MaterialSetting> heroMaterial;

    bool showDebug = false; // рамка безопасной области и панель отладки
    // F3 показывает и прячет панель отладки: в собранной игре — если не выключена возможность «Панель отладки» (M14b).
    bool debugAllowed = true;
    // Кнопка «≡» экранного геймпада в физических пикселях области вывода (если видна): панель отладки — правее.
    std::optional<render::RectF> menuButton;
    std::string debugText; // текст панели отладки (строки через '\n'), его собирает плеер
    // Обводка заголовков (баннер названия карты, M13b): цвет и толщина в лп; плеер берёт их из скина окна.
    render::Color titleOutline{0.0f, 0.0f, 0.0f, 0.86f};
    float titleOutlineWidth = 1.0f;
};

// Экран карты: герой ходит по клеткам, камера следует за ним, события карты запускаются
// триггерами и выполняются интерпретатором; пока идёт событие (кроме параллельных), герой стоит.
//
// Управление:
//  * стрелки/WASD, стик или крестовина — шаг в сторону; Shift или X/□ — бег;
//  * Enter/Пробел/Z, кнопка A — действие: заговорить с тем, кто стоит перед героем (или запустить
//    событие с «касанием» перед ним);
//  * Esc/Tab/M, Start или Y, кнопка «≡» экранного геймпада — главное меню, если оно не запрещено командой
//    "menu-access"; отмена (X, B, «Назад» на Android) на карте ничего не делает;
//  * F3 (или настройка «Панель отладки») — рамка безопасной области 1280×720 и панель отладки.
//
// Экранный геймпад телефона — те же действия (модуль ввода), карта о нём не знает.
//
// Меню и магазин — сцены поверх карты (ScreenFactory): пока они открыты, карта стоит.
//
// События: триггеры action, touch, event-touch, autorun, parallel; общие события с
// автозапуском и параллельные — пока включён их переключатель; жители ходят сами по типу
// движения страницы; маршруты движения; перенос на другую карту с затемнением; музыка карты.
//
// Интерфейс (проход UI, физические пиксели): название карты при входе, окно сообщений
// (через MessageView), рамка и панель отладки.
class MapScene final : public scene::Scene, private EventHost, private PluginScreen {
public:
    struct Start {
        std::string mapId;
        int x = 0;
        int y = 0;
        Direction direction = Direction::Down;
        // Загрузка сохранения: положения событий и музыка из снимка (остальное — в GameState).
        const GameSnapshot* restore = nullptr;
        // Карта открыта переходом: событие входа MapEntered — с transfer (по нему плеер делает автосохранение).
        bool autosave = false;
    };

    // Ошибка загрузки — в тексте результата. context должен жить дольше сцены. Файлы читаются здесь же — для тестов,
    // горячей перезагрузки и проверок; игра идёт на карту через prepare или load.
    [[nodiscard]] static data::LoadResult<std::unique_ptr<MapScene>> create(MapContext& context, const Start& start);
    // Подготовить карту mapId в фоне (шаги M12b, M12c): документ карты читается и разбирается, мир карты и таблица
    // тайлов строятся, листы персонажей и атлас тайлов готовятся в реестре ресурсов — главный поток не ждёт диска.
    // Результат — для create; context должен жить, пока обещание не готово или не брошено.
    [[nodiscard]] static core::Future<PreparedMap> prepare(MapContext& context, const std::string& mapId);
    // Сцена из подготовленной карты: листы и атлас уже готовы — без диска (каких нет, грузятся сейчас).
    [[nodiscard]] static data::LoadResult<std::unique_ptr<MapScene>> create(MapContext& context, const Start& start,
                                                                            PreparedMap prepared);
    // prepare, затем create — сборка сцены для SceneManager::goTo (переход на карту): create — в момент замены, на
    // шаге конца затемнения (M16c: погода, экран и звук карты меняются на том же шаге игры на любой машине).
    // start.restore должен жить, пока сцена не собрана.
    [[nodiscard]] static core::Future<scene::SceneManager::SceneBuilder> load(MapContext& context, const Start& start);

    ~MapScene() override;
    MapScene(const MapScene&) = delete;
    MapScene& operator=(const MapScene&) = delete;

    void start() override;
    void stop() override;
    void update() override;
    void draw(render::Renderer& renderer, double alpha) override;
    // Меню можно открыть: есть экраны, меню разрешено, не идёт событие, переход или встреча с врагом.
    [[nodiscard]] bool acceptsMenu() const override;

    [[nodiscard]] const MapWorld& world() const noexcept { return *m_world; }
    // Камера и слои параллакса (M13c; тесты, отладка).
    [[nodiscard]] const render::Camera& camera() const noexcept { return m_camera; }
    [[nodiscard]] const Parallax& parallax() const noexcept { return m_parallax; }
    [[nodiscard]] scene::Entity player() const noexcept { return m_player; }
    // Для заголовка окна: название карты и клетка героя.
    [[nodiscard]] std::string statusText() const;
    [[nodiscard]] const std::string& mapName() const noexcept { return m_mapName; }
    // Сущностей мира карты (герой, события) — счётчик профайлера.
    [[nodiscard]] std::uint32_t entityCount() const noexcept;
    // Живых частиц карты и погоды (строка «Рендер» панели отладки).
    [[nodiscard]] int particleCount() const noexcept {
        return (m_particles ? m_particles->alive() : 0) + m_context.weather.particleCount();
    }
    // Освещение и тени последнего кадра (M13d; строка «Время» панели отладки, тесты).
    [[nodiscard]] const MapLighting& lighting() const noexcept { return m_lighting; }
    // Источники звука страниц (M15b): что звучит — для отладки и тестов.
    [[nodiscard]] const SoundSources& soundSources() const noexcept { return m_soundSources; }
    // Эффект частиц effect (particles.json) на герое (kRoutePlayer), событии по ID или в клетке (kParticlesAtCell):
    // once — частицы рождаются в пределах длительности эффекта (без неё — секунду); stop — снять (effect 0 — все
    // эффекты цели из команд и плагинов). false — эффекта или цели нет.
    bool playParticles(int effect, int target, int x, int y, data::ParticlesMode mode);

    // Контрольный хеш (M16c, gameplay/state_hash.hpp): мир карты — карта, герой и события (клетки, направления, точное
    // положение, страницы, маршруты), идущее событие; генераторы карты — ходьба и встречи.
    void hashWorld(StateHasher& hasher) const;
    void hashRandom(StateHasher& hasher) const;

    // Снимок для сохранения: GameState, клетка героя, положения событий, музыка. Данные плагинов
    // добавляет плеер.
    [[nodiscard]] GameSnapshot snapshot() const;
    // Можно ли сейчас делать снимок: нет события (кроме параллельных) и перехода.
    [[nodiscard]] bool canSnapshot() const noexcept;
    // На карте ничего не идёт: нет события (кроме параллельных), перехода, сообщения, встречи с врагом и
    // открытого экрана — безопасный момент для горячей перезагрузки (решение 4 плана M6e).
    [[nodiscard]] bool idle() const noexcept;

    [[nodiscard]] const MessageModel& messages() const noexcept { return m_messages; }
    // Идёт событие, которое останавливает героя (не параллельное).
    [[nodiscard]] bool eventRunning() const noexcept { return m_interpreter.running(); }
    // Сущность события по ID (kNoEntity — нет такого).
    [[nodiscard]] scene::Entity eventEntity(int eventId) const noexcept;
    // Активная страница события (-1 — нет).
    [[nodiscard]] int eventPage(int eventId) const noexcept;

private:
    // Маршрут движения персонажа: из команды "move-route" (forced) или из страницы ("route").
    struct RouteRunner {
        data::MoveRoute route;
        std::size_t index = 0;
        int wait = 0;
        int stepTicks = kWalkStepTicks; // скорость, её меняет шаг "speed"
        bool forced = false;
    };

    // Событие карты во время игры.
    struct EventSlot {
        scene::Entity entity = scene::kNoEntity;
        int page = -1;
        std::optional<Direction> prelockDirection; // направление до разговора
        std::unique_ptr<EventInterpreter> parallel; // для страницы с триггером parallel
        std::optional<RouteRunner> route;
        // Маршрут страницы, прерванный маршрутом из команды: когда тот кончится, он идёт дальше с того же шага, как
        // после memorizeMoveRoute / restoreMoveRoute в RPG Maker, и доигрывает остаток своего ожидания.
        std::optional<RouteRunner> suspendedRoute;
        bool pageRouteDone = false; // маршрут страницы без повтора пройден — заново не начинается
        // «Сквозь» последним задал шаг "through" маршрута страницы, а не маршрута из команды: в снимке оно — часть
        // состояния маршрута (SavedEvent::routeThrough).
        bool pageRouteThrough = false;
        int stepTicks = kWalkStepTicks;
        int idle = 0; // шагов до следующего самостоятельного движения
        // Постоянный эффект частиц страницы (M13a) и его ID.
        scene::ParticleHandle particles;
        int particlesEffect = 0;
        // Свет из команды «Свет» (M13d): вместо света страницы, до перехода; в снимке.
        std::optional<data::LightSource> commandLight;
        // Материал плагина (shaders.material, M13e): вместо материала страницы, до перехода; в снимке.
        std::optional<data::MaterialSetting> commandMaterial;
    };

    // Свет плагина (lights.add, M13d): точка в лп мира, до ухода с карты.
    struct PluginLight {
        int id = 0;
        float x = 0.0f;
        float y = 0.0f;
        data::LightSource light;
    };

    // Эффект частиц из команды или плагина.
    struct ParticleRun {
        scene::ParticleHandle handle;
        int effect = 0;
        int target = data::kRouteThisEvent; // kRoutePlayer, ID события или kParticlesAtCell
        int x = 0; // клетка (kParticlesAtCell)
        int y = 0;
        int stopIn = -1; // шагов до конца рождения ("once"); -1 — пока не снят
    };

    // Параллельное общее событие.
    struct CommonRunner {
        const data::CommonEventDef* def = nullptr;
        std::unique_ptr<EventInterpreter> interpreter;
    };

    MapScene(MapContext& context, std::shared_ptr<MapWorld> world, core::Handle<MapAtlas> atlas, std::string mapName);

    // --- события (map_events.cpp) ---
    void refreshPages(bool force);
    void applyPage(std::size_t index, int page);
    [[nodiscard]] const data::EventPage* activePageOf(std::size_t index) const;
    [[nodiscard]] std::optional<std::size_t> eventIndex(int eventId) const;
    // Событие в клетке с активной страницей, у которой триггер из списка и приоритет:
    // same == true — «на уровне персонажей», false — «ниже» или «выше».
    [[nodiscard]] std::optional<std::size_t> findEvent(physics::Cell cell, bool same,
                                                       std::initializer_list<data::EventTrigger> triggers) const;
    void startEvent(std::size_t index, bool faceHero);
    void finishEvent();
    void startAutorun();
    void updateParallel();
    void performTransfer();

    // EventHost
    void transfer(const data::TransferCommand& command) override;
    bool startRoute(int target, int eventId, const data::MoveRoute& route) override;
    [[nodiscard]] bool routeRunning(int target, int eventId) const override;
    [[nodiscard]] const data::CommonEventDef* commonEvent(int id) const override;
    void playMusic(const data::PlayMusicCommand& command) override;
    void playSound(const data::PlaySoundCommand& command, int eventId) override;
    bool audioCommand(const data::EventCommand& command) override;
    [[nodiscard]] bool jinglePlaying() const override;
    std::optional<std::string> pluginCommand(const data::PluginCommand& command, int eventId) override;
    void script(const data::ScriptCommand& command, int eventId) override;
    bool openShop(const data::ShopCommand& command) override;
    bool openMenu() override;
    bool openSaveMenu() override;
    bool openNameInput(const data::NameInputCommand& command) override;
    bool openBattle(const data::BattleCommand& command) override;
    [[nodiscard]] std::optional<BattleOutcome> takeBattleOutcome() override {
        return std::exchange(m_battleOutcome, {});
    }
    [[nodiscard]] bool screenOpen() const override { return m_screenOpen; }
    bool screenCommand(const data::EventCommand& command) override;
    // PluginScreen: screen.* и particles.* плагинов (API уровня 4).
    bool pluginCommand(const data::EventCommand& command) override;
    [[nodiscard]] data::WeatherSetting currentWeather() const override { return m_context.weather.current(); }
    // Погода к setting за frames шагов (команда, плагин): гроза — с новым зерном молний; изменилась — событие шины.
    void changeWeather(const data::WeatherSetting& setting, int frames);
    void particles(const data::ParticlesCommand& command, int eventId) override;
    // Камера и параллакс (M13c, map_events.cpp): команды событий и плагинов.
    bool cameraCommand(const data::EventCommand& command, int eventId) override;
    [[nodiscard]] bool mapScrolling() const override { return m_camera.scrolling(); }
    // Свет (M13d, map_events.cpp): команда «Свет» у героя или события; свет плагинов (lights.add и lights.remove).
    bool lightCommand(const data::LightCommand& command, int eventId) override;
    int addLight(float cellX, float cellY, const data::LightSource& light) override;
    bool removeLight(int id) override;
    // Материал персонажа (M13e, map_events.cpp): shaders.material плагинов — у героя или события.
    bool setMaterial(int target, const std::optional<data::MaterialSetting>& material) override;
    // Материал сущности — из настройки (nullptr — снять); шейдера нет — без материала (в логе).
    void applyMaterial(scene::Entity entity, const data::MaterialSetting* setting);
    // Материал события: из плагина или страницы.
    void refreshMaterial(std::size_t index);
    // Свет события: из команды, страницы или тайла её графики; nullptr — не светит.
    [[nodiscard]] const data::LightSource* eventLight(std::size_t index) const;
    // Частицы (map_events.cpp): точка цели в пикселях мира (середина клетки); nullopt — цели нет.
    [[nodiscard]] std::optional<std::pair<float, float>> particleAnchor(int target, int x, int y) const;
    // Запустить эффект effect в точке; пустой хэндл — эффекта нет.
    scene::ParticleHandle startParticles(int effect, float x, float y);
    // Шаг частиц: эффекты следуют за целями, "once" гаснут, отработавшие убираются.
    void updateParticles();
    // Выполнить общее событие, зарезервированное меню (эффект предмета).
    void startReservedCommon();
    // Герой закончил шаг: яд и снятие состояний по шагам, случайная встреча.
    void afterHeroStep();
    // Случайная встреча (регионы и "encounters" карты, решение 4 M4b): true — бой начат.
    bool checkEncounter();
    void resetEncounter();
    // Переход «встреча с врагом» (решение 4 M4c): музыка боя сразу, две вспышки, наезд камеры на
    // героя с затемнением — потом экран боя. Музыка карты запоминается и после боя продолжается.
    void beginEncounter(std::unique_ptr<scene::Scene> battle, int troop);
    void updateEncounter();
    void drawEncounter(render::Renderer& renderer);
    // Наезд камеры (1 — нет).
    [[nodiscard]] float encounterZoom() const noexcept;

    // --- движение (map_movement.cpp) ---
    void updateMovement(bool eventBusy);
    // Один шаг маршрута; true — маршрут закончился.
    bool runRoute(scene::Entity entity, RouteRunner& runner);
    // Загрузка: маршрут страницы события продолжается с сохранённого шага с той же скоростью и «сквозь», пройденный
    // без повтора остаётся пройденным — если у активной страницы тот же маршрут (SavedEvent::routeHash); «сквозь» из
    // маршрута команды — как при сохранении, если номер активной страницы тот же.
    void restorePageState(std::size_t index, const SavedEvent& saved);
    // Самостоятельное движение жителя по типу движения страницы.
    void selfMove(std::size_t index);
    // Шаг персонажа; если шагнуть нельзя из-за героя — проверить триггер event-touch.
    bool stepCharacter(scene::Entity entity, Direction direction, int stepTicks);
    [[nodiscard]] Direction resolveDirection(scene::Entity entity, data::RouteDirection direction);
    [[nodiscard]] Direction directionToPlayer(scene::Entity entity, bool away);
    // Герой: клетка, на которую он пришёл (finishedStep), и ввод — клавиши, стик, крестовина. inputBlocked —
    // ввод забрало сообщение параллельного события: остаётся только проверка клетки.
    void controlPlayer(bool finishedStep, bool inputBlocked);
    // Событие поворачивается к герою при запуске (триггер «действие»).
    [[nodiscard]] bool facesHero(std::size_t index) const;

    [[nodiscard]] std::optional<StepIntent> keyboardIntent() const;

    // --- камера (map_scene.cpp, M13c) ---
    // Шаг карты без камеры: события, движение, ввод.
    void updateMap();
    // Шаг камеры — в конце каждого шага сцены: центр идёт к цели (середина клетки героя, события или точка).
    void updateCamera();
    // Точка, за которой следит камера (лп, без интерполяции).
    [[nodiscard]] std::pair<float, float> cameraTarget() const;
    // Камера сразу в цели: вход на карту, перенос по той же карте, загрузка.
    void jumpCamera();

    // --- позиционный звук (map_events.cpp, M15b) ---
    // Источники звука страниц: каждый шаг сцены — после камеры (слушатель — её центр).
    void updateSoundSources();
    // Звуки шагов героя по тегу местности (кадр "footstep" листа).
    void playFootsteps();
    // Слушатель — центр камеры, клетки.
    [[nodiscard]] std::pair<float, float> listener() const;

    // --- отрисовка (map_scene.cpp) ---
    void buildTileLayers(render::Renderer& renderer);
    // Спрайты части (часть тенетайла, анитайл или клетка автотайла с тенью) в атласе карты в этом кадре.
    [[nodiscard]] int pieceSprites(const ShadowtilePiece& piece, std::array<PieceSprite, 4>& out) const;
    // Хозяин источника и тени — персонаж (свой фонарь его не затеняет).
    [[nodiscard]] static std::uint64_t ownerOf(scene::Entity entity);
    void drawCharacters(render::Renderer& renderer, std::span<const MapWorld::CharacterDraw> characters, double alpha,
                        double scale);
    // Освещение и тени кадра (M13d): источники и тени — в маску и карту освещения до мира. firstShadowLayer —
    // первый слой с флажком «отбрасывает тень» (нет — число слоёв): перед ним маска ложится на мир.
    void prepareLighting(render::Renderer& renderer, const render::RectF& view, double alpha, double scale,
                         std::span<const MapWorld::CharacterDraw> characters);
    void drawUi(render::Renderer& renderer, double alpha);
    void drawMapBanner(render::Renderer& renderer);
    void drawSafeArea(render::Renderer& renderer);
    void drawDebugPanel(render::Renderer& renderer);
    // График времени кадров за 2 с по фазам (профайлер) в прямоугольнике; ширина — вся, высота — по ней.
    void drawProfileGraph(render::Renderer& renderer, float x, float y, float width, float height, double scale);

    MapContext& m_context;
    // Общий с подготовкой в фоне (prepare): атлас тайлов собирается по таблице тайлов мира.
    std::shared_ptr<MapWorld> m_world;
    core::Handle<MapDocument> m_document;
    // Атлас в реестре ресурсов: пересобран (изменился мастер-файл, горячая перезагрузка) — версия другая, меши слоёв
    // строятся заново.
    core::Handle<MapAtlas> m_atlas;
    std::uint32_t m_atlasVersion = 0;

    MapTileGraphics m_tiles;
    scene::Entity m_player = scene::kNoEntity;
    std::string m_mapName;

    // Сообщения — раньше всех интерпретаторов: члены разрушаются в обратном порядке, а интерпретатор,
    // ждавший ответа, при разрушении отменяет своё сообщение (иначе — запись в уже разрушенную модель).
    MessageModel m_messages;
    // События: слоты по порядку map().events, листы персонажей всех страниц (загружены заранее).
    std::vector<EventSlot> m_events;
    std::vector<CommonRunner> m_commonParallel;
    std::map<std::string, core::Handle<CharacterSheet>, std::less<>> m_sheets; // и лист героя
    // Запас вокруг видимой области для персонажей (drawCharacters): самый большой кадр листов карты и героя —
    // спрайт выше или шире клетки виден раньше неё.
    float m_spriteMargin = 0.0f;
    std::uint64_t m_seenRevision = 0;
    EventInterpreter m_interpreter;
    std::optional<std::size_t> m_runningEvent; // событие карты в основном интерпретаторе
    std::optional<data::TransferCommand> m_pendingTransfer;
    bool m_transferring = false;
    bool m_entered = false; // start() уже был: следующий — возврат из меню или магазина
    bool m_covered = false; // сверху меню или магазин
    input::ContextScope m_inputContext; // контекст ввода «карта», пока карта сверху (M16a)
    bool m_screenOpen = false; // открыт экран, которого ждёт событие (shop, open-menu, battle)
    // Бой поверх карты (команда battle или случайная встреча) — с переходом до конца: HP, состояния и
    // предметы в GameState — боевые, снимок для сохранения делать нельзя.
    bool m_battleRunning = false;
    std::optional<BattleOutcome> m_battleOutcome; // исход последнего боя для интерпретатора
    bool m_autosaveOnEnter = false;
    std::optional<AudioSnapshot> m_restoredAudio; // звук из снимка при загрузке (M15a)
    bool m_weatherEntered = false; // при входе погода сменилась: событие шины — в start()
    // Фильтры мира кадра: движка и плагинов (M13e) — вектор живёт со сценой, без выделений памяти в кадре.
    std::vector<render::ScreenFilter> m_worldFilters;
    // Материал персонажа в кадре (drawCharacters): шейдер и параметры — без выделений памяти.
    render::Shader m_materialShader;
    render::ShaderParams m_materialParams;

    std::optional<RouteRunner> m_playerRoute;
    // Случайное движение жителей (PCG32, M16c): с постоянным зерном при входе на карту, после загрузки — с состоянием
    // из снимка.
    core::Random m_random{20261128u};
    core::Random m_encounterRandom; // шаги до встречи и выбор группы — повторяемо
    int m_encounterCount = -1; // шагов до случайной встречи (-1 — ещё не брошено)
    static constexpr int kFlashSteps = 24; // вспышка экрана от урона «каждый ход» (шагов)
    // Частицы карты (M13a): эффекты страниц событий, команд и плагинов. nullptr — возможность «Частицы» выключена
    // (M14b): система не создаётся.
    std::unique_ptr<scene::ParticleSystem> m_particles;
    std::vector<ParticleRun> m_particleRuns;
    // Переход к бою: шаг перехода (-1 — нет) и экран боя, который откроется после него. Музыку и фон карты до боя
    // помнит MapContext::gameAudio (M15a): после боя они продолжаются.
    std::unique_ptr<scene::Scene> m_encounterBattle;
    int m_encounterStep = -1;
    static constexpr int kEncounterFlashSteps = 18; // две вспышки
    static constexpr int kEncounterSteps = 44; // всего (около 0,7 с)

    // Слои параллакса (M13c): из карты, команда «Параллакс» их меняет.
    Parallax m_parallax;
    // Камера (M13c): следует за героем (kRoutePlayer), событием по ID или стоит в точке (kCameraPoint).
    static constexpr int kCameraPoint = data::kCameraStay;
    render::Camera m_camera;
    int m_cameraTarget = data::kRoutePlayer;
    float m_cameraPointX = 0.0f; // точка kCameraPoint, лп
    float m_cameraPointY = 0.0f;
    // Переходы камеры через край зацикленной карты в прошлом кадре: погода на экране от переноса не прыгает.
    std::int64_t m_drawnWrapsX = 0;
    std::int64_t m_drawnWrapsY = 0;

    // Освещение и тени (M13d): источники тайлов карты, маска и карта освещения кадра. События со светом — списком
    // (m_litEvents), он пересобирается после смены страниц и команды «Свет».
    MapLighting m_lighting;
    std::vector<std::size_t> m_litEvents;
    bool m_litEventsDirty = true;
    std::vector<PluginLight> m_pluginLights;
    int m_nextPluginLight = 1;
    static constexpr std::size_t kMaxPluginLights = 256;
    bool m_lightingLogged = false; // первый кадр со светом записан в лог (проверки)

    // Позиционный звук (M15b): источники страниц, список кадра (без выделений после первого), размер вида для
    // «только на экране» (лп, из последнего кадра; 0 — кадра ещё не было) и счётчик шагов героя (высота шага).
    SoundSources m_soundSources;
    std::vector<SoundSources::Source> m_soundSourceList;
    float m_viewWidth = 0.0f;
    float m_viewHeight = 0.0f;
    int m_footstepCount = 0;
};

} // namespace rccfrg::gameplay
