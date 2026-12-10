#pragma once

#include <rccfrg/core/random.hpp>
#include <rccfrg/data/database.hpp>
#include <rccfrg/gameplay/event_interpreter.hpp>
#include <rccfrg/gameplay/formula.hpp>
#include <rccfrg/gameplay/game_state.hpp>
#include <rccfrg/gameplay/message.hpp>
#include <rccfrg/gameplay/plugin_host.hpp>
#include <rccfrg/gameplay/traits.hpp>

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace rccfrg::gameplay {
class GameAudio;
}

namespace rccfrg::gameplay::battle {

// Боевая система (docs/architecture/04-gameplay-scripting.md, 4.6) — менеджер боя без графики и
// ввода: фазы, очередь ходов, действия, урон, состояния, усиления, награды, поражение, боевые
// события группы. Экран боя (модуль UI) показывает его состояние, журнал и окно сообщений событий
// и передаёт выбор игрока; тесты гоняют целые бои с зерном случайности.
//
// Порядок ходов — "battle.turnOrder" из system.json; сейчас один вариант — "d20" (решение 2 плана
// M4): в начале боя каждый боец бросает d20 (+ особенность «инициатива»), больше — раньше; равные
// броски решает «камень, ножницы, бумага». Очередь держится до конца боя; боец, получивший
// состояние с «инициативой», меняет место со следующего раунда, а при снятии состояния итог не
// пересчитывается (решение 3 M4b). Команду бойцу партии игрок выбирает в его очередь.
//
// Ход бойца: в начале — снимается защита; «не может действовать» — пропуск, «атакует…» — сам бьёт;
// в конце — урон «каждый ход» (яд), ходы состояний и усилений. Раунд — проход по всей очереди.

enum class Side : std::uint8_t { Party, Enemies };

// Боец: сторона и номер в ней (партия — по порядку GameState::party(), враги — по порядку группы).
struct BattlerRef {
    Side side = Side::Party;
    int index = 0;

    friend bool operator==(const BattlerRef&, const BattlerRef&) = default;
};

inline constexpr int kMaxBuffStage = 2; // ступени усиления и ослабления: −2…+2, по 25 %

struct Battler {
    BattlerRef ref;
    int actorId = 0; // персонаж (партия)
    int enemyId = 0; // враг (группа)
    std::string name;
    int level = 1;
    int hp = 0;
    int mp = 0;
    data::ParamArray params{}; // итоговые: с особенностями и усилениями
    std::vector<StateInstance> states; // у бойца партии — копия ActorState::states
    std::array<int, data::kParamCount> buffs{}; // ступень −2…+2
    std::array<int, data::kParamCount> buffTurns{}; // ходов до конца усиления
    int initiative = 0; // бросок d20
    int initiativeBonus = 0; // особенности «инициатива» (накапливается, решение 3 M4b)
    bool guarding = false; // защищается до своего следующего хода
    bool escaped = false; // враг сбежал (команда "enemy-escape")

