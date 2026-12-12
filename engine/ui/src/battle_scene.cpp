// Экран боя (docs/architecture/11-ui.md; логика — gameplay/battle, 4.6): вид спереди.
//
// Сверху — журнал боя, посередине — враги на фоне, снизу — команды бойца, чей ход, и партия (имя,
// HP и MP). Экран показывает менеджер боя и передаёт ему выбор игрока; записи журнала появляются
// по одной, «действие» или тап ускоряют. Подача (M4c): враг перед действием подпрыгивает, на целях
// играет анимация эффекта (таймлайн, модуль 6), на её кадре удара — цифры урона и звуки; скорость
// боя и автобой — из настроек игрока.

#include "screen_base.hpp"

#include <rccfrg/anim/effect_player.hpp>
#include <rccfrg/audio/audio.hpp>
#include <rccfrg/core/event_bus.hpp>
#include <rccfrg/core/log.hpp>
#include <rccfrg/core/profiler.hpp>
#include <rccfrg/gameplay/battle/battle.hpp>
#include <rccfrg/gameplay/events.hpp>
#include <rccfrg/gameplay/game_audio.hpp>
#include <rccfrg/input/input.hpp>

#include <algorithm>
#include <cmath>
#include <deque>
#include <map>
#include <string>
#include <vector>

namespace rccfrg::ui {

namespace detail {
namespace {

using gameplay::BattleOutcome;
using gameplay::battle::Action;
using gameplay::battle::ActionKind;
using gameplay::battle::BattleManager;
using gameplay::battle::Battler;
using gameplay::battle::BattlerRef;
using gameplay::battle::Event;
using gameplay::battle::EventKind;
using gameplay::battle::Side;
using render::Color;
using render::RectF;

constexpr int kLineFrames = 42; // сколько шагов запись журнала стоит до следующей
constexpr int kBlinkFrames = 24; // мигание врага от удара
constexpr int kFadeFrames = 36; // враг исчезает
constexpr int kIntroSteps = 24; // экран боя проявляется из чёрного
constexpr int kHopSteps = 14; // враг подпрыгивает перед действием
constexpr int kPopupSteps = 56; // цифра урона видна
constexpr float kPopupFont = 30.0f;
constexpr float kPopupZoomSteps = 9.0f; // наезд цифры (M13e): 2× → 1×
constexpr int kFlashFrames = 20; // строка партии вспыхивает от урона
// Раскладка (лп интерфейса): журнал и партия — полупрозрачные полосы без рамки окна, команды —
// полоса кнопок, видна только в ход бойца. Поле боя — всё, что между ними.
constexpr int kLogLines = 2; // строк журнала на экране
constexpr float kLogRow = 28.0f;
constexpr float kLogFont = 21.0f;
constexpr float kBandPad = 8.0f; // отступ внутри полос
constexpr float kPartyRow = 40.0f; // строка бойца в полосе партии
constexpr int kPartyColumns = 2; // бойцы партии — сеткой: 1 2 / 3 4
constexpr float kPartyColumnGap = 16.0f;
constexpr float kPartyCellMin = 360.0f; // уже — одна колонка (крупный масштаб на узком экране)
constexpr float kCommandBar = 50.0f; // высота полосы команд
const render::Color kBand{0.04f, 0.05f, 0.1f, 0.7f};
constexpr float kReferenceHeight = 720.0f; // изображения врагов нарисованы под эту высоту экрана

// Высота полосы партии в rows строк.
float partyBandHeight(int rows) {
    return kPartyRow * static_cast<float>(std::max(1, rows)) + kBandPad * 2.0f;
}

// Полоса партии внизу экрана: прямоугольник и число колонок сетки бойцов.
struct PartyBand {
    render::RectF rect;
    int columns = 1;
};

PartyBand partyBand(float screenWidth, float screenHeight, int members) {
    // Бойцы партии — сеткой в две колонки (1 2 / 3 4): четверо занимают две строки. Если ячейка выходит
    // уже kPartyCellMin, — одна колонка.
    const float width = screenWidth - kMargin * 2.0f;
    const int count = std::max(1, members);
    const float cellWidth = (width - kBandPad * 2.0f - kPartyColumnGap) / static_cast<float>(kPartyColumns);
    PartyBand band;
    band.columns = count > 1 && cellWidth >= kPartyCellMin ? kPartyColumns : 1;
    const int rows = (count + band.columns - 1) / band.columns;
    const float height = partyBandHeight(rows);
    band.rect = {kMargin, screenHeight - kMargin - height, width, height};
    return band;
}

// Ячейка бойца партии с номером index: сетка columns колонок, по строкам.
render::RectF partyCellIn(const render::RectF& band, int columns, int index) {
    const int column = index % columns;
    const int row = index / columns;
    const float gaps = kPartyColumnGap * static_cast<float>(columns - 1);
    const float width = (band.width - kBandPad * 2.0f - gaps) / static_cast<float>(columns);
    return {band.x + kBandPad + (width + kPartyColumnGap) * static_cast<float>(column),
            band.y + kBandPad + kPartyRow * static_cast<float>(row), width, kPartyRow};
}

enum class Command { Attack, Skill, Item, Guard, Escape, Count };

enum class Mode {
    Playing, // идут записи журнала, ходят враги
    Commands, // команда бойцу партии
    Skills, // список навыков
    Items, // список предметов
    TargetEnemy, // цель среди врагов
    TargetAlly, // цель среди партии
    Rewards // окно наград
};

// Отложенная команда: что выбрано до выбора цели.
struct Pending {
    ActionKind kind = ActionKind::Attack;
    int id = 0;
    Mode back = Mode::Commands; // куда «отмена» из выбора цели
};

[[nodiscard]] bool hasSave(const ScreenScene& screen) {
    return screen.env().flow != nullptr && screen.env().flow->saves().latest().has_value();
}

// Окно «Поражение» (решение 5 плана M4): «Последнее сохранение» — самое свежее по времени (ручное
// или автосохранение; без сохранений пункт недоступен), «В главное меню» — титул. Поверх боя или
// одно на экране (вся партия «Без сил» на карте).
class DefeatPage final : public Page {
public:
    // noFlow — что делать без хода игры (проверки без окна): например, закрыть бой.
    explicit DefeatPage(std::function<void(ScreenScene&)> noFlow) : m_noFlow(std::move(noFlow)) {
        RCCFRG_LOG_INFO("battle", "Окно «Поражение»");
    }

    [[nodiscard]] bool overlay() const override { return true; }

    void update(ScreenScene& screen) override {
        layout(screen);
        if (!m_started) {
            m_started = true;
            m_list.setIndex(hasSave(screen) ? 0 : 1);
            // Музыка поражения — один раз (решение по замечанию после M4c); без неё — тишина. Фон карты и джингл
            // затихают (замечание после M15a): поражение на карте — без птиц и ветра под музыкой поражения.
            if (audio::AudioSystem* audio = screen.env().ui.audio) {
                audio->stopAmbience(-1, 1.0f);
                audio->stopJingle(0.5f);
                const std::string& music = screen.db().system.battle.defeatMusic;
                if (music.empty()) {
                    audio->stopMusic(1.0f);
                } else {
                    audio->playMusicOnce(screen.env().game.paths.resolve(music), 1.0f, 0.5f);
                }
            }
        }
        const ListResult result = m_list.update(screen, true);
        if (result.event != ListEvent::Ok) {
            return;
        }
        GameFlow* flow = screen.env().flow;
        if (m_list.index() == 0) {
            const std::optional<int> latest = flow != nullptr ? flow->saves().latest() : std::nullopt;
            if (!latest) {
                screen.playError();
                return;
            }
            screen.playOk();
            RCCFRG_LOG_INFO("battle", "Поражение: загрузка последнего сохранения (слот %d)", *latest);
            if (!flow->loadGame(*latest)) {
                screen.playError();
            }
            return;
        }
        screen.playOk();
        if (flow == nullptr) {
            if (m_noFlow) {
                m_noFlow(screen);
            } else {
                screen.close();
            }
            return;
        }
        RCCFRG_LOG_INFO("battle", "Поражение: в главное меню");
        flow->toTitle();
    }

    void draw(const UiPainter& painter, ScreenScene& screen) override {
        layout(screen);
        screen.drawBacking(painter, m_title);
        const RectF title = painter.toPixels(m_title);
        painter.frame(title);
        painter.textIn(screen.term("battle.defeatTitle", "Поражение"), title, kTitleFont,
                       screen.ui().color("accent", colors::kAccent), render::TextAlign::Center);
        screen.drawBacking(painter, m_list.rect());
        const bool save = hasSave(screen);
        const Color text = screen.ui().color("text", colors::kText);
        m_list.draw(painter, screen, true, [&](int index, const RectF& rect) {
            const bool enabled = index != 0 || save;
            painter.textIn(index == 0 ? screen.term("battle.lastSave", "Последнее сохранение")
                                      : screen.term("battle.toTitle", "В главное меню"),
                           rect, kFont, enabled ? text : colors::kDisabled, render::TextAlign::Center);
        });
    }

private:
    void layout(const ScreenScene& screen) {
        const float width = std::min(520.0f, screen.width() - kMargin * 2.0f);
        m_title = {std::round((screen.width() - width) / 2.0f), std::round(screen.height() * 0.3f), width,
                   screen.windowHeight(1)};
        const int index = m_list.index();
        m_list.layout(screen, {m_title.x, m_title.y + m_title.height + kGap, width, screen.windowHeight(2)}, 2);
        m_list.restoreIndex(std::max(0, index));
    }

