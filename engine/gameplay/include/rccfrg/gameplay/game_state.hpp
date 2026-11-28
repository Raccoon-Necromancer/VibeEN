#pragma once

#include <rccfrg/data/event.hpp>

#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <tuple>

namespace rccfrg::gameplay {

// Состояние игры, которое меняют события: переключатели, переменные (целые) и локальные
// переключатели событий (карта, событие, буква). Без ссылок на графику и сущности —
// это будущий снимок для сохранений (M3).
class GameState {
public:
    [[nodiscard]] bool switchValue(int id) const noexcept;
    void setSwitch(int id, bool value);

    [[nodiscard]] int variable(int id) const noexcept;
    void setVariable(int id, int value);

    [[nodiscard]] bool selfSwitch(std::string_view mapId, int eventId, char letter) const;
    void setSelfSwitch(std::string_view mapId, int eventId, char letter, bool value);

    // Выполнено ли условие для события eventId на карте mapId (для локального переключателя).
    [[nodiscard]] bool check(const data::Condition& condition, std::string_view mapId, int eventId) const;

    // Ненулевые переменные и включённые переключатели (для панели отладки и будущих сохранений).
    [[nodiscard]] const std::map<int, int>& variables() const noexcept { return m_variables; }
    [[nodiscard]] const std::map<int, bool>& switches() const noexcept { return m_switches; }

    // Растёт при каждом изменении значения: по нему карта понимает, что пора пересчитать
    // активные страницы событий.
    [[nodiscard]] std::uint64_t revision() const noexcept { return m_revision; }

private:
    using SelfSwitchKey = std::tuple<std::string, int, char>;

    std::map<int, bool> m_switches;
    std::map<int, int> m_variables;
    std::set<SelfSwitchKey, std::less<>> m_selfSwitches; // включённые
    std::uint64_t m_revision = 0;
};

} // namespace rccfrg::gameplay
