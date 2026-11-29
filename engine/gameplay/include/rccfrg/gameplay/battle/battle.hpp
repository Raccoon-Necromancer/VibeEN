#pragma once

#include <rccfrg/core/random.hpp>
#include <rccfrg/data/database.hpp>
#include <rccfrg/gameplay/formula.hpp>
#include <rccfrg/gameplay/game_state.hpp>

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace rccfrg::gameplay::battle {

// Боевая система (docs/architecture/04-gameplay-scripting.md, 4.6) — менеджер боя без графики и
// ввода: фазы, очередь ходов, действия, урон, награды, поражение. Экран боя (модуль UI) показывает
// его состояние и журнал и передаёт выбор игрока; тесты гоняют целые бои с зерном случайности.
//
// Порядок ходов — "battle.turnOrder" из system.json; сейчас один вариант — "d20" (решение 2 плана
// M4): в начале боя каждый боец бросает d20, больше — раньше; равные броски решает «камень, ножницы,
// бумага». Очередь держится до конца боя. Команду бойцу партии игрок выбирает в его очередь.

enum class Side : std::uint8_t { Party, Enemies };

// Боец: сторона и номер в ней (партия — по порядку GameState::party(), враги — по порядку группы).
struct BattlerRef {
    Side side = Side::Party;
    int index = 0;

    friend bool operator==(const BattlerRef&, const BattlerRef&) = default;
};

struct Battler {
    BattlerRef ref;
    int actorId = 0; // персонаж (партия)
    int enemyId = 0; // враг (группа)
    std::string name;
    int level = 1;
    int hp = 0;
    int mp = 0;
    data::ParamArray params{}; // итоговые (для партии — с снаряжением)
    int initiative = 0;        // бросок d20
    bool guarding = false;     // защищается до своего следующего хода

    [[nodiscard]] bool alive() const noexcept { return hp > 0; }
    [[nodiscard]] int param(data::Param which) const noexcept { return params[static_cast<std::size_t>(which)]; }
    [[nodiscard]] int maxHp() const noexcept { return param(data::Param::MaxHp); }
    [[nodiscard]] int maxMp() const noexcept { return param(data::Param::MaxMp); }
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
    Appear,     // battlers — враги
    Initiative, // battlers и values — броски d20
    TieRound,   // battlers и values (Hand) — розыгрыш; value 1 — решено, 0 — ничья, ещё раз
    Order,      // battlers — очередь ходов
    Use,        // subject применяет: action (Attack, Skill, Item), id
    Guard,      // subject защищается
    Damage,     // target теряет value HP (mp — MP); critical
    Recover,    // target восстанавливает value HP (mp — MP)
    Miss,       // по target не попали
    Defeated,   // target выбывает
    EscapeFail,
    Escaped,
    Victory,
    Defeat,
    Exp,     // value — опыт каждому живому
    Gold,    // value
    Drop,    // itemKind, id
    LevelUp, // subject — персонаж партии, value — новый уровень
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
};

struct BattleSetup {
    int troop = 0;
    bool canEscape = true;
    bool canLose = false;
    std::uint32_t seed = 1;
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
        Turn,    // можно делать step(): ходит следующий в очереди
        Input,   // ждём команду бойцу партии current()
        Victory, // награды начислены
        Defeat,  // при canLose партия уже с 1 HP
        Escaped,
    };

    // formulas может быть nullptr: тогда урон по формулам — 0. Группы troop нет в БД — бой сразу
    // кончается победой без наград (с предупреждением в логе).
    BattleManager(GameState& state, const data::Database& database, FormulaEngine* formulas, BattleSetup setup,
                  TextFn text = {}, TermFn term = {});

    // Бойцы, броски, очередь (в журнал). Счётчик боёв в GameState растёт.
    void start();
    // Phase::Turn: следующий живой в очереди. Враг сразу действует (решение — ИИ), для бойца
    // партии — Phase::Input.
    void step();
    // Phase::Input: команда бойцу current(). false — так нельзя (не хватает MP, нет предмета, нет
    // побега…): ничего не изменилось.
    bool act(const Action& action);
    [[nodiscard]] bool canAct(const Action& action) const;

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

    // Навыки бойца партии (ActorDef::skills) и можно ли применить сейчас (MP, когда можно).
    [[nodiscard]] std::vector<int> skills(BattlerRef ref) const;
    [[nodiscard]] bool canUseSkill(BattlerRef ref, int skillId) const;
    // Предметы, которые можно применить в бою ("occasion": "always" или "battle") и есть в инвентаре.
    [[nodiscard]] std::vector<int> battleItems() const;
    // Кого можно выбрать целью: живые противники или союзники user (для навыка или предмета на одного).
    [[nodiscard]] std::vector<BattlerRef> targets(BattlerRef user, bool opponents) const;

    // Новые записи журнала с прошлого вызова (каждая уже записана в лог «[battle] …»).
    [[nodiscard]] std::vector<Event> takeEvents();
    // Текст записи журнала (одна строка).
    [[nodiscard]] std::string describe(const Event& event) const;

    [[nodiscard]] const Rewards& rewards() const noexcept { return m_rewards; }
    // Общие события из эффектов навыков и предметов — их выполнит карта после боя.
    [[nodiscard]] const std::vector<int>& commonEvents() const noexcept { return m_commonEvents; }

private:
    Battler& mutableBattler(BattlerRef ref);
    [[nodiscard]] std::vector<Battler>& side(Side which) { return which == Side::Party ? m_party : m_enemies; }
    [[nodiscard]] const std::vector<Battler>& side(Side which) const {
        return which == Side::Party ? m_party : m_enemies;
    }
    [[nodiscard]] static Side opposite(Side which) noexcept {
        return which == Side::Party ? Side::Enemies : Side::Party;
    }

    void rollInitiative();
    // Упорядочить равные броски розыгрышем «камень, ножницы, бумага».
    std::vector<BattlerRef> breakTie(std::vector<BattlerRef> group);
    void performEnemy(Battler& enemy);
    void perform(BattlerRef user, const Action& action);
    void useSkill(BattlerRef user, const data::SkillDef& skill, std::optional<BattlerRef> target);
    void useItem(BattlerRef user, const data::ItemDef& item, std::optional<BattlerRef> target);
    void tryEscape();
    // Цели навыка или предмета по охвату.
    std::vector<BattlerRef> resolveTargets(BattlerRef user, data::SkillScope scope, std::optional<BattlerRef> target);
    void applyDamage(BattlerRef user, BattlerRef target, const data::SkillDef& skill);
    void applyEffects(BattlerRef target, const std::vector<data::ItemEffect>& effects);
    void changeHp(Battler& target, int delta);
    void changeMp(Battler& target, int delta);
    // Записать HP и MP бойца партии в его экземпляр в GameState.
    void writeBack(const Battler& battler);
    [[nodiscard]] FormulaValues formulaValues(const Battler& battler) const;
    // Победа или поражение, если пора. true — бой кончился.
    bool checkEnd();
    void victory();
    void defeat();

    void emit(Event event);
    [[nodiscard]] std::string term(std::string_view key, std::string_view fallback) const;
    [[nodiscard]] std::string text(std::string_view keyOrText) const;
    [[nodiscard]] std::string names(const std::vector<BattlerRef>& refs) const;

    GameState& m_state;
    const data::Database& m_db;
    FormulaEngine* m_formulas;
    BattleSetup m_setup;
    TextFn m_text;
    TermFn m_term;
    const data::TroopDef* m_troop = nullptr;
    core::Random m_random;

    Phase m_phase = Phase::NotStarted;
    std::vector<Battler> m_party;
    std::vector<Battler> m_enemies;
    std::vector<BattlerRef> m_order;
    int m_turn = -1; // индекс в m_order того, кто ходит
    int m_round = 0;
    std::optional<BattlerRef> m_current;
    int m_escapeFailures = 0;

    std::vector<Event> m_events;
    Rewards m_rewards;
    std::vector<int> m_commonEvents;
};

} // namespace rccfrg::gameplay::battle
