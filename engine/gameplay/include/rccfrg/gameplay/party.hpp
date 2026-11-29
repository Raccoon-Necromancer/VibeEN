#pragma once

#include <rccfrg/data/database.hpp>
#include <rccfrg/data/event.hpp>
#include <rccfrg/gameplay/game_state.hpp>

#include <cstddef>
#include <string_view>
#include <vector>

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

    // --- снаряжение (экран снаряжения) ---
    // Может ли персонаж носить вещь: класс подходит и у вещи есть такой слот в system.json.
    [[nodiscard]] bool canEquip(const ActorState& actor, const data::EquipmentDef& equipment) const;
    // Надеть вещь из инвентаря в слот (equipmentId 0 — снять). Снятое возвращается в инвентарь,
    // HP и MP зажимаются в новые максимумы. false — персонажа нет в партии, слота нет, вещи нет
    // в инвентаре или она не подходит; тогда ничего не меняется.
    bool equip(int actorId, std::string_view slot, int equipmentId);
    // Параметры, если бы в слоте была вещь equipmentId (0 — пусто): сравнение на экране снаряжения.
    [[nodiscard]] data::ParamArray paramsWith(const ActorState& actor, std::string_view slot, int equipmentId) const;

    // Поменять местами персонажей партии на позициях a и b (экран «Порядок»).
    bool swap(std::size_t a, std::size_t b);

    // --- предметы ---
    // Предмет можно использовать из меню: "occasion" — "always" или "menu".
    [[nodiscard]] static bool usableInMenu(const data::ItemDef& item) noexcept;
    // Что-то изменится, если применить предмет к персонажу (kWholeParty — хоть к одному из партии):
    // HP или MP не полные, или эффект вызывает общее событие.
    [[nodiscard]] bool hasEffect(const data::ItemDef& item, int actorId) const;
    // Использовать предмет из инвентаря на персонажа (для "scope": "party" и "none" — на всех).
    // Расходуемый тратится. Общие события эффектов добавляются в commonEvents — их выполняет карта.
    // false — предмета нет, его нельзя использовать в меню или он ничего не изменит.
    bool useItem(int itemId, int actorId, std::vector<int>* commonEvents = nullptr);

    // --- магазин ---
    // Цена товара: из команды или из БД; -1 — такого предмета нет в БД.
    [[nodiscard]] int buyPrice(const data::ShopGood& good) const;
    // Цена продажи: половина цены в БД (вниз); 0 — не продаётся.
    [[nodiscard]] int sellPrice(data::ItemKind kind, int id) const;
    // Сколько можно купить по цене price: хватает золота и есть место в инвентаре.
    [[nodiscard]] int maxBuy(data::ItemKind kind, int id, int price) const;
    // Купить count штук по цене price. false — денег или места не хватает.
    bool buy(data::ItemKind kind, int id, int count, int price);
    // Продать count штук из инвентаря (надетое не продаётся). false — столько нет или не продаётся.
    bool sell(data::ItemKind kind, int id, int count);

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
