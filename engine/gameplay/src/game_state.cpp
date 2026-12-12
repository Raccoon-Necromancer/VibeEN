#include <rccfrg/gameplay/game_state.hpp>

#include <rccfrg/data/database.hpp>
#include <rccfrg/gameplay/events.hpp>

#include <algorithm>
#include <utility>

namespace rccfrg::gameplay {

bool GameState::switchValue(int id) const noexcept {
    const auto it = m_switches.find(id);
    return it != m_switches.end() && it->second;
}

void GameState::setSwitch(int id, bool value) {
    if (switchValue(id) == value) {
        return;
    }
    if (value) {
        m_switches[id] = true;
    } else {
        m_switches.erase(id);
    }
    ++m_revision;
    if (m_publish.on) {
        core::events().enqueue(SwitchChanged{id, value});
    }
}

int GameState::variable(int id) const noexcept {
    const auto it = m_variables.find(id);
    return it == m_variables.end() ? 0 : it->second;
}

void GameState::setVariable(int id, int value) {
    if (variable(id) == value) {
        return;
    }
    if (value == 0) {
        m_variables.erase(id);
    } else {
        m_variables[id] = value;
    }
    ++m_revision;
    if (m_publish.on) {
        core::events().enqueue(VariableChanged{id, value});
    }
}

bool GameState::selfSwitch(std::string_view mapId, int eventId, char letter) const {
    return m_selfSwitches.contains(std::make_tuple(std::string(mapId), eventId, letter));
}

void GameState::setSelfSwitch(std::string_view mapId, int eventId, char letter, bool value) {
    SelfSwitchKey key{std::string(mapId), eventId, letter};
    const bool changed = value ? m_selfSwitches.insert(std::move(key)).second : m_selfSwitches.erase(key) > 0;
    if (changed) {
        ++m_revision;
    }
}

void GameState::setMenuEnabled(bool enabled) {
    if (enabled != m_menuEnabled) {
        m_menuEnabled = enabled;
        ++m_revision;
    }
}

void GameState::setSaveEnabled(bool enabled) {
    if (enabled != m_saveEnabled) {
        m_saveEnabled = enabled;
        ++m_revision;
    }
}

void GameState::setGold(int value) {
    value = std::clamp(value, 0, data::kMaxGold);
    if (value != m_gold) {
        const int delta = value - m_gold;
        m_gold = value;
        ++m_revision;
        if (m_publish.on) {
            core::events().enqueue(GoldChanged{value, delta});
        }
    }
}

int GameState::itemCount(data::ItemKind kind, int id) const noexcept {
    const std::map<int, int>& items = m_inventory[static_cast<std::size_t>(kind)];
    const auto it = items.find(id);
    return it == items.end() ? 0 : it->second;
}

void GameState::setItemCount(data::ItemKind kind, int id, int count) {
    count = std::clamp(count, 0, data::kMaxItemCount);
    const int before = itemCount(kind, id);
    if (count == before) {
        return;
    }
    if (m_publish.on && count > before) {
        core::events().enqueue(ItemGained{kind, id, count - before, count});
    }
    std::map<int, int>& items = m_inventory[static_cast<std::size_t>(kind)];
    if (count == 0) {
        items.erase(id);
    } else {
        items[id] = count;
    }
    ++m_revision;
}

bool GameState::inParty(int actorId) const noexcept {
    return std::find(m_party.begin(), m_party.end(), actorId) != m_party.end();
}

void GameState::setParty(std::vector<int> party) {
    if (party != m_party) {
        m_party = std::move(party);
        ++m_revision;
    }
}

const ActorState* GameState::actor(int id) const noexcept {
    const auto it = m_actors.find(id);
    return it == m_actors.end() ? nullptr : &it->second;
}

ActorState* GameState::actor(int id) noexcept {
    const auto it = m_actors.find(id);
    return it == m_actors.end() ? nullptr : &it->second;
}

ActorState& GameState::setActor(ActorState actor) {
    ++m_revision;
    ActorState& slot = m_actors[actor.id];
    slot = std::move(actor);
    return slot;
}

int GameState::equippedCount(data::ItemRef item) const noexcept {
    int count = 0;
    for (const int id : m_party) {
        if (const ActorState* member = actor(id)) {
            for (const auto& [slot, equipped] : member->equipment) {
                count += equipped == item ? 1 : 0;
            }
        }
    }
    return count;
}

const std::string* GameState::actorName(int id) const noexcept {
    const auto it = m_actorNames.find(id);
    return it != m_actorNames.end() ? &it->second : nullptr;
}

void GameState::setActorName(int id, std::string name) {
    if (name.empty()) {
        m_actorNames.erase(id);
    } else {
        m_actorNames[id] = std::move(name);
    }
}

bool GameState::check(const data::Condition& condition, std::string_view mapId, int eventId) const {
    if (condition.switchCheck && switchValue(condition.switchCheck->id) != condition.switchCheck->value) {
        return false;
    }
    if (condition.variable &&
        !data::compare(variable(condition.variable->id), condition.variable->op, condition.variable->value)) {
        return false;
    }
    if (condition.selfSwitch &&
        selfSwitch(mapId, eventId, condition.selfSwitch->letter) != condition.selfSwitch->value) {
        return false;
    }
    for (const std::optional<data::ItemCondition>& part : condition.items) {
        if (!part) {
            continue;
        }
        int count = itemCount(part->kind, part->id);
        if (data::isEquipment(part->kind) && part->includeEquipped) {
            count += equippedCount({part->kind, part->id});
        }
        if (count < part->count) {
            return false;
        }
    }
    if (condition.gold && !data::compare(m_gold, condition.gold->op, condition.gold->value)) {
        return false;
    }
    if (condition.actor && inParty(condition.actor->id) != condition.actor->inParty) {
        return false;
    }
    return true;
}

} // namespace rccfrg::gameplay
