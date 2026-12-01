#pragma once

#include <rccfrg/core/random.hpp>
#include <rccfrg/data/database.hpp>
#include <rccfrg/data/event.hpp>
#include <rccfrg/gameplay/game_state.hpp>
#include <rccfrg/gameplay/traits.hpp>

#include <cstddef>
#include <cstdint>
#include <utility>
#include <string_view>
#include <vector>

namespace rccfrg::gameplay {

class FormulaEngine;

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

    // actorId — ID персонажа или data::kWholeParty. Опыт двигает уровень и наоборот; на новом
    // уровне персонаж изучает навыки класса ("learnings").
    void changeExp(int actorId, int delta);
    void changeLevel(int actorId, int delta);
    // Полные HP и MP, все состояния снимаются (в том числе «Без сил»).
    void recoverAll(int actorId);
    // Изменить HP (команда "change-hp"). Персонажей «Без сил» не трогает; урон без canKnockOut
    // оставляет хотя бы 1 HP.
    void changeHp(int actorId, int delta, bool canKnockOut);

    // --- состояния (4.5; решение 1 M4b — «Без сил») ---
    // Наложить состояние (команда, эффект): не накладывается при иммунитете ("state-resist") и на
    // персонажа «Без сил». Состояние «Без сил» из system.json ставит HP 0 и снимает остальные.
    // true — хоть кому-то наложено.
    bool addState(int actorId, int stateId);
    // Снять состояние; снятие «Без сил» поднимает с 1 HP. true — хоть с кого-то снято.
    bool removeState(int actorId, int stateId);
    bool addState(ActorState& actor, int stateId) const;
    bool removeState(ActorState& actor, int stateId) const;
    // HP стало 0 — «Без сил» (если оно задано в system.json); снятое «Без сил» — хотя бы 1 HP.
    void refreshKnockout(ActorState& actor) const;
    [[nodiscard]] static bool knockedOut(const ActorState& actor) noexcept { return actor.hp <= 0; }

    // Шаг героя по карте: состояния со снятием по шагам считают шаги, раз в 20 шагов — урон или
    // лечение «каждый ход» (яд; решение 2 M4b — без slipDeathOnMap не ниже 1 HP).
    struct MapStep {
        bool slip = false;                 // кто-то получил урон «каждый ход» — вспышка экрана
        std::vector<std::pair<int, int>> removed; // (персонаж, состояние), снятые по шагам
    };
    static constexpr std::uint64_t kSlipSteps = 20;
    MapStep onMapStep();
    // Конец боя: снять состояния с "removeAtBattleEnd".
    void onBattleEnd();

    // --- навыки ---
    // После загрузки сохранения: свои навыки персонажей и навыки класса до текущего уровня
    // (сохранения до M4b навыков не хранят; повторно ничего не добавляется).
    void restoreSkills();
    // Изучить навык (без повторов). false — уже знает или навыка нет.
    bool learnSkill(ActorState& actor, int skillId) const;
    // После загрузки сохранения до M5d (снаряжение одним файлом): вид надетого — по виду слота, вещи
    // старого инвентаря legacy (ID → количество) — по ID в оружии, затем экипировке, затем аксессуарах.
    void restoreEquipmentKinds(const std::map<int, int>& legacy);
    // Горячая перезагрузка (решение 4 плана M6e): сверить состояние с новой базой данных. Персонажи,
    // вещи инвентаря и надетое, навыки и состояния, которых больше нет, убираются (каждое — строкой в
    // лог); новые навыки класса до текущего уровня изучаются; HP и MP — не больше новых наибольших.
    // Сколько убрано.
    int reconcile();

    // Особенности персонажа: сам, класс, снаряжение, наборы, состояния.
    [[nodiscard]] TraitSet traits(const ActorState& actor) const;

    // Итоговый параметр: (кривая класса на текущем уровне + снаряжение + бонусы наборов + рост) ×
    // множители особенностей. Макс. HP не меньше 1, остальные — не меньше 0.
    [[nodiscard]] int param(const ActorState& actor, data::Param param) const;
    [[nodiscard]] data::ParamArray params(const ActorState& actor) const;
    [[nodiscard]] int maxHp(const ActorState& actor) const { return param(actor, data::Param::MaxHp); }
    [[nodiscard]] int maxMp(const ActorState& actor) const { return param(actor, data::Param::MaxMp); }
    // Сколько опыта нужно до следующего уровня (0 — уровень максимальный).
    [[nodiscard]] int expToNext(const ActorState& actor) const;

