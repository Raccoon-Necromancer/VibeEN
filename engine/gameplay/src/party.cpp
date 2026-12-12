#include <rccfrg/gameplay/party.hpp>

#include <rccfrg/gameplay/day_time.hpp>

#include <rccfrg/core/log.hpp>
#include <rccfrg/gameplay/formula.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <string>

namespace rccfrg::gameplay {

namespace {

void logParty(const GameState& state) {
    std::string list;
    for (const int id : state.party()) {
        list += list.empty() ? "" : ", ";
        list += std::to_string(id);
    }
    RCCFRG_LOG_INFO("party", "Партия: %s", list.empty() ? "пусто" : list.c_str());
}

int clampedSum(int value, int delta) noexcept {
    const std::int64_t sum = static_cast<std::int64_t>(value) + delta;
    return static_cast<int>(
        std::clamp<std::int64_t>(sum, std::numeric_limits<int>::min(), std::numeric_limits<int>::max()));
}

} // namespace

void Party::setupNewGame() {
    m_state.setGold(m_db.system.gold);
    // Часы игры (M13d): с начала суток проекта, час — в переменную часа.
    m_state.setClock(startClock(m_db.system.time));
    syncHourVariable(m_state, m_db.system.time);
    std::vector<int> party;
    for (const int id : m_db.system.party) {
        if (initializeActor(id)) {
            party.push_back(id);
        }
    }
    m_state.setParty(std::move(party));
}

bool Party::initializeActor(int actorId) {
    const data::ActorDef* def = m_db.actor(actorId);
    if (def == nullptr) {
        RCCFRG_LOG_WARN("party", "Персонажа %d нет в базе данных", actorId);
        return false;
    }
    ActorState actor;
    actor.id = actorId;
    actor.level = def->initialLevel;
    if (const data::ClassDef* classDef = m_db.classDef(def->classId)) {
        actor.exp = classDef->expForLevel(actor.level);
    }
    for (const auto& [slot, id] : def->equipment) {
        actor.equipment.emplace(slot, data::ItemRef{m_db.system.slotKind(slot), id});
    }
    for (const int skill : def->skills) {
        learnSkill(actor, skill);
    }
    if (const data::ClassDef* classDef = m_db.classDef(def->classId)) {
        learnClassSkills(actor, *classDef);
    }
    actor.hp = maxHp(actor);
    actor.mp = maxMp(actor);
    m_state.setActor(std::move(actor));
    return true;
}

bool Party::add(int actorId, bool initialize) {
    if (m_state.inParty(actorId)) {
        return false;
    }
    if (initialize || m_state.actor(actorId) == nullptr) {
        if (!initializeActor(actorId)) {
            return false;
        }
    }
    std::vector<int> party = m_state.party();
    party.push_back(actorId);
    m_state.setParty(std::move(party));
    logParty(m_state);
    return true;
}

bool Party::remove(int actorId) {
    std::vector<int> party = m_state.party();
    const auto it = std::find(party.begin(), party.end(), actorId);
    if (it == party.end()) {
        return false;
    }
    party.erase(it);
    m_state.setParty(std::move(party));
    logParty(m_state);
    return true;
}

void Party::changeGold(int delta) {
    m_state.setGold(clampedSum(m_state.gold(), delta));
}

void Party::changeItems(data::ItemKind kind, int id, int delta) {
    m_state.setItemCount(kind, id, clampedSum(m_state.itemCount(kind, id), delta));
}

template <typename F> void Party::forEach(int actorId, F f) {
    const auto apply = [&](int id) {
        ActorState* actor = m_state.actor(id);
        const data::ActorDef* def = m_db.actor(id);
        const data::ClassDef* classDef = def != nullptr ? m_db.classDef(def->classId) : nullptr;
        if (actor == nullptr || classDef == nullptr) {
            RCCFRG_LOG_WARN("party", "Персонаж %d ещё не входил в партию или его нет в базе данных", id);
            return;
        }
        f(*actor, *def, *classDef);
        m_state.markChanged();
    };
    if (actorId == data::kWholeParty) {
        const std::vector<int> party = m_state.party(); // копия: f не меняет состав, но так надёжнее
        for (const int id : party) {
            apply(id);
        }
    } else {
        apply(actorId);
    }
}

void Party::setLevelFromExp(ActorState& actor, const data::ActorDef& def, const data::ClassDef& classDef) {
    int level = 1;
    while (level < def.maxLevel && classDef.expForLevel(level + 1) <= actor.exp) {
        ++level;
    }
    actor.level = level;
    learnClassSkills(actor, classDef);
    clampHpMp(actor);
}

void Party::restoreSkills() {
    for (const auto& [id, state] : m_state.actors()) {
        ActorState* actor = m_state.actor(id);
        const data::ActorDef* def = m_db.actor(id);
        if (actor == nullptr || def == nullptr) {
            continue;
        }
        for (const int skill : def->skills) {
            (void)learnSkill(*actor, skill);
        }
        if (const data::ClassDef* classDef = m_db.classDef(def->classId)) {
            learnClassSkills(*actor, *classDef);
        }
    }
}

int Party::reconcile() {
    int removed = 0;
    // Персонажи партии, которых больше нет в базе данных.
    std::vector<int> party;
    for (const int id : m_state.party()) {
        if (m_db.actor(id) != nullptr) {
            party.push_back(id);
        } else {
            RCCFRG_LOG_WARN("party", "Перезагрузка: персонажа %d больше нет — он вышел из партии", id);
            ++removed;
        }
    }
    if (party.size() != m_state.party().size()) {
        m_state.setParty(std::move(party));
    }
    // Вещи инвентаря.
    for (const data::ItemKind kind :
         {data::ItemKind::Item, data::ItemKind::Weapon, data::ItemKind::Armor, data::ItemKind::Accessory}) {
        const std::map<int, int> items = m_state.items(kind);
        for (const auto& [id, count] : items) {
            const bool exists =
                kind == data::ItemKind::Item ? m_db.item(id) != nullptr : m_db.equipmentDef(kind, id) != nullptr;
            if (!exists) {
                RCCFRG_LOG_WARN("party", "Перезагрузка: вещи %s %d больше нет — убрана из инвентаря (%d шт.)",
                                std::string(data::itemKindKey(kind)).c_str(), id, count);
                m_state.setItemCount(kind, id, 0);
                ++removed;
            }
        }
    }
    // Надетое, навыки и состояния персонажей.
    for (const auto& [id, unused] : m_state.actors()) {
        ActorState* actor = m_state.actor(id);
        if (actor == nullptr || m_db.actor(id) == nullptr) {
            continue;
        }
        for (auto it = actor->equipment.begin(); it != actor->equipment.end();) {
            if (m_db.equipmentDef(it->second.kind, it->second.id) == nullptr) {
                RCCFRG_LOG_WARN("party", "Перезагрузка: у персонажа %d в слоте %s вещи %d больше нет — снята", id,
                                it->first.c_str(), it->second.id);
                it = actor->equipment.erase(it);
                ++removed;
            } else {
                ++it;
            }
        }
        const std::size_t skills = actor->skills.size();
        std::erase_if(actor->skills, [&](int skill) {
            if (m_db.skill(skill) != nullptr) {
                return false;
            }
            RCCFRG_LOG_WARN("party", "Перезагрузка: у персонажа %d навыка %d больше нет — забыт", id, skill);
            return true;
        });
        removed += static_cast<int>(skills - actor->skills.size());
        const std::size_t states = actor->states.size();
        std::erase_if(actor->states, [&](const StateInstance& state) {
            if (m_db.state(state.id) != nullptr) {
                return false;
            }
            // NOLINTNEXTLINE(clang-analyzer-core.NullDereference): ложное срабатывание анализатора в лямбде erase_if
            RCCFRG_LOG_WARN("party", "Перезагрузка: у персонажа %d состояния %d больше нет — снято", id, state.id);
            return true;
        });
        removed += static_cast<int>(states - actor->states.size());
    }
    restoreSkills();
    for (const auto& [id, unused] : m_state.actors()) {
        if (ActorState* actor = m_state.actor(id); actor != nullptr && m_db.actor(id) != nullptr) {
            clampHpMp(*actor);
        }
    }
    m_state.markChanged();
    return removed;
}

void Party::learnClassSkills(ActorState& actor, const data::ClassDef& classDef) const {
    for (const data::Learning& learning : classDef.learnings) {
        if (learning.level <= actor.level && learnSkill(actor, learning.skill)) {
            RCCFRG_LOG_INFO("party", "Персонаж %d изучил навык %d (уровень %d)", actor.id, learning.skill, actor.level);
        }
    }
}

bool Party::learnSkill(ActorState& actor, int skillId) const {
    if (m_db.skill(skillId) == nullptr ||
        std::find(actor.skills.begin(), actor.skills.end(), skillId) != actor.skills.end()) {
        return false;
    }
    actor.skills.push_back(skillId);
    return true;
}

void Party::clampHpMp(ActorState& actor) const {
    actor.hp = std::clamp(actor.hp, 0, maxHp(actor));
    actor.mp = std::clamp(actor.mp, 0, maxMp(actor));
}

bool Party::effectApplies(const ActorState& actor, const data::ItemEffect& effect) const {
    const bool alive = !knockedOut(actor);
    switch (effect.type) {
    case data::EffectType::RecoverHp:
        return alive && actor.hp < maxHp(actor) && (effect.value > 0 || effect.percent > 0);
    case data::EffectType::RecoverMp:
        return alive && actor.mp < maxMp(actor) && (effect.value > 0 || effect.percent > 0);
    case data::EffectType::CommonEvent:
        return true;
    case data::EffectType::AddState:
        return alive && !actor.hasState(effect.state) && !traits(actor).resists(effect.state);
    case data::EffectType::RemoveState:
        return actor.hasState(effect.state);
    case data::EffectType::Grow:
        return effect.value != 0;
    case data::EffectType::LearnSkill:
        return std::find(actor.skills.begin(), actor.skills.end(), effect.skill) == actor.skills.end();
    case data::EffectType::Buff:
    case data::EffectType::Debuff:
        return false; // усиления — только в бою
    }
    return false;
}

void Party::applyEffect(ActorState& actor, const data::ItemEffect& effect) const {
    const auto recover = [&effect](int current, int maximum) {
        const std::int64_t amount = effect.value + static_cast<std::int64_t>(maximum) * effect.percent / 100;
        return static_cast<int>(std::clamp<std::int64_t>(current + amount, 0, maximum));
    };
    switch (effect.type) {
    case data::EffectType::RecoverHp:
        if (!knockedOut(actor)) {
            actor.hp = recover(actor.hp, maxHp(actor));
        }
        break;
    case data::EffectType::RecoverMp:
        if (!knockedOut(actor)) {
            actor.mp = recover(actor.mp, maxMp(actor));
        }
        break;
    case data::EffectType::AddState:
        (void)addState(actor, effect.state);
        break;
    case data::EffectType::RemoveState:
        (void)removeState(actor, effect.state);
        break;
    case data::EffectType::Grow:
        actor.growth[static_cast<std::size_t>(effect.param)] =
            clampedSum(actor.growth[static_cast<std::size_t>(effect.param)], effect.value);
        clampHpMp(actor);
        break;
    case data::EffectType::LearnSkill:
        (void)learnSkill(actor, effect.skill);
        break;
    case data::EffectType::CommonEvent:
    case data::EffectType::Buff:
    case data::EffectType::Debuff:
        break;
    }
}

void Party::changeExp(int actorId, int delta) {
    forEach(actorId, [&](ActorState& actor, const data::ActorDef& def, const data::ClassDef& classDef) {
        actor.exp = std::clamp(clampedSum(actor.exp, delta), 0, classDef.expForLevel(def.maxLevel));
        setLevelFromExp(actor, def, classDef);
    });
}

void Party::changeLevel(int actorId, int delta) {
    forEach(actorId, [&](ActorState& actor, const data::ActorDef& def, const data::ClassDef& classDef) {
        actor.level = std::clamp(clampedSum(actor.level, delta), 1, def.maxLevel);
        actor.exp = classDef.expForLevel(actor.level);
        learnClassSkills(actor, classDef);
        clampHpMp(actor);
    });
}

void Party::recoverAll(int actorId) {
    forEach(actorId, [&](ActorState& actor, const data::ActorDef&, const data::ClassDef&) {
        actor.states.clear();
        actor.hp = maxHp(actor);
        actor.mp = maxMp(actor);
    });
}

void Party::changeHp(int actorId, int delta, bool canKnockOut) {
    forEach(actorId, [&](ActorState& actor, const data::ActorDef&, const data::ClassDef&) {
        if (knockedOut(actor)) {
            return; // «Без сил» команда не трогает: поднимают только снятием состояния
        }
        const int floor = canKnockOut ? 0 : 1;
        actor.hp = std::clamp(clampedSum(actor.hp, delta), std::min(floor, actor.hp), maxHp(actor));
        refreshKnockout(actor);
    });
}

void Party::refreshKnockout(ActorState& actor) const {
    const int knockout = m_db.system.battle.knockoutState;
    if (actor.hp <= 0) {
        actor.hp = 0;
        if (knockout != 0 && !actor.hasState(knockout)) {
            actor.states.clear(); // «Без сил» снимает остальные состояния
            actor.states.push_back({knockout, 0, 0});
            RCCFRG_LOG_INFO("party", "Персонаж %d без сил", actor.id);
        }
    } else if (knockout != 0 && actor.hasState(knockout)) {
        std::erase_if(actor.states, [knockout](const StateInstance& state) { return state.id == knockout; });
    }
}

bool Party::addState(ActorState& actor, int stateId) const {
    const data::StateDef* def = m_db.state(stateId);
    if (def == nullptr) {
        return false;
    }
    if (stateId == m_db.system.battle.knockoutState) {
        actor.hp = 0;
        refreshKnockout(actor);
        return true;
    }
    if (knockedOut(actor) || traits(actor).resists(stateId)) {
        return false;
    }
    for (StateInstance& state : actor.states) {
        if (state.id == stateId) {
            state.turns = 0; // наложено снова — ходы бросаются заново, шаги до снятия — тоже с нуля
            state.steps = 0;
            return true;
        }
    }
    actor.states.push_back({stateId, 0, 0});
    clampHpMp(actor);
    return true;
}

bool Party::removeState(ActorState& actor, int stateId) const {
    const auto before = actor.states.size();
    std::erase_if(actor.states, [stateId](const StateInstance& state) { return state.id == stateId; });
    if (actor.states.size() == before) {
        return false;
    }
    if (stateId == m_db.system.battle.knockoutState) {
        actor.hp = std::max(actor.hp, 1); // снятое «Без сил» поднимает
    }
    clampHpMp(actor);
    return true;
}

bool Party::addState(int actorId, int stateId) {
    bool any = false;
    forEach(actorId, [&](ActorState& actor, const data::ActorDef&, const data::ClassDef&) {
        any = addState(actor, stateId) || any;
    });
    return any;
}

bool Party::removeState(int actorId, int stateId) {
    bool any = false;
    forEach(actorId, [&](ActorState& actor, const data::ActorDef&, const data::ClassDef&) {
        any = removeState(actor, stateId) || any;
    });
    return any;
}

Party::MapStep Party::onMapStep() {
    MapStep result;
    const bool slipStep = m_state.steps() > 0 && m_state.steps() % kSlipSteps == 0;
    for (const int id : m_state.party()) {
        ActorState* actor = m_state.actor(id);
        if (actor == nullptr) {
            continue;
        }
        bool changed = false;
        // Снятие по шагам.
        for (StateInstance& state : actor->states) {
            ++state.steps;
        }
        std::vector<int> expired;
        for (const StateInstance& state : actor->states) {
            const data::StateDef* def = m_db.state(state.id);
            if (def != nullptr && def->removeBySteps > 0 && state.steps >= def->removeBySteps) {
                expired.push_back(state.id);
            }
        }
        for (const int stateId : expired) {
            removeState(*actor, stateId);
            result.removed.emplace_back(id, stateId);
            changed = true;
            RCCFRG_LOG_INFO("party", "Персонаж %d: состояние %d прошло (шаги)", id, stateId);
        }
        // Урон или лечение «каждый ход» — раз в kSlipSteps шагов.
        if (slipStep && !knockedOut(*actor)) {
            int hpDelta = 0;
            int mpDelta = 0;
            for (const StateInstance& state : actor->states) {
                if (const data::StateDef* def = m_db.state(state.id)) {
                    hpDelta += maxHp(*actor) * def->slipHp / 100;
                    mpDelta += maxMp(*actor) * def->slipMp / 100;
                }
            }
            if (hpDelta != 0 || mpDelta != 0) {
                const int floor = m_db.system.battle.slipDeathOnMap ? 0 : 1;
                actor->hp = std::clamp(clampedSum(actor->hp, hpDelta), std::min(floor, actor->hp), maxHp(*actor));
                actor->mp = std::clamp(clampedSum(actor->mp, mpDelta), 0, maxMp(*actor));
                refreshKnockout(*actor);
                result.slip = result.slip || hpDelta < 0;
                changed = true;
                RCCFRG_LOG_INFO("party", "Персонаж %d: «каждый ход» на карте HP %+d (стало %d)", id, hpDelta,
                                actor->hp);
            }
        }
        if (changed) {
            m_state.markChanged();
        }
    }
    return result;
}

void Party::onBattleEnd() {
    for (const int id : m_state.party()) {
        ActorState* actor = m_state.actor(id);
        if (actor == nullptr) {
            continue;
        }
        std::vector<int> expired;
        for (const StateInstance& state : actor->states) {
            const data::StateDef* def = m_db.state(state.id);
            if (def != nullptr && def->removeAtBattleEnd) {
                expired.push_back(state.id);
            }
        }
        for (const int stateId : expired) {
            removeState(*actor, stateId);
        }
        for (StateInstance& state : actor->states) {
            state.turns = 0; // в следующем бою ходы бросаются заново
        }
    }
    m_state.markChanged();
}

TraitSet Party::traits(const ActorState& actor) const {
    TraitSet set;
    const data::ActorDef* def = m_db.actor(actor.id);
    if (def != nullptr) {
        set.add(def->traits);
        if (const data::ClassDef* classDef = m_db.classDef(def->classId)) {
            set.add(classDef->traits);
        }
    }
    for (const auto& [slot, item] : actor.equipment) {
        if (const data::EquipmentDef* equipment = m_db.equipmentDef(item.kind, item.id)) {
            set.add(equipment->traits);
        }
    }
    for (const SetProgress& progress : sets(actor)) {
        if (progress.complete()) {
            set.add(progress.set->traits);
        }
    }
    addStateTraits(set, m_db, actor.stateIds());
    return set;
}

int Party::param(const ActorState& actor, data::Param which) const {
    int value = 0;
    const data::ActorDef* def = m_db.actor(actor.id);
    if (def != nullptr) {
        if (const data::ClassDef* classDef = m_db.classDef(def->classId)) {
            value = classDef->param(which, actor.level);
        }
    }
    for (const auto& [slot, item] : actor.equipment) {
        if (const data::EquipmentDef* equipment = m_db.equipmentDef(item.kind, item.id)) {
            value = clampedSum(value, equipment->params[static_cast<std::size_t>(which)]);
        }
    }
    for (const SetProgress& progress : sets(actor)) {
        if (progress.complete()) {
            value = clampedSum(value, progress.set->params[static_cast<std::size_t>(which)]);
        }
    }
    value = clampedSum(value, actor.growth[static_cast<std::size_t>(which)]);
    const double rate = traits(actor).paramRate(which);
    if (rate != 1.0) {
        value = static_cast<int>(std::lround(std::clamp(value * rate, -1e9, 1e9)));
    }
    return std::max(which == data::Param::MaxHp ? 1 : 0, value);
}

data::ParamArray Party::params(const ActorState& actor) const {
    data::ParamArray result{};
    for (std::size_t i = 0; i < data::kParamCount; ++i) {
        result[i] = param(actor, static_cast<data::Param>(i));
    }
    return result;
}

bool Party::canEquip(const ActorState& actor, const data::EquipmentDef& equipment) const {
    const data::ActorDef* def = m_db.actor(actor.id);
    const data::EquipSlotDef* slot = m_db.system.slot(equipment.slot);
    return def != nullptr && slot != nullptr && slot->kind == equipment.kind && equipment.allowedFor(def->classId);
}

std::vector<Party::SetProgress> Party::sets(const ActorState& actor) const {
    std::vector<SetProgress> result;
    for (const data::SetDef& set : m_db.sets) {
        SetProgress progress{&set, 0, static_cast<int>(set.items.size())};
        for (const data::ItemRef& item : set.items) {
            for (const auto& [slot, worn] : actor.equipment) {
                if (worn == item) {
                    ++progress.worn;
                    break;
                }
            }
        }
        if (progress.worn > 0) {
            result.push_back(progress);
        }
    }
    return result;
}

Party::SetProgress Party::setProgress(const ActorState& actor, data::ItemRef item) const {
    const data::SetDef* set = m_db.setOf(item);
    if (set == nullptr) {
        return {};
    }
    for (const SetProgress& progress : sets(actor)) {
        if (progress.set == set) {
            return progress;
        }
    }
    return {set, 0, static_cast<int>(set->items.size())};
}

void Party::restoreEquipmentKinds(const std::map<int, int>& legacy) {
    for (const auto& [id, actor] : m_state.actors()) {
        ActorState* state = m_state.actor(id);
        for (auto& [slot, item] : state->equipment) {
            item.kind = m_db.system.slotKind(slot);
        }
    }
    for (const auto& [id, count] : legacy) {
        for (const data::ItemKind kind : data::kEquipmentKinds) {
            if (m_db.equipmentDef(kind, id) != nullptr) {
                m_state.setItemCount(kind, id, m_state.itemCount(kind, id) + count);
                break;
            }
        }
    }
    m_state.markChanged();
}

bool Party::equip(int actorId, std::string_view slot, int equipmentId) {
    ActorState* actor = m_state.actor(actorId);
    if (actor == nullptr || !m_state.inParty(actorId) || m_db.system.slot(slot) == nullptr) {
        return false;
    }
    const data::ItemKind kind = m_db.system.slotKind(slot);
    if (equipmentId != 0) {
        const data::EquipmentDef* equipment = m_db.equipmentDef(kind, equipmentId);
        if (equipment == nullptr || equipment->slot != slot || !canEquip(*actor, *equipment) ||
            m_state.itemCount(kind, equipmentId) <= 0) {
            return false;
        }
    }
    const auto current = actor->equipment.find(slot);
    const data::ItemRef previous = current != actor->equipment.end() ? current->second : data::ItemRef{kind, 0};
    if (previous.id == equipmentId && previous.kind == kind) {
        return true;
    }
    // Снятая вещь возвращается в сумку; там уже kMaxItemCount таких — она пропала бы (количество
    // зажимается), а равно ли снять — решает игрок: ничего не меняем.
    if (previous.id != 0 && m_state.itemCount(previous.kind, previous.id) >= data::kMaxItemCount) {
        RCCFRG_LOG_WARN("party", "Снаряжение: в сумке уже %d шт. вещи %d — снять нельзя", data::kMaxItemCount,
                        previous.id);
        return false;
    }
    if (previous.id != 0) {
        changeItems(previous.kind, previous.id, 1);
    }
    if (equipmentId != 0) {
        changeItems(kind, equipmentId, -1);
        actor->equipment.insert_or_assign(std::string(slot), data::ItemRef{kind, equipmentId});
    } else {
        actor->equipment.erase(std::string(slot));
    }
    clampHpMp(*actor);
    m_state.markChanged();
    RCCFRG_LOG_INFO("party", "Снаряжение: персонаж %d, слот %.*s — %d", actorId, static_cast<int>(slot.size()),
                    slot.data(), equipmentId);
    return true;
}

data::ParamArray Party::paramsWith(const ActorState& actor, std::string_view slot, int equipmentId) const {
    ActorState copy = actor;
    if (equipmentId != 0) {
        copy.equipment.insert_or_assign(std::string(slot), data::ItemRef{m_db.system.slotKind(slot), equipmentId});
    } else {
        copy.equipment.erase(std::string(slot));
    }
    return params(copy);
}

bool Party::swap(std::size_t a, std::size_t b) {
    std::vector<int> party = m_state.party();
    if (a >= party.size() || b >= party.size()) {
        return false;
    }
    if (a != b) {
        std::swap(party[a], party[b]);
        m_state.setParty(std::move(party));
        logParty(m_state);
    }
    return true;
}

bool Party::usableInMenu(const data::ItemDef& item) noexcept {
    return item.occasion == data::ItemOccasion::Always || item.occasion == data::ItemOccasion::Menu;
}

bool Party::hasEffect(const data::ItemDef& item, int actorId) const {
    const bool single = item.scope == data::ItemScope::Actor || item.scope == data::ItemScope::DeadActor;
    const auto affects = [&](const ActorState& actor) {
        // На одного: "actor" — только живой, "dead-actor" — только «Без сил».
        if (single && knockedOut(actor) != (item.scope == data::ItemScope::DeadActor)) {
            return false;
        }
        return std::any_of(item.effects.begin(), item.effects.end(),
                           [&](const data::ItemEffect& effect) { return effectApplies(actor, effect); });
    };
    if (actorId == data::kWholeParty || !single) {
        for (const int id : m_state.party()) {
            if (const ActorState* actor = m_state.actor(id); actor != nullptr && affects(*actor)) {
                return true;
            }
        }
        return false;
    }
    const ActorState* actor = m_state.actor(actorId);
    return actor != nullptr && affects(*actor);
}

bool Party::useItem(int itemId, int actorId, std::vector<int>* commonEvents) {
    const data::ItemDef* item = m_db.item(itemId);
    if (item == nullptr || m_state.itemCount(data::ItemKind::Item, itemId) <= 0 || !usableInMenu(*item)) {
        return false;
    }
    const bool single = item->scope == data::ItemScope::Actor || item->scope == data::ItemScope::DeadActor;
    const int target = single ? actorId : data::kWholeParty;
    if (!hasEffect(*item, target)) {
        return false;
    }
    if (item->scope != data::ItemScope::None) {
        forEach(target, [&](ActorState& actor, const data::ActorDef&, const data::ClassDef&) {
            for (const data::ItemEffect& effect : item->effects) {
                applyEffect(actor, effect);
            }
        });
    }
    for (const data::ItemEffect& effect : item->effects) {
        if (effect.type == data::EffectType::CommonEvent && commonEvents != nullptr) {
            commonEvents->push_back(effect.commonEvent);
        }
    }
    if (item->consumable) {
        changeItems(data::ItemKind::Item, itemId, -1);
    }
    RCCFRG_LOG_INFO("party", "Использован предмет %d (на %d)", itemId, target);
    return true;
}

bool Party::usableInMenu(const data::SkillDef& skill) noexcept {
    const bool occasion = skill.occasion == data::ItemOccasion::Always || skill.occasion == data::ItemOccasion::Menu;
    const bool scope = skill.scope == data::SkillScope::Ally || skill.scope == data::SkillScope::DeadAlly ||
                       skill.scope == data::SkillScope::AllAllies || skill.scope == data::SkillScope::User ||
                       skill.scope == data::SkillScope::None;
    return occasion && scope;
}

bool Party::canUseSkill(int userId, int skillId) const {
    const data::SkillDef* skill = m_db.skill(skillId);
    const ActorState* user = m_state.actor(userId);
    if (skill == nullptr || user == nullptr || !usableInMenu(*skill) || knockedOut(*user) || user->mp < skill->mpCost) {
        return false;
    }
    return std::find(user->skills.begin(), user->skills.end(), skillId) != user->skills.end();
}

bool Party::skillHasEffect(int userId, const data::SkillDef& skill, int targetId) const {
    const data::DamageType type = skill.damage.type;
    const bool single = skill.scope == data::SkillScope::Ally || skill.scope == data::SkillScope::DeadAlly;
    const auto affects = [&](const ActorState& actor) {
        const bool alive = !knockedOut(actor);
        // На одного: "ally" — только живой, "dead-ally" — только «Без сил».
        if (single && alive == (skill.scope == data::SkillScope::DeadAlly)) {
            return false;
        }
        if (type == data::DamageType::HpRecover && alive && actor.hp < maxHp(actor)) {
            return true;
        }
        if (type == data::DamageType::MpRecover && alive && actor.mp < maxMp(actor)) {
            return true;
        }
        return std::any_of(skill.effects.begin(), skill.effects.end(),
                           [&](const data::ItemEffect& effect) { return effectApplies(actor, effect); });
    };
    if (skill.scope == data::SkillScope::None) {
        return std::any_of(skill.effects.begin(), skill.effects.end(),
                           [](const data::ItemEffect& effect) { return effect.type == data::EffectType::CommonEvent; });
    }
    if (skill.scope == data::SkillScope::User) {
        targetId = userId;
    }
    if (targetId == data::kWholeParty || skill.scope == data::SkillScope::AllAllies) {
        return std::any_of(m_state.party().begin(), m_state.party().end(), [&](int id) {
            const ActorState* actor = m_state.actor(id);
            return actor != nullptr && affects(*actor);
        });
    }
    const ActorState* actor = m_state.actor(targetId);
    return actor != nullptr && affects(*actor);
}

bool Party::useSkill(int userId, int skillId, int targetId, FormulaEngine* formulas, core::Random& random,
                     std::vector<int>* commonEvents) {
    const data::SkillDef* skill = m_db.skill(skillId);
    if (skill == nullptr || !canUseSkill(userId, skillId)) {
        return false;
    }
    const bool single = skill->scope == data::SkillScope::Ally || skill->scope == data::SkillScope::DeadAlly;
    if (skill->scope == data::SkillScope::User) {
        targetId = userId;
    } else if (!single) {
        targetId = data::kWholeParty;
    }
    if (single && m_state.actor(targetId) == nullptr) {
        return false;
    }
    if (!skillHasEffect(userId, *skill, targetId)) {
        return false;
    }
    ActorState* user = m_state.actor(userId);
    user->mp -= skill->mpCost;
    m_state.markChanged();
    // Характеристики для формулы — как в бою (таблица "battle.params").
    const auto values = [this](const ActorState& actor) {
        return formulaValues(m_db.system.battle.params, [&](data::FormulaStat stat) -> double {
            switch (stat) {
            case data::FormulaStat::Hp:
                return actor.hp;
            case data::FormulaStat::Mp:
                return actor.mp;
            case data::FormulaStat::Level:
                return actor.level;
            default:
                return param(actor, static_cast<data::Param>(stat));
            }
        });
    };
    const data::DamageType type = skill->damage.type;
    const bool recoverHp = type == data::DamageType::HpRecover;
    const bool recoverMp = type == data::DamageType::MpRecover;
    const FormulaValues userValues = values(*user);
    if (skill->scope != data::SkillScope::None) {
        forEach(targetId, [&](ActorState& actor, const data::ActorDef&, const data::ClassDef&) {
            if ((recoverHp || recoverMp) && !knockedOut(actor)) {
                double value = 0.0;
                if (formulas != nullptr) {
                    const FormulaValues targetValues = values(actor);
                    const FormulaScope scope{&userValues, &targetValues, &m_state, [&random] { return random.unit(); }};
                    value = formulas->evaluate(skill->damage.formula, scope).value_or(0.0);
                }
                // Как в бою (roundToInt): значение зажато в ±10⁹ до округления — lround от 3e9 переполнял int,
                // и лечение в меню давало 0 при потраченных MP, а в бою тот же навык лечил полностью.
                constexpr double kLimit = 1'000'000'000.0;
                const double clamped = std::clamp(value, -kLimit, kLimit);
                const int spread = static_cast<int>(std::lround(std::abs(clamped) * skill->damage.variance / 100.0));
                const int amount = std::max(0, static_cast<int>(std::lround(clamped)) +
                                                   (spread > 0 ? random.range(-spread, spread) : 0));
                if (recoverHp) {
                    actor.hp = std::min(maxHp(actor), clampedSum(actor.hp, amount));
                } else {
                    actor.mp = std::min(maxMp(actor), clampedSum(actor.mp, amount));
                }
            }
            for (const data::ItemEffect& effect : skill->effects) {
                applyEffect(actor, effect);
            }
        });
    }
    for (const data::ItemEffect& effect : skill->effects) {
        if (effect.type == data::EffectType::CommonEvent && commonEvents != nullptr) {
            commonEvents->push_back(effect.commonEvent);
        }
    }
    RCCFRG_LOG_INFO("party", "Навык %d: персонаж %d (на %d)", skillId, userId, targetId);
    return true;
}

int Party::buyPrice(const data::ShopGood& good) const {
    int price = -1;
    if (good.kind == data::ItemKind::Item) {
        if (const data::ItemDef* item = m_db.item(good.id)) {
            price = item->price;
        }
    } else if (const data::EquipmentDef* equipment = m_db.equipmentDef(good.kind, good.id)) {
        price = equipment->price;
    }
    if (price < 0) {
        return -1;
    }
    return good.price >= 0 ? good.price : price;
}

int Party::sellPrice(data::ItemKind kind, int id) const {
    int price = 0;
    if (kind == data::ItemKind::Item) {
        if (const data::ItemDef* item = m_db.item(id)) {
            price = item->price;
        }
    } else if (const data::EquipmentDef* equipment = m_db.equipmentDef(kind, id)) {
        price = equipment->price;
    }
    return std::max(0, price) / 2;
}

int Party::maxBuy(data::ItemKind kind, int id, int price) const {
    const int room = data::kMaxItemCount - m_state.itemCount(kind, id);
    if (room <= 0) {
        return 0;
    }
    if (price <= 0) {
        return room;
    }
    return std::min(room, m_state.gold() / price);
}

bool Party::buy(data::ItemKind kind, int id, int count, int price) {
    if (count <= 0 || price < 0 || count > maxBuy(kind, id, price)) {
        return false;
    }
    changeGold(-price * count);
    changeItems(kind, id, count);
    RCCFRG_LOG_INFO("shop", "Куплено: %s %d ×%d за %d", kind == data::ItemKind::Item ? "предмет" : "снаряжение", id,
                    count, price * count);
    return true;
}

bool Party::sell(data::ItemKind kind, int id, int count) {
    const int price = sellPrice(kind, id);
    if (count <= 0 || price <= 0 || count > m_state.itemCount(kind, id)) {
        return false;
    }
    changeItems(kind, id, -count);
    const std::int64_t total = static_cast<std::int64_t>(price) * count;
    changeGold(static_cast<int>(std::min<std::int64_t>(total, data::kMaxGold)));
    RCCFRG_LOG_INFO("shop", "Продано: %s %d ×%d за %d", kind == data::ItemKind::Item ? "предмет" : "снаряжение", id,
                    count, static_cast<int>(std::min<std::int64_t>(total, data::kMaxGold)));
    return true;
}

int Party::expToNext(const ActorState& actor) const {
    const data::ActorDef* def = m_db.actor(actor.id);
    const data::ClassDef* classDef = def != nullptr ? m_db.classDef(def->classId) : nullptr;
    if (classDef == nullptr || actor.level >= def->maxLevel) {
        return 0;
    }
    return std::max(0, classDef->expForLevel(actor.level + 1) - actor.exp);
}

} // namespace rccfrg::gameplay
