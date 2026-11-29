#pragma once

#include <rccfrg/data/event.hpp>
#include <rccfrg/data/load_result.hpp>

#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace rccfrg::data {

class ProjectPaths;

// База данных игры (docs/architecture/12-data.md, 12.2): по файлу на раздел в data/database/.
// Записи — массив объектов со стабильным числовым "id" (1…9999), тексты — ключи "str:".
// Ссылки между разделами проверяет validateDatabase(). Формулы урона навыков (4.4) — текст
// выражения JavaScript: компилирует их Логика (gameplay::compileDatabaseFormulas) при загрузке.

inline constexpr int kMaxRecordId = 9999;
// Больше уровня персонаж не растёт, сколько бы опыта ни набрал.
inline constexpr int kMaxLevel = 99;
// Сколько одного предмета или снаряжения помещается в инвентарь.
inline constexpr int kMaxItemCount = 99;
inline constexpr int kMaxGold = 99'999'999;

// Базовые параметры (4.5). Имена в JSON — в скобках.
enum class Param : std::uint8_t {
    MaxHp,        // "maxHp"
    MaxMp,        // "maxMp"
    Attack,       // "attack"
    Defense,      // "defense"
    MagicAttack,  // "magicAttack"
    MagicDefense, // "magicDefense"
    Agility,      // "agility"
    Luck,         // "luck"
    Count
};

inline constexpr std::size_t kParamCount = static_cast<std::size_t>(Param::Count);
using ParamArray = std::array<int, kParamCount>;

[[nodiscard]] std::string_view paramKey(Param param) noexcept;
[[nodiscard]] std::optional<Param> paramByKey(std::string_view key) noexcept;

// Кривая «база + рост × (уровень − 1)», с округлением: на 1-м уровне — база.
//   { "base": 120, "growth": 18.5 }
struct Curve {
    int base = 0;
    double growth = 0.0;

    [[nodiscard]] int at(int level) const noexcept;
};

// Класс (classes.json):
//
//   { "format": "rccfrg.classes", "version": 1,
//     "classes": [ { "id": 1, "name": "str:class.wanderer",
//                    "exp": { "base": 30, "growth": 20 },
//                    "params": { "maxHp": { "base": 120, "growth": 18 }, "maxMp": { … }, "attack": { … },
//                                "defense": { … }, "magicAttack": { … }, "magicDefense": { … },
//                                "agility": { … }, "luck": { … } } } ] }
//
// "exp" — сколько опыта нужно с уровня L на L + 1: base + growth × (L − 1). Все восемь
// параметров обязательны.
struct ClassDef {
    int id = 0;
    std::string name;
    Curve exp;
    std::array<Curve, kParamCount> params{};

    // Сколько опыта нужно набрать всего, чтобы оказаться на уровне level (на 1-м — 0).
    [[nodiscard]] int expForLevel(int level) const noexcept;
    // Параметр на уровне level без снаряжения.
    [[nodiscard]] int param(Param param, int level) const noexcept;
};

// Персонаж (actors.json):
//
//   { "format": "rccfrg.actors", "version": 1,
//     "actors": [ { "id": 1, "name": "str:actor.hero", "class": 1, "level": 1, "maxLevel": 99,
//                   "sheet": "hero", "portrait": "assets/portraits/hero.png",
//                   "equipment": { "weapon": 1 }, "skills": [3] } ] }
//
// "sheet" — лист персонажа (assets/characters/<sheet>), "portrait" — путь от корня проекта,
// оба необязательны. "equipment" — начальное снаряжение по слотам из system.json. "skills" —
// навыки персонажа в бою (skills.json; навыки класса по уровням — в M4b).
struct ActorDef {
    int id = 0;
    std::string name;
    int classId = 0;
    int initialLevel = 1;
    int maxLevel = kMaxLevel;
    std::string sheet;
    std::string portrait;
    std::map<std::string, int, std::less<>> equipment; // слот → ID снаряжения
    std::vector<int> skills;
};

