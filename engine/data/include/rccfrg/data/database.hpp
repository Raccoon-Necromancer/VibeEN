#pragma once

#include <rccfrg/data/animation.hpp>
#include <rccfrg/data/event.hpp>
#include <rccfrg/data/load_result.hpp>
#include <rccfrg/data/particles.hpp>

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
// Наибольший номер иконки: лист 2048×2048 с клетками 8 px — 65 536 иконок (план M9).
inline constexpr int kMaxIcon = 65535;
// Больше уровня персонаж не растёт, сколько бы опыта ни набрал.
inline constexpr int kMaxLevel = 99;
// Сколько одного предмета или снаряжения помещается в инвентарь.
inline constexpr int kMaxItemCount = 99;
inline constexpr int kMaxGold = 99'999'999;

// Базовые параметры (4.5). Имена в JSON — в скобках.
enum class Param : std::uint8_t {
    MaxHp, // "maxHp"
    MaxMp, // "maxMp"
    Attack, // "attack"
    Defense, // "defense"
    MagicAttack, // "magicAttack"
    MagicDefense, // "magicDefense"
    Agility, // "agility"
    Luck, // "luck"
    Count
};

inline constexpr std::size_t kParamCount = static_cast<std::size_t>(Param::Count);
using ParamArray = std::array<int, kParamCount>;

[[nodiscard]] std::string_view paramKey(Param param) noexcept;
[[nodiscard]] std::optional<Param> paramByKey(std::string_view key) noexcept;

// Особенность (trait, 4.5) — модификатор, который дают персонаж, класс, снаряжение, состояние или
// враг; итог собирается со всех источников бойца:
//   { "type": "param-rate", "param": "attack", "percent": 120 }    параметр × 120 %
//   { "type": "element-rate", "element": "nature", "percent": 200 } урон по стихии × 200 %
//   { "type": "attack-element", "element": "physical" }           стихия обычной атаки
//   { "type": "state-rate", "state": 3, "percent": 50 }           шанс получить состояние × 50 %
//   { "type": "state-resist", "state": 3 }                        состояние не накладывается
//   { "type": "hit", "value": 5 }, { "type": "evasion", "value": 5 }, { "type": "critical", "value": 5 }
//                                     меткость, уклонение, шанс крита: +N процентных пунктов
//   { "type": "initiative", "value": 3 }                          бросок d20 за очередь +N (решение 3 M4b)
//   { "type": "target-rate", "percent": 200 }                     вдвое чаще становится целью врагов
enum class TraitType : std::uint8_t {
    ParamRate,
    ElementRate,
    AttackElement,
    StateRate,
    StateResist,
    Hit,
    Evasion,
    Critical,
    Initiative,
    TargetRate
};

struct Trait {
    TraitType type = TraitType::ParamRate;
    Param param = Param::MaxHp; // ParamRate
    std::string element; // ElementRate, AttackElement
    int state = 0; // StateRate, StateResist
    int value = 0; // проценты у *Rate, пункты у Hit, Evasion, Critical, Initiative
};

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
// параметров обязательны. Необязательно: "learnings" — навыки по уровням, "traits" — особенности.
// Навык класса по уровню: { "level": 3, "skill": 5 } — на 3-м уровне персонаж его изучает.
struct Learning {
    int level = 1;
    int skill = 0;
};

struct ClassDef {
    int id = 0;
    std::string name;
    Curve exp;
    std::array<Curve, kParamCount> params{};
    std::vector<Learning> learnings; // "learnings"
    std::vector<Trait> traits; // "traits"

    // Сколько опыта нужно набрать всего, чтобы оказаться на уровне level (на 1-м — 0).
    [[nodiscard]] int expForLevel(int level) const noexcept;
    // Параметр на уровне level без снаряжения.
    [[nodiscard]] int param(Param which, int level) const noexcept;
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
    std::vector<Trait> traits; // "traits"
};

// Когда предмет можно использовать.
enum class ItemOccasion : std::uint8_t { Always, Menu, Battle, Never };
// На кого действует предмет: "actor" — один живой персонаж, "dead-actor" — один персонаж «Без
// сил» (поднимающие предметы: на живых не действуют), "party" — вся партия, "none" — ни на кого
// (только общее событие).
enum class ItemScope : std::uint8_t { Actor, Party, None, DeadActor };