    [[nodiscard]] bool alive() const noexcept { return hp > 0 && !escaped; }
    [[nodiscard]] int param(data::Param which) const noexcept { return params[static_cast<std::size_t>(which)]; }
    [[nodiscard]] int maxHp() const noexcept { return param(data::Param::MaxHp); }
    [[nodiscard]] int maxMp() const noexcept { return param(data::Param::MaxMp); }
    [[nodiscard]] int initiativeTotal() const noexcept { return initiative + initiativeBonus; }
    [[nodiscard]] bool hasState(int id) const noexcept {
        for (const StateInstance& state : states) {
            if (state.id == id) {
                return true;
            }
        }
        return false;
    }
    [[nodiscard]] std::vector<int> stateIds() const {
        std::vector<int> ids;
        ids.reserve(states.size());
        for (const StateInstance& state : states) {
            ids.push_back(state.id);
        }
        return ids;
    }
};

enum class ActionKind : std::uint8_t { Attack, Skill, Item, Guard, Escape };

// Команда бойца. Для навыка и предмета на одного — цель (nullopt или выбывшая — первая живая).
struct Action {
    ActionKind kind = ActionKind::Attack;
    int id = 0; // навык или предмет
    std::optional<BattlerRef> target;
};

[[nodiscard]] inline Action makeAction(ActionKind kind, int id = 0, std::optional<BattlerRef> target = std::nullopt) {
    return {kind, id, target};
}

// «Камень, ножницы, бумага» при равных бросках.
enum class Hand : std::uint8_t { Rock, Scissors, Paper };

// Запись журнала боя. Текст строит BattleManager::describe() по терминам проекта.
enum class EventKind : std::uint8_t {
    Appear, // battlers — враги
    Initiative, // battlers, values — броски d20; values2 — модификаторы
    TieRound, // battlers и values (Hand) — розыгрыш; value 1 — решено, 0 — ничья, ещё раз
    Order, // battlers — очередь ходов
    Use, // subject применяет: action (Attack, Skill, Item), id
    Guard, // subject защищается
    Damage, // target теряет value HP (mp — MP); critical
    Recover, // target восстанавливает value HP (mp — MP)
    Miss, // по target не попали
    Evade, // target увернулся
    NoEffect, // на target не подействовало
    Defeated, // target выбывает
    StateAdded, // target получил состояние id
    StateRemoved, // с target снято состояние id
    StatePersist, // target под состоянием id пропускает ход
    Buff, // у target параметр id (data::Param) на value ступеней выше (ниже — отрицательное)
    BuffEnded, // у target параметр id вернулся к обычному
    EnemyEscape, // враг target сбежал
    EscapeFail,
    Escaped,
    Victory,
    Defeat,
    Exp, // value — опыт каждому живому
    Gold, // value
    Drop, // itemKind, id; value — сколько выпало (одинаковая добыча — одним событием)
    LevelUp, // subject — персонаж партии, value — новый уровень
    Learned, // subject изучил навык id
};

struct Event {
    EventKind kind = EventKind::Appear;
    std::optional<BattlerRef> subject;
    std::optional<BattlerRef> target;
    int value = 0;
    bool critical = false;
    bool mp = false;
    ActionKind action = ActionKind::Attack;
    int id = 0;
    data::ItemKind itemKind = data::ItemKind::Item;
    std::vector<BattlerRef> battlers;
    std::vector<int> values;
    std::vector<int> values2;
};

struct BattleSetup {
    int troop = 0;
    bool canEscape = true;
    bool canLose = false;
    std::uint32_t seed = 1;
};

// Что нужно боевым событиям сверх БД: общие события; плагины — хук урона «damage» (M6c). Всё необязательно.
// Начало и конец боя, побеждённый враг, урон персонажу, звук и музыка боевых событий — события шины
// (gameplay/events.hpp, шаг M12e).
struct BattleServices {
    const std::map<int, data::CommonEventDef>* commonEvents = nullptr;
    PluginHost* plugins = nullptr;
    // Выключатели возможностей проекта (M14b): команды выключенных в боевых событиях пропускаются; nullptr — всё есть.
    const data::Features* features = nullptr;
    // Звук игры (M15a): команды звука боевых событий; nullptr — пропускаются (кроме «Музыки» и «Звука»).
    GameAudio* audio = nullptr;
};

// Награды победы.
struct Rewards {
    int exp = 0;
    int gold = 0;
    std::vector<data::EnemyDrop> drops; // выпавшее (chance не важен)
};

// Имя из строк проекта: ключ "str:…" или текст как есть.
using TextFn = std::function<std::string(std::string_view)>;
// Термин интерфейса по ключу (battle.victory…) или запасной текст.
using TermFn = std::function<std::string(std::string_view key, std::string_view fallback)>;

class BattleManager {
public:
    enum class Phase : std::uint8_t {
        NotStarted,
        Turn, // можно делать step(): ходит следующий в очереди
        Input, // ждём команду бойцу партии current()
        Victory, // награды начислены
        Defeat, // при canLose партия уже с 1 HP
        Escaped,
    };

    // formulas может быть nullptr: тогда урон по формулам — 0. Группы troop нет в БД — бой сразу
    // кончается победой без наград (с предупреждением в логе).
    BattleManager(GameState& state, const data::Database& database, FormulaEngine* formulas, BattleSetup setup,
                  TextFn text = {}, TermFn term = {}, BattleServices services = {});
    ~BattleManager();

    BattleManager(const BattleManager&) = delete;
    BattleManager& operator=(const BattleManager&) = delete;

    // Бойцы, броски, очередь (в журнал), боевые события начала боя. Счётчик боёв растёт.
    void start();
    // Phase::Turn: следующий живой в очереди. Враг (и боец партии под «атакует…») сразу действует,
    // под «не может действовать» — пропускает ход; иначе для бойца партии — Phase::Input.
    // Пока идёт боевое событие, ничего не делает.
    void step();
    // Phase::Input: команда бойцу current(). false — так нельзя (не хватает MP, нет предмета, нет
    // побега…): ничего не изменилось.
    bool act(const Action& action);
    [[nodiscard]] bool canAct(const Action& action) const;
    // Автобой (решение 3 M4c): команда бойцу партии ref по ИИ (модуль 8) — атака, навык или
    // лечение. Предметы автобой не тратит.
    [[nodiscard]] Action autoAction(BattlerRef ref);