    // --- снаряжение (экран снаряжения) ---
    // Может ли персонаж носить вещь: класс подходит, у вещи есть такой слот в system.json и он того
    // же вида (оружие, экипировка, аксессуар).
    [[nodiscard]] bool canEquip(const ActorState& actor, const data::EquipmentDef& equipment) const;
    // Надеть вещь из инвентаря в слот (equipmentId 0 — снять; вид вещи — вид слота). Снятое
    // возвращается в инвентарь, HP и MP зажимаются в новые максимумы. false — персонажа нет в
    // партии, слота нет, вещи нет в инвентаре или она не подходит; тогда ничего не меняется.
    bool equip(int actorId, std::string_view slot, int equipmentId);
    // Параметры, если бы в слоте была вещь equipmentId (0 — пусто): сравнение на экране снаряжения
    // (с бонусами наборов).
    [[nodiscard]] data::ParamArray paramsWith(const ActorState& actor, std::string_view slot, int equipmentId) const;

    // --- наборы (решение 3 плана M5d) ---
    struct SetProgress {
        const data::SetDef* set = nullptr;
        int worn = 0;  // сколько вещей набора надето
        int total = 0; // сколько вещей в наборе
        [[nodiscard]] bool complete() const noexcept { return total > 0 && worn == total; }
    };
    // Наборы, из которых на персонаже надета хоть одна вещь (по порядку sets.json).
    [[nodiscard]] std::vector<SetProgress> sets(const ActorState& actor) const;
    // Набор вещи item и сколько его вещей надето на персонаже; set == nullptr — вещь не из набора.
    [[nodiscard]] SetProgress setProgress(const ActorState& actor, data::ItemRef item) const;

    // Поменять местами персонажей партии на позициях a и b (экран «Порядок»).
    bool swap(std::size_t a, std::size_t b);

    // --- предметы ---
    // Предмет можно использовать из меню: "occasion" — "always" или "menu".
    [[nodiscard]] static bool usableInMenu(const data::ItemDef& item) noexcept;
    // Что-то изменится, если применить предмет к персонажу (kWholeParty — хоть к одному из партии;
    // "actor" — только к живому, "dead-actor" — только к «Без сил»):
    // HP или MP не полные (и персонаж не «Без сил»), состояние можно наложить или снять, рост,
    // новый навык, или эффект вызывает общее событие. Усиления вне боя ничего не делают.
    [[nodiscard]] bool hasEffect(const data::ItemDef& item, int actorId) const;
    // Использовать предмет из инвентаря на персонажа (для "scope": "party" и "none" — на всех).
    // Расходуемый тратится. Общие события эффектов добавляются в commonEvents — их выполняет карта.
    // false — предмета нет, его нельзя использовать в меню или он ничего не изменит.
    bool useItem(int itemId, int actorId, std::vector<int>* commonEvents = nullptr);

    // --- навыки в меню (вне боя) ---
    // Навык можно применить из меню: "occasion" — "always" или "menu", на своих ("ally",
    // "dead-ally", "all-allies", "user") или ни на кого ("none" — только эффекты вроде общего события).
    [[nodiscard]] static bool usableInMenu(const data::SkillDef& skill) noexcept;
    // Сейчас можно: персонаж знает навык, не «Без сил», MP хватает, навык годится для меню.
    [[nodiscard]] bool canUseSkill(int userId, int skillId) const;
    // Что-то изменится, если user применит навык к target (kWholeParty — хоть к одному из партии):
    // лечение HP или MP — у живого с неполными HP или MP, эффекты — как у предметов. На одного:
    // "ally" — только живой, "dead-ally" — только «Без сил» (подъём на живых не действует).
    [[nodiscard]] bool skillHasEffect(int userId, const data::SkillDef& skill, int targetId) const;
    // Применить навык: MP тратятся, лечение по формуле (как в бою, с разбросом; formulas == nullptr —
    // 0), затем эффекты. Цель — targetId для "ally" и "dead-ally", вся партия для "all-allies", сам для
    // "user".
    // Общие события эффектов — в commonEvents. false — нельзя или ничего не изменится; тогда ничего
    // не меняется.
    bool useSkill(int userId, int skillId, int targetId, FormulaEngine* formulas, core::Random& random,
                  std::vector<int>* commonEvents = nullptr);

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
    void learnClassSkills(ActorState& actor, const data::ClassDef& classDef) const;
    void clampHpMp(ActorState& actor) const;
    // Применимо ли действие эффекта к персонажу и применить его.
    [[nodiscard]] bool effectApplies(const ActorState& actor, const data::ItemEffect& effect) const;
    void applyEffect(ActorState& actor, const data::ItemEffect& effect) const;

    GameState& m_state;
    const data::Database& m_db;
};

} // namespace rccfrg::gameplay