enum class EffectType : std::uint8_t {
    RecoverHp,
    RecoverMp,
    CommonEvent,
    AddState,
    RemoveState,
    Buff,
    Debuff,
    Grow,
    LearnSkill
};

// Эффект предмета или навыка:
//   { "type": "recover-hp", "value": 50 }      восстановить 50 HP
//   { "type": "recover-mp", "percent": 30 }    восстановить 30 % макс. MP
//   { "type": "common-event", "id": 2 }        вызвать общее событие после использования
//   { "type": "add-state", "state": 2, "chance": 60 }    наложить состояние (шанс в %, по умолчанию 100)
//   { "type": "remove-state", "state": 2 }     снять состояние (снятие «Без сил» поднимает с 1 HP)
//   { "type": "buff", "param": "attack", "turns": 3 }    усиление параметра на ступень (в бою)
//   { "type": "debuff", "param": "defense", "turns": 3, "chance": 80 }  ослабление на ступень
//   { "type": "grow", "param": "maxHp", "value": 5 }     навсегда +5 к параметру
//   { "type": "learn-skill", "skill": 4 }      изучить навык
// У восстановления можно задать и "value", и "percent" — они складываются.
struct ItemEffect {
    EffectType type = EffectType::RecoverHp;
    int value = 0;
    int percent = 0;
    int commonEvent = 0;
    int state = 0;
    int chance = 100;
    Param param = Param::MaxHp;
    int turns = 3;
    int skill = 0;
};

// Предмет (items.json):
//
//   { "format": "rccfrg.items", "version": 1,
//     "items": [ { "id": 1, "name": "str:item.carrot", "description": "str:item.carrot.desc", "icon": 4,
//                  "price": 20, "consumable": true, "occasion": "always", "scope": "actor",
//                  "effects": [ { "type": "recover-hp", "value": 50 } ] } ] }
//
// "icon" — номер иконки в листе иконок (M3b), -1 — без иконки. "price" 0 — не продаётся.
// По умолчанию: расходуемый, "occasion": "always", "scope": "actor". "animation" — анимация в бою
// (animations.json), 0 — без анимации.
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
    int animation = 0;
};

// Снаряжение (4.5) — три вида, у каждого свой файл и свои ID (решение 2 плана M5d):
// оружие (weapons.json), экипировка — броня, головные уборы, обувь… (armors.json), аксессуары —
// кольца, ожерелья… (accessories.json):
//
//   { "format": "rccfrg.weapons", "version": 1,
//     "weapons": [ { "id": 1, "name": "str:equip.wooden_sword", "description": "…", "icon": 8,
//                    "price": 40, "slot": "weapon", "params": { "attack": 4, "agility": -1 },
//                    "classes": [1, 2] } ] }
//   { "format": "rccfrg.armors", "version": 1, "armors": [ … ] }
//   { "format": "rccfrg.accessories", "version": 1, "accessories": [ … ] }
//
// "slot" — слот из system.json того же вида. "params" — прибавки к параметрам (могут быть
// отрицательными). "classes" — какие классы могут носить; без поля — все. "traits" — особенности
// (стихия атаки, сопротивления…). "animation" — анимация атаки этим оружием (animations.json; 0 — нет,
// тогда "battle.attackAnimation").
struct EquipmentDef {
    ItemKind kind = ItemKind::Weapon; // вид — по файлу
    int id = 0;
    std::string name;
    std::string description;
    int icon = -1;
    int price = 0;
    std::string slot;
    ParamArray params{};
    std::vector<int> classes;
    std::vector<Trait> traits; // "traits"
    int animation = 0; // "animation"

    [[nodiscard]] bool allowedFor(int classId) const noexcept;
};

// --- бой (4.6): навыки, враги, группы врагов, настройки боя ---

// На кого действует навык.
enum class SkillScope : std::uint8_t {
    Enemy, // "enemy" — один противник (для врага — один из партии)
    AllEnemies, // "all-enemies"
    Ally, // "ally" — один живой союзник
    AllAllies, // "all-allies"
    User, // "user" — сам
    None, // "none" — ни на кого (только сообщение)
    DeadAlly // "dead-ally" — один союзник «Без сил» (подъём: на живых не действует)
};

// Что делает формула навыка.
enum class DamageType : std::uint8_t {
    None, // "none" — без формулы
    HpDamage, // "hp-damage"
    HpRecover, // "hp-recover"
    MpDamage, // "mp-damage"
    MpRecover // "mp-recover"
};