    // Боевое событие группы (страница "pages"): идёт — экран показывает окно сообщений messages()
    // и каждый шаг вызывает updateEvent().
    [[nodiscard]] bool eventRunning() const;
    void updateEvent();
    [[nodiscard]] MessageModel& messages() noexcept { return m_messages; }

    [[nodiscard]] Phase phase() const noexcept { return m_phase; }
    [[nodiscard]] bool finished() const noexcept {
        return m_phase == Phase::Victory || m_phase == Phase::Defeat || m_phase == Phase::Escaped;
    }
    // Чей ход (в Phase::Input — кому выбирают команду).
    [[nodiscard]] std::optional<BattlerRef> current() const noexcept { return m_current; }
    [[nodiscard]] int round() const noexcept { return m_round; }
    [[nodiscard]] const std::vector<BattlerRef>& order() const noexcept { return m_order; }

    [[nodiscard]] const std::vector<Battler>& party() const noexcept { return m_party; }
    [[nodiscard]] const std::vector<Battler>& enemies() const noexcept { return m_enemies; }
    [[nodiscard]] const Battler& battler(BattlerRef ref) const;
    [[nodiscard]] const data::TroopDef* troop() const noexcept { return m_troop; }
    [[nodiscard]] const BattleSetup& setup() const noexcept { return m_setup; }
    [[nodiscard]] const data::Database& database() const noexcept { return m_db; }
    // Особенности бойца: у персонажа — сам, класс, снаряжение, состояния; у врага — враг и состояния.
    [[nodiscard]] TraitSet traits(BattlerRef ref) const;
    // Иконки состояний бойца по приоритету (без иконки — пропускаются).
    [[nodiscard]] std::vector<int> stateIcons(BattlerRef ref) const;

    // Навыки бойца партии (изученные) и можно ли применить сейчас (MP, когда можно).
    [[nodiscard]] std::vector<int> skills(BattlerRef ref) const;
    [[nodiscard]] bool canUseSkill(BattlerRef ref, int skillId) const;
    // Предметы, которые можно применить в бою ("occasion": "always" или "battle") и есть в инвентаре.
    [[nodiscard]] std::vector<int> battleItems() const;
    // Кого можно выбрать целью: живые противники или союзники user (для навыка или предмета на одного).
    // deadAllies — союзники «Без сил» (охват "dead-ally" / "dead-actor").
    [[nodiscard]] std::vector<BattlerRef> targets(BattlerRef user, bool opponents, bool deadAllies = false) const;
    // Эффекты снимают «Без сил»: на всю партию такой навык или предмет действует и на выбывших.
    // Одного выбывшего выбирают по охвату "dead-ally" / "dead-actor".
    [[nodiscard]] bool revives(const std::vector<data::ItemEffect>& effects) const;

    // Новые записи журнала с прошлого вызова (каждая уже записана в лог «[battle] …»).
    [[nodiscard]] std::vector<Event> takeEvents();
    // Текст записи журнала (одна строка).
    [[nodiscard]] std::string describe(const Event& event) const;

    [[nodiscard]] const Rewards& rewards() const noexcept { return m_rewards; }
    // Общие события из эффектов навыков и предметов — их выполнит карта после боя.
    [[nodiscard]] const std::vector<int>& commonEvents() const noexcept { return m_commonEvents; }

    // --- для боевых событий (команды "change-hp", "change-state", "enemy-escape") ---
    void eventChangeHp(const data::ChangeHpCommand& command);
    void eventChangeState(const data::ChangeStateCommand& command);
    void eventEnemyEscape(const data::EnemyEscapeCommand& command);

    class EventHostImpl;

private:
    Battler& mutableBattler(BattlerRef ref);
    [[nodiscard]] std::vector<Battler>& side(Side which) { return which == Side::Party ? m_party : m_enemies; }
    [[nodiscard]] const std::vector<Battler>& side(Side which) const {
        return which == Side::Party ? m_party : m_enemies;
    }
    [[nodiscard]] static Side opposite(Side which) noexcept {
        return which == Side::Party ? Side::Enemies : Side::Party;
    }
    // Бойцы, к которым применяется пачка изменений, по цели команды события.
    [[nodiscard]] std::vector<BattlerRef> eventTargets(const data::BattlerTarget& target) const;