// Когда предмет можно использовать.
enum class ItemOccasion : std::uint8_t { Always, Menu, Battle, Never };
// На кого действует предмет: на одного персонажа, на всю партию или ни на кого (например,
// только вызывает общее событие).
enum class ItemScope : std::uint8_t { Actor, Party, None };

enum class EffectType : std::uint8_t { RecoverHp, RecoverMp, CommonEvent };

// Эффект предмета:
//   { "type": "recover-hp", "value": 50 }      восстановить 50 HP
//   { "type": "recover-mp", "percent": 30 }    восстановить 30 % макс. MP
//   { "type": "common-event", "id": 2 }        вызвать общее событие после использования
// У восстановления можно задать и "value", и "percent" — они складываются.
struct ItemEffect {
    EffectType type = EffectType::RecoverHp;
    int value = 0;
    int percent = 0;
    int commonEvent = 0;
};

// Предмет (items.json):
//
//   { "format": "rccfrg.items", "version": 1,
//     "items": [ { "id": 1, "name": "str:item.carrot", "description": "str:item.carrot.desc", "icon": 4,
//                  "price": 20, "consumable": true, "occasion": "always", "scope": "actor",
//                  "effects": [ { "type": "recover-hp", "value": 50 } ] } ] }
//
// "icon" — номер иконки в листе иконок (M3b), -1 — без иконки. "price" 0 — не продаётся.
// По умолчанию: расходуемый, "occasion": "always", "scope": "actor".
struct ItemDef {
    int id = 0;
    std::string name;
    std::string description;
    int icon = -1;
    int price = 0;
    bool consumable = true;
    ItemOccasion occasion = ItemOccasion::Always;
    ItemScope scope = ItemScope::Actor;
    std::vector<ItemEffect> effects;
};

// Снаряжение (equipment.json) — единая категория со слотами (4.5):
//
//   { "format": "rccfrg.equipment", "version": 1,
//     "equipment": [ { "id": 1, "name": "str:equip.wooden_sword", "description": "…", "icon": 8,
//                      "price": 40, "slot": "weapon", "params": { "attack": 4, "agility": -1 },
//                      "classes": [1, 2] } ] }
//
// "params" — прибавки к параметрам (могут быть отрицательными). "classes" — какие классы могут
// носить; без поля — все.
struct EquipmentDef {
    int id = 0;
    std::string name;
    std::string description;
    int icon = -1;
    int price = 0;
    std::string slot;
    ParamArray params{};
    std::vector<int> classes;

    [[nodiscard]] bool allowedFor(int classId) const noexcept;
};

// --- бой (4.6): навыки, враги, группы врагов, настройки боя ---

// На кого действует навык.
enum class SkillScope : std::uint8_t {
    Enemy,      // "enemy" — один противник (для врага — один из партии)
    AllEnemies, // "all-enemies"
    Ally,       // "ally" — один союзник
    AllAllies,  // "all-allies"
    User,       // "user" — сам
    None        // "none" — ни на кого (только сообщение)
};

// Что делает формула навыка.
enum class DamageType : std::uint8_t {
    None,      // "none" — без формулы
    HpDamage,  // "hp-damage"
    HpRecover, // "hp-recover"
    MpDamage,  // "mp-damage"
    MpRecover  // "mp-recover"
};

// Как проверяется попадание: "certain" — всегда, "physical" — меткость и уклонение (M4b — особенности),
// "magical" — без уклонения.
enum class HitType : std::uint8_t { Certain, Physical, Magical };

// "damage": { "type": "hp-damage", "formula": "user.atk * 4 - target.def * 2", "variance": 20,
//             "critical": true }
// Формула — выражение JavaScript (4.4): имена параметров бойцов — из таблицы "battle.params"
// в system.json (user.atk, target.def…), vars[N] — переменная игры, Math.* — математика.
// "variance" — разброс в процентах (0…100), "critical" — может ли быть критический удар.
struct SkillDamage {
    DamageType type = DamageType::None;
    std::string formula;
    int variance = 20;
    bool critical = false;
};