// Как проверяется попадание: "certain" — всегда, "physical" — меткость и уклонение (M4b — особенности),
// "magical" — без уклонения.
enum class HitType : std::uint8_t { Certain, Physical, Magical };

// "damage": { "type": "hp-damage", "formula": "user.atk * 4 - target.def * 2", "variance": 20,
//             "critical": true, "element": "physical" }
// Формула — выражение JavaScript (4.4): имена параметров бойцов — из таблицы "battle.params"
// в system.json (user.atk, target.def…), vars[N] — переменная игры, Math.* — математика.
// "variance" — разброс в процентах (0…100), "critical" — может ли быть критический удар.
struct SkillDamage {
    DamageType type = DamageType::None;
    std::string formula;
    int variance = 20;
    bool critical = false;
    // Стихия из "elements" в system.json; "attack" — стихия атаки бойца (особенность
    // "attack-element"); пусто — без стихии.
    std::string element;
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
// "successRate": 100, "occasion": "battle". "animation" — анимация в бою (animations.json): 0 — без
// анимации, -1 — анимация атаки бойца (оружия, врага или "battle.attackAnimation").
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
    int animation = 0;

    // Навык действует на противников (иначе — на своих или ни на кого).
    [[nodiscard]] bool targetsOpponents() const noexcept {
        return scope == SkillScope::Enemy || scope == SkillScope::AllEnemies;
    }
    // Цель выбирают (один противник или один союзник).
    [[nodiscard]] bool needsTarget() const noexcept {
        return scope == SkillScope::Enemy || scope == SkillScope::Ally || scope == SkillScope::DeadAlly;
    }
};

// Добыча врага: { "item": 1, "chance": 50 } или { "weapon": 2, "chance": 10 } ("armor", "accessory") —
// шанс в процентах.
struct EnemyDrop {
    ItemKind kind = ItemKind::Item;
    int id = 0;
    int chance = 100;
};

// Ход боя для условий: "turn": { "a": 2, "b": 3 } — ход a, a + b, a + 2b…; b = 0 — только ход a.
struct TurnCondition {
    int a = 1;
    int b = 0;

    [[nodiscard]] bool matches(int turn) const noexcept {
        return b == 0 ? turn == a : turn >= a && (turn - a) % b == 0;
    }
};

// Условие действия врага (все заданные части должны выполняться):
//   { "turn": { "a": 2, "b": 3 }, "hp": { "min": 0, "max": 50 }, "mp": { "min": 20 }, "state": 3,
//     "partyLevel": 5, "switch": 4 }
// "hp" и "mp" — доля у самого врага в процентах, "state" — у врага есть состояние, "partyLevel" —
// наибольший уровень в партии не меньше, "switch" — переключатель (ID или имя) включён.
struct EnemyActionCondition {
    std::optional<TurnCondition> turn;
    int hpMin = 0;
    int hpMax = 100;
    int mpMin = 0;
    int mpMax = 100;
    int state = 0;
    int partyLevel = 0;
    int switchId = 0;
};

// Кого бьёт враг: случайно (с весом особенности "target-rate") или слабейшего (меньшая доля HP).
enum class EnemyTargeting : std::uint8_t { Random, Weakest };

// Действие врага: { "skill": 3, "weight": 5, "condition": { … }, "target": "weakest" } — навык, вес
// (1…100) при случайном выборе среди действий с выполненными условиями (ИИ, модуль 8).
struct EnemyAction {
    int skill = 0;
    int weight = 5;
    EnemyActionCondition condition;
    EnemyTargeting targeting = EnemyTargeting::Random;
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
// атакует (навык "battle.attackSkill"). "attackAnimation" — анимация его атаки (0 —
// "battle.attackAnimation").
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
    std::vector<Trait> traits; // "traits"
    int attackAnimation = 0;

    [[nodiscard]] int param(Param which) const noexcept { return params[static_cast<std::size_t>(which)]; }
};

// Враг в группе: "x" — середина изображения в долях ширины поля боя (0…1), "y" — нижний край
// изображения в долях высоты поля над окном статуса (0…1; без поля — 0.85).
struct TroopMember {
    int enemy = 0;
    double x = 0.5;
    double y = 0.85;
};

// Как часто выполняется страница боевого события: один раз за бой, раз за ход, каждый раз, когда
// условия выполнены (проверка — в начале боя, в начале хода и после каждого действия).
enum class TroopSpan : std::uint8_t { Battle, Turn, Moment };

