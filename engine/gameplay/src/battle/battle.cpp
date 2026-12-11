#include <rccfrg/gameplay/battle/battle.hpp>

#include <rccfrg/ai/battle_ai.hpp>
#include <rccfrg/core/log.hpp>
#include <rccfrg/gameplay/events.hpp>
#include <rccfrg/gameplay/game_audio.hpp>
#include <rccfrg/gameplay/party.hpp>

#include <algorithm>
#include <cmath>
#include <map>
#include <set>

namespace rccfrg::gameplay::battle {

namespace {

constexpr int kDie = 20; // d20
constexpr int kMaxTieRounds = 50; // предохранитель розыгрыша «камень, ножницы, бумага»
constexpr int kCriticalMultiplier = 2;
constexpr double kBuffStep = 0.25; // ступень усиления — ±25 % параметра

// Кто побеждает: камень бьёт ножницы, ножницы — бумагу, бумага — камень.
bool beats(Hand a, Hand b) noexcept {
    return (a == Hand::Rock && b == Hand::Scissors) || (a == Hand::Scissors && b == Hand::Paper) ||
           (a == Hand::Paper && b == Hand::Rock);
}

int roundToInt(double value) noexcept {
    constexpr double kLimit = 1'000'000'000.0;
    return static_cast<int>(std::lround(std::clamp(value, -kLimit, kLimit)));
}

// Подставить {name} → value в шаблон.
std::string fill(std::string text, std::string_view name, const std::string& value) {
    const std::string key = "{" + std::string(name) + "}";
    for (std::size_t at = text.find(key); at != std::string::npos; at = text.find(key, at + value.size())) {
        text.replace(at, key.size(), value);
    }
    return text;
}

Event makeEvent(EventKind kind) {
    Event event;
    event.kind = kind;
    return event;
}

bool usableInBattle(data::ItemOccasion occasion) noexcept {
    return occasion == data::ItemOccasion::Always || occasion == data::ItemOccasion::Battle;
}

int percentOf(int value, int maximum) noexcept {
    return maximum > 0 ? value * 100 / maximum : 0;
}

} // namespace

// --- боевые события: то, что команды делают в бою -----------------------------------------------

class BattleManager::EventHostImpl final : public EventHost {
public:
    explicit EventHostImpl(BattleManager& manager) : m_manager(manager) {}