    void rollInitiative();
    // Упорядочить равные броски розыгрышем «камень, ножницы, бумага».
    std::vector<BattlerRef> breakTie(std::vector<BattlerRef> group);
    void newRound();
    [[nodiscard]] data::StateRestriction restriction(const Battler& battler) const;
    void performEnemy(Battler& enemy);
    void performRestricted(Battler& battler, data::StateRestriction limit);
    void perform(BattlerRef user, const Action& action);
    void useSkill(BattlerRef user, const data::SkillDef& skill, std::optional<BattlerRef> target);
    void useItem(BattlerRef user, const data::ItemDef& item, std::optional<BattlerRef> target);
    void tryEscape();
    // Конец хода бойца: урон «каждый ход», ходы состояний и усилений, проверка конца боя и событий.
    void endTurn(BattlerRef ref);
    void afterAction();
    // Цели навыка или предмета по охвату.
    // Цели не нашлось (поднимать некого): «без эффекта» у выбранной цели.
    void noTarget(std::optional<BattlerRef> target);
    std::vector<BattlerRef> resolveTargets(BattlerRef user, data::SkillScope scope, std::optional<BattlerRef> target,
                                           bool revive = false);
    void applyDamage(BattlerRef user, BattlerRef target, const data::SkillDef& skill);
    void applyEffects(BattlerRef user, BattlerRef target, const std::vector<data::ItemEffect>& effects);
    [[nodiscard]] double elementRate(BattlerRef user, BattlerRef target, const data::SkillDamage& damage) const;
    // Изменение HP и MP бойца с «Без сил»; removeByDamage — урон от удара снимает состояния
    // с "removeByDamage" (сон).
    void changeHp(Battler& target, int delta, bool removeByDamage = true);
    void changeMp(Battler& target, int delta);
    void knockOut(Battler& target);
    // Состояния в бою. true — наложено (снято).
    bool addState(Battler& target, int stateId);
    bool removeState(Battler& target, int stateId);
    void addBuff(Battler& target, data::Param param, int stages, int turns);
    // Параметры с особенностями и усилениями.
    void refreshParams(Battler& battler);
    // Записать HP, MP и состояния бойца партии в его экземпляр в GameState (и обратно).
    void writeBack(Battler& battler);
    void syncFromState();
    [[nodiscard]] FormulaValues formulaValues(const Battler& battler) const;
    // Боевые события группы: запустить подходящую страницу. true — событие пошло.
    bool checkPages();
    [[nodiscard]] bool pageMet(const data::TroopPage& page) const;
    // Победа или поражение, если пора. true — бой кончился.
    bool checkEnd();
    void victory();
    void defeat();
    // Хук плагинов «battleEnd» (outcome — "win", "escape", "lose").
    void notifyEnd(std::string_view outcome);
    [[nodiscard]] DamageBattler damageBattler(BattlerRef ref) const;
    void finishStates();

    void emit(Event event);
    [[nodiscard]] std::string term(std::string_view key, std::string_view fallback) const;
    [[nodiscard]] std::string text(std::string_view keyOrText) const;
    [[nodiscard]] std::string names(const std::vector<BattlerRef>& refs) const;
    [[nodiscard]] std::string paramName(data::Param param) const;
    [[nodiscard]] std::string stateName(int id) const;

    GameState& m_state;
    const data::Database& m_db;
    FormulaEngine* m_formulas;
    BattleSetup m_setup;
    TextFn m_text;
    TermFn m_term;
    BattleServices m_services;
    const data::TroopDef* m_troop = nullptr;
    core::Random m_random;

    Phase m_phase = Phase::NotStarted;
    std::vector<Battler> m_party;
    std::vector<Battler> m_enemies;
    std::vector<BattlerRef> m_order;
    int m_turn = -1; // индекс в m_order того, кто ходит
    int m_round = 0;
    int m_partyKnockouts = 0; // сколько раз персонажи партии выбывали (хук «battleEnd»)
    bool m_reorder = false; // кто-то получил «инициативу» — пересортировать в начале раунда
    std::optional<BattlerRef> m_current;
    int m_escapeFailures = 0;

    // Боевые события группы.
    MessageModel m_messages;
    std::unique_ptr<EventHostImpl> m_host;
    std::unique_ptr<EventInterpreter> m_interpreter;
    std::set<std::size_t> m_pagesDone; // страницы "battle", уже выполненные
    std::map<std::size_t, int> m_pageRound; // страницы "turn": в каком раунде выполнялись

    std::vector<Event> m_events;
    Rewards m_rewards;
    std::vector<int> m_commonEvents;
};

} // namespace rccfrg::gameplay::battle