// Условия страницы боевого события (все заданные части):
//   { "turn": { "a": 1, "b": 0 }, "enemyHp": { "enemy": 0, "max": 50 }, "actorHp": { "actor": 1, "max": 30 },
//     "switch": 3 }
// "enemyHp" — у врага группы с этим номером (с 0) HP не больше max %, "actorHp" — у персонажа партии.
// Страница без условий не выполняется.
struct TroopPageConditions {
    std::optional<TurnCondition> turn;
    std::optional<int> enemy; // номер врага в группе
    int enemyHpMax = 100;
    std::optional<int> actor; // ID персонажа
    int actorHpMax = 100;
    int switchId = 0;

    [[nodiscard]] bool empty() const noexcept { return !turn && !enemy && !actor && switchId == 0; }
};

struct TroopPage {
    TroopPageConditions conditions;
    TroopSpan span = TroopSpan::Battle;
    CommandList commands;
};

// Группа врагов (troops.json):
//
//   { "format": "rccfrg.troops", "version": 1,
//     "troops": [ { "id": 1, "name": "str:troop.slime", "background": "assets/battlebacks/meadow.png",
//                   "members": [ { "enemy": 1, "x": 0.5 } ],
//                   "pages": [ { "conditions": { … }, "span": "battle", "commands": [ … ] } ] } ] }
//
// "background" — фон боя (без поля — фон карты "battleBackground", затем "battle.background" из
// system.json). "music" — музыка боя (без поля — "battle.music"). "pages" — боевые
// события: команды событий в бою (сообщения — окном сообщений поверх боя, "change-hp",
// "change-state", "enemy-escape" и обычные команды).
struct TroopDef {
    int id = 0;
    std::string name;
    std::string background;
    std::string music;
    std::vector<TroopMember> members;
    std::vector<TroopPage> pages;
};

// Ограничение состояния: что боец может делать.
enum class StateRestriction : std::uint8_t {
    None, // "none"
    CannotAct, // "cannot-act" — пропускает ход (сон, оглушение)
    AttackEnemy, // "attack-enemy" — сам атакует случайного противника
    AttackAnyone, // "attack-anyone" — атакует кого попало
    AttackAlly // "attack-ally" — атакует своих
};

// Состояние (states.json):
//
//   { "format": "rccfrg.states", "version": 1,
//     "states": [ { "id": 2, "name": "str:state.poison", "icon": 17, "priority": 60, "restriction": "none",
//                   "removeAtBattleEnd": false, "turns": { "min": 3, "max": 5 }, "removeByDamage": 0,
//                   "removeBySteps": 60, "slip": { "hp": -10, "mp": 0 }, "traits": [ … ],
//                   "messages": { "inflicted": "str:state.poison.on", "persist": "…", "removed": "…" } } ] }
//
// "priority" — какие иконки показываются первыми (больше — раньше). "turns" — снимается в конце
// хода бойца через случайное число ходов от min до max (без поля — по ходам не снимается).
// "removeByDamage" — шанс снятия при уроне HP, %. "removeBySteps" — снимается на карте через
// столько шагов героя. "slip" — изменение HP и MP в конце каждого хода бойца, % от максимума
// (минус — урон, как у яда); на карте — раз в 20 шагов. Сообщения журнала — с {target}.
struct StateDef {
    int id = 0;
    std::string name;
    int icon = -1;
    int priority = 50;
    StateRestriction restriction = StateRestriction::None;
    bool removeAtBattleEnd = false;
    int minTurns = 0; // 0 — по ходам не снимается
    int maxTurns = 0;
    int removeByDamage = 0;
    int removeBySteps = 0;
    int slipHp = 0;
    int slipMp = 0;
    std::vector<Trait> traits;
    std::string messageInflicted;
    std::string messagePersist;
    std::string messageRemoved;
};