    std::function<void(ScreenScene&)> m_noFlow;
    bool m_started = false;
    RectF m_title;
    ListWindow m_list;
};

class BattlePage final : public Page {
public:
    // Строка подсказок (M16e): пока ход идёт сам — пусто; награды — «Дальше».
    void hints(const ScreenScene& screen, std::vector<HintItem>& out) const override {
        switch (m_mode) {
        case Mode::Playing:
            return;
        case Mode::Rewards:
            out.push_back(hint(screen, input::Action::Ok, "hint.next", "Дальше"));
            return;
        case Mode::Commands:
            out.push_back(hint(screen, input::Action::Ok, "hint.select", "Выбрать"));
            return;
        default:
            Page::hints(screen, out);
            return;
        }
    }

    BattlePage(const ScreenEnv& env, data::BattleCommand command, std::function<void(BattleOutcome)> onFinish)
        : m_command(std::move(command)), m_onFinish(std::move(onFinish)), m_state(env.state),
          m_soundSubscription(subscribeSound(env)), m_musicSubscription(subscribeMusic(env)),
          m_manager(
              env.state, env.game.database, env.formulas,
              {m_command.troop, m_command.canEscape, m_command.canLose, seedFor(env)},
              [&env](std::string_view key) { return env.game.text(key); },
              [&env](std::string_view key, std::string_view fallback) {
                  return env.game.strings.has(key)
                             ? env.game.text(std::string(data::kStringKeyPrefix) + std::string(key))
                             : std::string(fallback);
              },
              services(env)) {
        m_manager.start();
        collect();
    }

    void update(ScreenScene& screen) override {
        layout(screen);
        ++m_ticks;
        if (m_mode == Mode::Playing) {
            // Скорость боя (настройка игрока): журнал, анимации и цифры — несколько шагов за кадр.
            const int speed = battleSpeed(screen);
            for (int i = 0; i < speed && m_mode == Mode::Playing && !m_finished; ++i) {
                tick(screen);
                updatePlaying(screen, i == 0);
            }
            return;
        }
        tick(screen);
        switch (m_mode) {
        case Mode::Playing:
            break;
        case Mode::Commands:
            updateCommands(screen);
            break;
        case Mode::Skills:
        case Mode::Items:
            updateList(screen);
            break;
        case Mode::TargetEnemy:
        case Mode::TargetAlly:
            updateTarget(screen);
            break;
        case Mode::Rewards:
            levelUpJingle(screen, false);
            if (screen.input().isTriggered(input::Action::Ok)) {
                screen.playOk();
                levelUpJingle(screen, true);
                finish(screen, BattleOutcome::Victory);
            }
            break;
        }
    }

    void draw(const UiPainter& painter, ScreenScene& screen) override {
        layout(screen);
        applyMotion();
        drawEnemies(painter, screen);
        drawLog(painter, screen);
        drawCommands(painter, screen);
        drawParty(painter, screen);
        drawEffect(painter, screen);
        drawPopups(painter);
        drawScreenFlash(painter);
        drawTargetMarker(painter, screen);
        if (m_mode == Mode::Skills || m_mode == Mode::Items) {
            drawList(painter, screen);
        }
        if (m_mode == Mode::Rewards) {
            drawRewards(painter, screen);
        }
        // Сообщения боевых событий — обычным окном сообщений поверх боя.
        if (gameplay::MessageView* view = screen.env().messages;
            view != nullptr && m_manager.eventRunning() && m_pending.empty() && m_wait == 0) {
            view->draw(painter.renderer(), m_manager.messages(), 0.0);
        }
        // Экран боя проявляется из чёрного (конец перехода «встреча с врагом» на карте).
        if (m_intro > 0) {
            fillScreen(painter, {0.0f, 0.0f, 0.0f, static_cast<float>(m_intro) / static_cast<float>(kIntroSteps)});
        }
    }

private:
    // Что нужно боевым событиям: общие события проекта и плагины (хук урона).
    static gameplay::battle::BattleServices services(const ScreenEnv& env) {
        gameplay::battle::BattleServices result;
        result.commonEvents = &env.game.commonEvents;
        result.plugins = env.plugins;
        result.features = &env.game.project.features;
        result.audio = env.gameAudio;
        return result;
    }

    // Звук и музыка боевых событий — подпиской на события боя (шаг M12e); подписки живут, пока жив экран боя.
    static core::Subscription subscribeSound(const ScreenEnv& env) {
        audio::AudioSystem* audio = env.ui.audio;
        if (audio == nullptr) {
            return {};
        }
        return core::events().subscribe<gameplay::BattleSound>([audio, &env](const gameplay::BattleSound& sound) {
            const data::PlaySoundCommand& command = sound.command;
            audio->playSound(env.game.paths.resolve(command.file), static_cast<float>(command.volume) / 100.0f,
                             static_cast<float>(command.pitch) / 100.0f);
        });
    }

    static core::Subscription subscribeMusic(const ScreenEnv& env) {
        audio::AudioSystem* audio = env.ui.audio;
        if (audio == nullptr) {
            return {};
        }
        return core::events().subscribe<gameplay::BattleMusic>([audio, &env](const gameplay::BattleMusic& music) {
            const data::PlayMusicCommand& command = music.command;
            if (command.file.empty()) {
                audio->stopMusic(static_cast<float>(command.fadeFrames) / 60.0f);
            } else {
                audio->playMusic(env.game.paths.resolve(command.file), static_cast<float>(command.volume) / 100.0f,
                                 static_cast<float>(command.fadeFrames) / 60.0f);
            }
        });
    }

    // Зерно боя: от игрового времени и числа боёв — повторяемо в проверках по шагам (--press).
    static std::uint32_t seedFor(const ScreenEnv& env) {
        const std::uint64_t frames = env.state.playFrames();
        return static_cast<std::uint32_t>(frames * 2654435761u) ^
               static_cast<std::uint32_t>(env.state.battleCount() + 1) * 40503u;
    }

    // --- журнал ---

    void collect() {
        for (Event& event : m_manager.takeEvents()) {
            const bool reward = event.kind == EventKind::Exp || event.kind == EventKind::Gold ||
                                event.kind == EventKind::Drop || event.kind == EventKind::LevelUp;
            m_levelUpJingle = m_levelUpJingle || event.kind == EventKind::LevelUp;
            if (reward) {
                m_rewards.push_back(m_manager.describe(event));
            } else {
                m_pending.push_back(std::move(event));
            }
        }
    }

    void show(ScreenScene& screen, const Event& event) {
        m_log.push_back(m_manager.describe(event));
        if (m_log.size() > 20) {
            m_log.erase(m_log.begin());
        }
        m_wait = kLineFrames;
        const auto& target = event.target;
        const data::BattleSystemDef& system = m_manager.database().system.battle;
        const std::string value = std::to_string(event.value);
        switch (event.kind) {
        case EventKind::Damage:
            if (target && target->side == Side::Enemies) {
                m_blink[target->index] = kBlinkFrames;
                playFile(screen, system.sounds.enemyDamage, true);
            } else if (target) {
                m_cellFlash[target->index].start({230, 60, 50, 80}, kFlashFrames);
                m_partyShake.start(5, 14);
                playFile(screen, system.sounds.actorDamage, true);
                if (system.rumbleOnHit && !event.mp) {
                    // Удар по бойцу партии — вибрация (M16e): крит сильнее и дольше; включена ли она у игрока и
                    // на чём — решает плеер.
                    core::events().publish(
                        gameplay::RumbleRequested{event.critical ? 100 : 60, event.critical ? 18 : 10});
                }
            }
            if (target) {
                // Крит — крупнее и жёлтым, MP — синим.
                const Color color =
                    event.mp ? Color{0.55f, 0.7f, 1.0f, 1.0f}
                             : (event.critical ? Color{1.0f, 0.85f, 0.3f, 1.0f} : Color{1.0f, 1.0f, 1.0f, 1.0f});
                popup(*target, event.mp ? value + " MP" : (event.critical ? value + "!" : value), color,
                      event.critical ? kPopupFont * 1.3f : kPopupFont, /*glow=*/event.critical && !event.mp);
            }
            break;
        case EventKind::Recover:
            if (target) {
                popup(*target, "+" + value + (event.mp ? " MP" : ""),
                      event.mp ? Color{0.55f, 0.75f, 1.0f, 1.0f} : Color{0.5f, 1.0f, 0.55f, 1.0f});
                if (target->side == Side::Party) {
                    m_cellFlash[target->index].start({120, 255, 140, 80}, kFlashFrames);
                }
            }
            playFile(screen, system.sounds.recovery);
            break;
        case EventKind::Miss:
        case EventKind::Evade:
            if (target) {
                popup(*target,
                      event.kind == EventKind::Miss ? screen.term("battle.popupMiss", "Мимо")
                                                    : screen.term("battle.popupEvade", "Уклон"),
                      {0.8f, 0.82f, 0.88f, 1.0f}, kPopupFont * 0.85f);
            }
            playFile(screen, event.kind == EventKind::Miss ? system.sounds.miss : system.sounds.evade);
            break;
        case EventKind::Defeated:
            if (target && target->side == Side::Enemies) {
                m_fade[target->index] = kFadeFrames;
                m_gone.push_back(target->index);
                playFile(screen, system.sounds.enemyCollapse);
            } else if (target) {
                playFile(screen, system.sounds.actorCollapse);
            }
            break;
        case EventKind::EnemyEscape:
            // Враг сбежал (команда события) — исчезает так же, как выбывший, иначе он оставался на поле
            // со значками состояний до конца боя.
            if (target && target->side == Side::Enemies) {
                m_fade[target->index] = kFadeFrames;
                m_gone.push_back(target->index);
                playFile(screen, system.sounds.escape);
            }
            break;
        case EventKind::Escaped:
            playFile(screen, system.sounds.escape);
            break;
        case EventKind::Victory:
            // Джингл победы (M15a): музыка боя стоит, музыка карты после боя ждёт его конца, как в MZ.
            playJingle(screen, m_manager.database().system.audio.jingles.victory);
            break;
        case EventKind::Defeat:
            if (audio::AudioSystem* audio = screen.env().ui.audio) {
                audio->stopMusic(1.5f);
            }
            break;
        case EventKind::Appear:
        case EventKind::Initiative:
        case EventKind::Order:
            m_wait = kLineFrames + 18; // начало боя читается дольше
            break;
        default:
            break;
        }
    }

