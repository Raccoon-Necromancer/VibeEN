#pragma once

#include <rccfrg/core/profiler.hpp>
#include <rccfrg/data/database.hpp>
#include <rccfrg/data/event.hpp>
#include <rccfrg/data/map.hpp>
#include <rccfrg/gameplay/game_state.hpp>
#include <rccfrg/gameplay/message.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace rccfrg::gameplay {

// Активная страница события: последняя, условия которой выполнены; -1 — ни одной.
[[nodiscard]] int activePage(const data::MapEventDef& event, const GameState& state, std::string_view mapId);

// Чем закончился бой (команда "battle").
enum class BattleOutcome : std::uint8_t { Victory, Escape, Defeat };

// То, что команды событий делают за пределами интерпретатора: карта, движение, звук.
// Реализует карта (MapScene); в тестах — заглушка.
class EventHost {
public:
    virtual ~EventHost() = default;

    // Перенос героя. После него событие заканчивается: команды старой карты больше не выполняются.
    virtual void transfer(const data::TransferCommand& command) = 0;
    // Маршрут для героя (kRoutePlayer), самого события (kRouteThisEvent) или события по ID.
    // false — такого персонажа нет.
    virtual bool startRoute(int target, int eventId, const data::MoveRoute& route) = 0;
    [[nodiscard]] virtual bool routeRunning(int target, int eventId) const = 0;
    [[nodiscard]] virtual const data::CommonEventDef* commonEvent(int id) const = 0;
    virtual void playMusic(const data::PlayMusicCommand& command) = 0;
    // eventId — событие, которое выполняет команду (0 — общее или боевое): цель "this" звука с позицией (M15b).
    virtual void playSound(const data::PlaySoundCommand& command, int eventId) = 0;
    // Команда плагина: строка — показать сообщением; nullopt — ничего.
    virtual std::optional<std::string> pluginCommand(const data::PluginCommand& command, int eventId) = 0;
    virtual void script(const data::ScriptCommand& command, int eventId) = 0;
    // Магазин и главное меню поверх карты. false — экранов нет (проверки без окна): команда
    // пропускается. Пока экран открыт (screenOpen), событие ждёт.
    virtual bool openShop(const data::ShopCommand& /*command*/) { return false; }
    virtual bool openMenu() { return false; }
    virtual bool openSaveMenu() { return false; }
    // Экран «Ввод имени» (команда "name-input", M16a); false — экранов нет (или бой): команда пропускается.
    virtual bool openNameInput(const data::NameInputCommand& /*command*/) { return false; }
    // Бой (команда "battle") — экран поверх карты, событие ждёт его конца; false — экранов нет,
    // команда пропускается. Исход боя забирают после закрытия экрана (nullopt — неизвестен:
    // после поражения игра ушла на титул или загрузку).
    virtual bool openBattle(const data::BattleCommand& /*command*/) { return false; }
    [[nodiscard]] virtual std::optional<BattleOutcome> takeBattleOutcome() { return std::nullopt; }
    // Команды "change-hp", "change-state", "enemy-escape". В бою их выполняет бой (персонажей
    // и врагов); true — выполнено. false — вне боя: персонажей меняет интерпретатор (Party),
    // а команды для врагов пропускаются.
    virtual bool changeHp(const data::ChangeHpCommand& /*command*/) { return false; }
    virtual bool changeState(const data::ChangeStateCommand& /*command*/) { return false; }
    virtual bool enemyEscape(const data::EnemyEscapeCommand& /*command*/) { return false; }
    [[nodiscard]] virtual bool screenOpen() const { return false; }
    // Команды экрана "screen-tone", "screen-flash", "screen-effect" (M13a) — тон и эффекты мира — и "weather" (M13b).
    // false — команда пропущена (в бою их нет): "wait" не ждёт.
    virtual bool screenCommand(const data::EventCommand& /*command*/) { return false; }
    // Команда "particles": эффект частиц на цели (eventId — событие, которое выполняет команду).
    virtual void particles(const data::ParticlesCommand& /*command*/, int /*eventId*/) {}
    // Команды камеры "scroll-map", "camera", "camera-zoom", "screen-shake" и "parallax" (M13c); eventId — событие,
    // которое выполняет команду ("camera" с "this"). false — команда пропущена (в бою камеры нет): "wait" не ждёт.
    virtual bool cameraCommand(const data::EventCommand& /*command*/, int /*eventId*/) { return false; }
    // Прокрутка карты ещё идёт ("scroll-map" с "wait").
    [[nodiscard]] virtual bool mapScrolling() const { return false; }
    // Команда "light" (M13d): свет героя или события (eventId — событие, которое выполняет команду). false — нет цели
    // или команда пропущена (в бою света нет).
    virtual bool lightCommand(const data::LightCommand& /*command*/, int /*eventId*/) { return false; }
    // Команды звука M15a: "play-ambience", "stop-ambience", "play-jingle", "fade-music", "save-music",
    // "restore-music", "stop-sounds", и "audio-effect" (M15c) — gameplay::GameAudio. false — команда пропущена (звука
    // нет): "wait" не ждёт.
    virtual bool audioCommand(const data::EventCommand& /*command*/) { return false; }
    // Джингл ещё звучит ("play-jingle" с "wait").
    [[nodiscard]] virtual bool jinglePlaying() const { return false; }
};