// Стихия: { "id": "nature", "name": "str:element.nature" }.
struct ElementDef {
    std::string id; // латинские буквы, цифры, «-» и «_»
    std::string name;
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
    MaxHp,
    MaxMp,
    Attack,
    Defense,
    MagicAttack,
    MagicDefense,
    Agility,
    Luck, // как Param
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
// критического удара в процентах (урон ×2). "knockoutState" — состояние «Без сил», "slipDeathOnMap" —
// может ли урон «каждый ход» убить на карте. Без "params" — таблица по умолчанию:
// mhp, mmp, atk, def, mat, mdf, agi, luk (параметры), hp, mp, level.
// Подача (M4c): "attackAnimation" — анимация атаки без оружия, "music" — музыка боя по умолчанию,
// "defeatMusic" — музыка окна «Поражение» (один раз; в бою и на карте), "sounds" — звуки боя (фанфары победы — с
// M15a джингл "audio.jingles.victory"; прежнее "victoryMusic" читается как он):
//   "sounds": { "start": "…", "enemyDamage": "…", "enemyCollapse": "…", "actorDamage": "…",
//               "actorCollapse": "…", "recovery": "…", "miss": "…", "evade": "…", "escape": "…" }
// Вибрация (M16e): "rumbleOnHit" (по умолчанию true) — удар по бойцу партии трясёт геймпад или телефон (если вибрация
// не выключена в настройках игрока).
struct BattleSounds {
    std::string start; // встреча с врагом (начало перехода)
    std::string enemyDamage; // враг получил урон
    std::string enemyCollapse; // враг повержен
    std::string actorDamage; // боец партии получил урон
    std::string actorCollapse; // боец партии без сил
    std::string recovery; // лечение
    std::string miss; // промах
    std::string evade; // уклонение
    std::string escape; // побег партии
};

struct BattleSystemDef {
    BattleView view = BattleView::Front;
    TurnOrder turnOrder = TurnOrder::D20;
    int attackSkill = 1;
    int criticalRate = 5;
    std::string background;
    std::vector<FormulaParam> params;
    // Состояние «Без сил» (решение 1 M4b): накладывается при HP 0; 0 — состояний нет, HP 0 — просто выбыл.
    int knockoutState = 0;
    // Яд на карте может довести до «Без сил» (решение 2 M4b); по умолчанию — не ниже 1 HP.
    bool slipDeathOnMap = false;
    // Удар по бойцу партии — вибрация (M16e).
    bool rumbleOnHit = true;
    int attackAnimation = 0;
    std::string music;
    std::string defeatMusic;
    BattleSounds sounds;
};

// Звук игры (M15a, блок "audio" файла system.json):
//
//   "audio": { "jingles": { "victory": "assets/audio/me/victory.ogg", "levelUp": "assets/audio/me/levelup.ogg" },
//              "volumes": { "master": 100, "music": 80, "ambience": 80, "jingle": 90, "sound": 90 } }
//
// "jingles" — джинглы победы в бою и нового уровня после боя (пусто — без джингла). "volumes" — громкость шин в
// настройках у нового игрока (пока settings.json нет), проценты 0–100 шагом 10. Прежнее "battle.victoryMusic"
// читается как "jingles.victory", если его нет.
//
// SoundFont (M15d, audio/midi.hpp): "soundFont" — файл .sf2, которым звучат мелодии MIDI (музыка, фон, джинглы и звуки
// из файлов .mid). Нет поля — MIDI не звучит («Проверка» — ошибка у каждого звука MIDI). Новый проект и демо — свой
// маленький набор General MIDI "assets/audio/soundfonts/default.sf2" (его синтезирует tools/demo_audio.py):
//   "audio": { "soundFont": "assets/audio/soundfonts/default.sf2" }
//
// Перевод в Ogg (M15e): "oggQuality" — качество Ogg Vorbis 0–10 у редактора (AAC при импорте, «Перевести в Ogg»):
//   "audio": { "oggQuality": 6 }
//
// Эффекты (M15c, data/sound.hpp): "effects" — пресеты автора (с ID стандартного — меняют его), "acoustics" — акустика
// карт, у которых нет своей (нет поля — без эффектов), с шинами, на которые она ложится (M15d, пункт 0):
//   "audio": { "effects": [ { "id": "cellar", "name": "Погреб", "reverb": { "size": 60, "level": 40 } } ],
//              "acoustics": { "preset": "room", "share": 30, "music": false } }
struct AudioSystemDef {
    struct Jingles {
        std::string victory;
        std::string levelUp;
    } jingles;
    std::string soundFont; // SoundFont мелодий MIDI (M15d); пусто — MIDI не звучит
    // Качество Ogg Vorbis 0–10 (как у oggenc -q), с которым редактор переводит в Ogg AAC при импорте и большие WAV и
    // FLAC (M15e, "oggQuality"; по умолчанию 5 — около 160 кбит/с стерео). Игра его не использует.
    int oggQuality = 5;
    struct Volumes {
        int master = 100;
        int music = 100;
        int ambience = 100;
        int jingle = 100;
        int sound = 100;
    } volumes;
    std::vector<EffectPresetDef> effects; // пресеты автора, до kMaxEffectPresets (M15c)
    AcousticsDef acoustics; // акустика карт без своей (M15c); пустой пресет — без эффектов