    // acceptInput — шаг первый в кадре (при ускорении остальные шаги ввод не читают).
    void updatePlaying(ScreenScene& screen, bool acceptInput) {
        const input::Input& in = screen.input();
        // Действие: враг подпрыгивает → анимация на целях до кадра удара → результаты (цифры,
        // звуки, строки журнала) разом.
        if (m_stage == Stage::Hop) {
            if (m_hop > 0) {
                return;
            }
            startEffect();
        }
        if (m_stage == Stage::Effect) {
            if (m_effect.playing() && !m_effect.hitReached()) {
                return;
            }
            releaseResults(screen);
        }
        if (m_wait > 0) {
            // «Действие» — следующая запись сразу.
            if (acceptInput && in.isTriggered(input::Action::Ok)) {
                m_wait = 0;
            } else {
                --m_wait;
                return;
            }
        }
        if (m_effect.playing()) {
            return; // хвост анимации (вспышка, тряска) — следующее действие подождёт
        }
        if (!m_pending.empty()) {
            const Event event = std::move(m_pending.front());
            m_pending.pop_front();
            if (event.kind == EventKind::Use) {
                beginAction(screen, event);
            } else {
                show(screen, event);
            }
            return;
        }
        if (m_manager.eventRunning()) {
            // Боевое событие группы: окно сообщений поверх боя; бой ждёт. Событие идёт шагом в кадр:
            // окно сообщений читает ввод, и при ускорении боя одно нажатие иначе отвечало бы на
            // несколько окон подряд, а выбор получал бы ответ раньше, чем его покажут.
            if (!acceptInput) {
                return;
            }
            if (gameplay::MessageView* view = screen.env().messages) {
                view->update(m_manager.messages());
            } else if (m_manager.messages().isOpen()) {
                m_manager.messages().answer(m_manager.messages().request().hasChoices() ? 0 : -1);
            }
            m_manager.updateEvent();
            collect();
            return;
        }
        if (m_manager.finished()) {
            if (!m_finishedDefeat) {
                ended(screen);
            }
            return;
        }
        if (m_manager.phase() == BattleManager::Phase::Input) {
            if (autoBattle(screen)) {
                // Автобой (решение 3 M4c): команда по ИИ партии, без окна команд.
                const Action action = m_manager.autoAction(actor());
                RCCFRG_LOG_INFO("battle", "Автобой: %s", m_manager.battler(actor()).name.c_str());
                if (!m_manager.act(action)) {
                    (void)m_manager.act(gameplay::battle::makeAction(ActionKind::Guard));
                }
                collect();
                return;
            }
            enterCommands();
            return;
        }
        m_manager.step();
        collect();
    }

    // --- подача действия (M4c) ---

    [[nodiscard]] static int battleSpeed(const ScreenScene& screen) {
        GameFlow* flow = screen.env().flow;
        return flow != nullptr ? std::clamp(flow->settings().battleSpeed, 1, 3) : 1;
    }

    [[nodiscard]] static bool autoBattle(const ScreenScene& screen) {
        GameFlow* flow = screen.env().flow;
        return flow != nullptr && flow->settings().autoBattle;
    }

    // Звук из файла проекта; пустой путь — fallback ? звук курсора : тишина.
    static void playFile(ScreenScene& screen, const std::string& file, bool fallback = false, float volume = 1.0f,
                         float pitch = 1.0f) {
        if (file.empty()) {
            if (fallback) {
                screen.playCursor();
            }
            return;
        }
        if (audio::AudioSystem* audio = screen.env().ui.audio) {
            audio->playSound(screen.env().game.paths.resolve(file), volume, pitch);
        }
    }

    // Результат действия: запись сразу после «применяет». Урон и лечение «каждый ход» (без того,
    // кто действует) — уже не результат.
    [[nodiscard]] static bool isResult(const Event& event) {
        switch (event.kind) {
        case EventKind::Damage:
        case EventKind::Recover:
            return event.subject.has_value();
        case EventKind::Miss:
        case EventKind::Evade:
        case EventKind::NoEffect:
        case EventKind::Defeated:
        case EventKind::StateAdded:
        case EventKind::StateRemoved:
        case EventKind::Buff:
            return true;
        default:
            return false;
        }
    }

    void beginAction(ScreenScene& screen, const Event& use) {
        show(screen, use); // «Енот атакует!»
        m_results = 0;
        m_effectTargets.clear();
        while (m_results < m_pending.size() && isResult(m_pending[m_results])) {
            const std::optional<BattlerRef>& target = m_pending[m_results].target;
            if (target && std::find(m_effectTargets.begin(), m_effectTargets.end(), *target) == m_effectTargets.end()) {
                m_effectTargets.push_back(*target);
            }
            ++m_results;
        }
        m_actionAnimation = animationFor(use);
        if (use.subject && use.subject->side == Side::Enemies) {
            m_hopIndex = use.subject->index;
            m_hop = kHopSteps;
            m_stage = Stage::Hop;
        } else {
            startEffect();
        }
    }

    void startEffect() {
        m_stage = Stage::Effect;
        if (m_actionAnimation != nullptr) {
            m_effect.play(m_actionAnimation);
        } else {
            m_effect.stop();
        }
    }

    void releaseResults(ScreenScene& screen) {
        for (std::size_t i = 0; i < m_results && !m_pending.empty(); ++i) {
            const Event event = std::move(m_pending.front());
            m_pending.pop_front();
            show(screen, event);
        }
        m_results = 0;
        m_stage = Stage::Idle;
        m_wait = kLineFrames;
    }

    // Анимация действия: у навыка и предмета — своя; -1 (и атака) — анимация атаки бойца: оружия
    // персонажа, врага или "battle.attackAnimation".
    [[nodiscard]] const data::AnimationDef* animationFor(const Event& use) const {
        const data::Database& db = m_manager.database();
        int id = 0;
        if (use.action == ActionKind::Attack || use.action == ActionKind::Skill) {
            const data::SkillDef* skill = db.skill(use.id);
            id = skill != nullptr ? skill->animation : -1;
        } else if (use.action == ActionKind::Item) {
            const data::ItemDef* item = db.item(use.id);
            id = item != nullptr ? item->animation : 0;
        }
        if (id == -1 && use.subject) {
            id = attackAnimation(*use.subject);
        }
        return id > 0 ? db.animation(id) : nullptr;
    }

    [[nodiscard]] int attackAnimation(BattlerRef who) const {
        const data::Database& db = m_manager.database();
        const Battler& battler = m_manager.battler(who);
        if (who.side == Side::Enemies) {
            if (const data::EnemyDef* def = db.enemy(battler.enemyId); def != nullptr && def->attackAnimation > 0) {
                return def->attackAnimation;
            }
        } else if (const gameplay::ActorState* actorState = m_state.actor(battler.actorId)) {
            // Оружие — снаряжение с анимацией в слотах по порядку system.json.
            for (const data::EquipSlotDef& slot : db.system.equipSlots) {
                const auto it = actorState->equipment.find(slot.id);
                if (it == actorState->equipment.end()) {
                    continue;
                }
                if (const data::EquipmentDef* item = db.equipmentDef(it->second.kind, it->second.id);
                    item != nullptr && item->animation > 0) {
                    return item->animation;
                }
            }
        }
        return db.system.battle.attackAnimation;
    }

