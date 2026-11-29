#pragma once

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
// Ссылки между разделами проверяет validateDatabase(). Формулы (4.4) появятся в M4, а пока
// кривые параметров и эффекты предметов — числа.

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
//                   "equipment": { "weapon": 1 } } ] }
//
// "sheet" — лист персонажа (assets/characters/<sheet>), "portrait" — путь от корня проекта,
// оба необязательны. "equipment" — начальное снаряжение по слотам из system.json.
struct ActorDef {
    int id = 0;
    std::string name;
    int classId = 0;
    int initialLevel = 1;
    int maxLevel = kMaxLevel;
    std::string sheet;
    std::string portrait;
    std::map<std::string, int, std::less<>> equipment; // слот → ID снаряжения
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
//     "saveSlots": 8, "saveInMenu": true }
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
    SystemDef system;
    NameTable names;

    [[nodiscard]] const ActorDef* actor(int id) const noexcept;
    [[nodiscard]] const ClassDef* classDef(int id) const noexcept;
    [[nodiscard]] const ItemDef* item(int id) const noexcept;
    [[nodiscard]] const EquipmentDef* equipmentDef(int id) const noexcept;
};

[[nodiscard]] LoadResult<std::vector<ActorDef>> parseActors(std::span<const std::uint8_t> bytes,
                                                            std::string_view sourceName);
[[nodiscard]] LoadResult<std::vector<ClassDef>> parseClasses(std::span<const std::uint8_t> bytes,
                                                             std::string_view sourceName);
[[nodiscard]] LoadResult<std::vector<ItemDef>> parseItems(std::span<const std::uint8_t> bytes,
                                                          std::string_view sourceName);
[[nodiscard]] LoadResult<std::vector<EquipmentDef>> parseEquipment(std::span<const std::uint8_t> bytes,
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
};

// Проверить ссылки между разделами: класс персонажа, начальное снаряжение (есть, подходит к слоту
// и классу), слоты снаряжения, начальная партия, уровни. Пустая строка — всё в порядке; иначе
// «файл: поле «путь»: что не так».
[[nodiscard]] std::string validateDatabase(const Database& database, const DatabaseSources& sources = {});

// Загрузить разделы из data/database/ (отсутствующий файл — пустой раздел) и проверить ссылки.
[[nodiscard]] LoadResult<Database> loadDatabase(const ProjectPaths& paths);

} // namespace rccfrg::data