    // Пресет по ID: свой (из "effects") или стандартный; nullptr — нет такого.
    [[nodiscard]] const EffectPresetDef* effectPreset(std::string_view id) const noexcept;
    // Все пресеты по порядку: стандартные (с правками автора), затем свои.
    [[nodiscard]] std::vector<EffectPresetDef> effectPresets() const;
};

// Звуки шагов (M15b, блок "footsteps" файла system.json; редактор — «Геймплей → Звуки шагов»): звук шага героя по тегу
// местности клетки (свойство тайла "terrainTag", 3.1). Играет на событии кадра "footstep" листа персонажа.
//
//   "footsteps": [ { "tag": 1, "file": "assets/audio/sounds/step-grass.ogg", "volume": 50 },
//                  { "tag": 2, "file": "assets/audio/sounds/step-wood.ogg", "volume": 70, "pitch": 90 } ]
//
// Тег 0 — клетки без тега. Нет строки для тега — шаг тихий. Высота каждого шага чуть меняется (±4 %), чтобы шаги не
// звучали одинаково.
struct FootstepSound {
    int tag = 0;
    std::string file;
    int volume = 100;
    int pitch = 100;

    friend bool operator==(const FootstepSound&, const FootstepSound&) = default;
};
inline constexpr int kMaxTerrainTag = 999999;
RCCFRG_REFLECT(FootstepSound, RCCFRG_FIELD(tag, core::range(-kMaxTerrainTag, kMaxTerrainTag), core::absent(0)),
               RCCFRG_FIELD(file, core::asset("assets/audio/sounds")),
               RCCFRG_FIELD(volume, core::range(0, 100), core::absent(100)),
               RCCFRG_FIELD(pitch, core::range(kMinSoundPitch, kMaxSoundPitch), core::absent(100)))

// Проверка после чтения: файл задан.
[[nodiscard]] std::string rccfrgValidate(const FootstepSound& step);

[[nodiscard]] std::string_view formulaStatKey(FormulaStat stat) noexcept;
[[nodiscard]] std::optional<FormulaStat> formulaStatByKey(std::string_view key) noexcept;
// Таблица имён по умолчанию (см. BattleSystemDef).
[[nodiscard]] std::vector<FormulaParam> defaultFormulaParams();

// Слот снаряжения: { "id": "head", "name": "str:slot.head", "kind": "armor" }. "kind" — вид вещей
// слота: "weapon", "armor" или "accessory"; без поля — по ID: "weapon" — оружие, "accessory" —
// аксессуар, прочие — экипировка.
struct EquipSlotDef {
    std::string id; // латинские буквы, цифры, «-» и «_»
    std::string name;
    ItemKind kind = ItemKind::Armor;
};

// Вид слота по умолчанию (без поля "kind").
[[nodiscard]] ItemKind defaultSlotKind(std::string_view slotId) noexcept;

// Набор снаряжения (sets.json, решение 3 плана M5d):
//
//   { "format": "rccfrg.sets", "version": 1,
//     "sets": [ { "id": 1, "name": "Набор кожаной брони", "description": "…",
//                 "items": [ { "armor": 2 }, { "armor": 3 }, { "accessory": 1 } ],
//                 "params": { "defense": 4 }, "traits": [ … ] } ] }
//
// Бонус (прибавки и особенности) действует, когда на персонаже надеты все вещи набора. В наборе —
// экипировка и аксессуары (не оружие), от 2 вещей, без повторов; вещь — не больше чем в одном наборе.
// Пустой набор ("items": []) — заготовка (новая запись редактора): проверку проходит, но не действует.
struct SetDef {
    int id = 0;
    std::string name;
    std::string description;
    std::vector<ItemRef> items;
    ParamArray params{};
    std::vector<Trait> traits;
};

// Система (system.json):
//
//   { "format": "rccfrg.system", "version": 1,
//     "party": [1], "gold": 0, "currency": "str:term.currency",
//     "equipSlots": [ { "id": "weapon", "name": "str:slot.weapon" }, { "id": "head", "name": "…" } ],
//     "sounds": { "buy": "assets/audio/sounds/buy.ogg", "use": "…", "equip": "…", "error": "…", "thunder": "…" },
//     "icons": { "image": "assets/system/icons.png", "size": 64 },
//     "saveSlots": 8, "saveInMenu": true, "battle": { … см. BattleSystemDef … },
//     "elements": [ { "id": "physical", "name": "str:element.physical" } ],
//     "camera": { "smoothTime": 150, "deadZone": 0 } }
//
// "party" — начальная партия по порядку, "gold" — начальное золото. "icons" — лист иконок
// предметов и снаряжения: квадратные клетки "size" пикселей слева направо, сверху вниз, номер
// клетки — поле "icon" записи. "camera" (M13c) — камера карты: время сглаживания следования в миллисекундах
// (0 — камера держит цель точно) и «мёртвая зона» у центра в логических пикселях. Все поля необязательны.
struct IconSheetDef {
    std::string image; // пусто — иконок нет
    int size = 64;
};

// Пределы настроек камеры (system.json, "camera").
inline constexpr int kMaxCameraSmoothTime = 2000; // мс
inline constexpr int kMaxCameraDeadZone = 480; // лп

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
        std::string thunder; // гром грозы (погода, M13b); пусто — гроза без грома
    } sounds;
    IconSheetDef icons;
    // Сохранения: число слотов (кроме автосохранения) и пункт «Сохранить» в главном меню.
    int saveSlots = 8;
    bool saveInMenu = true;
    BattleSystemDef battle;
    std::vector<ElementDef> elements; // "elements": стихии урона
    // Камера карты (M13c): время сглаживания следования, мс (0 — без сглаживания), и мёртвая зона, лп.
    struct Camera {
        int smoothTime = 0;
        int deadZone = 0;
    } camera;
    // Время суток (M13d, блок "time", data/lighting.hpp): длина суток, начало игры, переменная часа, кривая суток.
    DayTimeDef time;
    AudioSystemDef audio; // джинглы и громкости по умолчанию (M15a)
    std::vector<FootstepSound> footsteps; // звуки шагов по тегу местности (M15b)

    // Звук шага для тега местности; nullptr — шаг тихий.
    [[nodiscard]] const FootstepSound* footstep(int terrainTag) const noexcept;

    [[nodiscard]] const EquipSlotDef* slot(std::string_view id) const noexcept;
    // Вид вещей слота; слота нет — вид по умолчанию по ID.
    [[nodiscard]] ItemKind slotKind(std::string_view id) const noexcept;
    [[nodiscard]] const ElementDef* element(std::string_view id) const noexcept;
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
// Имя подходит (переменная, переключатель, параметр формул): латинские буквы, цифры и «_», не с цифры.
[[nodiscard]] bool validGameName(std::string_view name) noexcept;