// Навык (skills.json):
//
//   { "format": "rccfrg.skills", "version": 1,
//     "skills": [ { "id": 1, "name": "str:skill.attack", "description": "…", "icon": 12, "mpCost": 0,
//                   "scope": "enemy", "hitType": "physical", "successRate": 95, "occasion": "battle",
//                   "damage": { … }, "effects": [ … как у предметов … ],
//                   "message": "str:skill.attack.message" } ] }
//
// "message" — строка журнала боя, когда навык применяют: {user} — кто, {skill} — название навыка;
// без неё — «{user}: {skill}!». По умолчанию: "scope": "enemy", "hitType": "certain",
// "successRate": 100, "occasion": "battle".
struct SkillDef {
    int id = 0;
    std::string name;
    std::string description;
    int icon = -1;
    int mpCost = 0;
    SkillScope scope = SkillScope::Enemy;
    HitType hitType = HitType::Certain;
    int successRate = 100;
    ItemOccasion occasion = ItemOccasion::Battle;
    SkillDamage damage;
    std::vector<ItemEffect> effects;
    std::string message;

    // Навык действует на противников (иначе — на своих или ни на кого).
    [[nodiscard]] bool targetsOpponents() const noexcept {
        return scope == SkillScope::Enemy || scope == SkillScope::AllEnemies;
    }
    // Цель выбирают (один противник или один союзник).
    [[nodiscard]] bool needsTarget() const noexcept { return scope == SkillScope::Enemy || scope == SkillScope::Ally; }
};

// Добыча врага: { "item": 1, "chance": 50 } или { "equipment": 2, "chance": 10 } — шанс в процентах.
struct EnemyDrop {
    ItemKind kind = ItemKind::Item;
    int id = 0;
    int chance = 100;
};

// Действие врага: { "skill": 3, "weight": 5 } — навык и вес (1…100) при случайном выборе (ИИ, модуль 8).
// Условия действий — в M4b.
struct EnemyAction {
    int skill = 0;
    int weight = 5;
};

// Враг (enemies.json):
//
//   { "format": "rccfrg.enemies", "version": 1,
//     "enemies": [ { "id": 1, "name": "str:enemy.slime", "image": "assets/enemies/slime.png", "level": 1,
//                    "params": { "maxHp": 40, "maxMp": 0, "attack": 12, "defense": 6, "magicAttack": 5,
//                                "magicDefense": 5, "agility": 8, "luck": 5 },
//                    "exp": 12, "gold": 8, "drops": [ { "item": 1, "chance": 50 } ],
//                    "actions": [ { "skill": 1, "weight": 5 } ] } ] }
//
// Параметры — числа (кривых у врагов нет), все восемь обязательны. Без "actions" враг только
// атакует (навык "battle.attackSkill").
struct EnemyDef {
    int id = 0;
    std::string name;
    std::string image; // путь от корня проекта; пусто — без изображения
    int level = 1;
    ParamArray params{};
    int exp = 0;
    int gold = 0;
    std::vector<EnemyDrop> drops;
    std::vector<EnemyAction> actions;

    [[nodiscard]] int param(Param which) const noexcept { return params[static_cast<std::size_t>(which)]; }
};

// Враг в группе: "x" — середина изображения в долях ширины поля боя (0…1), "y" — нижний край
// изображения в долях высоты поля над окном статуса (0…1; без поля — 0.85).
struct TroopMember {
    int enemy = 0;
    double x = 0.5;
    double y = 0.85;
};

// Группа врагов (troops.json):
//
//   { "format": "rccfrg.troops", "version": 1,
//     "troops": [ { "id": 1, "name": "str:troop.slime", "background": "assets/battlebacks/meadow.png",
//                   "members": [ { "enemy": 1, "x": 0.5 } ] } ] }
//
// "background" — фон боя (без поля — "battle.background" из system.json). Боевые события — в M4b.
struct TroopDef {
    int id = 0;
    std::string name;
    std::string background;
    std::vector<TroopMember> members;
};

// Вид боя (решение 1 плана M4): как бой показан. Логика у видов общая.
enum class BattleView : std::uint8_t {
    Front // "front" — вид спереди: враги на фоне, партия — окно статуса снизу
};

