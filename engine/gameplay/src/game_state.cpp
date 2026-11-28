#include <rccfrg/gameplay/game_state.hpp>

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
    return true;
}

} // namespace rccfrg::gameplay