// Вся база данных. Раздела нет (файла нет) — он пустой.
struct Database {
    std::vector<ActorDef> actors;
    std::vector<ClassDef> classes;
    std::vector<ItemDef> items;
    std::vector<EquipmentDef> weapons;
    std::vector<EquipmentDef> armors;
    std::vector<EquipmentDef> accessories;
    std::vector<SetDef> sets;
    std::vector<SkillDef> skills;
    std::vector<EnemyDef> enemies;
    std::vector<TroopDef> troops;
    std::vector<StateDef> states;
    std::vector<AnimationDef> animations;
    std::vector<ParticleEffectDef> particles; // эффекты частиц (M13a)
    SystemDef system;
    NameTable names;

    [[nodiscard]] const ActorDef* actor(int id) const noexcept;
    [[nodiscard]] const ClassDef* classDef(int id) const noexcept;
    [[nodiscard]] const ItemDef* item(int id) const noexcept;
    // Снаряжение вида kind (Item — всегда nullptr).
    [[nodiscard]] const EquipmentDef* equipmentDef(ItemKind kind, int id) const noexcept;
    [[nodiscard]] const std::vector<EquipmentDef>& equipmentList(ItemKind kind) const noexcept;
    [[nodiscard]] const SetDef* set(int id) const noexcept;
    // Набор, в который входит вещь; nullptr — ни в какой.
    [[nodiscard]] const SetDef* setOf(ItemRef item) const noexcept;
    [[nodiscard]] const SkillDef* skill(int id) const noexcept;
    [[nodiscard]] const EnemyDef* enemy(int id) const noexcept;
    [[nodiscard]] const TroopDef* troop(int id) const noexcept;
    [[nodiscard]] const StateDef* state(int id) const noexcept;
    [[nodiscard]] const AnimationDef* animation(int id) const noexcept;
    [[nodiscard]] const ParticleEffectDef* particleEffect(int id) const noexcept;
};

