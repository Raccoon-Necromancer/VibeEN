#include <rccfrg/gameplay/party.hpp>

#include <rccfrg/core/log.hpp>

#include <algorithm>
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
    return static_cast<int>(std::clamp<std::int64_t>(sum, std::numeric_limits<int>::min(),
                                                     std::numeric_limits<int>::max()));
}

} // namespace

void Party::setupNewGame() {
    m_state.setGold(m_db.system.gold);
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
    actor.equipment = def->equipment;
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

template <typename F>
void Party::forEach(int actorId, F f) {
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
    clampHpMp(actor);
}

void Party::clampHpMp(ActorState& actor) const {
    actor.hp = std::clamp(actor.hp, 0, maxHp(actor));
    actor.mp = std::clamp(actor.mp, 0, maxMp(actor));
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
        clampHpMp(actor);
    });
}

void Party::recoverAll(int actorId) {
    forEach(actorId, [&](ActorState& actor, const data::ActorDef&, const data::ClassDef&) {
        actor.hp = maxHp(actor);
        actor.mp = maxMp(actor);
    });
}

int Party::param(const ActorState& actor, data::Param which) const {
    int value = 0;
    const data::ActorDef* def = m_db.actor(actor.id);
    if (def != nullptr) {
        if (const data::ClassDef* classDef = m_db.classDef(def->classId)) {
            value = classDef->param(which, actor.level);
        }
    }
    for (const auto& [slot, equipmentId] : actor.equipment) {
        if (const data::EquipmentDef* equipment = m_db.equipmentDef(equipmentId)) {
            value = clampedSum(value, equipment->params[static_cast<std::size_t>(which)]);
        }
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

int Party::expToNext(const ActorState& actor) const {
    const data::ActorDef* def = m_db.actor(actor.id);
    const data::ClassDef* classDef = def != nullptr ? m_db.classDef(def->classId) : nullptr;
    if (classDef == nullptr || actor.level >= def->maxLevel) {
        return 0;
    }
    return std::max(0, classDef->expForLevel(actor.level + 1) - actor.exp);
}

} // namespace rccfrg::gameplay