    // Шаг подачи: таймеры мигания и исчезновения, цифры, вспышки, тряска, анимация и её события.
    void tick(ScreenScene& screen) {
        for (auto& [index, timer] : m_blink) {
            timer = std::max(0, timer - 1);
        }
        for (auto& [index, timer] : m_fade) {
            timer = std::max(0, timer - 1);
        }
        for (auto& [index, flash] : m_cellFlash) {
            flash.advance();
        }
        m_intro = std::max(0, m_intro - 1);
        m_hop = std::max(0, m_hop - 1);
        for (Popup& popup : m_popups) {
            ++popup.age;
        }
        std::erase_if(m_popups, [](const Popup& popup) { return popup.age >= kPopupSteps; });
        m_screenFlash.advance();
        m_shake.advance();
        m_partyShake.advance();
        if (m_effect.playing()) {
            m_effect.advance();
            for (const data::AnimationEvent* event : m_effect.events()) {
                effectEvent(screen, *event);
            }
        }
    }

    void effectEvent(ScreenScene& screen, const data::AnimationEvent& event) {
        switch (event.type) {
        case data::AnimationEventType::Sound:
            playFile(screen, event.file, false, static_cast<float>(event.volume) / 100.0f,
                     static_cast<float>(event.pitch) / 100.0f);
            break;
        case data::AnimationEventType::FlashTarget:
            // Врага вспышка заставляет мигнуть (осветлять изображения рендерер пока не умеет),
            // ячейку бойца партии — залить цветом.
            for (const BattlerRef& target : m_effectTargets) {
                if (target.side == Side::Enemies) {
                    m_blink[target.index] = std::max(m_blink[target.index], event.steps);
                } else {
                    m_cellFlash[target.index].start(event.color, event.steps);
                }
            }
            break;
        case data::AnimationEventType::FlashScreen:
            m_screenFlash.start(event.color, event.steps);
            break;
        case data::AnimationEventType::Shake:
            m_shake.start(event.power, event.steps);
            break;
        }
    }

    void popup(BattlerRef target, std::string text, Color color, float size = kPopupFont, bool glow = false) {
        // Несколько цифр подряд у одной цели (урон и лечение, удар по всем дважды) — столбиком.
        int row = 0;
        for (const Popup& other : m_popups) {
            if (other.target == target && other.age < kPopupSteps / 2) {
                ++row;
            }
        }
        m_popups.push_back({target, std::move(text), color, size, 0, row, glow});
    }

    void ended(ScreenScene& screen) {
        switch (m_manager.phase()) {
        case BattleManager::Phase::Victory:
            m_mode = Mode::Rewards;
            RCCFRG_LOG_INFO("battle", "Окно наград");
            break;
        case BattleManager::Phase::Escaped:
            finish(screen, BattleOutcome::Escape);
            break;
        case BattleManager::Phase::Defeat:
            if (m_command.canLose) {
                finish(screen, BattleOutcome::Defeat);
            } else {
                // Окно поверх боя; без хода игры (проверки без окна) — просто конец боя.
                screen.pushPage(
                    std::make_unique<DefeatPage>([this](ScreenScene& owner) { finish(owner, BattleOutcome::Defeat); }));
                m_finishedDefeat = true;
            }
            break;
        default:
            break;
        }
    }

    // Джинглы боя — звуком игры (M16c): конец джингла — по его длине в шагах логики.
    void playJingle(ScreenScene& screen, const std::string& file) {
        if (gameplay::GameAudio* audio = screen.env().gameAudio; audio != nullptr && !file.empty()) {
            data::SoundSetting jingle;
            jingle.file = file;
            audio->playJingle(jingle, false);
        } else if (audio::AudioSystem* system = screen.env().ui.audio; system != nullptr && !file.empty()) {
            system->playJingle(screen.env().game.paths.resolve(file)); // без звука игры (проверки экранов)
        }
    }

    // Джингл нового уровня (M15a) — после джингла победы; окно наград закрыли раньше (now) — сразу.
    void levelUpJingle(ScreenScene& screen, bool now) {
        const gameplay::GameAudio* audio = screen.env().gameAudio;
        if (!m_levelUpJingle || (!now && audio != nullptr && audio->jinglePlaying())) {
            return;
        }
        m_levelUpJingle = false;
        playJingle(screen, m_manager.database().system.audio.jingles.levelUp);
    }

    void finish(ScreenScene& screen, BattleOutcome outcome) {
        if (m_finished) {
            return;
        }
        m_finished = true;
        constexpr const char* kNames[] = {"победа", "побег", "поражение"};
        RCCFRG_LOG_INFO("battle", "Экран боя закрыт: %s", kNames[static_cast<int>(outcome)]);
        if (std::vector<int>* reserved = screen.env().reservedCommonEvents) {
            reserved->insert(reserved->end(), m_manager.commonEvents().begin(), m_manager.commonEvents().end());
        }
        if (m_onFinish) {
            m_onFinish(outcome);
        }
        screen.close();
    }

    // --- команды ---

    [[nodiscard]] BattlerRef actor() const { return m_manager.current().value_or(BattlerRef{}); }

    void enterCommands() {
        m_mode = Mode::Commands;
        m_commands.setIndex(0);
        RCCFRG_LOG_INFO("battle", "Ход: %s", m_manager.battler(actor()).name.c_str());
    }

    [[nodiscard]] bool commandEnabled(Command command) const {
        switch (command) {
        case Command::Skill:
            return !m_manager.skills(actor()).empty();
        case Command::Item:
            return !m_manager.battleItems().empty();
        case Command::Escape:
            return m_command.canEscape;
        default:
            return true;
        }
    }

    [[nodiscard]] std::string commandName(const ScreenScene& screen, Command command) const {
        switch (command) {
        case Command::Attack:
            return screen.term("battle.attack", "Атака");
        case Command::Skill:
            return screen.term("battle.skill", "Навык");
        case Command::Item:
            return screen.term("battle.item", "Предмет");
        case Command::Guard:
            return screen.term("battle.guardCommand", "Защита");
        default:
            return screen.term("battle.escape", "Побег");
        }
    }

    void updateCommands(ScreenScene& screen) {
        const ListResult result = m_commands.update(screen, true);
        if (result.event != ListEvent::Ok || m_commands.index() < 0) {
            return; // «отмена» на первом уровне ничего не делает
        }
        const auto command = static_cast<Command>(m_commands.index());
        if (!commandEnabled(command)) {
            screen.playError();
            return;
        }
        screen.playOk();
        switch (command) {
        case Command::Attack:
            m_pendingAction = {ActionKind::Attack, 0, Mode::Commands};
            enterTarget(true);
            break;
        case Command::Skill:
            m_mode = Mode::Skills;
            m_skills.setIndex(0);
            break;
        case Command::Item:
            m_mode = Mode::Items;
            m_items.setIndex(0);
            break;
        case Command::Guard:
            submit(screen, gameplay::battle::makeAction(ActionKind::Guard));
            break;
        default:
            submit(screen, gameplay::battle::makeAction(ActionKind::Escape));
            break;
        }
    }

    void updateList(ScreenScene& screen) {
        const bool skills = m_mode == Mode::Skills;
        ListWindow& list = skills ? m_skills : m_items;
        const ListResult result = list.update(screen, true);
        if (result.event == ListEvent::Cancel) {
            screen.playCancel();
            m_mode = Mode::Commands;
            return;
        }
        if (result.event != ListEvent::Ok || list.index() < 0) {
            return;
        }
        if (skills) {
            const std::vector<int> ids = m_manager.skills(actor());
            const int id = ids.at(static_cast<std::size_t>(list.index()));
            const data::SkillDef* skill = screen.db().skill(id);
            if (skill == nullptr || !m_manager.canUseSkill(actor(), id)) {
                screen.playError();
                return;
            }
            const bool dead = skill->scope == data::SkillScope::DeadAlly;
            if (dead && m_manager.targets(actor(), false, true).empty()) {
                screen.playError(); // поднимать некого
                return;
            }
            screen.playOk();
            if (skill->needsTarget()) {
                m_pendingAction = {ActionKind::Skill, id, Mode::Skills};
                enterTarget(skill->targetsOpponents(), dead);
            } else {
                submit(screen, gameplay::battle::makeAction(ActionKind::Skill, id));
            }
            return;
        }
        const std::vector<int> ids = m_manager.battleItems();
        const int id = ids.at(static_cast<std::size_t>(list.index()));
        const data::ItemDef* item = screen.db().item(id);
        if (item == nullptr) {
            screen.playError();
            return;
        }
        const bool dead = item->scope == data::ItemScope::DeadActor;
        if (dead && m_manager.targets(actor(), false, true).empty()) {
            screen.playError(); // поднимать некого
            return;
        }
        screen.playOk();
        if (item->scope == data::ItemScope::Actor || dead) {
            m_pendingAction = {ActionKind::Item, id, Mode::Items};
            enterTarget(false, dead);
        } else {
            submit(screen, gameplay::battle::makeAction(ActionKind::Item, id));
        }
    }

    // Цели выбора: живые враги или союзники; для поднимающих ("dead-ally", "dead-actor") — только
    // союзники «Без сил».
    [[nodiscard]] std::vector<BattlerRef> targetList(bool enemies) const {
        return m_manager.targets(actor(), enemies, !enemies && m_targetDead);
    }