[[nodiscard]] LoadResult<std::vector<ActorDef>> parseActors(std::span<const std::uint8_t> bytes,
                                                            std::string_view sourceName);
[[nodiscard]] LoadResult<std::vector<ClassDef>> parseClasses(std::span<const std::uint8_t> bytes,
                                                             std::string_view sourceName);
[[nodiscard]] LoadResult<std::vector<ItemDef>> parseItems(std::span<const std::uint8_t> bytes,
                                                          std::string_view sourceName);
// Снаряжение вида kind (Weapon, Armor, Accessory) — файл и массив по виду.
[[nodiscard]] LoadResult<std::vector<EquipmentDef>> parseEquipment(ItemKind kind, std::span<const std::uint8_t> bytes,
                                                                   std::string_view sourceName);
[[nodiscard]] LoadResult<std::vector<EquipmentDef>> parseWeapons(std::span<const std::uint8_t> bytes,
                                                                 std::string_view sourceName);
[[nodiscard]] LoadResult<std::vector<EquipmentDef>> parseArmors(std::span<const std::uint8_t> bytes,
                                                                std::string_view sourceName);
[[nodiscard]] LoadResult<std::vector<EquipmentDef>> parseAccessories(std::span<const std::uint8_t> bytes,
                                                                     std::string_view sourceName);
[[nodiscard]] LoadResult<std::vector<SetDef>> parseSets(std::span<const std::uint8_t> bytes,
                                                        std::string_view sourceName);
[[nodiscard]] LoadResult<std::vector<SkillDef>> parseSkills(std::span<const std::uint8_t> bytes,
                                                            std::string_view sourceName);
// database — для имён переключателей в условиях действий (может быть nullptr).
[[nodiscard]] LoadResult<std::vector<EnemyDef>>
parseEnemies(std::span<const std::uint8_t> bytes, std::string_view sourceName, const Database* database = nullptr);
// database — для имён переменных и проверки ссылок в командах боевых событий (может быть nullptr).
[[nodiscard]] LoadResult<std::vector<TroopDef>>
parseTroops(std::span<const std::uint8_t> bytes, std::string_view sourceName, const Database* database = nullptr);
[[nodiscard]] LoadResult<std::vector<StateDef>> parseStates(std::span<const std::uint8_t> bytes,
                                                            std::string_view sourceName);
[[nodiscard]] LoadResult<SystemDef> parseSystem(std::span<const std::uint8_t> bytes, std::string_view sourceName);
[[nodiscard]] LoadResult<NameTable> parseNames(std::span<const std::uint8_t> bytes, std::string_view sourceName);

// Имена файлов разделов — для сообщений об ошибках проверки ссылок.
struct DatabaseSources {
    std::string actors = "actors.json";
    std::string classes = "classes.json";
    std::string items = "items.json";
    std::string weapons = "weapons.json";
    std::string armors = "armors.json";
    std::string accessories = "accessories.json";
    std::string sets = "sets.json";
    std::string system = "system.json";
    std::string skills = "skills.json";
    std::string enemies = "enemies.json";
    std::string troops = "troops.json";
    std::string states = "states.json";
    std::string animations = "animations.json";
    std::string particles = "particles.json";
};

// Проверить ссылки между разделами: класс персонажа, начальное снаряжение (есть, подходит к слоту
// и классу), слоты снаряжения, начальная партия, уровни, навыки персонажей и врагов, добыча,
// враги в группах, навык атаки, анимации. Пусто — всё в порядке; иначе первая ошибка
// («файл: поле «путь»: что не так» и путь до поля).
[[nodiscard]] DataIssue validateDatabase(const Database& db, const DatabaseSources& sources = {});

// Загрузить разделы из data/database/ (отсутствующий файл — пустой раздел) и проверить ссылки.
[[nodiscard]] LoadResult<Database> loadDatabase(const ProjectPaths& paths);

} // namespace rccfrg::data