// Интерпретатор команд события — сопрограмма: стек кадров (список команд, индекс следующей).
// update() выполняет команды до первого ожидания (сообщение открыто, выбор не сделан,
// "wait" N шагов, маршрут с "wait", открытый магазин или меню, прокрутка карты с "wait") и продолжает с того же места в
// следующем шаге. Ветви "choice" и "if", тело "loop" и общее событие из "call-common" — новые кадры стека. Если окно
// сообщений занято другим событием (параллельным), сообщение ждёт своей очереди.
//
// Списки команд принадлежат карте (data::MapDef) и должны жить, пока событие идёт.
class EventInterpreter {
public:
    // Предохранитель от бесконечных циклов: сколько команд выполняется за шаг, не больше.
    static constexpr int kMaxCommandsPerStep = 10000;
    // Глубина вложенности (ветви, циклы, общие события), больше которой "call-common" не идёт.
    static constexpr std::size_t kMaxDepth = 100;

    // host может быть nullptr: тогда перенос, маршруты, звук и общие события пропускаются.
    // database — определения для команд партии (опыт, уровни, вход в партию); nullptr — пустая БД:
    // золото и инвентарь меняются, а команды персонажей пропускаются.
    // features — выключатели возможностей проекта (M14b): команды выключенной возможности пропускаются, о каждой
    // команде — одно предупреждение в лог за запуск игры; «Бой» при выключенном бое идёт по ветви «Победа» без
    // наград. nullptr — всё включено. Должны жить дольше интерпретатора.
    EventInterpreter(GameState& state, MessageModel& messages, EventHost* host = nullptr,
                     const data::Database* database = nullptr, const data::Features* features = nullptr);
    ~EventInterpreter();

    EventInterpreter(const EventInterpreter&) = delete;
    EventInterpreter& operator=(const EventInterpreter&) = delete;

    // Начать список команд события eventId на карте mapId (для локальных переключателей).
    void start(const data::CommandList& commands, std::string mapId, int eventId);
    // Чьё время считает профайлер (решение 1 плана M6e). start() ставит «событие eventId карты mapId»;
    // страницу, общее или боевое событие задаёт тот, кто запустил.
    void setProfileSource(core::ProfileSource source) { m_source = std::move(source); }
    // Остановить; открытое этим событием сообщение закрывается.
    void stop();

    [[nodiscard]] bool running() const noexcept { return !m_stack.empty(); }
    [[nodiscard]] int eventId() const noexcept { return m_eventId; }

    void update();

private:
    struct Frame {
        const data::CommandList* list = nullptr;
        std::size_t index = 0;
        bool loop = false; // тело "loop": после конца — снова с начала
    };

    // Шаг без замера времени (update() — с замером, когда профайлер включён).
    void step();
    // false — команда начала ожидание, выполнение шага закончено.
    bool execute(const data::EventCommand& command);
    void breakLoop();
    void showText(const data::TextCommand& text);
    void showChoice(const data::ChoiceCommand& choice, const data::TextCommand* text);
    void pushBranch(const data::CommandList& list);
    // Команда выключенной возможности (M14b): true — пропущена (продолжать), иначе выполнять как обычно.
    bool skipDisabled(const data::EventCommand& command);

    GameState& m_state;
    MessageModel& m_messages;
    EventHost* m_host;
    const data::Database& m_database;
    const data::Features* m_features = nullptr;
    std::vector<Frame> m_stack;
    std::string m_mapId;
    int m_eventId = 0;

    bool m_waitMessage = false;
    const data::ChoiceCommand* m_pendingChoice = nullptr; // выбор, ответа на который ждём
    int m_waitFrames = 0;
    std::optional<int> m_waitRoute; // цель маршрута, конца которого ждём
    bool m_waitScreen = false; // ждём, пока закроется магазин, меню или бой
    bool m_waitScroll = false; // ждём конца прокрутки карты
    bool m_waitJingle = false; // ждём конца джингла (M15a)
    const data::BattleCommand* m_pendingBattle = nullptr; // бой, исхода которого ждём
    core::ProfileSource m_source;
};

} // namespace rccfrg::gameplay