    void enterTarget(bool enemies, bool dead = false) {
        m_mode = enemies ? Mode::TargetEnemy : Mode::TargetAlly;
        m_targetDead = dead;
        const std::vector<BattlerRef> targets = targetList(enemies);
        m_target = 0;
        if (!enemies && !dead) {
            // Свой ход — по умолчанию на себя.
            for (std::size_t i = 0; i < targets.size(); ++i) {
                if (targets[i] == actor()) {
                    m_target = static_cast<int>(i);
                }
            }
        }
    }

    void updateTarget(ScreenScene& screen) {
        const bool enemies = m_mode == Mode::TargetEnemy;
        const std::vector<BattlerRef> targets = targetList(enemies);
        if (targets.empty()) {
            m_mode = m_pendingAction.back;
            return;
        }
        m_target = std::clamp(m_target, 0, static_cast<int>(targets.size()) - 1);
        const input::Input& in = screen.input();
        const bool down = in.isRepeated(input::Action::Down);
        const bool up = in.isRepeated(input::Action::Up);
        const bool next = in.isRepeated(input::Action::Right) || down;
        const bool previous = in.isRepeated(input::Action::Left) || up;
        if (next || previous) {
            m_target = targetStep(targets, m_target, !enemies && (down || up), next);
            screen.playCursor();
            return;
        }
        if (in.isTriggered(input::Action::Ok)) {
            screen.playOk();
            choose(screen, targets[static_cast<std::size_t>(m_target)]);
        } else if (in.isTriggered(input::Action::Cancel)) {
            screen.playCancel();
            m_mode = m_pendingAction.back;
        }
    }

    void choose(ScreenScene& screen, BattlerRef target) {
        submit(screen, gameplay::battle::makeAction(m_pendingAction.kind, m_pendingAction.id, target));
    }

    void submit(ScreenScene& screen, const Action& action) {
        if (!m_manager.act(action)) {
            screen.playError();
            m_mode = Mode::Commands;
            return;
        }
        m_mode = Mode::Playing;
        collect();
    }

    // --- раскладка (лп интерфейса) ---

    void layout(const ScreenScene& screen) {
        const float width = screen.width() - kMargin * 2.0f;
        m_logRect = {kMargin, kMargin, width, kLogRow * static_cast<float>(kLogLines) + kBandPad * 2.0f};
        // Снизу — полоса партии (сетка бойцов — partyBand), над ней — полоса команд (одна строка кнопок).
        const int members = std::max(1, static_cast<int>(m_manager.party().size()));
        const PartyBand band = partyBand(screen.width(), screen.height(), members);
        m_partyColumns = band.columns;
        const int rows = (members + m_partyColumns - 1) / m_partyColumns;
        m_partyRect = band.rect;
        const float commandTop = m_partyRect.y - kGap / 2.0f - kCommandBar;
        const int command = m_commands.index();
        m_commands.setFramed(false);
        m_commands.layout(screen, {kMargin, commandTop, width, kCommandBar}, static_cast<int>(Command::Count),
                          kCommandBar, static_cast<int>(Command::Count));
        m_commands.restoreIndex(std::max(0, command));
        // Поле боя — между журналом и полосой команд (её место держится, чтобы враги не прыгали).
        const float fieldTop = m_logRect.y + m_logRect.height + kGap;
        m_field = battleFieldRect(screen.width(), screen.height(), rows);

        // Списки навыков и предметов — снизу, над полосой партии (вместо полосы команд), высотой по
        // числу пунктов: враги остаются видны. Длинный список листается.
        const float listBottom = m_partyRect.y - kGap / 2.0f;
        const auto listRect = [&](int count) {
            const int listRows = std::max(1, (count + 1) / 2);
            const float height = std::min(listBottom - fieldTop, screen.windowHeight(listRows));
            return RectF{kMargin, listBottom - height, width, height};
        };
        const int skillCount = static_cast<int>(m_manager.skills(actor()).size());
        const int skillIndex = m_skills.index();
        m_skills.layout(screen, listRect(skillCount), skillCount, kRow, 2);
        m_skills.restoreIndex(std::max(0, skillIndex));
        const int itemCount = static_cast<int>(m_manager.battleItems().size());
        const int itemIndex = m_items.index();
        m_items.layout(screen, listRect(itemCount), itemCount, kRow, 2);
        m_items.restoreIndex(std::max(0, itemIndex));

        // Враги: середина по "x", низ по "y" поля; размер — от высоты экрана, но в поле.
        const data::TroopDef* troop = m_manager.troop();
        m_enemyRects.assign(m_manager.enemies().size(), RectF{});
        for (std::size_t i = 0; i < m_manager.enemies().size(); ++i) {
            const Battler& enemy = m_manager.enemies()[i];
            const data::TroopMember member =
                troop != nullptr && i < troop->members.size() ? troop->members[i] : data::TroopMember{};
            const render::Texture* image = enemyImage(screen, enemy);
            m_enemyRects[i] = image != nullptr ? battleEnemyRect(m_field, screen.height(), member.x, member.y,
                                                                 image->width, image->height)
                                               : battleEnemyRect(m_field, screen.height(), member.x, member.y, 0, 0);
        }
    }

    // Ячейка бойца партии с номером index: сетка m_partyColumns колонок, по строкам.
    [[nodiscard]] RectF partyCell(int index) const { return partyCellIn(m_partyRect, m_partyColumns, index); }

    // Соседняя цель. Враги — по порядку; союзники — по сетке партии: по горизонтали — предыдущая/следующая,
    // по вертикали — боец той же колонки в другой строке (если там нет цели — по порядку).
    [[nodiscard]] int targetStep(const std::vector<BattlerRef>& targets, int from, bool vertical, bool forward) const {
        const int count = static_cast<int>(targets.size());
        const int linear = (from + (forward ? 1 : count - 1)) % count;
        if (!vertical || m_partyColumns == 1) {
            return linear;
        }
        const int members = static_cast<int>(m_manager.party().size());
        const int rows = (members + m_partyColumns - 1) / m_partyColumns;
        const int cells = rows * m_partyColumns;
        const int origin = targets[static_cast<std::size_t>(from)].index;
        for (int step = 1; step < rows; ++step) {
            const int shift = (forward ? step : rows - step) * m_partyColumns;
            const int cell = (origin + shift) % cells;
            for (int i = 0; i < count; ++i) {
                if (targets[static_cast<std::size_t>(i)].index == cell) {
                    return i;
                }
            }
        }
        return linear;
    }

    [[nodiscard]] static const render::Texture* enemyImage(const ScreenScene& screen, const Battler& enemy) {
        const data::EnemyDef* def = screen.db().enemy(enemy.enemyId);
        if (def == nullptr || def->image.empty() || !screen.env().image) {
            return nullptr;
        }
        return screen.env().image(def->image);
    }

    // --- рисование ---

    void drawEnemies(const UiPainter& painter, ScreenScene& screen) {
        for (std::size_t i = 0; i < m_manager.enemies().size(); ++i) {
            const Battler& enemy = m_manager.enemies()[i];
            const int index = static_cast<int>(i);
            float opacity = 1.0f;
            if (enemy.alive()) {
                // Ожил (навык врага на выбывшего союзника, снятие «Без сил» командой) — снова на поле.
                m_gone.erase(std::remove(m_gone.begin(), m_gone.end(), index), m_gone.end());
            }
            const bool gone = std::find(m_gone.begin(), m_gone.end(), index) != m_gone.end();
            if (gone) {
                opacity = static_cast<float>(m_fade[index]) / static_cast<float>(kFadeFrames);
                if (opacity <= 0.0f) {
                    continue;
                }
            } else if (m_blink[index] > 0 && (m_blink[index] / 3) % 2 == 0) {
                continue; // мигание от удара
            }
            const RectF rect = painter.toPixels(m_enemyRects[i]);
            if (const render::Texture* image = enemyImage(screen, enemy)) {
                painter.renderer().drawSprite(
                    *image, {0.0f, 0.0f, static_cast<float>(image->width), static_cast<float>(image->height)}, rect,
                    withOpacity({}, opacity * painter.opacity()));
            } else {
                painter.fill(rect, withOpacity({0.4f, 0.7f, 0.5f, 0.8f}, opacity));
            }
            // Состояния врага — иконками над ним.
            const std::vector<int> icons = m_manager.stateIcons(enemy.ref);
            if (!icons.empty() && !gone) {
                const float size = 26.0f;
                const int shown = std::min(4, static_cast<int>(icons.size()));
                const float width = painter.px(size + 2.0f) * static_cast<float>(shown);
                screen.drawStateIcons(painter, icons, std::round(rect.x + (rect.width - width) / 2.0f),
                                      rect.y - painter.px(size + 4.0f), size, shown);
            }
        }
    }

    // Тряска и прыжок — сдвиг прямоугольников только для этого кадра (layout() их пересчитает).
    void applyMotion() {
        const float shake = m_shake.offset();
        for (RectF& rect : m_enemyRects) {
            rect.x += shake;
        }
        if (m_hop > 0 && m_hopIndex >= 0 && static_cast<std::size_t>(m_hopIndex) < m_enemyRects.size()) {
            const float t = static_cast<float>(kHopSteps - m_hop) / static_cast<float>(kHopSteps);
            m_enemyRects[static_cast<std::size_t>(m_hopIndex)].y -= 18.0f * std::sin(t * 3.14159265f);
        }
        m_partyRect.x += m_partyShake.offset();
    }

