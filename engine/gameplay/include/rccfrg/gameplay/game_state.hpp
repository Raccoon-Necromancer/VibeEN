#pragma once

#include <rccfrg/data/database.hpp>
#include <rccfrg/data/event.hpp>

#include <array>
#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

namespace rccfrg::gameplay {

// Состояние на персонаже: ID, сколько ходов осталось (0 — ещё не брошено или не снимается по
// ходам: бой бросает при начале), сколько шагов героя сделано с ним (снятие по шагам).
struct StateInstance {
    int id = 0;
    int turns = 0;
    int steps = 0;

    friend bool operator==(const StateInstance&, const StateInstance&) = default;
};

// Экземпляр персонажа (4.1): то, что меняется в игре. Определение (имя, класс, кривые) — в БД
// по id, здесь не копируется. Параметры считает Party (кривая класса + снаряжение + рост, с
// особенностями).
struct ActorState {
    int id = 0;
    int level = 1;
    int exp = 0; // всего набрано
    int hp = 0;
    int mp = 0;
    std::map<std::string, data::ItemRef, std::less<>> equipment; // слот → вещь (вид слота и ID; нет записи — пусто)
    std::vector<StateInstance> states; // по порядку наложения
    std::vector<int> skills; // изученные навыки (свои, класса по уровням, от эффектов)
    data::ParamArray growth{}; // постоянный рост параметров (эффект "grow")

    [[nodiscard]] bool hasState(int stateId) const noexcept {
        for (const StateInstance& state : states) {
            if (state.id == stateId) {
                return true;
            }
        }
        return false;
    }
    [[nodiscard]] std::vector<int> stateIds() const {
        std::vector<int> ids;
        ids.reserve(states.size());
        for (const StateInstance& state : states) {
            ids.push_back(state.id);
        }
        return ids;
    }

    friend bool operator==(const ActorState&, const ActorState&) = default;
};

// Состояние игры, которое меняют события: переключатели, переменные (целые), локальные
// переключатели событий (карта, событие, буква), партия, экземпляры персонажей, инвентарь и
// золото. Без ссылок на графику и сущности — это снимок для сохранений (M3c). Правила
// (уровни, параметры, кто может войти в партию) — в Party, здесь только значения.
class GameState {
public:
    // Локальный переключатель: карта, событие, буква.
    using SelfSwitchKey = std::tuple<std::string, int, char>;

    [[nodiscard]] bool switchValue(int id) const noexcept;
    void setSwitch(int id, bool value);

    [[nodiscard]] int variable(int id) const noexcept;
    void setVariable(int id, int value);

    [[nodiscard]] bool selfSwitch(std::string_view mapId, int eventId, char letter) const;
    void setSelfSwitch(std::string_view mapId, int eventId, char letter, bool value);

    // --- партия, инвентарь, золото ---
    [[nodiscard]] int gold() const noexcept { return m_gold; }
    // Зажимается в 0…kMaxGold.
    void setGold(int value);

    [[nodiscard]] int itemCount(data::ItemKind kind, int id) const noexcept;
    // Зажимается в 0…kMaxItemCount; 0 — предмета нет.
    void setItemCount(data::ItemKind kind, int id, int count);
    // Вещи вида kind в инвентаре (снаряжение — не надетое): ID → количество (только ненулевые), по
    // возрастанию ID.
    [[nodiscard]] const std::map<int, int>& items(data::ItemKind kind = data::ItemKind::Item) const noexcept {
        return m_inventory[static_cast<std::size_t>(kind)];
    }

    // Партия: ID персонажей по порядку.
    [[nodiscard]] const std::vector<int>& party() const noexcept { return m_party; }
    [[nodiscard]] bool inParty(int actorId) const noexcept;
    void setParty(std::vector<int> party);

    // Экземпляр персонажа (есть, если персонаж хоть раз входил в партию); nullptr — нет.
    [[nodiscard]] const ActorState* actor(int id) const noexcept;
    [[nodiscard]] ActorState* actor(int id) noexcept;
    // Записать экземпляр (новый или заменить прежний).
    ActorState& setActor(ActorState actor);
    [[nodiscard]] const std::map<int, ActorState>& actors() const noexcept { return m_actors; }
    // Сколько вещи item надето на персонажей партии.
    [[nodiscard]] int equippedCount(data::ItemRef item) const noexcept;

    // Можно ли игроку открыть главное меню (команда "menu-access").
    [[nodiscard]] bool menuEnabled() const noexcept { return m_menuEnabled; }
    void setMenuEnabled(bool enabled);
    // Можно ли сохраняться из главного меню (команда "save-access").
    [[nodiscard]] bool saveEnabled() const noexcept { return m_saveEnabled; }
    void setSaveEnabled(bool enabled);

    // Отметить изменение, которое прошло мимо сеттеров (экземпляр персонажа по указателю).
    void markChanged() noexcept { ++m_revision; }

    // Выполнено ли условие для события eventId на карте mapId (для локального переключателя).
    [[nodiscard]] bool check(const data::Condition& condition, std::string_view mapId, int eventId) const;

    // Ненулевые переменные и включённые переключатели (для панели отладки и будущих сохранений).
    [[nodiscard]] const std::map<int, int>& variables() const noexcept { return m_variables; }
    [[nodiscard]] const std::map<int, bool>& switches() const noexcept { return m_switches; }

    // Растёт при каждом изменении значения: по нему карта понимает, что пора пересчитать
    // активные страницы событий.
    [[nodiscard]] std::uint64_t revision() const noexcept { return m_revision; }

    // Включённые локальные переключатели (для сохранений).
    [[nodiscard]] const std::set<SelfSwitchKey, std::less<>>& selfSwitches() const noexcept { return m_selfSwitches; }

    // Игровое время в логических шагах (1/60 с) и шаги героя. Не меняют revision(): страницы
    // событий от них не зависят.
    [[nodiscard]] std::uint64_t playFrames() const noexcept { return m_playFrames; }
    void addPlayFrame() noexcept { ++m_playFrames; }
    void setPlayFrames(std::uint64_t frames) noexcept { m_playFrames = frames; }
    [[nodiscard]] std::uint64_t steps() const noexcept { return m_steps; }
    void addStep() noexcept { ++m_steps; }
    void setSteps(std::uint64_t steps) noexcept { m_steps = steps; }
    // Сколько боёв начато (4.6). Не меняет revision().
    [[nodiscard]] int battleCount() const noexcept { return m_battleCount; }
    void addBattle() noexcept { ++m_battleCount; }
    void setBattleCount(int count) noexcept { m_battleCount = count; }

private:
    std::map<int, bool> m_switches;
    std::map<int, int> m_variables;
    std::set<SelfSwitchKey, std::less<>> m_selfSwitches; // включённые
    int m_gold = 0;
    // Инвентарь по видам (предметы, оружие, экипировка, аксессуары): ID → количество.
    std::array<std::map<int, int>, data::kItemKindCount> m_inventory;
    std::vector<int> m_party;
    std::map<int, ActorState> m_actors;
    bool m_menuEnabled = true;
    bool m_saveEnabled = true;
    std::uint64_t m_playFrames = 0;
    std::uint64_t m_steps = 0;
    int m_battleCount = 0;
    std::uint64_t m_revision = 0;
};

} // namespace rccfrg::gameplay