// Порядок ходов (решение 2 плана M4).
enum class TurnOrder : std::uint8_t {
    D20 // "d20" — бросок d20 один раз за бой, ничьи — «камень, ножницы, бумага»
};

// Характеристика бойца, привязанная к имени в формулах.
enum class FormulaStat : std::uint8_t {
    MaxHp, MaxMp, Attack, Defense, MagicAttack, MagicDefense, Agility, Luck, // как Param
    Hp,
    Mp,
    Level
};

// Имя в формулах: { "key": "atk", "stat": "attack", "name": "str:param.attack" }. "key" — латинские
// буквы, цифры и «_», не с цифры; "name" — подпись для редактора (необязательно). Редактор
// переименовывает ключи и меняет привязку, движок имён не знает.
struct FormulaParam {
    std::string key;
    FormulaStat stat = FormulaStat::Attack;
    std::string name;
};

// Настройки боя — поле "battle" в system.json:
//
//   "battle": { "view": "front", "turnOrder": "d20", "attackSkill": 1, "criticalRate": 5,
//               "background": "assets/battlebacks/meadow.png",
//               "params": [ { "key": "atk", "stat": "attack" }, … ] }
//
// "attackSkill" — навык команды «Атака» (и действие врага по умолчанию). "criticalRate" — шанс
// критического удара в процентах (урон ×2). Без "params" — таблица по умолчанию:
// mhp, mmp, atk, def, mat, mdf, agi, luk (параметры), hp, mp, level.
struct BattleSystemDef {
    BattleView view = BattleView::Front;
    TurnOrder turnOrder = TurnOrder::D20;
    int attackSkill = 1;
    int criticalRate = 5;
    std::string background;
    std::vector<FormulaParam> params;
};

[[nodiscard]] std::string_view formulaStatKey(FormulaStat stat) noexcept;
[[nodiscard]] std::optional<FormulaStat> formulaStatByKey(std::string_view key) noexcept;
// Таблица имён по умолчанию (см. BattleSystemDef).
[[nodiscard]] std::vector<FormulaParam> defaultFormulaParams();


struct EquipSlotDef {
    std::string id; // латинские буквы, цифры, «-» и «_»
    std::string name;
};

// Система (system.json):
//
//   { "format": "rccfrg.system", "version": 1,
//     "party": [1], "gold": 0, "currency": "str:term.currency",
//     "equipSlots": [ { "id": "weapon", "name": "str:slot.weapon" }, { "id": "head", "name": "…" } ],
//     "sounds": { "buy": "assets/audio/sounds/buy.ogg", "use": "…", "equip": "…", "error": "…" },
//     "icons": { "image": "assets/system/icons.png", "size": 64 },
//     "saveSlots": 8, "saveInMenu": true, "battle": { … см. BattleSystemDef … } }
//
// "party" — начальная партия по порядку, "gold" — начальное золото. "icons" — лист иконок
// предметов и снаряжения: квадратные клетки "size" пикселей слева направо, сверху вниз, номер
// клетки — поле "icon" записи. Все поля необязательны.
struct IconSheetDef {
    std::string image; // пусто — иконок нет
    int size = 64;
};

struct SystemDef {
    std::vector<int> party;
    int gold = 0;
    std::string currency;
    std::vector<EquipSlotDef> equipSlots;
    struct Sounds {
        std::string buy;
        std::string use;
        std::string equip;
        std::string error;
    } sounds;
    IconSheetDef icons;
    // Сохранения: число слотов (кроме автосохранения) и пункт «Сохранить» в главном меню.
    int saveSlots = 8;
    bool saveInMenu = true;
    BattleSystemDef battle;

    [[nodiscard]] const EquipSlotDef* slot(std::string_view id) const noexcept;
};

