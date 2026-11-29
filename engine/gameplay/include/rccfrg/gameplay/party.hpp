#pragma once

#include <rccfrg/data/database.hpp>
#include <rccfrg/data/event.hpp>
#include <rccfrg/gameplay/game_state.hpp>

namespace rccfrg::gameplay {

// Правила партии (4.5) поверх GameState и определений из БД: новая игра, вход и выход из
// партии, опыт и уровни, итоговые параметры (кривая класса + снаряжение), золото и инвентарь.
// Ничего не хранит сам — лёгкая обёртка, её можно создавать на месте.
//
// Персонажа нет в БД — команда пропускается (с предупреждением в логе), игра не падает.
class Party {
public:
    Party(GameState& state, const data::Database& database) noexcept : m_state(state), m_db(database) {}

    // Начало игры: начальная партия и золото из system.json, персонажи — как в начале.
    void setupNewGame();

    // Экземпляр персонажа «как в начале игры»: начальный уровень и снаряжение, полные HP и MP.
    // false — персонажа нет в БД.
    bool initializeActor(int actorId);
    // Ввести в партию (в конец). Экземпляра ещё нет или initialize — создаётся как в начале.
    // false — персонажа нет в БД или он уже в партии.
    bool add(int actorId, bool initialize = false);
    // false — его и не было в партии. Экземпляр (уровень, снаряжение) сохраняется.
    bool remove(int actorId);

    void changeGold(int delta);
    void changeItems(data::ItemKind kind, int id, int delta);

    // actorId — ID персонажа или data::kWholeParty. Опыт двигает уровень и наоборот.
    void changeExp(int actorId, int delta);
    void changeLevel(int actorId, int delta);
    void recoverAll(int actorId);

    // Итоговый параметр: кривая класса на текущем уровне + снаряжение. Макс. HP не меньше 1,
    // остальные — не меньше 0.
    [[nodiscard]] int param(const ActorState& actor, data::Param param) const;
    [[nodiscard]] data::ParamArray params(const ActorState& actor) const;
    [[nodiscard]] int maxHp(const ActorState& actor) const { return param(actor, data::Param::MaxHp); }
    [[nodiscard]] int maxMp(const ActorState& actor) const { return param(actor, data::Param::MaxMp); }
    // Сколько опыта нужно до следующего уровня (0 — уровень максимальный).
    [[nodiscard]] int expToNext(const ActorState& actor) const;

    [[nodiscard]] const data::Database& database() const noexcept { return m_db; }

private:
    // Применить f к персонажу actorId или ко всем в партии.
    template <typename F>
    void forEach(int actorId, F f);
    void setLevelFromExp(ActorState& actor, const data::ActorDef& def, const data::ClassDef& classDef);
    void clampHpMp(ActorState& actor) const;

    GameState& m_state;
    const data::Database& m_db;
};

} // namespace rccfrg::gameplay
