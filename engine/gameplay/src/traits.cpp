#include <rccfrg/gameplay/traits.hpp>

#include <algorithm>

namespace rccfrg::gameplay {

void TraitSet::add(const std::vector<data::Trait>& traits) {
    for (const data::Trait& trait : traits) {
        m_traits.push_back(&trait);
    }
}

double TraitSet::paramRate(data::Param param) const {
    double rate = 1.0;
    for (const data::Trait* trait : m_traits) {
        if (trait->type == data::TraitType::ParamRate && trait->param == param) {
            rate *= trait->value / 100.0;
        }
    }
    return rate;
}

int TraitSet::sum(data::TraitType type) const {
    int total = 0;
    for (const data::Trait* trait : m_traits) {
        if (trait->type == type) {
            total += trait->value;
        }
    }
    return total;
}

double TraitSet::elementRate(std::string_view element) const {
    if (element.empty()) {
        return 1.0;
    }
    double rate = 1.0;
    for (const data::Trait* trait : m_traits) {
        if (trait->type == data::TraitType::ElementRate && trait->element == element) {
            rate *= trait->value / 100.0;
        }
    }
    return rate;
}

bool TraitSet::resists(int state) const {
    return std::any_of(m_traits.begin(), m_traits.end(), [state](const data::Trait* trait) {
        return trait->type == data::TraitType::StateResist && trait->state == state;
    });
}

double TraitSet::stateRate(int state) const {
    if (resists(state)) {
        return 0.0;
    }
    double rate = 1.0;
    for (const data::Trait* trait : m_traits) {
        if (trait->type == data::TraitType::StateRate && trait->state == state) {
            rate *= trait->value / 100.0;
        }
    }
    return rate;
}

std::vector<std::string> TraitSet::attackElements() const {
    std::vector<std::string> elements;
    for (const data::Trait* trait : m_traits) {
        if (trait->type == data::TraitType::AttackElement &&
            std::find(elements.begin(), elements.end(), trait->element) == elements.end()) {
            elements.push_back(trait->element);
        }
    }
    return elements;
}

double TraitSet::targetRate() const {
    double rate = 1.0;
    for (const data::Trait* trait : m_traits) {
        if (trait->type == data::TraitType::TargetRate) {
            rate *= trait->value / 100.0;
        }
    }
    return rate;
}

void addStateTraits(TraitSet& set, const data::Database& database, const std::vector<int>& states) {
    for (const int id : states) {
        if (const data::StateDef* state = database.state(id)) {
            set.add(state->traits);
        }
    }
}

} // namespace rccfrg::gameplay