    // Точка привязки бойца (лп): середина изображения врага или ячейки бойца партии.
    [[nodiscard]] RectF anchorRect(BattlerRef ref) const {
        if (ref.side == Side::Enemies) {
            const auto index = static_cast<std::size_t>(ref.index);
            return index < m_enemyRects.size() ? m_enemyRects[index] : RectF{};
        }
        return partyCell(ref.index);
    }

    void drawEffect(const UiPainter& painter, ScreenScene& screen) {
        const data::AnimationDef* def = m_effect.animation();
        if (def == nullptr || m_effect.cells().empty() || def->image.empty() || !screen.env().image) {
            return;
        }
        const render::Texture* sheet = screen.env().image(def->image);
        if (sheet == nullptr || sheet->width <= 0 || sheet->height <= 0) {
            return;
        }
        const auto drawAt = [&](const EffectAnchor& anchor) {
            for (const data::AnimationCell& cell : m_effect.cells()) {
                const RectF target =
                    battleEffectCellRect(*def, cell, sheet->width, sheet->height, screen.height(), anchor);
                painter.renderer().drawSprite(
                    *sheet, effectCellSource(*def, cell.cell, sheet->width, sheet->height), painter.toPixels(target),
                    withOpacity({}, static_cast<float>(cell.opacity) / 255.0f * painter.opacity()));
            }
        };
        if (def->position == data::AnimationPosition::Screen || m_effectTargets.empty()) {
            drawAt(battleEffectAnchor(EffectAnchorKind::Field, m_field));
            return;
        }
        for (const BattlerRef& target : m_effectTargets) {
            // На бойце партии — меньше: ячейка ниже и уже изображения врага.
            drawAt(battleEffectAnchor(target.side == Side::Party ? EffectAnchorKind::Party : EffectAnchorKind::Enemy,
                                      anchorRect(target)));
        }
    }

    void drawPopups(const UiPainter& painter) {
        for (const Popup& popup : m_popups) {
            const RectF rect = anchorRect(popup.target);
            const bool enemy = popup.target.side == Side::Enemies;
            // Цифра подскакивает, медленно всплывает и гаснет; у бойца партии — над ячейкой.
            const float bounce =
                popup.age < 10 ? 16.0f * std::sin(static_cast<float>(popup.age) / 10.0f * 3.14159265f) : 0.0f;
            const float top = enemy ? rect.y + rect.height * 0.3f : rect.y - popup.size - 6.0f;
            const float y = top - bounce - 0.25f * static_cast<float>(popup.age) -
                            (popup.size + 2.0f) * static_cast<float>(popup.row);
            const float fade =
                popup.age > kPopupSteps - 14 ? static_cast<float>(kPopupSteps - popup.age) / 14.0f : 1.0f;
            const RectF at = painter.toPixels({rect.x + rect.width / 2.0f, y, 0.0f, 0.0f});
            // Наезд (M13e): цифра появляется вдвое крупнее и за kPopupZoomSteps шагов садится в свой размер —
            // SDF-текстом, без размытия. С обводкой скина (M13b) цифра читается и на светлом фоне боя; гаснут и
            // заливка, и обводка, и тень. Крит — со свечением своего цвета.
            const float zoomLeft = std::max(0.0f, 1.0f - static_cast<float>(popup.age) / kPopupZoomSteps);
            const float zoom = 1.0f + zoomLeft * zoomLeft;
            const Color glow =
                popup.glow ? Color{popup.color.r, popup.color.g, popup.color.b, 0.45f} : Color{0.0f, 0.0f, 0.0f, 0.0f};
            painter.faded(fade).scaledText(popup.text, at.x, at.y, popup.size, popup.color, zoom,
                                           render::TextAlign::Center, glow);
        }
    }

    static void fillScreen(const UiPainter& painter, Color color) {
        const render::Viewport& viewport = painter.renderer().viewport();
        painter.renderer().drawRect(
            {0.0f, 0.0f, static_cast<float>(viewport.output.width), static_cast<float>(viewport.output.height)}, color);
    }

    void drawScreenFlash(const UiPainter& painter) const {
        if (!m_screenFlash.active()) {
            return;
        }
        const data::Rgba8 c = m_screenFlash.color();
        fillScreen(painter, {static_cast<float>(c.r) / 255.0f, static_cast<float>(c.g) / 255.0f,
                             static_cast<float>(c.b) / 255.0f, static_cast<float>(c.a) / 255.0f});
    }

    // Метка цели — поверх окон, чтобы имя не пряталось под журналом.
    void drawTargetMarker(const UiPainter& painter, ScreenScene& screen) {
        const bool targeting = m_mode == Mode::TargetEnemy;
        const std::vector<BattlerRef> targets =
            targeting ? m_manager.targets(actor(), true) : std::vector<BattlerRef>{};
        if (targeting && !targets.empty()) {
            const BattlerRef target =
                targets[static_cast<std::size_t>(std::clamp(m_target, 0, static_cast<int>(targets.size()) - 1))];
            // Над целью — покачивающаяся стрелка и имя.
            const RectF logical = m_enemyRects[static_cast<std::size_t>(target.index)];
            const float bob = 6.0f * screen.pulse();
            const float arrowY = std::max(m_field.y + 12.0f, logical.y - 14.0f - bob);
            const RectF arrow = painter.toPixels({logical.x + logical.width / 2.0f, arrowY, 0.0f, 0.0f});
            painter.arrow(arrow.x, arrow.y, 28.0f, false);
            // Имя — над стрелкой; если поле низкое (телефон, крупный интерфейс), — под врагом.
            float labelY = arrowY - 52.0f;
            if (labelY < m_field.y) {
                labelY = logical.y + logical.height + 4.0f;
            }
            const RectF label = painter.toPixels({logical.x - 120.0f, labelY, logical.width + 240.0f, 34.0f});
            painter.fill(painter.toPixels({logical.x + logical.width / 2.0f - 110.0f, labelY, 220.0f, 34.0f}),
                         {0.04f, 0.05f, 0.1f, 0.7f});
            painter.textIn(m_manager.battler(target).name, label, kFont, screen.ui().color("accent", colors::kAccent),
                           render::TextAlign::Center);
        }
    }

    void drawLog(const UiPainter& painter, ScreenScene& screen) {
        const RectF frame = painter.toPixels(m_logRect);
        painter.fill(frame, kBand);
        const float padX = painter.px(kBandPad * 2.0f);
        const float padY = painter.px(kBandPad);
        const float row = painter.px(kLogRow);
        const Color text = screen.ui().color("text", colors::kText);
        const Color accent = screen.ui().color("accent", colors::kAccent);
        const Color muted = screen.ui().color("muted", colors::kMuted);
        const float width = frame.width - padX * 2.0f;

        std::vector<std::string> lines;
        Color last = text;
        if (m_mode == Mode::Skills || m_mode == Mode::Items) {
            lines = screen.wrapText(listDescription(screen), width, kLogFont);
        } else {
            // Видно только последние строки: переносятся записи с конца, пока их хватает на экран (раньше — весь
            // журнал каждый кадр).
            std::size_t from = m_log.size();
            std::size_t wrapped = 0;
            while (from > 0 && wrapped < static_cast<std::size_t>(kLogLines)) {
                --from;
                wrapped += screen.wrapText(m_log[from], width, kLogFont).size();
            }
            for (std::size_t i = from; i < m_log.size(); ++i) {
                for (std::string& line : screen.wrapText(m_log[i], width, kLogFont)) {
                    lines.push_back(std::move(line));
                }
            }
            if (m_mode == Mode::Commands || m_mode == Mode::TargetEnemy || m_mode == Mode::TargetAlly) {
                lines.push_back(prompt(screen));
                last = accent;
            }
        }
        const std::size_t first = lines.size() > static_cast<std::size_t>(kLogLines) ? lines.size() - kLogLines : 0;
        for (std::size_t i = first; i < lines.size(); ++i) {
            const bool newest = i + 1 == lines.size();
            const RectF line{frame.x + padX, frame.y + padY + row * static_cast<float>(i - first), width, row};
            painter.textIn(lines[i], line, kLogFont, newest ? last : (m_mode == Mode::Playing ? text : muted));
        }
    }

    [[nodiscard]] std::string prompt(const ScreenScene& screen) const {
        const std::string name = m_manager.battler(actor()).name;
        if (m_mode == Mode::Commands) {
            return name + ": " + screen.term("battle.prompt", "что делать?");
        }
        return name + ": " + screen.term("battle.chooseTarget", "на кого?");
    }

    [[nodiscard]] std::string listDescription(const ScreenScene& screen) const {
        if (m_mode == Mode::Skills) {
            const std::vector<int> ids = m_manager.skills(actor());
            const int index = m_skills.index();
            if (index >= 0 && index < static_cast<int>(ids.size())) {
                if (const data::SkillDef* skill = screen.db().skill(ids[static_cast<std::size_t>(index)])) {
                    return screen.text(skill->description);
                }
            }
            return {};
        }
        const std::vector<int> ids = m_manager.battleItems();
        const int index = m_items.index();
        if (index >= 0 && index < static_cast<int>(ids.size())) {
            return screen.item(data::ItemKind::Item, ids[static_cast<std::size_t>(index)]).description;
        }
        return {};
    }