    void transfer(const data::TransferCommand&) override {
        RCCFRG_LOG_WARN("battle", "Команда transfer в бою пропущена");
    }
    bool startRoute(int, int, const data::MoveRoute&) override { return false; }
    [[nodiscard]] bool routeRunning(int, int) const override { return false; }
    [[nodiscard]] const data::CommonEventDef* commonEvent(int id) const override {
        const auto* events = m_manager.m_services.commonEvents;
        if (events == nullptr) {
            return nullptr;
        }
        const auto it = events->find(id);
        return it != events->end() ? &it->second : nullptr;
    }
    // Звук и музыка боевых событий — событием шины: играет тот, кто подписан (экран боя, шаг M12e).
    void playMusic(const data::PlayMusicCommand& command) override { core::events().publish(BattleMusic{command}); }
    // В бою позиции нет: звук — как без неё.
    void playSound(const data::PlaySoundCommand& command, int) override {
        core::events().publish(BattleSound{command});
    }
    // Команды звука M15a — звуком игры: музыка и фон карты после боя от них не меняются (GameAudio в бою).
    bool audioCommand(const data::EventCommand& command) override {
        GameAudio* audio = m_manager.m_services.audio;
        return audio != nullptr && audio->run(command);
    }
    [[nodiscard]] bool jinglePlaying() const override {
        const GameAudio* audio = m_manager.m_services.audio;
        return audio != nullptr && audio->jinglePlaying();
    }
    std::optional<std::string> pluginCommand(const data::PluginCommand& command, int) override {
        RCCFRG_LOG_WARN("battle", "Команда плагина \"%s\" в бою пропущена", command.id.c_str());
        return std::nullopt;
    }
    void script(const data::ScriptCommand&, int) override {
        RCCFRG_LOG_WARN("battle", "Команда script в бою пропущена");
    }
    bool changeHp(const data::ChangeHpCommand& command) override {
        m_manager.eventChangeHp(command);
        return true;
    }
    bool changeState(const data::ChangeStateCommand& command) override {
        m_manager.eventChangeState(command);
        return true;
    }
    bool enemyEscape(const data::EnemyEscapeCommand& command) override {
        m_manager.eventEnemyEscape(command);
        return true;
    }

private:
    BattleManager& m_manager;
};

// --- менеджер ----------------------------------------------------------------------------------

BattleManager::BattleManager(GameState& state, const data::Database& database, FormulaEngine* formulas,
                             BattleSetup setup, TextFn text, TermFn term, BattleServices services)
    : m_state(state), m_db(database), m_formulas(formulas), m_setup(setup), m_text(std::move(text)),
      m_term(std::move(term)), m_services(services), m_troop(database.troop(setup.troop)), m_random(setup.seed),
      m_host(std::make_unique<EventHostImpl>(*this)),
      m_interpreter(std::make_unique<EventInterpreter>(state, m_messages, m_host.get(), &database, services.features)) {
}

BattleManager::~BattleManager() = default;

std::string BattleManager::text(std::string_view keyOrText) const {
    return m_text ? m_text(keyOrText) : std::string(keyOrText);
}

std::string BattleManager::term(std::string_view key, std::string_view fallback) const {
    return m_term ? m_term(key, fallback) : std::string(fallback);
}

const Battler& BattleManager::battler(BattlerRef ref) const {
    return side(ref.side).at(static_cast<std::size_t>(ref.index));
}

Battler& BattleManager::mutableBattler(BattlerRef ref) {
    return side(ref.side).at(static_cast<std::size_t>(ref.index));
}

TraitSet BattleManager::traits(BattlerRef ref) const {
    const Battler& b = battler(ref);
    if (ref.side == Side::Party) {
        if (const ActorState* actor = m_state.actor(b.actorId)) {
            return Party(m_state, m_db).traits(*actor);
        }
        return {};
    }
    TraitSet set;
    if (const data::EnemyDef* def = m_db.enemy(b.enemyId)) {
        set.add(def->traits);
    }
    addStateTraits(set, m_db, b.stateIds());
    return set;
}

std::vector<int> BattleManager::stateIcons(BattlerRef ref) const {
    std::vector<const data::StateDef*> states;
    for (const StateInstance& state : battler(ref).states) {
        if (const data::StateDef* def = m_db.state(state.id); def != nullptr && def->icon >= 0) {
            states.push_back(def);
        }
    }
    std::stable_sort(states.begin(), states.end(),
                     [](const data::StateDef* a, const data::StateDef* b) { return a->priority > b->priority; });
    std::vector<int> icons;
    icons.reserve(states.size());
    for (const data::StateDef* def : states) {
        icons.push_back(def->icon);
    }
    return icons;
}

void BattleManager::refreshParams(Battler& b) {
    data::ParamArray base{};
    if (b.ref.side == Side::Party) {
        if (const ActorState* actor = m_state.actor(b.actorId)) {
            base = Party(m_state, m_db).params(*actor);
        }
    } else if (const data::EnemyDef* def = m_db.enemy(b.enemyId)) {
        const TraitSet set = traits(b.ref);
        for (std::size_t i = 0; i < data::kParamCount; ++i) {
            base[i] = roundToInt(def->params[i] * set.paramRate(static_cast<data::Param>(i)));
        }
    }
    for (std::size_t i = 0; i < data::kParamCount; ++i) {
        const int value = roundToInt(base[i] * (1.0 + kBuffStep * b.buffs[i]));
        b.params[i] = std::max(i == static_cast<std::size_t>(data::Param::MaxHp) ? 1 : 0, value);
    }
    b.hp = std::min(b.hp, b.maxHp());
    b.mp = std::min(b.mp, b.maxMp());
}

void BattleManager::writeBack(Battler& b) {
    if (b.ref.side != Side::Party) {
        refreshParams(b);
        return;
    }
    ActorState* actor = m_state.actor(b.actorId);
    if (actor == nullptr) {
        return;
    }
    actor->hp = b.hp;
    actor->mp = b.mp;
    actor->states = b.states;
    Party(m_state, m_db).refreshKnockout(*actor);
    b.states = actor->states;
    m_state.markChanged();
    refreshParams(b);
    actor->hp = b.hp;
    actor->mp = b.mp;
}

void BattleManager::syncFromState() {
    for (Battler& b : m_party) {
        if (const ActorState* actor = m_state.actor(b.actorId)) {
            b.hp = actor->hp;
            b.mp = actor->mp;
            b.states = actor->states;
            b.level = actor->level; // change-level и change-exp в боевом событии — уровень в формулах и у ИИ
            refreshParams(b);
        }
    }
}

void BattleManager::start() {
    if (m_phase != Phase::NotStarted) {
        return;
    }
    m_state.addBattle();
    for (const int actorId : m_state.party()) {
        const data::ActorDef* def = m_db.actor(actorId);
        const ActorState* actor = m_state.actor(actorId);
        if (def == nullptr || actor == nullptr) {
            continue;
        }
        Battler b;
        b.ref = {Side::Party, static_cast<int>(m_party.size())};
        b.actorId = actorId;
        b.name = actorDisplayName(m_state, m_db, actorId, [this](std::string_view name) { return text(name); });
        b.level = actor->level;
        b.hp = actor->hp;
        b.mp = actor->mp;
        b.states = actor->states;
        // Ходы состояний, наложенных вне боя, бросаются сейчас — и сразу в состояние персонажа: боевые
        // события группы после каждого шага берут состояния оттуда (syncFromState), и ходы, брошенные
        // только у бойца, затирались нулями — яд не проходил по ходам весь бой.
        bool rolled = false;
        for (StateInstance& state : b.states) {
            const data::StateDef* stateDef = m_db.state(state.id);
            if (stateDef != nullptr && stateDef->minTurns > 0 && state.turns <= 0) {
                state.turns = m_random.range(stateDef->minTurns, stateDef->maxTurns);
                rolled = true;
            }
        }
        if (rolled) {
            if (ActorState* stored = m_state.actor(actorId)) {
                stored->states = b.states;
            }
        }
        refreshParams(b);
        m_party.push_back(std::move(b));
    }
    if (m_troop == nullptr) {
        RCCFRG_LOG_WARN("battle", "Группы врагов %d нет в troops.json — бой пропущен", m_setup.troop);
        m_phase = Phase::Victory;
        return;
    }
    // Одинаковые враги различаются буквами: «Слайм A», «Слайм B».
    std::map<int, int> sameEnemy;
    for (const data::TroopMember& member : m_troop->members) {
        ++sameEnemy[member.enemy];
    }
    std::map<int, int> letter;
    for (const data::TroopMember& member : m_troop->members) {
        const data::EnemyDef* def = m_db.enemy(member.enemy);
        if (def == nullptr) {
            continue;
        }
        Battler b;
        b.ref = {Side::Enemies, static_cast<int>(m_enemies.size())};
        b.enemyId = def->id;
        b.name = text(def->name);
        if (sameEnemy[member.enemy] > 1) {
            b.name += " " + std::string(1, static_cast<char>('A' + letter[member.enemy]++));
        }
        b.level = def->level;
        m_enemies.push_back(std::move(b));
        Battler& added = m_enemies.back();
        refreshParams(added);
        added.hp = added.maxHp();
        added.mp = added.maxMp();
    }
    RCCFRG_LOG_INFO("battle", "Начало боя: группа %d, врагов %zu, в партии %zu (зерно %u)", m_setup.troop,
                    m_enemies.size(), m_party.size(), static_cast<unsigned>(m_setup.seed));
    Event appear = makeEvent(EventKind::Appear);
    for (const Battler& enemy : m_enemies) {
        appear.battlers.push_back(enemy.ref);
    }
    emit(std::move(appear));
    rollInitiative();
    m_phase = Phase::Turn;
    core::events().publish(BattleStartInfo{m_setup.troop, m_setup.canEscape, m_setup.canLose});
    if (checkEnd()) {
        return;
    }
    // События «ход 0» — начало боя; затем идёт первый раунд (его события — после них).
    m_round = 0;
    const bool started = checkPages();
    m_round = 1;
    if (!started) {
        (void)checkPages();
    }
}

void BattleManager::rollInitiative() {
    std::vector<BattlerRef> all;
    all.reserve(m_party.size());
    for (const Battler& member : m_party) {
        all.push_back(member.ref);
    }
    for (const Battler& enemy : m_enemies) {
        all.push_back(enemy.ref);
    }
    Event rolls = makeEvent(EventKind::Initiative);
    for (const BattlerRef ref : all) {
        Battler& b = mutableBattler(ref);
        b.initiative = m_random.range(1, kDie);
        b.initiativeBonus = traits(ref).sum(data::TraitType::Initiative);
        rolls.battlers.push_back(ref);
        rolls.values.push_back(b.initiative);
        rolls.values2.push_back(b.initiativeBonus);
    }
    emit(std::move(rolls));
    // По убыванию итога «бросок + модификатор»; равные — розыгрышем.
    std::map<int, std::vector<BattlerRef>, std::greater<>> byRoll;
    for (const BattlerRef ref : all) {
        byRoll[battler(ref).initiativeTotal()].push_back(ref);
    }
    m_order.clear();
    for (auto& [roll, group] : byRoll) {
        const std::vector<BattlerRef> ordered = breakTie(std::move(group));
        m_order.insert(m_order.end(), ordered.begin(), ordered.end());
    }
    Event order = makeEvent(EventKind::Order);
    order.battlers = m_order;
    emit(std::move(order));
}

std::vector<BattlerRef> BattleManager::breakTie(std::vector<BattlerRef> group) {
    if (group.size() <= 1) {
        return group;
    }
    for (int attempt = 0; attempt < kMaxTieRounds; ++attempt) {
        Event round = makeEvent(EventKind::TieRound);
        round.battlers = group;
        std::set<int> shown;
        for (std::size_t i = 0; i < group.size(); ++i) {
            const int hand = m_random.range(0, 2);
            round.values.push_back(hand);
            shown.insert(hand);
        }
        // Решено, когда показаны ровно две разные фигуры: одна из них бьёт другую.
        if (shown.size() != 2) {
            round.value = 0;
            emit(std::move(round));
            continue;
        }
        const auto first = static_cast<Hand>(*shown.begin());
        const auto second = static_cast<Hand>(*shown.rbegin());
        const int winner = static_cast<int>(beats(first, second) ? first : second);
        std::vector<BattlerRef> winners;
        std::vector<BattlerRef> losers;
        for (std::size_t i = 0; i < group.size(); ++i) {
            (round.values[i] == winner ? winners : losers).push_back(group[i]);
        }
        round.value = 1;
        emit(std::move(round));
        std::vector<BattlerRef> ordered = breakTie(std::move(winners));
        const std::vector<BattlerRef> rest = breakTie(std::move(losers));
        ordered.insert(ordered.end(), rest.begin(), rest.end());
        return ordered;
    }
    return group; // невероятно долгая ничья — как есть
}

void BattleManager::newRound() {
    m_turn = -1;
    ++m_round;
    if (m_reorder) {
        // Получившие «инициативу» меняют место; равные итоги сохраняют прежний порядок.
        m_reorder = false;
        const std::vector<BattlerRef> previous = m_order;
        std::stable_sort(m_order.begin(), m_order.end(), [this](BattlerRef a, BattlerRef b) {
            return battler(a).initiativeTotal() > battler(b).initiativeTotal();
        });
        if (m_order != previous) {
            Event order = makeEvent(EventKind::Order);
            order.battlers = m_order;
            emit(std::move(order));
        }
    }
}

data::StateRestriction BattleManager::restriction(const Battler& b) const {
    // Самое строгое ограничение из всех состояний: «не может действовать» строже всех, затем
    // «атакует союзника», «атакует кого угодно», «атакует врага».
    const auto rank = [](data::StateRestriction r) {
        switch (r) {
        case data::StateRestriction::CannotAct:
            return 4;
        case data::StateRestriction::AttackAlly:
            return 3;
        case data::StateRestriction::AttackAnyone:
            return 2;
        case data::StateRestriction::AttackEnemy:
            return 1;
        case data::StateRestriction::None:
            return 0;
        }
        return 0;
    };
    auto result = data::StateRestriction::None;
    for (const StateInstance& state : b.states) {
        if (const data::StateDef* def = m_db.state(state.id); def != nullptr && rank(def->restriction) > rank(result)) {
            result = def->restriction;
        }
    }
    return result;
}

void BattleManager::step() {
    if (m_phase != Phase::Turn || m_order.empty() || eventRunning()) {
        return;
    }
    // Следующий живой в очереди; после последнего — новый раунд (и его боевые события).
    for (std::size_t tried = 0; tried <= m_order.size(); ++tried) {
        ++m_turn;
        if (m_turn >= static_cast<int>(m_order.size())) {
            newRound();
            if (checkPages()) {
                return; // событие начала раунда — ход продолжится после него
            }
            continue;
        }
        Battler& next = mutableBattler(m_order[static_cast<std::size_t>(m_turn)]);
        if (!next.alive()) {
            continue;
        }
        next.guarding = false; // защита держится до своего следующего хода
        m_current = next.ref;
        const data::StateRestriction limit = restriction(next);
        if (limit == data::StateRestriction::CannotAct) {
            // Пропуск хода: сообщение самого важного состояния.
            int shown = 0;
            int priority = -1;
            for (const StateInstance& state : next.states) {
                const data::StateDef* def = m_db.state(state.id);
                if (def != nullptr && def->restriction == data::StateRestriction::CannotAct &&
                    def->priority > priority) {
                    shown = state.id;
                    priority = def->priority;
                }
            }
            Event persist = makeEvent(EventKind::StatePersist);
            persist.target = next.ref;
            persist.id = shown;
            emit(std::move(persist));
            endTurn(next.ref);
            afterAction();
            return;
        }
        if (limit != data::StateRestriction::None) {
            performRestricted(next, limit);
            endTurn(next.ref);
            afterAction();
            return;
        }
        if (next.ref.side == Side::Party) {
            m_phase = Phase::Input;
        } else {
            performEnemy(next);
            endTurn(next.ref);
            afterAction();
        }
        return;
    }
    checkEnd(); // живых нет — бой кончился
}

void BattleManager::afterAction() {
    if (!checkEnd()) {
        (void)checkPages();
    }
}

bool BattleManager::canAct(const Action& action) const {
    if (m_phase != Phase::Input || !m_current) {
        return false;
    }
    switch (action.kind) {
    case ActionKind::Attack:
        return m_db.skill(m_db.system.battle.attackSkill) != nullptr;
    case ActionKind::Skill:
        return canUseSkill(*m_current, action.id);
    case ActionKind::Item: {
        const data::ItemDef* item = m_db.item(action.id);
        return item != nullptr && usableInBattle(item->occasion) &&
               m_state.itemCount(data::ItemKind::Item, action.id) > 0;
    }
    case ActionKind::Guard:
        return true;
    case ActionKind::Escape:
        return m_setup.canEscape;
    }
    return false;
}

bool BattleManager::act(const Action& action) {
    if (!canAct(action) || eventRunning()) {
        return false;
    }
    const BattlerRef user = *m_current;
    m_phase = Phase::Turn;
    perform(user, action);
    if (m_phase == Phase::Escaped) {
        return true;
    }
    endTurn(user);
    afterAction();
    return true;
}

std::vector<int> BattleManager::skills(BattlerRef ref) const {
    // Пустая партия (все убраны событием перед боем) — бой сразу проигран, но экран боя ещё
    // раскладывает список навыков «текущего» бойца: такого бойца нет.
    if (ref.side != Side::Party || ref.index < 0 || static_cast<std::size_t>(ref.index) >= m_party.size()) {
        return {};
    }
    if (const ActorState* actor = m_state.actor(battler(ref).actorId)) {
        return actor->skills;
    }
    return {};
}

bool BattleManager::canUseSkill(BattlerRef ref, int skillId) const {
    const data::SkillDef* skill = m_db.skill(skillId);
    if (skill == nullptr || !usableInBattle(skill->occasion)) {
        return false;
    }
    const Battler& user = battler(ref);
    return user.alive() && user.mp >= skill->mpCost;
}

std::vector<int> BattleManager::battleItems() const {
    std::vector<int> items;
    for (const auto& [id, count] : m_state.items()) {
        const data::ItemDef* item = m_db.item(id);
        if (item != nullptr && count > 0 && usableInBattle(item->occasion)) {
            items.push_back(id);
        }
    }
    return items;
}

bool BattleManager::revives(const std::vector<data::ItemEffect>& effects) const {
    const int knockout = m_db.system.battle.knockoutState;
    return knockout != 0 && std::any_of(effects.begin(), effects.end(), [knockout](const data::ItemEffect& effect) {
               return effect.type == data::EffectType::RemoveState && effect.state == knockout;
           });
}

std::vector<BattlerRef> BattleManager::targets(BattlerRef user, bool opponents, bool deadAllies) const {
    std::vector<BattlerRef> result;
    for (const Battler& b : side(opponents ? opposite(user.side) : user.side)) {
        const bool wanted = deadAllies ? (!b.escaped && b.hp <= 0) : b.alive();
        if (wanted) {
            result.push_back(b.ref);
        }
    }
    return result;
}

void BattleManager::performEnemy(Battler& enemy) {
    const data::EnemyDef* def = m_db.enemy(enemy.enemyId);
    if (def == nullptr) {
        return;
    }
    const auto view = [this](const std::vector<Battler>& battlers) {
        std::vector<ai::BattlerView> views;
        views.reserve(battlers.size());
        for (const Battler& b : battlers) {
            views.push_back({b.hp, b.maxHp(), b.mp, b.maxMp(), b.alive(), b.stateIds(), traits(b.ref).targetRate()});
        }
        return views;
    };
    const std::vector<ai::BattlerView> allies = view(m_enemies);
    const std::vector<ai::BattlerView> opponents = view(m_party);
    ai::AiContext context;
    context.turn = std::max(1, m_round);
    for (const Battler& member : m_party) {
        context.partyLevel = std::max(context.partyLevel, member.level);
    }
    context.switchOn = [this](int id) { return m_state.switchValue(id); };
    const ai::EnemyDecision decision = ai::chooseEnemyAction(
        *def, m_db, allies, static_cast<std::size_t>(enemy.ref.index), opponents, context, m_random);
    const data::SkillDef* skill = m_db.skill(decision.skill);
    if (skill == nullptr) {
        return;
    }
    std::optional<BattlerRef> target;
    if (decision.target >= 0) {
        target = BattlerRef{skill->targetsOpponents() ? Side::Party : Side::Enemies, decision.target};
    }
    const bool attack = decision.skill == m_db.system.battle.attackSkill;
    perform(enemy.ref, makeAction(attack ? ActionKind::Attack : ActionKind::Skill, decision.skill, target));
}

Action BattleManager::autoAction(BattlerRef ref) {
    const int attack = m_db.system.battle.attackSkill;
    std::vector<int> usable{attack};
    for (const int id : skills(ref)) {
        if (id != attack && canUseSkill(ref, id)) {
            usable.push_back(id);
        }
    }
    const auto view = [this](const std::vector<Battler>& battlers) {
        std::vector<ai::BattlerView> views;
        views.reserve(battlers.size());
        for (const Battler& b : battlers) {
            views.push_back({b.hp, b.maxHp(), b.mp, b.maxMp(), b.alive(), b.stateIds(), traits(b.ref).targetRate()});
        }
        return views;
    };
    const std::vector<ai::BattlerView> allies = view(m_party);
    const std::vector<ai::BattlerView> opponents = view(m_enemies);
    const ai::ActorDecision decision =
        ai::chooseActorAction(usable, m_db, allies, static_cast<std::size_t>(ref.index), opponents, m_random);
    const data::SkillDef* skill = m_db.skill(decision.skill);
    if (skill == nullptr) {
        return makeAction(ActionKind::Guard);
    }
    std::optional<BattlerRef> target;
    if (decision.target >= 0) {
        target = BattlerRef{skill->targetsOpponents() ? Side::Enemies : Side::Party, decision.target};
    }
    return makeAction(decision.skill == attack ? ActionKind::Attack : ActionKind::Skill, decision.skill, target);
}

void BattleManager::performRestricted(Battler& b, data::StateRestriction limit) {
    // «Атакует…»: обычная атака по случайной живой цели нужной стороны.
    std::vector<BattlerRef> candidates;
    const auto addSide = [&](Side which) {
        for (const Battler& other : side(which)) {
            if (other.alive() && !(other.ref == b.ref)) {
                candidates.push_back(other.ref);
            }
        }
    };
    if (limit == data::StateRestriction::AttackEnemy || limit == data::StateRestriction::AttackAnyone) {
        addSide(opposite(b.ref.side));
    }
    if (limit == data::StateRestriction::AttackAlly || limit == data::StateRestriction::AttackAnyone) {
        addSide(b.ref.side);
    }
    if (candidates.empty()) {
        return;
    }
    const BattlerRef target =
        candidates[static_cast<std::size_t>(m_random.range(0, static_cast<int>(candidates.size()) - 1))];
    const data::SkillDef* skill = m_db.skill(m_db.system.battle.attackSkill);
    if (skill == nullptr) {
        return;
    }
    Event use = makeEvent(EventKind::Use);
    use.subject = b.ref;
    use.action = ActionKind::Attack;
    use.id = skill->id;
    emit(std::move(use));
    // Цель уже выбрана — бьём именно её, даже если это союзник.
    if (!m_random.chance(skill->successRate)) {
        Event miss = makeEvent(EventKind::Miss);
        miss.subject = b.ref;
        miss.target = target;
        emit(std::move(miss));
        return;
    }
    if (skill->damage.type != data::DamageType::None) {
        applyDamage(b.ref, target, *skill);
    }
    applyEffects(b.ref, target, skill->effects);
}

void BattleManager::perform(BattlerRef user, const Action& action) {
    switch (action.kind) {
    case ActionKind::Attack:
        if (const data::SkillDef* skill = m_db.skill(m_db.system.battle.attackSkill)) {
            Event use = makeEvent(EventKind::Use);
            use.subject = user;
            use.action = ActionKind::Attack;
            use.id = skill->id;
            emit(std::move(use));
            useSkill(user, *skill, action.target);
        }
        break;
    case ActionKind::Skill:
        if (const data::SkillDef* skill = m_db.skill(action.id)) {
            Battler& self = mutableBattler(user);
            changeMp(self, -skill->mpCost);
            Event use = makeEvent(EventKind::Use);
            use.subject = user;
            use.action = ActionKind::Skill;
            use.id = skill->id;
            emit(std::move(use));
            useSkill(user, *skill, action.target);
        }
        break;
    case ActionKind::Item:
        if (const data::ItemDef* item = m_db.item(action.id)) {
            Event use = makeEvent(EventKind::Use);
            use.subject = user;
            use.action = ActionKind::Item;
            use.id = item->id;
            emit(std::move(use));
            useItem(user, *item, action.target);
        }
        break;
    case ActionKind::Guard: {
        mutableBattler(user).guarding = true;
        Event guard = makeEvent(EventKind::Guard);
        guard.subject = user;
        emit(std::move(guard));
        break;
    }
    case ActionKind::Escape:
        tryEscape();
        break;
    }
}

std::vector<BattlerRef> BattleManager::resolveTargets(BattlerRef user, data::SkillScope scope,
                                                      std::optional<BattlerRef> target, bool revive) {
    const Side own = user.side;
    const Side other = opposite(own);
    switch (scope) {
    case data::SkillScope::Enemy:
    case data::SkillScope::Ally:
    case data::SkillScope::DeadAlly: {
        const Side wanted = scope == data::SkillScope::Enemy ? other : own;
        // "dead-ally" — только союзники «Без сил», остальные — только живые.
        const bool dead = scope == data::SkillScope::DeadAlly;
        // Неподходящая или чужая цель заменяется первой подходящей на той же стороне.
        if (target && target->side == wanted && target->index >= 0 &&
            target->index < static_cast<int>(side(wanted).size())) {
            const Battler& chosen = battler(*target);
            if (dead ? !chosen.escaped && chosen.hp <= 0 : chosen.alive()) {
                return {*target};
            }
        }
        const std::vector<BattlerRef> list = targets(user, scope == data::SkillScope::Enemy, dead);
        if (list.empty()) {
            return {};
        }
        return {list.front()};
    }
    case data::SkillScope::AllEnemies:
        return targets(user, true);
    case data::SkillScope::AllAllies: {
        std::vector<BattlerRef> list = targets(user, false);
        if (revive) {
            const std::vector<BattlerRef> dead = targets(user, false, true);
            list.insert(list.end(), dead.begin(), dead.end());
        }
        return list;
    }
    case data::SkillScope::User:
        return {user};
    case data::SkillScope::None:
        return {};
    }
    return {};
}

void BattleManager::useSkill(BattlerRef user, const data::SkillDef& skill, std::optional<BattlerRef> target) {
    const TraitSet userTraits = traits(user);
    const bool revive = revives(skill.effects);
    const std::vector<BattlerRef> refs = resolveTargets(user, skill.scope, target, revive);
    if (refs.empty() && skill.scope == data::SkillScope::DeadAlly) {
        noTarget(target); // поднимать некого — без эффекта
    }
    for (const BattlerRef ref : refs) {
        // Попадание: шанс навыка; физическое — с меткостью, затем уклонение цели.
        int chance = skill.successRate;
        if (skill.hitType == data::HitType::Physical) {
            chance = chance * (100 + userTraits.sum(data::TraitType::Hit)) / 100;
        }
        if (!m_random.chance(chance)) {
            Event miss = makeEvent(EventKind::Miss);
            miss.subject = user;
            miss.target = ref;
            emit(std::move(miss));
            continue;
        }
        if (skill.hitType == data::HitType::Physical && ref.side != user.side &&
            m_random.chance(traits(ref).sum(data::TraitType::Evasion))) {
            Event evade = makeEvent(EventKind::Evade);
            evade.subject = user;
            evade.target = ref;
            emit(std::move(evade));
            continue;
        }
        if (skill.damage.type != data::DamageType::None) {
            applyDamage(user, ref, skill);
        }
        applyEffects(user, ref, skill.effects);
    }
}

void BattleManager::useItem(BattlerRef user, const data::ItemDef& item, std::optional<BattlerRef> target) {
    if (item.consumable) {
        m_state.setItemCount(data::ItemKind::Item, item.id, m_state.itemCount(data::ItemKind::Item, item.id) - 1);
    }
    const bool revive = revives(item.effects);
    std::vector<BattlerRef> refs;
    switch (item.scope) {
    case data::ItemScope::Actor:
        refs = resolveTargets(user, data::SkillScope::Ally, target, revive);
        break;
    case data::ItemScope::DeadActor:
        refs = resolveTargets(user, data::SkillScope::DeadAlly, target, revive);
        if (refs.empty()) {
            noTarget(target); // поднимать некого — без эффекта (предмет потрачен, как в RPG Maker)
        }
        break;
    case data::ItemScope::Party:
        refs = resolveTargets(user, data::SkillScope::AllAllies, target, revive);
        break;
    case data::ItemScope::None:
        // Только общее событие.
        for (const data::ItemEffect& effect : item.effects) {
            if (effect.type == data::EffectType::CommonEvent) {
                m_commonEvents.push_back(effect.commonEvent);
            }
        }
        return;
    }
    for (const BattlerRef ref : refs) {
        applyEffects(user, ref, item.effects);
    }
}

void BattleManager::noTarget(std::optional<BattlerRef> target) {
    if (!target) {
        return;
    }
    Event none = makeEvent(EventKind::NoEffect);
    none.target = target;
    emit(std::move(none));
}

double BattleManager::elementRate(BattlerRef user, BattlerRef target, const data::SkillDamage& damage) const {
    const TraitSet targetTraits = traits(target);
    if (damage.element != "attack") {
        return targetTraits.elementRate(damage.element);
    }
    // Стихия атаки бойца: из нескольких — самая сильная против цели.
    const std::vector<std::string> elements = traits(user).attackElements();
    if (elements.empty()) {
        return 1.0;
    }
    double rate = 0.0;
    for (const std::string& element : elements) {
        rate = std::max(rate, targetTraits.elementRate(element));
    }
    return rate;
}

void BattleManager::applyDamage(BattlerRef userRef, BattlerRef targetRef, const data::SkillDef& skill) {
    Battler& target = mutableBattler(targetRef);
    const data::DamageType type = skill.damage.type;
    const bool recover = type == data::DamageType::HpRecover || type == data::DamageType::MpRecover;
    const bool mp = type == data::DamageType::MpDamage || type == data::DamageType::MpRecover;
    if (!target.alive()) {
        return; // по выбывшим не бьют и не лечат
    }
    double value = 0.0;
    if (m_formulas != nullptr) {
        const FormulaValues userValues = formulaValues(battler(userRef));
        const FormulaValues targetValues = formulaValues(target);
        const FormulaScope scope{&userValues, &targetValues, &m_state, [this] { return m_random.unit(); }};
        value = m_formulas->evaluate(skill.damage.formula, scope).value_or(0.0);
    }
    value *= elementRate(userRef, targetRef, skill.damage);
    bool critical = false;
    const int criticalChance = m_db.system.battle.criticalRate + traits(userRef).sum(data::TraitType::Critical);
    if (!recover && skill.damage.critical && m_random.chance(criticalChance)) {
        critical = true;
        value *= kCriticalMultiplier;
    }
    // Разброс: ±variance % от значения.
    const int spread = roundToInt(std::abs(value) * skill.damage.variance / 100.0);
    int amount = roundToInt(value) + (spread > 0 ? m_random.range(-spread, spread) : 0);
    if (!recover && target.guarding) {
        amount /= 2; // защита — вдвое меньше урона
    }
    amount = std::max(0, amount);
    // Плагины с разрешением battle могут изменить итог (хук «damage», решение 6 плана M6c).
    if (m_services.plugins != nullptr) {
        constexpr std::string_view kTypes[] = {"none", "hp-damage", "hp-recover", "mp-damage", "mp-recover"};
        DamageInfo info;
        info.user = damageBattler(userRef);
        info.target = damageBattler(targetRef);
        info.skill = skill.id;
        info.type = std::string(kTypes[static_cast<std::size_t>(type)]);
        info.critical = critical;
        info.value = amount;
        amount = std::max(0, m_services.plugins->modifyDamage(info));
    }
    Event event = makeEvent(recover ? EventKind::Recover : EventKind::Damage);
    event.subject = userRef;
    event.target = targetRef;
    event.critical = critical;
    event.mp = mp;
    if (recover) {
        const int before = mp ? target.mp : target.hp;
        mp ? changeMp(target, amount) : changeHp(target, amount);
        event.value = (mp ? target.mp : target.hp) - before;
        emit(std::move(event));
        return;
    }
    // В журнале — весь урон, даже если у цели оставалось меньше.
    event.value = amount;
    emit(std::move(event));
    mp ? changeMp(target, -amount) : changeHp(target, -amount);
    if (targetRef.side == Side::Party) {
        core::events().publish(ActorDamaged{target.actorId, amount, mp, critical, target.hp});
    }
}

void BattleManager::applyEffects(BattlerRef userRef, BattlerRef targetRef,
                                 const std::vector<data::ItemEffect>& effects) {
    for (const data::ItemEffect& effect : effects) {
        Battler& target = mutableBattler(targetRef);
        // Выбывший (например, от урона этого же удара) — только «снять состояние» (поднять) и общее
        // событие; без записей «без эффекта».
        if (!target.alive() && effect.type != data::EffectType::RemoveState &&
            effect.type != data::EffectType::CommonEvent) {
            continue;
        }
        switch (effect.type) {
        case data::EffectType::CommonEvent:
            m_commonEvents.push_back(effect.commonEvent);
            break;
        case data::EffectType::RecoverHp:
        case data::EffectType::RecoverMp: {
            if (!target.alive()) {
                break;
            }
            const bool mp = effect.type == data::EffectType::RecoverMp;
            const int max = mp ? target.maxMp() : target.maxHp();
            const int amount = effect.value + max * effect.percent / 100;
            const int before = mp ? target.mp : target.hp;
            mp ? changeMp(target, amount) : changeHp(target, amount);
            Event event = makeEvent(EventKind::Recover);
            event.target = targetRef;
            event.mp = mp;
            event.value = (mp ? target.mp : target.hp) - before;
            emit(std::move(event));
            break;
        }
        case data::EffectType::AddState: {
            // Шанс эффекта × «шанс получить состояние» цели (иммунитет — 0).
            const double rate = traits(targetRef).stateRate(effect.state);
            const int chance = roundToInt(effect.chance * rate);
            if (!target.alive() || !m_random.chance(chance) || !addState(target, effect.state)) {
                Event none = makeEvent(EventKind::NoEffect);
                none.target = targetRef;
                emit(std::move(none));
            }
            break;
        }
        case data::EffectType::RemoveState:
            if (m_random.chance(effect.chance)) {
                (void)removeState(target, effect.state);
            }
            break;
        case data::EffectType::Buff:
        case data::EffectType::Debuff:
            if (target.alive() && m_random.chance(effect.chance)) {
                addBuff(target, effect.param, effect.type == data::EffectType::Buff ? 1 : -1, effect.turns);
            } else {
                Event none = makeEvent(EventKind::NoEffect);
                none.target = targetRef;
                emit(std::move(none));
            }
            break;
        case data::EffectType::Grow:
            if (targetRef.side == Side::Party) {
                if (ActorState* actor = m_state.actor(target.actorId)) {
                    actor->growth[static_cast<std::size_t>(effect.param)] += effect.value;
                    refreshParams(target);
                }
            }
            break;
        case data::EffectType::LearnSkill:
            if (targetRef.side == Side::Party) {
                if (ActorState* actor = m_state.actor(target.actorId);
                    actor != nullptr && Party(m_state, m_db).learnSkill(*actor, effect.skill)) {
                    Event learned = makeEvent(EventKind::Learned);
                    learned.subject = targetRef;
                    learned.id = effect.skill;
                    emit(std::move(learned));
                }
            }
            break;
        }
    }
    (void)userRef;
}

void BattleManager::changeHp(Battler& target, int delta, bool removeByDamage) {
    const bool wasAlive = target.alive();
    target.hp = std::clamp(target.hp + delta, 0, target.maxHp());
    if (removeByDamage && delta < 0 && target.hp > 0) {
        // Снятие состояний от урона (сон).
        std::vector<int> removed;
        for (const StateInstance& state : target.states) {
            const data::StateDef* def = m_db.state(state.id);
            if (def != nullptr && def->removeByDamage > 0 && m_random.chance(def->removeByDamage)) {
                removed.push_back(state.id);
            }
        }
        for (const int id : removed) {
            (void)removeState(target, id);
        }
    }
    if (wasAlive && target.hp <= 0) {
        knockOut(target);
        return;
    }
    writeBack(target);
}

void BattleManager::changeMp(Battler& target, int delta) {
    target.mp = std::clamp(target.mp + delta, 0, target.maxMp());
    writeBack(target);
}

void BattleManager::knockOut(Battler& target) {
    if (target.ref.side == Side::Party) {
        ++m_partyKnockouts;
    }
    target.hp = 0;
    target.guarding = false;
    target.buffs = {};
    target.buffTurns = {};
    if (target.ref.side == Side::Enemies) {
        target.states.clear();
    }
    writeBack(target); // у персонажа — состояние «Без сил»
    if (target.ref.side == Side::Enemies) {
        core::events().publish(EnemyKilled{target.enemyId, target.ref.index, m_setup.troop});
    }
    Event defeated = makeEvent(EventKind::Defeated);
    defeated.target = target.ref;
    emit(std::move(defeated));
}

bool BattleManager::addState(Battler& target, int stateId) {
    const data::StateDef* def = m_db.state(stateId);
    if (def == nullptr || target.escaped) {
        return false;
    }
    if (stateId == m_db.system.battle.knockoutState) {
        if (!target.alive()) {
            return false;
        }
        knockOut(target);
        return true;
    }
    if (!target.alive() || traits(target.ref).resists(stateId)) {
        return false;
    }
    const int turns = def->minTurns > 0 ? m_random.range(def->minTurns, def->maxTurns) : 0;
    bool fresh = true;
    for (StateInstance& state : target.states) {
        if (state.id == stateId) {
            state.turns = turns; // наложено снова — ходы заново, шаги до снятия — тоже
            state.steps = 0;
            fresh = false;
        }
    }
    if (fresh) {
        target.states.push_back({stateId, turns, 0});
        // «Инициатива» состояния: итог броска меняется, место в очереди — со следующего раунда.
        int bonus = 0;
        for (const data::Trait& trait : def->traits) {
            if (trait.type == data::TraitType::Initiative) {
                bonus += trait.value;
            }
        }
        if (bonus != 0) {
            target.initiativeBonus += bonus;
            m_reorder = true;
        }
    }
    if (def->restriction != data::StateRestriction::None) {
        target.guarding = false;
    }
    writeBack(target);
    Event added = makeEvent(EventKind::StateAdded);
    added.target = target.ref;
    added.id = stateId;
    emit(std::move(added));
    return true;
}

bool BattleManager::removeState(Battler& target, int stateId) {
    const auto before = target.states.size();
    std::erase_if(target.states, [stateId](const StateInstance& state) { return state.id == stateId; });
    if (target.states.size() == before) {
        return false;
    }
    if (stateId == m_db.system.battle.knockoutState) {
        target.hp = std::max(target.hp, 1); // снятое «Без сил» поднимает
    }
    // Итог броска при снятии не пересчитывается (решение 3 M4b).
    writeBack(target);
    Event removed = makeEvent(EventKind::StateRemoved);
    removed.target = target.ref;
    removed.id = stateId;
    emit(std::move(removed));
    return true;
}

void BattleManager::addBuff(Battler& target, data::Param param, int stages, int turns) {
    const auto i = static_cast<std::size_t>(param);
    const int before = target.buffs[i];
    target.buffs[i] = std::clamp(before + stages, -kMaxBuffStage, kMaxBuffStage);
    if (target.buffs[i] == before) {
        Event none = makeEvent(EventKind::NoEffect);
        none.target = target.ref;
        emit(std::move(none));
        return;
    }
    target.buffTurns[i] = turns;
    refreshParams(target);
    writeBack(target);
    Event buff = makeEvent(EventKind::Buff);
    buff.target = target.ref;
    buff.id = static_cast<int>(param);
    buff.value = target.buffs[i] - before;
    emit(std::move(buff));
}

void BattleManager::endTurn(BattlerRef ref) {
    Battler& b = mutableBattler(ref);
    if (!b.alive()) {
        return;
    }
    // Урон или лечение «каждый ход» (яд).
    int hpDelta = 0;
    int mpDelta = 0;
    for (const StateInstance& state : b.states) {
        if (const data::StateDef* def = m_db.state(state.id)) {
            hpDelta += b.maxHp() * def->slipHp / 100;
            mpDelta += b.maxMp() * def->slipMp / 100;
        }
    }
    if (hpDelta != 0) {
        Event slip = makeEvent(hpDelta < 0 ? EventKind::Damage : EventKind::Recover);
        slip.target = ref;
        slip.value = std::abs(hpDelta);
        emit(std::move(slip));
        changeHp(b, hpDelta, false); // урон «каждый ход» не будит (снятие — только от ударов)
    }
    if (mpDelta != 0 && b.alive()) {
        changeMp(b, mpDelta);
    }
    if (!b.alive()) {
        return;
    }
    // Ходы состояний.
    std::vector<int> expired;
    for (StateInstance& state : b.states) {
        if (state.turns > 0) {
            --state.turns;
            if (state.turns == 0) {
                expired.push_back(state.id);
            }
        }
    }
    for (const int id : expired) {
        (void)removeState(b, id);
    }
    // Ходы усилений.
    for (std::size_t i = 0; i < data::kParamCount; ++i) {
        if (b.buffs[i] == 0 || b.buffTurns[i] <= 0) {
            continue;
        }
        --b.buffTurns[i];
        if (b.buffTurns[i] == 0) {
            b.buffs[i] = 0;
            refreshParams(b);
            writeBack(b);
            Event ended = makeEvent(EventKind::BuffEnded);
            ended.target = ref;
            ended.id = static_cast<int>(i);
            emit(std::move(ended));
        }
    }
    writeBack(b);
}

FormulaValues BattleManager::formulaValues(const Battler& b) const {
    return gameplay::formulaValues(m_db.system.battle.params, [&b](data::FormulaStat stat) -> double {
        switch (stat) {
        case data::FormulaStat::Hp:
            return b.hp;
        case data::FormulaStat::Mp:
            return b.mp;
        case data::FormulaStat::Level:
            return b.level;
        default:
            return b.params[static_cast<std::size_t>(stat)];
        }
    });
}

void BattleManager::tryEscape() {
    // Как в RPG Maker: половина отношения средней ловкости партии к врагам, +10 % за каждую неудачу.
    const auto averageAgility = [](const std::vector<Battler>& battlers) {
        double sum = 0.0;
        int count = 0;
        for (const Battler& b : battlers) {
            if (b.alive()) {
                sum += b.param(data::Param::Agility);
                ++count;
            }
        }
        return count > 0 ? std::max(1.0, sum / count) : 1.0;
    };
    const double ratio = 0.5 * averageAgility(m_party) / averageAgility(m_enemies) + 0.1 * m_escapeFailures;
    if (m_random.unit() < ratio) {
        emit(makeEvent(EventKind::Escaped));
        m_phase = Phase::Escaped;
        m_current.reset();
        finishStates();
        RCCFRG_LOG_INFO("battle", "Конец боя: побег");
        notifyEnd("escape");
        return;
    }
    ++m_escapeFailures;
    emit(makeEvent(EventKind::EscapeFail));
}

// --- боевые события группы -----------------------------------------------------------------

bool BattleManager::eventRunning() const {
    return m_interpreter->running();
}

void BattleManager::updateEvent() {
    if (!m_interpreter->running()) {
        return;
    }
    m_interpreter->update();
    syncFromState(); // команды могли поменять HP, MP, состояния персонажей (recover-all и т.п.)
    if (!m_interpreter->running() && !checkEnd()) {
        (void)checkPages(); // следующая подходящая страница
    }
}

bool BattleManager::pageMet(const data::TroopPage& page) const {
    const data::TroopPageConditions& c = page.conditions;
    if (c.empty()) {
        return false;
    }
    if (c.turn && !c.turn->matches(m_round)) {
        return false;
    }
    if (c.enemy) {
        if (*c.enemy >= static_cast<int>(m_enemies.size())) {
            return false;
        }
        const Battler& enemy = m_enemies[static_cast<std::size_t>(*c.enemy)];
        if (!enemy.alive() || percentOf(enemy.hp, enemy.maxHp()) > c.enemyHpMax) {
            return false;
        }
    }
    if (c.actor) {
        const auto it =
            std::find_if(m_party.begin(), m_party.end(), [&c](const Battler& b) { return b.actorId == *c.actor; });
        if (it == m_party.end() || percentOf(it->hp, it->maxHp()) > c.actorHpMax) {
            return false;
        }
    }
    if (c.switchId != 0 && !m_state.switchValue(c.switchId)) {
        return false;
    }
    return true;
}

bool BattleManager::checkPages() {
    if (m_troop == nullptr || m_interpreter->running() || finished()) {
        return false;
    }
    for (std::size_t i = 0; i < m_troop->pages.size(); ++i) {
        const data::TroopPage& page = m_troop->pages[i];
        if (page.commands.empty() || !pageMet(page)) {
            continue;
        }
        if (page.span == data::TroopSpan::Battle && m_pagesDone.contains(i)) {
            continue;
        }
        if (page.span == data::TroopSpan::Turn) {
            const auto it = m_pageRound.find(i);
            if (it != m_pageRound.end() && it->second == m_round) {
                continue;
            }
        }
        m_pagesDone.insert(i);
        m_pageRound[i] = m_round;
        RCCFRG_LOG_INFO("battle", "Боевое событие: группа %d, страница %zu (ход %d)", m_setup.troop, i, m_round);
        m_interpreter->start(page.commands, "", 0);
        m_interpreter->setProfileSource(
            {core::ProfileSource::Kind::TroopEvent, {}, m_setup.troop, static_cast<int>(i), {}, {}});
        m_interpreter->update(); // команды без ожидания выполняются сразу
        syncFromState();
        if (m_interpreter->running()) {
            return true;
        }
        if (checkEnd()) {
            return true;
        }
    }
    return false;
}

std::vector<BattlerRef> BattleManager::eventTargets(const data::BattlerTarget& target) const {
    std::vector<BattlerRef> refs;
    if (target.enemy) {
        for (const Battler& enemy : m_enemies) {
            if (!enemy.escaped && (target.id == data::kAllEnemies || target.id == enemy.ref.index)) {
                refs.push_back(enemy.ref);
            }
        }
        return refs;
    }
    for (const Battler& member : m_party) {
        if (target.id == data::kWholeParty || target.id == member.actorId) {
            refs.push_back(member.ref);
        }
    }
    return refs;
}

void BattleManager::eventChangeHp(const data::ChangeHpCommand& command) {
    for (const BattlerRef ref : eventTargets(command.target)) {
        Battler& b = mutableBattler(ref);
        if (!b.alive()) {
            continue;
        }
        int delta = command.delta;
        if (delta < 0 && !command.canKnockOut && !command.target.enemy) {
            delta = std::max(delta, 1 - b.hp); // персонажа без canKnockOut — не ниже 1 HP
        }
        Event event = makeEvent(delta < 0 ? EventKind::Damage : EventKind::Recover);
        event.target = ref;
        const int before = b.hp;
        if (delta < 0) {
            event.value = -delta;
            emit(std::move(event));
            changeHp(b, delta);
        } else {
            changeHp(b, delta);
            event.value = b.hp - before;
            emit(std::move(event));
        }
    }
}

void BattleManager::eventChangeState(const data::ChangeStateCommand& command) {
    for (const BattlerRef ref : eventTargets(command.target)) {
        Battler& b = mutableBattler(ref);
        if (command.add) {
            (void)addState(b, command.state);
        } else {
            (void)removeState(b, command.state);
        }
    }
}

void BattleManager::eventEnemyEscape(const data::EnemyEscapeCommand& command) {
    for (Battler& enemy : m_enemies) {
        if (enemy.alive() && (command.enemy == data::kAllEnemies || command.enemy == enemy.ref.index)) {
            enemy.escaped = true;
            Event escape = makeEvent(EventKind::EnemyEscape);
            escape.target = enemy.ref;
            emit(std::move(escape));
        }
    }
}

// --- конец боя -----------------------------------------------------------------------------

bool BattleManager::checkEnd() {
    if (finished()) {
        return true;
    }
    if (m_phase == Phase::NotStarted) {
        return false;
    }
    const auto anyAlive = [](const std::vector<Battler>& battlers) {
        return std::any_of(battlers.begin(), battlers.end(), [](const Battler& b) { return b.alive(); });
    };
    if (!anyAlive(m_enemies)) {
        victory();
        return true;
    }
    if (!anyAlive(m_party)) {
        defeat();
        return true;
    }
    return false;
}

void BattleManager::finishStates() {
    // Состояния «до конца боя» снимаются, усиления пропадают.
    for (Battler& member : m_party) {
        member.buffs = {};
        member.buffTurns = {};
        writeBack(member);
    }
    Party(m_state, m_db).onBattleEnd();
    syncFromState();
}

void BattleManager::victory() {
    m_phase = Phase::Victory;
    m_current.reset();
    if (m_interpreter->running()) {
        m_interpreter->stop();
    }
    emit(makeEvent(EventKind::Victory));
    for (const Battler& enemy : m_enemies) {
        const data::EnemyDef* def = m_db.enemy(enemy.enemyId);
        if (def == nullptr || enemy.escaped) {
            continue; // сбежавший враг наград не даёт
        }
        m_rewards.exp += def->exp;
        m_rewards.gold += def->gold;
        for (const data::EnemyDrop& drop : def->drops) {
            if (m_random.chance(drop.chance)) {
                m_rewards.drops.push_back(drop);
            }
        }
    }
    finishStates();
    Party party(m_state, m_db);
    if (m_rewards.exp > 0) {
        Event exp = makeEvent(EventKind::Exp);
        exp.value = m_rewards.exp;
        emit(std::move(exp));
    }
    if (m_rewards.gold > 0) {
        party.changeGold(m_rewards.gold);
        Event gold = makeEvent(EventKind::Gold);
        gold.value = m_rewards.gold;
        emit(std::move(gold));
    }
    // Одинаковая добыча — одним событием с числом (строка «Добыча: Морковка ×2»), в порядке первого выпадения.
    std::vector<Event> found;
    for (const data::EnemyDrop& drop : m_rewards.drops) {
        party.changeItems(drop.kind, drop.id, 1);
        const auto same = std::find_if(found.begin(), found.end(), [&drop](const Event& event) {
            return event.itemKind == drop.kind && event.id == drop.id;
        });
        if (same != found.end()) {
            ++same->value;
            continue;
        }
        Event event = makeEvent(EventKind::Drop);
        event.itemKind = drop.kind;
        event.id = drop.id;
        event.value = 1;
        found.push_back(std::move(event));
    }
    for (Event& event : found) {
        emit(std::move(event));
    }
    // Опыт — каждому живому полностью.
    if (m_rewards.exp > 0) {
        for (Battler& member : m_party) {
            const ActorState* actor = m_state.actor(member.actorId);
            if (!member.alive() || actor == nullptr) {
                continue;
            }
            const int before = actor->level;
            const std::vector<int> knownBefore = actor->skills;
            party.changeExp(member.actorId, m_rewards.exp);
            const ActorState* grown = m_state.actor(member.actorId);
            member.level = grown->level;
            refreshParams(member);
            if (grown->level > before) {
                Event level = makeEvent(EventKind::LevelUp);
                level.subject = member.ref;
                level.value = grown->level;
                emit(std::move(level));
            }
            for (const int skill : grown->skills) {
                if (std::find(knownBefore.begin(), knownBefore.end(), skill) == knownBefore.end()) {
                    Event learned = makeEvent(EventKind::Learned);
                    learned.subject = member.ref;
                    learned.id = skill;
                    emit(std::move(learned));
                }
            }
        }
    }
    RCCFRG_LOG_INFO("battle", "Конец боя: победа (опыт %d, золото %d, добыча %zu)", m_rewards.exp, m_rewards.gold,
                    m_rewards.drops.size());
    notifyEnd("win");
}

void BattleManager::notifyEnd(std::string_view outcome) {
    BattleEndInfo info;
    info.troopId = m_setup.troop;
    info.outcome = std::string(outcome);
    info.turns = m_round;
    info.partyKnockouts = m_partyKnockouts;
    info.exp = m_rewards.exp;
    info.gold = m_rewards.gold;
    core::events().publish(info);
}

DamageBattler BattleManager::damageBattler(BattlerRef ref) const {
    const Battler& b = battler(ref);
    return {ref.side == Side::Enemies, ref.index, ref.side == Side::Enemies ? b.enemyId : b.actorId, b.name};
}

void BattleManager::defeat() {
    m_phase = Phase::Defeat;
    m_current.reset();
    if (m_interpreter->running()) {
        m_interpreter->stop();
    }
    emit(makeEvent(EventKind::Defeat));
    finishStates();
    if (m_setup.canLose) {
        // Поражение не конец игры: партия встаёт с 1 HP.
        Party party(m_state, m_db);
        for (Battler& member : m_party) {
            if (ActorState* actor = m_state.actor(member.actorId); actor != nullptr && actor->hp <= 0) {
                const int knockout = m_db.system.battle.knockoutState;
                if (knockout == 0 || !party.removeState(*actor, knockout)) {
                    actor->hp = 1;
                }
                actor->hp = std::max(actor->hp, 1);
            }
        }
        m_state.markChanged();
        syncFromState();
    }
    RCCFRG_LOG_INFO("battle", "Конец боя: поражение%s", m_setup.canLose ? " (canLose — игра продолжается)" : "");
    notifyEnd("lose");
}

// --- журнал --------------------------------------------------------------------------------

std::vector<Event> BattleManager::takeEvents() {
    return std::exchange(m_events, {});
}

void BattleManager::emit(Event event) {
    RCCFRG_LOG_INFO("battle", "%s", describe(event).c_str());
    m_events.push_back(std::move(event));
}

std::string BattleManager::names(const std::vector<BattlerRef>& refs) const {
    std::string result;
    for (const BattlerRef ref : refs) {
        result += result.empty() ? "" : ", ";
        result += battler(ref).name;
    }
    return result;
}

std::string BattleManager::paramName(data::Param param) const {
    constexpr std::pair<data::Param, std::string_view> kFallback[] = {
        {data::Param::MaxHp, "Макс. HP"},         {data::Param::MaxMp, "Макс. MP"},
        {data::Param::Attack, "Атака"},           {data::Param::Defense, "Защита"},
        {data::Param::MagicAttack, "Маг. атака"}, {data::Param::MagicDefense, "Маг. защита"},
        {data::Param::Agility, "Ловкость"},       {data::Param::Luck, "Удача"},
    };
    for (const auto& [which, fallback] : kFallback) {
        if (which == param) {
            return term("param." + std::string(data::paramKey(param)), fallback);
        }
    }
    return std::string(data::paramKey(param));
}

std::string BattleManager::stateName(int id) const {
    const data::StateDef* def = m_db.state(id);
    return def != nullptr ? text(def->name) : "#" + std::to_string(id);
}

std::string BattleManager::describe(const Event& event) const {
    const auto nameOf = [this](const std::optional<BattlerRef>& ref) {
        return ref ? battler(*ref).name : std::string();
    };
    std::string line;
    switch (event.kind) {
    case EventKind::Appear:
        return fill(term("battle.appear", "На пути: {names}!"), "names", names(event.battlers));
    case EventKind::Initiative: {
        std::string list;
        for (std::size_t i = 0; i < event.battlers.size() && i < event.values.size(); ++i) {
            list += list.empty() ? "" : ", ";
            list += battler(event.battlers[i]).name + " " + std::to_string(event.values[i]);
            const int bonus = i < event.values2.size() ? event.values2[i] : 0;
            if (bonus != 0) {
                list += std::string(" (") + (bonus > 0 ? "+" : "−") + std::to_string(std::abs(bonus)) + ")";
            }
        }
        return fill(term("battle.initiative", "Броски d20: {list}"), "list", list);
    }
    case EventKind::TieRound: {
        const std::string hands[] = {term("battle.rock", "камень"), term("battle.scissors", "ножницы"),
                                     term("battle.paper", "бумага")};
        std::string list;
        for (std::size_t i = 0; i < event.battlers.size() && i < event.values.size(); ++i) {
            list += list.empty() ? "" : ", ";
            list += battler(event.battlers[i]).name + " — " + hands[std::clamp(event.values[i], 0, 2)];
        }
        line = fill(term("battle.tie", "Камень, ножницы, бумага: {list}."), "list", list);
        if (event.value == 0) {
            return line + " " + term("battle.tieDraw", "Ничья, ещё раз!");
        }
        // Победившая фигура — та, что бьёт другую показанную.
        std::set<int> shown(event.values.begin(), event.values.end());
        const auto a = static_cast<Hand>(*shown.begin());
        const auto b = static_cast<Hand>(*shown.rbegin());
        const int winner = static_cast<int>(beats(a, b) ? a : b);
        std::vector<BattlerRef> winners;
        for (std::size_t i = 0; i < event.battlers.size() && i < event.values.size(); ++i) {
            if (event.values[i] == winner) {
                winners.push_back(event.battlers[i]);
            }
        }
        return line + " " + fill(term("battle.tieWin", "Раньше ходит: {names}."), "names", names(winners));
    }
    case EventKind::Order: {
        std::string list;
        for (const BattlerRef ref : event.battlers) {
            list += list.empty() ? "" : " → ";
            list += battler(ref).name;
        }
        return fill(term("battle.order", "Очередь: {list}"), "list", list);
    }
    case EventKind::Use: {
        const std::string user = nameOf(event.subject);
        if (event.action == ActionKind::Item) {
            const data::ItemDef* item = m_db.item(event.id);
            line = fill(term("battle.useItem", "{user} использует: {item}"), "user", user);
            return fill(line, "item", item != nullptr ? text(item->name) : "#" + std::to_string(event.id));
        }
        const data::SkillDef* skill = m_db.skill(event.id);
        const std::string message = skill != nullptr && !skill->message.empty()
                                        ? text(skill->message)
                                        : term("battle.useSkill", "{user}: {skill}!");
        line = fill(message, "user", user);
        return fill(line, "skill", skill != nullptr ? text(skill->name) : "#" + std::to_string(event.id));
    }
    case EventKind::Guard:
        return fill(term("battle.guard", "{user} защищается."), "user", nameOf(event.subject));
    case EventKind::Damage:
        line = event.mp ? term("battle.mpDamage", "{target} теряет {value} MP.")
                        : term("battle.damage", "{target} получает {value} урона.");
        line = fill(fill(line, "target", nameOf(event.target)), "value", std::to_string(event.value));
        if (event.critical) {
            line = term("battle.critical", "Критический удар!") + " " + line;
        }
        return line;
    case EventKind::Recover:
        line = event.mp ? term("battle.mpRecover", "{target} восстанавливает {value} MP.")
                        : term("battle.recover", "{target} восстанавливает {value} HP.");
        return fill(fill(line, "target", nameOf(event.target)), "value", std::to_string(event.value));
    case EventKind::Miss:
        return fill(term("battle.miss", "Мимо! {target} невредим."), "target", nameOf(event.target));
    case EventKind::Evade:
        return fill(term("battle.evade", "{target} уворачивается!"), "target", nameOf(event.target));
    case EventKind::NoEffect:
        return fill(term("battle.noEffect", "{target}: без эффекта."), "target", nameOf(event.target));
    case EventKind::Defeated:
        if (event.target && event.target->side == Side::Party) {
            return fill(term("battle.actorDown", "{target} выбывает из боя."), "target", nameOf(event.target));
        }
        return fill(term("battle.enemyDown", "{target} исчезает."), "target", nameOf(event.target));
    case EventKind::StateAdded:
    case EventKind::StateRemoved:
    case EventKind::StatePersist: {
        const data::StateDef* def = m_db.state(event.id);
        std::string message;
        if (def != nullptr) {
            message = event.kind == EventKind::StateAdded     ? def->messageInflicted
                      : event.kind == EventKind::StateRemoved ? def->messageRemoved
                                                              : def->messagePersist;
        }
        if (!message.empty()) {
            return fill(text(message), "target", nameOf(event.target));
        }
        const std::string pattern =
            event.kind == EventKind::StateAdded     ? term("battle.stateAdded", "{target}: {state}!")
            : event.kind == EventKind::StateRemoved ? term("battle.stateRemoved", "{target}: «{state}» прошло.")
                                                    : term("battle.statePersist", "{target} не может действовать.");
        return fill(fill(pattern, "target", nameOf(event.target)), "state", stateName(event.id));
    }
    case EventKind::Buff:
        line = event.value > 0 ? term("battle.buff", "{target}: {param} растёт!")
                               : term("battle.debuff", "{target}: {param} падает!");
        return fill(fill(line, "target", nameOf(event.target)), "param", paramName(static_cast<data::Param>(event.id)));
    case EventKind::BuffEnded:
        return fill(fill(term("battle.buffEnded", "{target}: {param} — как прежде."), "target", nameOf(event.target)),
                    "param", paramName(static_cast<data::Param>(event.id)));
    case EventKind::EnemyEscape:
        return fill(term("battle.enemyEscape", "{target} убегает!"), "target", nameOf(event.target));
    case EventKind::EscapeFail:
        return term("battle.escapeFail", "Сбежать не удалось!");
    case EventKind::Escaped:
        return term("battle.escaped", "Удалось сбежать!");
    case EventKind::Victory:
        return term("battle.victory", "Победа!");
    case EventKind::Defeat:
        return term("battle.defeat", "Поражение…");
    case EventKind::Exp:
        return fill(term("battle.exp", "Опыт: +{value}"), "value", std::to_string(event.value));
    case EventKind::Gold: {
        const std::string currency =
            m_db.system.currency.empty() ? term("term.currency", "G") : text(m_db.system.currency);
        return fill(fill(term("battle.gold", "{currency}: +{value}"), "value", std::to_string(event.value)), "currency",
                    currency);
    }
    case EventKind::Drop: {
        std::string item = "#" + std::to_string(event.id);
        if (event.itemKind == data::ItemKind::Item) {
            if (const data::ItemDef* def = m_db.item(event.id)) {
                item = text(def->name);
            }
        } else if (const data::EquipmentDef* def = m_db.equipmentDef(event.itemKind, event.id)) {
            item = text(def->name);
        }
        if (event.value > 1) {
            return fill(fill(term("battle.dropCount", "Добыча: {item} ×{value}"), "value", std::to_string(event.value)),
                        "item", item);
        }
        return fill(term("battle.drop", "Добыча: {item}"), "item", item);
    }
    case EventKind::LevelUp:
        return fill(
            fill(term("battle.levelUp", "{target}: уровень повышен — {value}!"), "target", nameOf(event.subject)),
            "value", std::to_string(event.value));
    case EventKind::Learned: {
        const data::SkillDef* skill = m_db.skill(event.id);
        return fill(fill(term("battle.learned", "{target} изучает навык «{skill}»!"), "target", nameOf(event.subject)),
                    "skill", skill != nullptr ? text(skill->name) : "#" + std::to_string(event.id));
    }
    }
    return line;
}

} // namespace rccfrg::gameplay::battle
