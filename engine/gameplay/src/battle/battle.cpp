#include <rccfrg/gameplay/battle/battle.hpp>

#include <rccfrg/ai/battle_ai.hpp>
#include <rccfrg/core/log.hpp>
#include <rccfrg/gameplay/party.hpp>

#include <algorithm>
#include <cmath>
#include <map>
#include <set>

namespace rccfrg::gameplay::battle {

namespace {

constexpr int kDie = 20;              // d20
constexpr int kMaxTieRounds = 50;     // предохранитель розыгрыша «камень, ножницы, бумага»
constexpr int kCriticalMultiplier = 2;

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

} // namespace

BattleManager::BattleManager(GameState& state, const data::Database& database, FormulaEngine* formulas,
                             BattleSetup setup, TextFn text, TermFn term)
    : m_state(state), m_db(database), m_formulas(formulas), m_setup(setup), m_text(std::move(text)),
      m_term(std::move(term)), m_troop(database.troop(setup.troop)), m_random(setup.seed) {}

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

void BattleManager::start() {
    if (m_phase != Phase::NotStarted) {
        return;
    }
    m_state.addBattle();
    const Party party(m_state, m_db);
    for (const int actorId : m_state.party()) {
        const data::ActorDef* def = m_db.actor(actorId);
        const ActorState* actor = m_state.actor(actorId);
        if (def == nullptr || actor == nullptr) {
            continue;
        }
        Battler battler;
        battler.ref = {Side::Party, static_cast<int>(m_party.size())};
        battler.actorId = actorId;
        battler.name = text(def->name);
        battler.level = actor->level;
        battler.params = party.params(*actor);
        battler.hp = std::clamp(actor->hp, 0, battler.maxHp());
        battler.mp = std::clamp(actor->mp, 0, battler.maxMp());
        m_party.push_back(std::move(battler));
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
        Battler battler;
        battler.ref = {Side::Enemies, static_cast<int>(m_enemies.size())};
        battler.enemyId = def->id;
        battler.name = text(def->name);
        if (sameEnemy[member.enemy] > 1) {
            battler.name += " " + std::string(1, static_cast<char>('A' + letter[member.enemy]++));
        }
        battler.level = def->level;
        battler.params = def->params;
        battler.hp = battler.maxHp();
        battler.mp = battler.maxMp();
        m_enemies.push_back(std::move(battler));
    }
    RCCFRG_LOG_INFO("battle", "Начало боя: группа %d, врагов %zu, в партии %zu (зерно %u)", m_setup.troop,
                    m_enemies.size(), m_party.size(), static_cast<unsigned>(m_setup.seed));
    Event appear = makeEvent(EventKind::Appear);
    for (const Battler& enemy : m_enemies) {
        appear.battlers.push_back(enemy.ref);
    }
    emit(std::move(appear));
    rollInitiative();
    m_round = 1;
    m_phase = Phase::Turn;
    checkEnd();
}

void BattleManager::rollInitiative() {
    std::vector<BattlerRef> all;
    for (const Battler& member : m_party) {
        all.push_back(member.ref);
    }
    for (const Battler& enemy : m_enemies) {
        all.push_back(enemy.ref);
    }
    Event rolls = makeEvent(EventKind::Initiative);
    for (const BattlerRef ref : all) {
        Battler& battler = mutableBattler(ref);
        battler.initiative = m_random.range(1, kDie);
        rolls.battlers.push_back(ref);
        rolls.values.push_back(battler.initiative);
    }
    emit(std::move(rolls));
    // По убыванию броска; равные — розыгрышем.
    std::map<int, std::vector<BattlerRef>, std::greater<>> byRoll;
    for (const BattlerRef ref : all) {
        byRoll[battler(ref).initiative].push_back(ref);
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

void BattleManager::step() {
    if (m_phase != Phase::Turn || m_order.empty()) {
        return;
    }
    // Следующий живой в очереди; после последнего — новый раунд.
    for (std::size_t tried = 0; tried < m_order.size(); ++tried) {
        ++m_turn;
        if (m_turn >= static_cast<int>(m_order.size())) {
            m_turn = 0;
            ++m_round;
        }
        Battler& next = mutableBattler(m_order[static_cast<std::size_t>(m_turn)]);
        if (!next.alive()) {
            continue;
        }
        next.guarding = false; // защита держится до своего следующего хода
        m_current = next.ref;
        if (next.ref.side == Side::Party) {
            m_phase = Phase::Input;
        } else {
            performEnemy(next);
            checkEnd();
        }
        return;
    }
    checkEnd(); // живых нет — бой кончился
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
    if (!canAct(action)) {
        return false;
    }
    perform(*m_current, action);
    if (!checkEnd() && m_phase == Phase::Input) {
        m_phase = Phase::Turn;
    }
    return true;
}

std::vector<int> BattleManager::skills(BattlerRef ref) const {
    const Battler& user = battler(ref);
    if (const data::ActorDef* def = m_db.actor(user.actorId); def != nullptr && ref.side == Side::Party) {
        return def->skills;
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

std::vector<BattlerRef> BattleManager::targets(BattlerRef user, bool opponents) const {
    std::vector<BattlerRef> result;
    for (const Battler& battler : side(opponents ? opposite(user.side) : user.side)) {
        if (battler.alive()) {
            result.push_back(battler.ref);
        }
    }
    return result;
}

void BattleManager::performEnemy(Battler& enemy) {
    const data::EnemyDef* def = m_db.enemy(enemy.enemyId);
    if (def == nullptr) {
        return;
    }
    const auto view = [](const std::vector<Battler>& battlers) {
        std::vector<ai::BattlerView> views;
        for (const Battler& battler : battlers) {
            views.push_back({battler.hp, battler.maxHp(), battler.mp, battler.maxMp(), battler.alive()});
        }
        return views;
    };
    const std::vector<ai::BattlerView> allies = view(m_enemies);
    const std::vector<ai::BattlerView> opponents = view(m_party);
    const ai::EnemyDecision decision = ai::chooseEnemyAction(
        *def, m_db, allies, static_cast<std::size_t>(enemy.ref.index), opponents, m_random);
    const data::SkillDef* skill = m_db.skill(decision.skill);
    if (skill == nullptr) {
        return;
    }
    std::optional<BattlerRef> target;
    if (decision.target >= 0) {
        target = BattlerRef{skill->targetsOpponents() ? Side::Party : Side::Enemies, decision.target};
    }
    const bool attack = decision.skill == m_db.system.battle.attackSkill;
    perform(enemy.ref, {attack ? ActionKind::Attack : ActionKind::Skill, decision.skill, target});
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
                                                      std::optional<BattlerRef> target) {
    const Side own = user.side;
    const Side other = opposite(own);
    switch (scope) {
    case data::SkillScope::Enemy:
    case data::SkillScope::Ally: {
        const Side wanted = scope == data::SkillScope::Enemy ? other : own;
        // Выбывшая или чужая цель заменяется первой живой на той же стороне.
        if (target && target->side == wanted && target->index >= 0 &&
            target->index < static_cast<int>(side(wanted).size()) && battler(*target).alive()) {
            return {*target};
        }
        const std::vector<BattlerRef> alive = targets(user, scope == data::SkillScope::Enemy);
        if (alive.empty()) {
            return {};
        }
        return {alive.front()};
    }
    case data::SkillScope::AllEnemies:
        return targets(user, true);
    case data::SkillScope::AllAllies:
        return targets(user, false);
    case data::SkillScope::User:
        return {user};
    case data::SkillScope::None:
        return {};
    }
    return {};
}

void BattleManager::useSkill(BattlerRef user, const data::SkillDef& skill, std::optional<BattlerRef> target) {
    for (const BattlerRef ref : resolveTargets(user, skill.scope, target)) {
        if (!m_random.chance(skill.successRate)) {
            Event miss = makeEvent(EventKind::Miss);
            miss.subject = user;
            miss.target = ref;
            emit(std::move(miss));
            continue;
        }
        if (skill.damage.type != data::DamageType::None) {
            applyDamage(user, ref, skill);
        }
        applyEffects(ref, skill.effects);
    }
}

void BattleManager::useItem(BattlerRef user, const data::ItemDef& item, std::optional<BattlerRef> target) {
    if (item.consumable) {
        m_state.setItemCount(data::ItemKind::Item, item.id, m_state.itemCount(data::ItemKind::Item, item.id) - 1);
    }
    std::vector<BattlerRef> refs;
    switch (item.scope) {
    case data::ItemScope::Actor:
        refs = resolveTargets(user, data::SkillScope::Ally, target);
        break;
    case data::ItemScope::Party:
        refs = resolveTargets(user, data::SkillScope::AllAllies, target);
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
        applyEffects(ref, item.effects);
    }
}

void BattleManager::applyDamage(BattlerRef userRef, BattlerRef targetRef, const data::SkillDef& skill) {
    const Battler& user = battler(userRef);
    Battler& target = mutableBattler(targetRef);
    const data::DamageType type = skill.damage.type;
    const bool recover = type == data::DamageType::HpRecover || type == data::DamageType::MpRecover;
    const bool mp = type == data::DamageType::MpDamage || type == data::DamageType::MpRecover;
    if (!target.alive()) {
        return; // по выбывшим не бьют и не лечат; воскрешение — эффектом состояний в M4b
    }
    double value = 0.0;
    if (m_formulas != nullptr) {
        const FormulaValues userValues = formulaValues(user);
        const FormulaValues targetValues = formulaValues(target);
        const FormulaScope scope{&userValues, &targetValues, &m_state, [this] { return m_random.unit(); }};
        value = m_formulas->evaluate(skill.damage.formula, scope).value_or(0.0);
    }
    bool critical = false;
    if (!recover && skill.damage.critical && m_random.chance(m_db.system.battle.criticalRate)) {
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
    mp ? changeMp(target, -amount) : changeHp(target, -amount);
    event.value = amount;
    emit(std::move(event));
    if (!target.alive()) {
        target.guarding = false;
        Event defeated = makeEvent(EventKind::Defeated);
        defeated.target = targetRef;
        emit(std::move(defeated));
    }
}

void BattleManager::applyEffects(BattlerRef targetRef, const std::vector<data::ItemEffect>& effects) {
    Battler& target = mutableBattler(targetRef);
    for (const data::ItemEffect& effect : effects) {
        if (effect.type == data::EffectType::CommonEvent) {
            m_commonEvents.push_back(effect.commonEvent);
            continue;
        }
        if (!target.alive()) {
            continue;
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
    }
}

void BattleManager::changeHp(Battler& target, int delta) {
    target.hp = std::clamp(target.hp + delta, 0, target.maxHp());
    writeBack(target);
}

void BattleManager::changeMp(Battler& target, int delta) {
    target.mp = std::clamp(target.mp + delta, 0, target.maxMp());
    writeBack(target);
}

void BattleManager::writeBack(const Battler& battler) {
    if (battler.ref.side != Side::Party) {
        return;
    }
    if (ActorState* actor = m_state.actor(battler.actorId)) {
        actor->hp = battler.hp;
        actor->mp = battler.mp;
        m_state.markChanged();
    }
}

FormulaValues BattleManager::formulaValues(const Battler& battler) const {
    return gameplay::formulaValues(m_db.system.battle.params, [&battler](data::FormulaStat stat) -> double {
        switch (stat) {
        case data::FormulaStat::Hp:
            return battler.hp;
        case data::FormulaStat::Mp:
            return battler.mp;
        case data::FormulaStat::Level:
            return battler.level;
        default:
            return battler.params[static_cast<std::size_t>(stat)];
        }
    });
}

void BattleManager::tryEscape() {
    // Как в RPG Maker: половина отношения средней ловкости партии к врагам, +10 % за каждую неудачу.
    const auto averageAgility = [](const std::vector<Battler>& battlers) {
        double sum = 0.0;
        int count = 0;
        for (const Battler& battler : battlers) {
            if (battler.alive()) {
                sum += battler.param(data::Param::Agility);
                ++count;
            }
        }
        return count > 0 ? std::max(1.0, sum / count) : 1.0;
    };
    const double ratio = 0.5 * averageAgility(m_party) / averageAgility(m_enemies) + 0.1 * m_escapeFailures;
    if (m_random.unit() < ratio) {
        emit(makeEvent(EventKind::Escaped));
        m_phase = Phase::Escaped;
        RCCFRG_LOG_INFO("battle", "Конец боя: побег");
        return;
    }
    ++m_escapeFailures;
    emit(makeEvent(EventKind::EscapeFail));
}

bool BattleManager::checkEnd() {
    if (finished()) {
        return true;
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

void BattleManager::victory() {
    m_phase = Phase::Victory;
    m_current.reset();
    emit(makeEvent(EventKind::Victory));
    for (const Battler& enemy : m_enemies) {
        const data::EnemyDef* def = m_db.enemy(enemy.enemyId);
        if (def == nullptr) {
            continue;
        }
        m_rewards.exp += def->exp;
        m_rewards.gold += def->gold;
        for (const data::EnemyDrop& drop : def->drops) {
            if (m_random.chance(drop.chance)) {
                m_rewards.drops.push_back(drop);
            }
        }
    }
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
    for (const data::EnemyDrop& drop : m_rewards.drops) {
        party.changeItems(drop.kind, drop.id, 1);
        Event found = makeEvent(EventKind::Drop);
        found.itemKind = drop.kind;
        found.id = drop.id;
        emit(std::move(found));
    }
    // Опыт — каждому живому полностью.
    if (m_rewards.exp > 0) {
        for (Battler& member : m_party) {
            const ActorState* actor = m_state.actor(member.actorId);
            if (!member.alive() || actor == nullptr) {
                continue;
            }
            const int before = actor->level;
            party.changeExp(member.actorId, m_rewards.exp);
            const ActorState* grown = m_state.actor(member.actorId);
            const int after = grown->level;
            // Новый уровень — новые параметры: окно партии показывает новый максимум HP и MP.
            member.level = after;
            member.params = party.params(*grown);
            if (after > before) {
                Event level = makeEvent(EventKind::LevelUp);
                level.subject = member.ref;
                level.value = after;
                emit(std::move(level));
            }
        }
    }
    RCCFRG_LOG_INFO("battle", "Конец боя: победа (опыт %d, золото %d, добыча %zu)", m_rewards.exp, m_rewards.gold,
                    m_rewards.drops.size());
}

void BattleManager::defeat() {
    m_phase = Phase::Defeat;
    m_current.reset();
    emit(makeEvent(EventKind::Defeat));
    if (m_setup.canLose) {
        // Поражение не конец игры: партия остаётся с 1 HP.
        for (Battler& member : m_party) {
            if (!member.alive()) {
                changeHp(member, 1);
            }
        }
    }
    RCCFRG_LOG_INFO("battle", "Конец боя: поражение%s", m_setup.canLose ? " (canLose — игра продолжается)" : "");
}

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
        const std::string message = skill != nullptr && !skill->message.empty() ? text(skill->message)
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
    case EventKind::Defeated:
        if (event.target && event.target->side == Side::Party) {
            return fill(term("battle.actorDown", "{target} выбывает из боя."), "target", nameOf(event.target));
        }
        return fill(term("battle.enemyDown", "{target} исчезает."), "target", nameOf(event.target));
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
        return fill(fill(term("battle.gold", "{currency}: +{value}"), "value", std::to_string(event.value)),
                    "currency", currency);
    }
    case EventKind::Drop: {
        std::string item = "#" + std::to_string(event.id);
        if (event.itemKind == data::ItemKind::Item) {
            if (const data::ItemDef* def = m_db.item(event.id)) {
                item = text(def->name);
            }
        } else if (const data::EquipmentDef* def = m_db.equipmentDef(event.id)) {
            item = text(def->name);
        }
        return fill(term("battle.drop", "Добыча: {item}"), "item", item);
    }
    case EventKind::LevelUp:
        return fill(fill(term("battle.levelUp", "{target}: уровень повышен — {value}!"), "target",
                         nameOf(event.subject)),
                    "value", std::to_string(event.value));
    }
    return line;
}

} // namespace rccfrg::gameplay::battle