    void drawCommands(const UiPainter& painter, ScreenScene& screen) {
        if (m_mode != Mode::Commands) {
            return; // полоса команд — только в ход бойца
        }
        const Color text = screen.ui().color("text", colors::kText);
        const float inset = painter.px(3.0f);
        m_commands.draw(painter, screen, true, [&](int index, const RectF& rect) {
            const auto command = static_cast<Command>(index);
            const RectF button{rect.x + inset, rect.y + inset, rect.width - inset * 2.0f, rect.height - inset * 2.0f};
            if (index != m_commands.index()) {
                painter.fill(button, kBand); // выбранная — под курсором
            }
            painter.textIn(commandName(screen, command), button, kFont,
                           commandEnabled(command) ? text : colors::kDisabled, render::TextAlign::Center);
        });
    }

    void drawParty(const UiPainter& painter, ScreenScene& screen) {
        painter.fill(painter.toPixels(m_partyRect), kBand);
        const Color text = screen.ui().color("text", colors::kText);
        const Color muted = screen.ui().color("muted", colors::kMuted);
        const Color accent = screen.ui().color("accent", colors::kAccent);
        const std::optional<BattlerRef> current = m_manager.current();
        const std::vector<BattlerRef> allyTargets =
            m_mode == Mode::TargetAlly ? targetList(false) : std::vector<BattlerRef>{};
        for (const Battler& member : m_manager.party()) {
            const RectF row = painter.toPixels(partyCell(member.ref.index));
            const bool turn = current && *current == member.ref && m_mode != Mode::Playing;
            bool targeted = false;
            if (!allyTargets.empty()) {
                const int t = std::clamp(m_target, 0, static_cast<int>(allyTargets.size()) - 1);
                targeted = allyTargets[static_cast<std::size_t>(t)] == member.ref;
            }
            if (targeted) {
                painter.cursor(row, screen.pulse());
            } else if (turn) {
                painter.cursor(row, 0.0f, true);
            }
            if (const auto flash = m_cellFlash.find(member.ref.index);
                flash != m_cellFlash.end() && flash->second.active()) {
                const data::Rgba8 c = flash->second.color();
                painter.fill(row, {static_cast<float>(c.r) / 255.0f, static_cast<float>(c.g) / 255.0f,
                                   static_cast<float>(c.b) / 255.0f, static_cast<float>(c.a) / 255.0f});
            }
            const float inset = painter.px(10.0f);
            const float nameWidth = std::round(row.width * (m_partyColumns > 1 ? 0.32f : 0.28f));
            const RectF nameRect{row.x + inset, row.y, nameWidth - inset, row.height};
            // Длинное имя в узкой ячейке — мельче (не меньше kSmallFont − 4), чтобы не заходило на шкалы.
            float nameSize = kFont;
            const float fullWidth = painter.textWidth(member.name, kFont);
            const float nameRoom = nameRect.width - painter.px(4.0f);
            if (fullWidth > nameRoom && fullWidth > 0.0f) {
                nameSize = std::max(kSmallFont - 4.0f, std::floor(kFont * nameRoom / fullWidth));
            }
            const float nameWidthPx = painter.textIn(member.name, nameRect, nameSize,
                                                     !member.alive() ? colors::kDisabled : (turn ? accent : text));
            // Состояния — иконками после имени (сколько помещается до шкал).
            const std::vector<int> icons = m_manager.stateIcons(member.ref);
            if (!icons.empty()) {
                const float size = 22.0f;
                const float iconsX = nameRect.x + nameWidthPx + painter.px(6.0f);
                const float room = row.x + nameWidth - iconsX;
                const int fits = std::max(0, static_cast<int>(room / painter.px(size + 2.0f)));
                screen.drawStateIcons(painter, icons, iconsX,
                                      std::round(row.y + (row.height - painter.px(size)) / 2.0f), size,
                                      std::min(fits, 3));
            }
            const float gap = painter.px(14.0f);
            const float gaugesX = row.x + nameWidth;
            const float gaugeWidth = (row.x + row.width - inset - gaugesX - gap) / 2.0f;
            const auto bar = [&](float x, std::string_view label, int value, int maximum, Color from, Color to) {
                const float barHeight = std::max(3.0f, painter.px(6.0f));
                const RectF area{x, row.y + painter.px(2.0f), gaugeWidth, row.height - painter.px(5.0f)};
                painter.gauge({area.x, std::round(area.y + area.height - barHeight), area.width, barHeight},
                              maximum > 0 ? static_cast<float>(value) / static_cast<float>(maximum) : 0.0f, from, to);
                const RectF labelRect{area.x, area.y, area.width, area.height - barHeight};
                painter.textIn(label, labelRect, kSmallFont - 2.0f, muted);
                painter.textIn(std::to_string(value) + " / " + std::to_string(maximum), labelRect, kSmallFont - 2.0f,
                               text, render::TextAlign::Right);
            };
            bar(gaugesX, "HP", member.hp, member.maxHp(), colors::kHpFrom, colors::kHpTo);
            bar(gaugesX + gaugeWidth + gap, "MP", member.mp, member.maxMp(), colors::kMpFrom, colors::kMpTo);
        }
    }

    void drawList(const UiPainter& painter, ScreenScene& screen) {
        const bool skills = m_mode == Mode::Skills;
        ListWindow& list = skills ? m_skills : m_items;
        screen.drawBacking(painter, list.rect());
        const Color text = screen.ui().color("text", colors::kText);
        const Color muted = screen.ui().color("muted", colors::kMuted);
        if (skills) {
            const std::vector<int> ids = m_manager.skills(actor());
            list.draw(painter, screen, true, [&](int index, const RectF& rect) {
                const int id = ids.at(static_cast<std::size_t>(index));
                const data::SkillDef* skill = screen.db().skill(id);
                if (skill == nullptr) {
                    return;
                }
                const bool usable = m_manager.canUseSkill(actor(), id);
                ItemInfo info{screen.text(skill->name), {}, skill->icon, 0, true};
                screen.drawItemName(painter, info, rect, usable);
                if (skill->mpCost > 0) {
                    const RectF cost{rect.x, rect.y, rect.width - painter.px(10.0f), rect.height};
                    painter.textIn(std::to_string(skill->mpCost) + " MP", cost, kSmallFont,
                                   usable ? muted : colors::kDisabled, render::TextAlign::Right);
                }
            });
            return;
        }
        const std::vector<int> ids = m_manager.battleItems();
        list.draw(painter, screen, true, [&](int index, const RectF& rect) {
            const int id = ids.at(static_cast<std::size_t>(index));
            screen.drawItemName(painter, screen.item(data::ItemKind::Item, id), rect, true);
            const RectF count{rect.x, rect.y, rect.width - painter.px(10.0f), rect.height};
            painter.textIn("× " + std::to_string(screen.env().state.itemCount(data::ItemKind::Item, id)), count,
                           kSmallFont, text, render::TextAlign::Right);
        });
    }

    void drawRewards(const UiPainter& painter, ScreenScene& screen) {
        std::vector<std::string> lines;
        lines.push_back(screen.term("battle.victory", "Победа!"));
        lines.insert(lines.end(), m_rewards.begin(), m_rewards.end());
        const float width = std::min(620.0f, screen.width() - kMargin * 2.0f);
        const float row = 40.0f;
        const float height = screen.windowHeight(static_cast<int>(lines.size()), row);
        const RectF rect{std::round((screen.width() - width) / 2.0f), std::round((screen.height() - height) / 2.0f),
                         width, height};
        screen.drawBacking(painter, rect);
        const RectF frame = painter.toPixels(rect);
        painter.frame(frame);
        const float padY = painter.px(screen.ui().paddingY());
        const Color text = screen.ui().color("text", colors::kText);
        const Color accent = screen.ui().color("accent", colors::kAccent);
        for (std::size_t i = 0; i < lines.size(); ++i) {
            const RectF line{frame.x, frame.y + padY + painter.px(row) * static_cast<float>(i), frame.width,
                             painter.px(row)};
            painter.textIn(lines[i], line, i == 0 ? kTitleFont : kFont, i == 0 ? accent : text,
                           render::TextAlign::Center);
        }
    }

    data::BattleCommand m_command;
    std::function<void(BattleOutcome)> m_onFinish;
    gameplay::GameState& m_state;
    core::Subscription m_soundSubscription; // до боя: команды звука в событиях начала боя
    core::Subscription m_musicSubscription;
    BattleManager m_manager;
    Mode m_mode = Mode::Playing;
    Pending m_pendingAction;
    int m_target = 0;
    bool m_targetDead = false; // цель — союзник «Без сил» (охват "dead-ally" / "dead-actor")
    bool m_finished = false;
    bool m_finishedDefeat = false; // окно «Поражение» уже открыто
    std::uint64_t m_ticks = 0;

    std::deque<Event> m_pending; // записи журнала, которые ещё не показаны
    std::vector<std::string> m_log; // показанные записи
    std::vector<std::string> m_rewards; // строки окна наград
    bool m_levelUpJingle = false; // кто-то получил уровень: джингл после джингла победы (M15a)
    int m_wait = 0;
    std::map<int, int> m_blink; // враг → шагов мигания
    std::map<int, int> m_fade; // враг → шагов исчезновения
    std::vector<int> m_gone; // выбывшие враги (в порядке выбывания)

