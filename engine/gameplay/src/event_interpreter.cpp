#include <rccfrg/gameplay/event_interpreter.hpp>

#include <rccfrg/gameplay/day_time.hpp>
#include <rccfrg/gameplay/events.hpp>

#include <array>
#include <atomic>

#include <rccfrg/core/frame_arena.hpp>
#include <rccfrg/core/log.hpp>
#include <rccfrg/gameplay/party.hpp>

#include <type_traits>
#include <utility>
#include <variant>

namespace rccfrg::gameplay {

// ---------------------------------------------------------------------------------------------
// MessageModel

void MessageModel::open(MessageRequest request) {
    // Номер — общий для всех моделей (карта, бой, следующая карта): окно сообщений одно на всю
    // игру и узнаёт новое сообщение по номеру. Свой счётчик у каждой модели повторялся — и после
    // загрузки или перехода окно показывало прежний текст с тем же номером.
    static std::atomic<std::uint64_t> next{0};
    m_request = std::move(request);
    m_state = State::Open;
    m_answer = -1;
    m_serial = ++next;
}

std::optional<int> MessageModel::takeAnswer() {
    if (m_state != State::Answered) {
        return std::nullopt;
    }
    m_state = State::Idle;
    return m_answer;
}

void MessageModel::answer(int choice) {
    if (m_state != State::Open) {
        return;
    }
    m_answer = choice;
    m_state = State::Answered;
}

// ---------------------------------------------------------------------------------------------

int activePage(const data::MapEventDef& event, const GameState& state, std::string_view mapId) {
    for (std::size_t i = event.pages.size(); i-- > 0;) {
        if (state.check(event.pages[i].conditions, mapId, event.id)) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

namespace {

const data::Database& emptyDatabase() {
    static const data::Database kEmpty;
    return kEmpty;
}

} // namespace

EventInterpreter::EventInterpreter(GameState& state, MessageModel& messages, EventHost* host,
                                   const data::Database* database, const data::Features* features)
    : m_state(state), m_messages(messages), m_host(host), m_database(database != nullptr ? *database : emptyDatabase()),
      m_features(features) {}

bool EventInterpreter::skipDisabled(const data::EventCommand& command) {
    const data::FeatureInfo* feature = data::commandFeature(command);
    if (feature == nullptr || data::featureEnabled(*m_features, *feature)) {
        return false;
    }
    // Одно предупреждение на команду за запуск игры: событие с параллельным триггером повторяло бы его каждый шаг.
    static std::array<std::atomic<bool>, std::variant_size_v<decltype(data::EventCommand::body)>> warned{};
    if (!warned[command.body.index()].exchange(true)) {
        const std::string_view name = data::commandName(command);
        RCCFRG_LOG_WARN("event",
                        "Событие %d: команда «%.*s» пропущена — возможность «%.*s» выключена (\"features\" файла "
                        "проекта)",
                        m_eventId, static_cast<int>(name.size()), name.data(), static_cast<int>(feature->id.size()),
                        feature->id.data());
    }
    // Бой выключен: событие идёт дальше, будто бой выигран, — по ветви «Победа», без наград.
    if (const auto* battle = std::get_if<data::BattleCommand>(&command.body)) {
        pushBranch(battle->win);
    }
    return true;
}

void EventInterpreter::start(const data::CommandList& commands, std::string mapId, int eventId) {
    stop();
    m_source = {core::ProfileSource::Kind::MapEvent, mapId, eventId, -1, {}, {}};
    m_mapId = std::move(mapId);
    m_eventId = eventId;
    m_stack.push_back({&commands, 0});
}

EventInterpreter::~EventInterpreter() {
    stop();
}

void EventInterpreter::stop() {
    if (m_waitMessage) {
        m_messages.cancel();
    }
    m_stack.clear();
    m_waitMessage = false;
    m_pendingChoice = nullptr;
    m_waitFrames = 0;
    m_waitRoute.reset();
    m_waitScreen = false;
    m_waitScroll = false;
    m_waitJingle = false;
    m_pendingBattle = nullptr;
}

void EventInterpreter::pushBranch(const data::CommandList& list) {
    if (!list.empty()) {
        m_stack.push_back({&list, 0});
    }
}

void EventInterpreter::update() {
    core::Profiler& profiler = core::profiler();
    if (!profiler.enabled() || m_stack.empty()) {
        step();
        return;
    }
    // Событие может закончиться и запустить другое: имя карты — копией в кадровой арене (без выделения памяти).
    const core::FrameString map(m_source.map, &core::frameArena());
    const core::ProfileSourceRef source(m_source.kind, map, m_source.id, m_source.page, m_source.plugin, m_source.what);
    const auto started = core::Profiler::Clock::now();
    {
        RCCFRG_PROFILE_ZONE(core::ProfilePhase::Events, "Событие");
        step();
    }
    profiler.addSlow(source, std::chrono::duration<double, std::milli>(core::Profiler::Clock::now() - started).count());
}

void EventInterpreter::step() {
    if (m_waitMessage) {
        const std::optional<int> answer = m_messages.takeAnswer();
        if (!answer) {
            return;
        }
        m_waitMessage = false;
        if (const data::ChoiceCommand* choice = std::exchange(m_pendingChoice, nullptr)) {
            const int index = *answer;
            if (index >= 0 && static_cast<std::size_t>(index) < choice->branches.size()) {
                pushBranch(choice->branches[static_cast<std::size_t>(index)]);
            } else {
                RCCFRG_LOG_WARN("event", "Событие %d: ответ %d вне вариантов выбора", m_eventId, index);
            }
        }
    }
    if (m_waitFrames > 0) {
        if (--m_waitFrames > 0) {
            return;
        }
    }
    if (m_waitRoute) {
        if (m_host != nullptr && m_host->routeRunning(*m_waitRoute, m_eventId)) {
            return;
        }
        m_waitRoute.reset();
    }
    if (m_waitScroll) {
        if (m_host != nullptr && m_host->mapScrolling()) {
            return;
        }
        m_waitScroll = false;
    }
    if (m_waitJingle) {
        if (m_host != nullptr && m_host->jinglePlaying()) {
            return;
        }
        m_waitJingle = false;
    }
    if (m_waitScreen) {
        if (m_host != nullptr && m_host->screenOpen()) {
            return;
        }
        m_waitScreen = false;
        if (const data::BattleCommand* battle = std::exchange(m_pendingBattle, nullptr)) {
            const std::optional<BattleOutcome> outcome = m_host != nullptr ? m_host->takeBattleOutcome() : std::nullopt;
            if (outcome == BattleOutcome::Victory) {
                pushBranch(battle->win);
            } else if (outcome == BattleOutcome::Escape) {
                pushBranch(battle->escape);
            } else if (outcome == BattleOutcome::Defeat) {
                pushBranch(battle->lose);
            }
        }
    }

    for (int executed = 0; executed < kMaxCommandsPerStep; ++executed) {
        // Закончившиеся списки снимаются со стека: продолжается список, из которого пришли в ветвь.
        // Тело цикла начинается заново.
        while (!m_stack.empty() && m_stack.back().index >= m_stack.back().list->size()) {
            if (m_stack.back().loop) {
                m_stack.back().index = 0;
                break;
            }
            m_stack.pop_back();
        }
        if (m_stack.empty()) {
            return;
        }
        Frame& frame = m_stack.back();
        const data::EventCommand& command = (*frame.list)[frame.index];
        // Окно занято другим событием: сообщение подождёт, команда не пропадает.
        const bool needsWindow = std::holds_alternative<data::TextCommand>(command.body) ||
                                 std::holds_alternative<data::ChoiceCommand>(command.body) ||
                                 std::holds_alternative<data::PluginCommand>(command.body);
        if (needsWindow && m_messages.busy()) {
            return;
        }
        ++frame.index;
        if (!execute(command)) {
            return;
        }
    }
    RCCFRG_LOG_WARN("event", "Событие %d выполнило %d команд за один шаг: продолжение в следующем", m_eventId,
                    kMaxCommandsPerStep);
}

void EventInterpreter::breakLoop() {
    // Выйти из ближайшего цикла: снять его кадр и всё, что выше (ветви внутри тела).
    while (!m_stack.empty()) {
        const bool loop = m_stack.back().loop;
        m_stack.pop_back();
        if (loop) {
            return;
        }
    }
}

void EventInterpreter::showText(const data::TextCommand& text) {
    // Если сразу за сообщением идёт выбор, они показываются вместе: вопрос остаётся на экране,
    // пока игрок выбирает ответ.
    Frame& frame = m_stack.back();
    if (frame.index < frame.list->size()) {
        if (const auto* choice = std::get_if<data::ChoiceCommand>(&(*frame.list)[frame.index].body)) {
            ++frame.index;
            showChoice(*choice, &text);
            return;
        }
    }
    m_messages.open({text.speaker, text.text, {}, -1});
    m_waitMessage = true;
}

void EventInterpreter::showChoice(const data::ChoiceCommand& choice, const data::TextCommand* text) {
    MessageRequest request;
    if (text != nullptr) {
        request.speaker = text->speaker;
        request.text = text->text;
    }
    request.choices = choice.options;
    request.cancelChoice = choice.cancel;
    m_messages.open(std::move(request));
    m_waitMessage = true;
    m_pendingChoice = &choice;
}

bool EventInterpreter::execute(const data::EventCommand& command) {
    if (m_features != nullptr && skipDisabled(command)) {
        return true;
    }
    return std::visit(
        [this, &command](const auto& cmd) -> bool {
            using T = std::decay_t<decltype(cmd)>;
            if constexpr (std::is_same_v<T, data::TextCommand>) {
                showText(cmd);
                return false;
            } else if constexpr (std::is_same_v<T, data::ChoiceCommand>) {
                showChoice(cmd, nullptr);
                return false;
            } else if constexpr (std::is_same_v<T, data::IfCommand>) {
                pushBranch(m_state.check(cmd.condition, m_mapId, m_eventId) ? cmd.thenBranch : cmd.elseBranch);
                return true;
            } else if constexpr (std::is_same_v<T, data::SetSwitchCommand>) {
                m_state.setSwitch(cmd.id, cmd.value);
                return true;
            } else if constexpr (std::is_same_v<T, data::SetVariableCommand>) {
                m_state.setVariable(cmd.id, data::assign(m_state.variable(cmd.id), cmd.op, cmd.value));
                return true;
            } else if constexpr (std::is_same_v<T, data::SelfSwitchCommand>) {
                m_state.setSelfSwitch(m_mapId, m_eventId, cmd.letter, cmd.value);
                return true;
            } else if constexpr (std::is_same_v<T, data::WaitCommand>) {
                m_waitFrames = cmd.frames;
                return false;
            } else if constexpr (std::is_same_v<T, data::CommentCommand>) {
                return true;
            } else if constexpr (std::is_same_v<T, data::TransferCommand>) {
                if (m_host != nullptr) {
                    m_host->transfer(cmd);
                }
                stop();
                return false;
            } else if constexpr (std::is_same_v<T, data::MoveRouteCommand>) {
                if (m_host == nullptr || !m_host->startRoute(cmd.target, m_eventId, cmd.route)) {
                    RCCFRG_LOG_WARN("event", "Событие %d: маршрут — нет персонажа %d", m_eventId, cmd.target);
                    return true;
                }
                if (cmd.wait && !cmd.route.repeat) {
                    m_waitRoute = cmd.target;
                    return false;
                }
                return true;
            } else if constexpr (std::is_same_v<T, data::CallCommonCommand>) {
                const data::CommonEventDef* common = m_host != nullptr ? m_host->commonEvent(cmd.id) : nullptr;
                if (common == nullptr) {
                    RCCFRG_LOG_WARN("event", "Событие %d: общего события %d нет", m_eventId, cmd.id);
                } else if (m_stack.size() >= kMaxDepth) {
                    RCCFRG_LOG_WARN("event", "Событие %d: слишком глубокая вложенность вызовов общих событий",
                                    m_eventId);
                } else {
                    pushBranch(common->commands);
                }
                return true;
            } else if constexpr (std::is_same_v<T, data::LoopCommand>) {
                m_stack.push_back({&cmd.body, 0, true});
                return true;
            } else if constexpr (std::is_same_v<T, data::BreakCommand>) {
                breakLoop();
                return true;
            } else if constexpr (std::is_same_v<T, data::PlayMusicCommand>) {
                if (m_host != nullptr) {
                    m_host->playMusic(cmd);
                }
                return true;
            } else if constexpr (std::is_same_v<T, data::PlaySoundCommand>) {
                if (m_host != nullptr) {
                    m_host->playSound(cmd, m_eventId);
                }
                return true;
            } else if constexpr (std::is_same_v<T, data::PluginCommand>) {
                if (m_host == nullptr) {
                    return true;
                }
                // Строка от обработчика показывается как обычное сообщение.
                std::optional<std::string> text = m_host->pluginCommand(cmd, m_eventId);
                if (!text) {
                    return true;
                }
                m_messages.open({cmd.speaker, std::move(*text), {}, -1});
                m_waitMessage = true;
                return false;
            } else if constexpr (std::is_same_v<T, data::ScriptCommand>) {
                if (m_host != nullptr) {
                    m_host->script(cmd, m_eventId);
                }
                return true;
            } else if constexpr (std::is_same_v<T, data::ChangeGoldCommand>) {
                Party(m_state, m_database).changeGold(cmd.delta);
                return true;
            } else if constexpr (std::is_same_v<T, data::ChangeItemsCommand>) {
                Party(m_state, m_database).changeItems(cmd.kind, cmd.id, cmd.delta);
                return true;
            } else if constexpr (std::is_same_v<T, data::ChangePartyCommand>) {
                Party party(m_state, m_database);
                if (cmd.add) {
                    party.add(cmd.actor, cmd.initialize);
                } else {
                    party.remove(cmd.actor);
                    if (cmd.initialize) {
                        party.initializeActor(cmd.actor);
                    }
                }
                return true;
            } else if constexpr (std::is_same_v<T, data::ChangeExpCommand>) {
                Party(m_state, m_database).changeExp(cmd.actor, cmd.delta);
                return true;
            } else if constexpr (std::is_same_v<T, data::ChangeLevelCommand>) {
                Party(m_state, m_database).changeLevel(cmd.actor, cmd.delta);
                return true;
            } else if constexpr (std::is_same_v<T, data::RecoverAllCommand>) {
                Party(m_state, m_database).recoverAll(cmd.actor);
                return true;
            } else if constexpr (std::is_same_v<T, data::ShopCommand>) {
                if (m_host != nullptr && m_host->openShop(cmd)) {
                    m_waitScreen = true;
                    return false;
                }
                return true;
            } else if constexpr (std::is_same_v<T, data::OpenMenuCommand>) {
                if (m_host != nullptr && m_host->openMenu()) {
                    m_waitScreen = true;
                    return false;
                }
                return true;
            } else if constexpr (std::is_same_v<T, data::MenuAccessCommand>) {
                m_state.setMenuEnabled(cmd.enabled);
                return true;
            } else if constexpr (std::is_same_v<T, data::SaveMenuCommand>) {
                if (m_host != nullptr && m_host->openSaveMenu()) {
                    m_waitScreen = true;
                    return false;
                }
                return true;
            } else if constexpr (std::is_same_v<T, data::NameInputCommand>) {
                if (m_host != nullptr && m_host->openNameInput(cmd)) {
                    m_waitScreen = true;
                    return false;
                }
                return true;
            } else if constexpr (std::is_same_v<T, data::RumbleCommand>) {
                // Вибрация (M16e): трясёт плеер (геймпад или телефон), событие не ждёт.
                core::events().publish(RumbleRequested{cmd.power, cmd.frames});
                return true;
            } else if constexpr (std::is_same_v<T, data::SaveAccessCommand>) {
                m_state.setSaveEnabled(cmd.enabled);
                return true;
            } else if constexpr (std::is_same_v<T, data::ChangeHpCommand>) {
                if (m_host != nullptr && m_host->changeHp(cmd)) {
                    return true;
                }
                if (cmd.target.enemy) {
                    RCCFRG_LOG_WARN("event", "Событие %d: change-hp для врага вне боя пропущена", m_eventId);
                } else {
                    Party(m_state, m_database).changeHp(cmd.target.id, cmd.delta, cmd.canKnockOut);
                }
                return true;
            } else if constexpr (std::is_same_v<T, data::ChangeStateCommand>) {
                if (m_host != nullptr && m_host->changeState(cmd)) {
                    return true;
                }
                if (cmd.target.enemy) {
                    RCCFRG_LOG_WARN("event", "Событие %d: change-state для врага вне боя пропущена", m_eventId);
                } else if (cmd.add) {
                    Party(m_state, m_database).addState(cmd.target.id, cmd.state);
                } else {
                    Party(m_state, m_database).removeState(cmd.target.id, cmd.state);
                }
                return true;
            } else if constexpr (std::is_same_v<T, data::EnemyEscapeCommand>) {
                if (m_host == nullptr || !m_host->enemyEscape(cmd)) {
                    RCCFRG_LOG_WARN("event", "Событие %d: enemy-escape вне боя пропущена", m_eventId);
                }
                return true;
            } else if constexpr (std::is_same_v<T, data::ScreenToneCommand> ||
                                 std::is_same_v<T, data::ScreenFlashCommand> ||
                                 std::is_same_v<T, data::ScreenEffectCommand> ||
                                 std::is_same_v<T, data::WeatherCommand> ||
                                 std::is_same_v<T, data::ScreenFilterCommand>) {
                // Команды экрана (M13a), погода (M13b) и фильтр плагина (M13e): "wait" — событие ждёт "frames" шагов.
                const bool done = m_host != nullptr && m_host->screenCommand(command);
                if (done && cmd.wait && cmd.frames > 0) {
                    m_waitFrames = cmd.frames;
                    return false;
                }
                return true;
            } else if constexpr (std::is_same_v<T, data::ScrollMapCommand>) {
                // Прокрутка карты (M13c): "wait" — событие ждёт, пока камера не дойдёт.
                if (m_host != nullptr && m_host->cameraCommand(command, m_eventId) && cmd.wait &&
                    m_host->mapScrolling()) {
                    m_waitScroll = true;
                    return false;
                }
                return true;
            } else if constexpr (std::is_same_v<T, data::CameraZoomCommand> ||
                                 std::is_same_v<T, data::ScreenShakeCommand>) {
                // Масштаб и тряска (M13c): "wait" — событие ждёт "frames" шагов.
                const bool done = m_host != nullptr && m_host->cameraCommand(command, m_eventId);
                if (done && cmd.wait && cmd.frames > 0) {
                    m_waitFrames = cmd.frames;
                    return false;
                }
                return true;
            } else if constexpr (std::is_same_v<T, data::CameraCommand> || std::is_same_v<T, data::ParallaxCommand>) {
                if (m_host != nullptr) {
                    (void)m_host->cameraCommand(command, m_eventId);
                }
                return true;
            } else if constexpr (std::is_same_v<T, data::ParticlesCommand>) {
                if (m_host != nullptr) {
                    m_host->particles(cmd, m_eventId);
                }
                return true;
            } else if constexpr (std::is_same_v<T, data::TimeCommand>) {
                // Часы игры (M13d) — в состоянии игры: и в бою.
                applyTimeCommand(m_state, m_database.system.time, cmd);
                RCCFRG_LOG_DEBUG("event", "Событие %d: время суток — день %d, %s%s", m_eventId, m_state.clock().day,
                                 formatClock(m_state.clock()).c_str(), m_state.clock().running ? "" : " (часы стоят)");
                return true;
            } else if constexpr (std::is_same_v<T, data::LightCommand>) {
                if (m_host != nullptr) {
                    (void)m_host->lightCommand(cmd, m_eventId);
                }
                return true;
            } else if constexpr (std::is_same_v<T, data::PlayJingleCommand>) {
                // Джингл (M15a): "wait" — событие ждёт, пока он не доиграет.
                if (m_host != nullptr && m_host->audioCommand(command) && cmd.wait && m_host->jinglePlaying()) {
                    m_waitJingle = true;
                    return false;
                }
                return true;
            } else if constexpr (std::is_same_v<T, data::AudioEffectCommand>) {
                // Эффект звука (M15c): "wait" — событие ждёт конца смены.
                const bool done = m_host != nullptr && m_host->audioCommand(command);
                if (done && cmd.wait && cmd.frames > 0) {
                    m_waitFrames = cmd.frames;
                    return false;
                }
                return true;
            } else if constexpr (std::is_same_v<T, data::PlayAmbienceCommand> ||
                                 std::is_same_v<T, data::StopAmbienceCommand> ||
                                 std::is_same_v<T, data::FadeMusicCommand> ||
                                 std::is_same_v<T, data::SaveMusicCommand> ||
                                 std::is_same_v<T, data::RestoreMusicCommand> ||
                                 std::is_same_v<T, data::StopSoundsCommand>) {
                if (m_host != nullptr) {
                    (void)m_host->audioCommand(command);
                }
                return true;
            } else {
                static_assert(std::is_same_v<T, data::BattleCommand>);
                if (m_host != nullptr && m_host->openBattle(cmd)) {
                    m_waitScreen = true;
                    m_pendingBattle = &cmd;
                    return false;
                }
                RCCFRG_LOG_WARN("event", "Событие %d: бой с группой %d пропущен — экранов нет", m_eventId, cmd.troop);
                return true;
            }
        },
        command.body);
}

} // namespace rccfrg::gameplay