// Имена переменных и переключателей (names.json):
//
//   { "format": "rccfrg.names", "version": 1,
//     "variables": { "1": "garden_answer", "2": "neighbor_talks" }, "switches": { "1": "clock" } }
//
// Имя — латинские буквы, цифры и «_», не с цифры. В командах событий вместо числового ID можно
// писать имя ("id": "garden_answer"), в разметке — {var:garden_answer}.
struct NameTable {
    std::map<int, std::string> variables;
    std::map<int, std::string> switches;

    [[nodiscard]] std::optional<int> variableId(std::string_view name) const noexcept;
    [[nodiscard]] std::optional<int> switchId(std::string_view name) const noexcept;
    [[nodiscard]] bool empty() const noexcept { return variables.empty() && switches.empty(); }
};

// Вся база данных. Раздела нет (файла нет) — он пустой.
struct Database {
    std::vector<ActorDef> actors;
    std::vector<ClassDef> classes;
    std::vector<ItemDef> items;
    std::vector<EquipmentDef> equipment;
    std::vector<SkillDef> skills;
    std::vector<EnemyDef> enemies;
    std::vector<TroopDef> troops;
    SystemDef system;
    NameTable names;

    [[nodiscard]] const ActorDef* actor(int id) const noexcept;
    [[nodiscard]] const ClassDef* classDef(int id) const noexcept;
    [[nodiscard]] const ItemDef* item(int id) const noexcept;
    [[nodiscard]] const EquipmentDef* equipmentDef(int id) const noexcept;
    [[nodiscard]] const SkillDef* skill(int id) const noexcept;
    [[nodiscard]] const EnemyDef* enemy(int id) const noexcept;
    [[nodiscard]] const TroopDef* troop(int id) const noexcept;
};

[[nodiscard]] LoadResult<std::vector<ActorDef>> parseActors(std::span<const std::uint8_t> bytes,
                                                            std::string_view sourceName);
[[nodiscard]] LoadResult<std::vector<ClassDef>> parseClasses(std::span<const std::uint8_t> bytes,
                                                             std::string_view sourceName);
[[nodiscard]] LoadResult<std::vector<ItemDef>> parseItems(std::span<const std::uint8_t> bytes,
                                                          std::string_view sourceName);
[[nodiscard]] LoadResult<std::vector<EquipmentDef>> parseEquipment(std::span<const std::uint8_t> bytes,
                                                                   std::string_view sourceName);
[[nodiscard]] LoadResult<std::vector<SkillDef>> parseSkills(std::span<const std::uint8_t> bytes,
                                                           std::string_view sourceName);
[[nodiscard]] LoadResult<std::vector<EnemyDef>> parseEnemies(std::span<const std::uint8_t> bytes,
                                                            std::string_view sourceName);
[[nodiscard]] LoadResult<std::vector<TroopDef>> parseTroops(std::span<const std::uint8_t> bytes,
                                                           std::string_view sourceName);
[[nodiscard]] LoadResult<SystemDef> parseSystem(std::span<const std::uint8_t> bytes, std::string_view sourceName);
[[nodiscard]] LoadResult<NameTable> parseNames(std::span<const std::uint8_t> bytes, std::string_view sourceName);

// Имена файлов разделов — для сообщений об ошибках проверки ссылок.
struct DatabaseSources {
    std::string actors = "actors.json";
    std::string classes = "classes.json";
    std::string items = "items.json";
    std::string equipment = "equipment.json";
    std::string system = "system.json";
    std::string skills = "skills.json";
    std::string enemies = "enemies.json";
    std::string troops = "troops.json";
};

// Проверить ссылки между разделами: класс персонажа, начальное снаряжение (есть, подходит к слоту
// и классу), слоты снаряжения, начальная партия, уровни, навыки персонажей и врагов, добыча,
// враги в группах, навык атаки. Пустая строка — всё в порядке; иначе
// «файл: поле «путь»: что не так».
[[nodiscard]] std::string validateDatabase(const Database& database, const DatabaseSources& sources = {});

// Загрузить разделы из data/database/ (отсутствующий файл — пустой раздел) и проверить ссылки.
[[nodiscard]] LoadResult<Database> loadDatabase(const ProjectPaths& paths);

} // namespace rccfrg::data