    // Подача действия (M4c).
    enum class Stage { Idle, Hop, Effect };
    struct Popup {
        BattlerRef target;
        std::string text;
        Color color;
        float size = kPopupFont;
        int age = 0;
        int row = 0; // столбик цифр у одной цели
        bool glow = false; // свечение (крит)
    };
    Stage m_stage = Stage::Idle;
    std::size_t m_results = 0; // сколько записей после «применяет» — результаты
    std::vector<BattlerRef> m_effectTargets; // цели анимации
    const data::AnimationDef* m_actionAnimation = nullptr;
    anim::EffectPlayer m_effect;
    int m_hop = 0; // враг m_hopIndex подпрыгивает перед действием (шагов осталось)
    int m_hopIndex = -1;
    int m_intro = kIntroSteps;
    std::vector<Popup> m_popups;
    std::map<int, anim::Flash> m_cellFlash; // ячейка бойца партии → вспышка (урон, лечение, эффект)
    anim::Flash m_screenFlash;
    anim::Shake m_shake; // тряска поля боя (событие анимации)
    anim::Shake m_partyShake; // тряска полосы партии от урона

    RectF m_logRect;
    int m_partyColumns = 1;
    RectF m_partyRect;
    RectF m_field;
    std::vector<RectF> m_enemyRects;
    ListWindow m_commands;
    ListWindow m_skills;
    ListWindow m_items;
};

class BattleScene final : public ScreenScene {
public:
    BattleScene(const ScreenEnv& env, data::BattleCommand command, std::function<void(BattleOutcome)> onFinish,
                std::string mapBackground)
        : ScreenScene(env), m_troop(command.troop), m_mapBackground(std::move(mapBackground)) {
        m_opaque = true;
        m_closeOnMenu = false;
        m_inputContextKind = input::Context::Battle;
        // Кнопка «←» видна весь бой (раскладка не прыгает); «отмена» на первом уровне ничего не делает.
        m_keepRoot = false;
        // Странице — своё окружение экрана (живёт столько же, сколько экран).
        pushPage(std::make_unique<BattlePage>(this->env(), std::move(command), std::move(onFinish)));
    }

protected:
    void onStart() override { RCCFRG_LOG_INFO("ui", "Экран боя (вид спереди)"); }

    void drawBackground(render::Renderer& renderer, float opacity) override {
        const render::Viewport& viewport = renderer.viewport();
        const auto width = static_cast<float>(viewport.output.width);
        const auto height = static_cast<float>(viewport.output.height);
        renderer.drawRect({0.0f, 0.0f, width, height}, {0.04f, 0.05f, 0.08f, 1.0f});
        // Фон: у группы, иначе у карты, иначе из system.json.
        const data::TroopDef* troop = db().troop(m_troop);
        const std::string& file = troop != nullptr && !troop->background.empty() ? troop->background
                                  : !m_mapBackground.empty()                     ? m_mapBackground
                                                                                 : db().system.battle.background;
        const render::Texture* image = !file.empty() && env().image ? env().image(file) : nullptr;
        if (image == nullptr || image->width <= 0 || image->height <= 0) {
            return;
        }
        // Фон заполняет область вывода целиком, лишнее по краям обрезается.
        const float scale =
            std::max(width / static_cast<float>(image->width), height / static_cast<float>(image->height));
        const float sourceWidth = width / scale;
        const float sourceHeight = height / scale;
        renderer.drawSprite(*image,
                            {(static_cast<float>(image->width) - sourceWidth) / 2.0f,
                             (static_cast<float>(image->height) - sourceHeight) / 2.0f, sourceWidth, sourceHeight},
                            {0.0f, 0.0f, width, height}, withOpacity({}, 0.4f + 0.6f * opacity));
    }

private:
    int m_troop = 0;
    std::string m_mapBackground;
};

// «Поражение» на карте: тёмный экран и окно выбора.
class GameOverScene final : public ScreenScene {
public:
    explicit GameOverScene(const ScreenEnv& env) : ScreenScene(env) {
        m_opaque = true;
        m_closeOnMenu = false;
        m_keepRoot = true;
        m_hintBar = false; // окно «Поражение» — без строки подсказок (M16e)
        pushPage(std::make_unique<DefeatPage>(nullptr));
    }

protected:
    void drawBackground(render::Renderer& renderer, float /*opacity*/) override {
        const render::Viewport& viewport = renderer.viewport();
        renderer.drawRect(
            {0.0f, 0.0f, static_cast<float>(viewport.output.width), static_cast<float>(viewport.output.height)},
            {0.05f, 0.03f, 0.05f, 1.0f});
    }
};

} // namespace
} // namespace detail

render::RectF battleFieldRect(float width, float height, int partyRows) {
    using namespace detail;
    // Как BattleScene::layout: журнал сверху, полоса партии снизу, над ней — полоса команд.
    const float logBottom = kMargin + kLogRow * static_cast<float>(kLogLines) + kBandPad * 2.0f;
    const float partyTop = height - kMargin - partyBandHeight(partyRows);
    const float commandTop = partyTop - kGap / 2.0f - kCommandBar;
    const float fieldTop = logBottom + kGap;
    return {0.0f, fieldTop, width, std::max(40.0f, commandTop - kGap / 2.0f - fieldTop)};
}

render::RectF battleEnemyRect(const render::RectF& field, float screenHeight, double x, double y, int imageWidth,
                              int imageHeight) {
    using namespace detail;
    float w = 120.0f; // без изображения — место под рамку
    float h = 100.0f;
    if (imageWidth > 0 && imageHeight > 0) {
        const float scale =
            std::min(screenHeight / kReferenceHeight, field.height * 0.95f / static_cast<float>(imageHeight));
        w = static_cast<float>(imageWidth) * scale;
        h = static_cast<float>(imageHeight) * scale;
    }
    const float cx = field.x + field.width * static_cast<float>(x);
    const float by = field.y + field.height * static_cast<float>(y);
    return {std::round(cx - w / 2.0f), std::round(std::max(field.y, by - h)), std::round(w), std::round(h)};
}

render::RectF battlePartyCellRect(float width, float height, int members, int index) {
    using namespace detail;
    const PartyBand band = partyBand(width, height, members);
    return partyCellIn(band.rect, band.columns, std::max(0, index));
}

EffectAnchor battleEffectAnchor(EffectAnchorKind kind, const render::RectF& rect) {
    switch (kind) {
    case EffectAnchorKind::Field:
        return {rect.x + rect.width / 2.0f, rect.y + rect.height * 0.55f, 1.0f};
    case EffectAnchorKind::Enemy:
        return {rect.x + rect.width / 2.0f, rect.y + rect.height / 2.0f, 1.0f};
    case EffectAnchorKind::Party:
        return {rect.x + rect.width / 2.0f, rect.y, 0.8f};
    }
    return {};
}

render::RectF effectCellSource(const data::AnimationDef& animation, int cell, int sheetWidth, int sheetHeight) {
    const int cellWidth = animation.cellWidth > 0 ? animation.cellWidth : sheetHeight;
    const int cellHeight = animation.cellHeight > 0 ? animation.cellHeight : sheetHeight;
    if (cellWidth <= 0 || cellHeight <= 0) {
        return {};
    }
    const int columns = std::max(1, sheetWidth / cellWidth);
    const int index = std::max(0, cell);
    return {static_cast<float>(index % columns * cellWidth), static_cast<float>(index / columns * cellHeight),
            static_cast<float>(cellWidth), static_cast<float>(cellHeight)};
}

render::RectF battleEffectCellRect(const data::AnimationDef& animation, const data::AnimationCell& cell, int sheetWidth,
                                   int sheetHeight, float screenHeight, const EffectAnchor& anchor) {
    using namespace detail;
    const render::RectF source = effectCellSource(animation, cell.cell, sheetWidth, sheetHeight);
    // Лист нарисован под высоту экрана kReferenceHeight, как враги.
    const float base = screenHeight / kReferenceHeight * static_cast<float>(animation.scale) / 100.0f * anchor.scale;
    const float k = base * static_cast<float>(cell.scale) / 100.0f;
    const float w = source.width * k;
    const float h = source.height * k;
    return {anchor.x + static_cast<float>(cell.x) * base - w / 2.0f,
            anchor.y + static_cast<float>(cell.y) * base - h / 2.0f, w, h};
}

std::unique_ptr<scene::Scene> createGameOverScene(const ScreenEnv& env) {
    return std::make_unique<detail::GameOverScene>(env);
}

std::unique_ptr<scene::Scene> createBattleScene(const ScreenEnv& env, data::BattleCommand command,
                                                std::function<void(gameplay::BattleOutcome)> onFinish,
                                                std::string mapBackground) {
    const core::ScopedTiming timing("battle-start");
    switch (env.game.database.system.battle.view) {
    case data::BattleView::Front:
        break; // другие виды — следующие варианты (решение 1 плана M4)
    }
    return std::make_unique<detail::BattleScene>(env, std::move(command), std::move(onFinish),
                                                 std::move(mapBackground));
}

} // namespace rccfrg::ui
