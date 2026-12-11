#pragma once

#include <rccfrg/core/reflect.hpp>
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

// Часы игры (M13d, gameplay/day_time.hpp): день (с 1), минута суток (0–1439), доля минуты в единицах хода
// (clockUnitsPerMinute), идут ли и скорость в процентах (100 — по длине суток проекта).
struct GameClock {
    int day = 1;
    int minute = 9 * 60;
    int units = 0;
    bool running = true;
    int speed = 100;

    [[nodiscard]] int hour() const noexcept { return minute / 60; }
    friend bool operator==(const GameClock&, const GameClock&) = default;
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

    // Имя персонажа, заданное игроком (команда «Ввод имени», M16a); nullptr — имя из базы данных (actorDisplayName).
    [[nodiscard]] const std::string* actorName(int id) const noexcept;
    // Записать имя персонажа; пустое — снова имя из базы данных. Не меняет revision(): страницы событий от имён не
    // зависят.
    void setActorName(int id, std::string name);
    [[nodiscard]] const std::map<int, std::string>& actorNames() const noexcept { return m_actorNames; }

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
    // Часы игры (M13d). Не меняют revision(): страницы зависят от времени через переменную часа (day_time.hpp).
    [[nodiscard]] const GameClock& clock() const noexcept { return m_clock; }
    void setClock(const GameClock& clock) noexcept { m_clock = clock; }

    // События шины об изменении золота, вещей, переключателей и переменных (gameplay/events.hpp) — в очередь до
    // конца кадра. Включает плеер у состояния игры; копия состояния (снимок для сохранения, разбор в фоне) их не
    // публикует, присваивание не меняет у состояния, в которое присваивают.
    void setPublishEvents(bool enabled) noexcept { m_publish.on = enabled; }
    [[nodiscard]] bool publishesEvents() const noexcept { return m_publish.on; }

private:
    struct PublishFlag {
        bool on = false;
        PublishFlag() = default;
        PublishFlag(const PublishFlag&) noexcept {}
        PublishFlag& operator=(const PublishFlag&) noexcept { return *this; }
        ~PublishFlag() = default;
    };

    std::map<int, bool> m_switches;
    std::map<int, int> m_variables;
    std::set<SelfSwitchKey, std::less<>> m_selfSwitches; // включённые
    int m_gold = 0;
    // Инвентарь по видам (предметы, оружие, экипировка, аксессуары): ID → количество.
    std::array<std::map<int, int>, data::kItemKindCount> m_inventory;
    std::vector<int> m_party;
    std::map<int, ActorState> m_actors;
    std::map<int, std::string> m_actorNames; // имена, заданные игроком (M16a)
    bool m_menuEnabled = true;
    bool m_saveEnabled = true;
    std::uint64_t m_playFrames = 0;
    std::uint64_t m_steps = 0;
    int m_battleCount = 0;
    GameClock m_clock;
    std::uint64_t m_revision = 0;
    PublishFlag m_publish;
};

// Имя персонажа для показа (M16a): заданное игроком (GameState::actorName) — как есть, иначе имя из базы данных через
// translate (ключ строки или текст → текст); персонажа нет в базе — "#id".
template <typename Translate>
[[nodiscard]] std::string actorDisplayName(const GameState& state, const data::Database& db, int id,
                                           const Translate& translate) {
    if (const std::string* own = state.actorName(id)) {
        return *own;
    }
    if (const data::ActorDef* def = db.actor(id)) {
        return translate(def->name);
    }
    return "#" + std::to_string(id);
}

// Методы для плагинов (state.* в JavaScript, шаг M12e): имя, разрешение, уровень API, описание для списка API.
RCCFRG_REFLECT(GameState,
               RCCFRG_METHOD(switchValue, core::name("getSwitch"), core::idArg(), core::since(1),
                             core::hint("переключатель")),
               RCCFRG_METHOD(setSwitch, core::idArg(), core::permission("state"), core::since(1),
                             core::hint("включить или выключить переключатель")),
               RCCFRG_METHOD(variable, core::name("getVariable"), core::idArg(), core::since(1),
                             core::hint("переменная")),
               RCCFRG_METHOD(setVariable, core::idArg(), core::permission("state"), core::since(1),
                             core::hint("записать переменную")),
               RCCFRG_METHOD(gold, core::since(1), core::hint("золото партии")))

} // namespace rccfrg::gameplay
