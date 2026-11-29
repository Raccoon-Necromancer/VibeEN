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

bool Party::canEquip(const ActorState& actor, const data::EquipmentDef& equipment) const {
    const data::ActorDef* def = m_db.actor(actor.id);
    return def != nullptr && m_db.system.slot(equipment.slot) != nullptr && equipment.allowedFor(def->classId);
}

bool Party::equip(int actorId, std::string_view slot, int equipmentId) {
    ActorState* actor = m_state.actor(actorId);
    if (actor == nullptr || !m_state.inParty(actorId) || m_db.system.slot(slot) == nullptr) {
        return false;
    }
    if (equipmentId != 0) {
        const data::EquipmentDef* equipment = m_db.equipmentDef(equipmentId);
        if (equipment == nullptr || equipment->slot != slot || !canEquip(*actor, *equipment) ||
            m_state.itemCount(data::ItemKind::Equipment, equipmentId) <= 0) {
            return false;
        }
    }
    const auto current = actor->equipment.find(slot);
    const int previous = current != actor->equipment.end() ? current->second : 0;
    if (previous == equipmentId) {
        return true;
    }
    if (previous != 0) {
        changeItems(data::ItemKind::Equipment, previous, 1);
    }
    if (equipmentId != 0) {
        changeItems(data::ItemKind::Equipment, equipmentId, -1);
        actor->equipment.insert_or_assign(std::string(slot), equipmentId);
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
        copy.equipment.insert_or_assign(std::string(slot), equipmentId);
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
    const auto affects = [&](const ActorState& actor) {
        for (const data::ItemEffect& effect : item.effects) {
            switch (effect.type) {
            case data::EffectType::RecoverHp:
                if (actor.hp < maxHp(actor) && (effect.value > 0 || effect.percent > 0)) {
                    return true;
                }
                break;
            case data::EffectType::RecoverMp:
                if (actor.mp < maxMp(actor) && (effect.value > 0 || effect.percent > 0)) {
                    return true;
                }
                break;
            case data::EffectType::CommonEvent:
                return true;
            }
        }
        return false;
    };
    if (actorId == data::kWholeParty || item.scope != data::ItemScope::Actor) {
        for (const int id : m_state.party()) {
            if (const ActorState* actor = m_state.actor(id); actor != nullptr && affects(*actor)) {
                return true;
            }
        }
        // Предмет без цели (только общее событие) действует и без партии.
        return item.scope == data::ItemScope::None &&
               std::any_of(item.effects.begin(), item.effects.end(),
                           [](const data::ItemEffect& e) { return e.type == data::EffectType::CommonEvent; });
    }
    const ActorState* actor = m_state.actor(actorId);
    return actor != nullptr && m_state.inParty(actorId) && affects(*actor);
}

bool Party::useItem(int itemId, int actorId, std::vector<int>* commonEvents) {
    const data::ItemDef* item = m_db.item(itemId);
    if (item == nullptr || m_state.itemCount(data::ItemKind::Item, itemId) <= 0 || !usableInMenu(*item)) {
        return false;
    }
    const int target = item->scope == data::ItemScope::Actor ? actorId : data::kWholeParty;
    if (!hasEffect(*item, target)) {
        return false;
    }
    const auto recover = [](int current, int maximum, const data::ItemEffect& effect) {
        const std::int64_t amount =
            effect.value + static_cast<std::int64_t>(maximum) * effect.percent / 100;
        return static_cast<int>(std::clamp<std::int64_t>(current + amount, 0, maximum));
    };
    if (item->scope != data::ItemScope::None) {
        forEach(target, [&](ActorState& actor, const data::ActorDef&, const data::ClassDef&) {
            for (const data::ItemEffect& effect : item->effects) {
                if (effect.type == data::EffectType::RecoverHp) {
                    actor.hp = recover(actor.hp, maxHp(actor), effect);
                } else if (effect.type == data::EffectType::RecoverMp) {
                    actor.mp = recover(actor.mp, maxMp(actor), effect);
                }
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

int Party::buyPrice(const data::ShopGood& good) const {
    int price = -1;
    if (good.kind == data::ItemKind::Item) {
        if (const data::ItemDef* item = m_db.item(good.id)) {
            price = item->price;
        }
    } else if (const data::EquipmentDef* equipment = m_db.equipmentDef(good.id)) {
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
    } else if (const data::EquipmentDef* equipment = m_db.equipmentDef(id)) {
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
