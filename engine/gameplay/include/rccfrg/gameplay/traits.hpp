#pragma once

#include <rccfrg/data/database.hpp>

#include <string>
#include <string_view>
#include <vector>

namespace rccfrg::gameplay {

// Особенности бойца (4.5), собранные со всех источников: персонаж, класс, снаряжение, состояния
// (у врага — сам враг и его состояния). Итог: множители перемножаются, пункты складываются.
class TraitSet {
public:
    void add(const std::vector<data::Trait>& traits);

    // Множитель параметра (произведение "param-rate"), 1 — без изменений.
    [[nodiscard]] double paramRate(data::Param param) const;
    // Сумма пунктов: "hit", "evasion", "critical", "initiative".
    [[nodiscard]] int sum(data::TraitType type) const;
    // Множитель урона по стихии (произведение "element-rate"); пустая стихия — 1.
    [[nodiscard]] double elementRate(std::string_view element) const;
    // Множитель шанса получить состояние ("state-rate"); 0 — иммунитет ("state-resist").
    [[nodiscard]] double stateRate(int state) const;
    [[nodiscard]] bool resists(int state) const;
    // Стихии атаки ("attack-element"), без повторов.
    [[nodiscard]] std::vector<std::string> attackElements() const;
    // Вес «быть целью» (произведение "target-rate"), 1 — обычный.
    [[nodiscard]] double targetRate() const;

    [[nodiscard]] const std::vector<const data::Trait*>& list() const noexcept { return m_traits; }

private:
    std::vector<const data::Trait*> m_traits;
};

// Особенности состояний по списку ID.
void addStateTraits(TraitSet& set, const data::Database& database, const std::vector<int>& states);

} // namespace rccfrg::gameplay
