#include <rccfrg/data/database.hpp>

#include <rccfrg/core/file.hpp>
#include <rccfrg/data/project.hpp>

#include "event_reader.hpp"
#include "json_reader.hpp"

#include <rccfrg/core/message.hpp>
#include <rccfrg/data/reflect_json.hpp>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <limits>
#include <utility>

namespace rccfrg::data {

using namespace detail;

namespace {

std::string unknownParam() {
    return core::msg("db.unknownParam", "неизвестный параметр (есть: maxHp, maxMp, attack, defense, magicAttack, "
                                        "magicDefense, agility, luck)");
}

constexpr std::pair<std::string_view, Param> kParamKeys[] = {
    {"maxHp", Param::MaxHp},
    {"maxMp", Param::MaxMp},
    {"attack", Param::Attack},
    {"defense", Param::Defense},
    {"magicAttack", Param::MagicAttack},
    {"magicDefense", Param::MagicDefense},
    {"agility", Param::Agility},
    {"luck", Param::Luck},
};

constexpr int kMaxParamValue = 999'999;
constexpr int kMaxPrice = 9'999'999;

int clampToInt(double value) noexcept {
    constexpr double kMin = std::numeric_limits<int>::min();
    constexpr double kMax = std::numeric_limits<int>::max();
    if (!(value == value)) { // NaN
        return 0;
    }
    return static_cast<int>(std::round(std::clamp(value, kMin, kMax)));
}

// Идентификатор слота: латинские буквы, цифры, «-» и «_».
bool validSlotId(std::string_view id) {
    return !id.empty() && std::all_of(id.begin(), id.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_';
    });
}

int recordId(const Json& object, const std::string& path) {
    return asIntInRange(field(object, "id", path), child(path, "id"), 1, kMaxRecordId);
}

int iconField(const Json& object, const std::string& path) {
    const Json* icon = optionalField(object, "icon");
    return icon == nullptr ? -1 : asIntInRange(*icon, child(path, "icon"), -1, kMaxIcon);
}

int priceField(const Json& object, const std::string& path) {
    const Json* price = optionalField(object, "price");
    return price == nullptr ? 0 : asIntInRange(*price, child(path, "price"), 0, kMaxPrice);
}

// Необязательное целое поле в диапазоне.
// Необязательный список ID записей: "skills": [1, 2].
std::vector<int> idList(const Json& object, std::string_view key, const std::string& path) {
    std::vector<int> ids;
    const Json* list = optionalField(object, key);
    if (list == nullptr) {
        return ids;
    }
    const std::string listPath = child(path, key);
    requireArray(*list, listPath);
    for (std::size_t i = 0; i < list->size(); ++i) {
        ids.push_back(asIntInRange((*list)[i], element(listPath, i), 1, kMaxRecordId));
    }
    return ids;
}

// Строка из списка вариантов: имя → значение; иначе ошибка с перечнем.
template <typename T, std::size_t N>
T enumField(const Json& object, std::string_view key, const std::string& path,
            const std::pair<std::string_view, T> (&names)[N], T fallback) {
    const Json* value = optionalField(object, key);
    if (value == nullptr) {
        return fallback;
    }
    const std::string valuePath = child(path, key);
    const std::string name = asString(*value, valuePath);
    std::string known;
    for (const auto& [text, result] : names) {
        if (text == name) {
            return result;
        }
        known += known.empty() ? "\"" : ", \"";
        known += text;
        known += '"';
    }
    fail(valuePath, core::msg("data.expectedOneOf", "ожидалось одно из: {0}", known));
}

Curve parseCurve(const Json& value, const std::string& path) {
    requireObject(value, path);
    Curve curve;
    curve.base = asIntInRange(field(value, "base", path), child(path, "base"), -kMaxParamValue, kMaxParamValue);
    if (const Json* growth = optionalField(value, "growth")) {
        const std::string growthPath = child(path, "growth");
        curve.growth = asNumber(*growth, growthPath);
        if (std::abs(curve.growth) > 100000.0) {
            fail(growthPath, core::msg("db.growthRange", "рост больше 100000 по модулю"));
        }
    }
    return curve;
}

constexpr std::pair<std::string_view, TraitType> kTraitTypes[] = {
    {"param-rate", TraitType::ParamRate},
    {"element-rate", TraitType::ElementRate},
    {"attack-element", TraitType::AttackElement},
    {"state-rate", TraitType::StateRate},
    {"state-resist", TraitType::StateResist},
    {"hit", TraitType::Hit},
    {"evasion", TraitType::Evasion},
    {"critical", TraitType::Critical},
    {"initiative", TraitType::Initiative},
    {"target-rate", TraitType::TargetRate},
};

Param paramField(const Json& object, const std::string& path) {
    const std::string paramPath = child(path, "param");
    const std::string key = asNonEmptyString(field(object, "param", path), paramPath);
    const std::optional<Param> param = paramByKey(key);
    if (!param) {
        fail(paramPath, unknownParam());
    }
    return *param;
}

Trait parseTrait(const Json& object, const std::string& path) {
    requireObject(object, path);
    Trait trait;
    const std::string typePath = child(path, "type");
    const std::string type = asNonEmptyString(field(object, "type", path), typePath);
    bool known = false;
    for (const auto& [name, value] : kTraitTypes) {
        if (name == type) {
            trait.type = value;
            known = true;
        }
    }
    if (!known) {
        std::string list;
        for (const auto& [name, value] : kTraitTypes) {
            list += list.empty() ? "\"" : ", \"";
            list += name;
            list += '"';
        }
        fail(typePath, core::msg("data.expectedOneOf", "ожидалось одно из: {0}", list));
    }
    const auto percent = [&] { return asIntInRange(field(object, "percent", path), child(path, "percent"), 0, 1000); };
    const auto points = [&] { return asIntInRange(field(object, "value", path), child(path, "value"), -100, 100); };
    switch (trait.type) {
    case TraitType::ParamRate:
        trait.param = paramField(object, path);
        trait.value = percent();
        break;
    case TraitType::ElementRate:
        trait.element = asNonEmptyString(field(object, "element", path), child(path, "element"));
        trait.value = percent();
        break;
    case TraitType::AttackElement:
        trait.element = asNonEmptyString(field(object, "element", path), child(path, "element"));
        break;
    case TraitType::StateRate:
        trait.state = asIntInRange(field(object, "state", path), child(path, "state"), 1, kMaxRecordId);
        trait.value = percent();
        break;
    case TraitType::StateResist:
        trait.state = asIntInRange(field(object, "state", path), child(path, "state"), 1, kMaxRecordId);
        break;
    case TraitType::Hit:
    case TraitType::Evasion:
    case TraitType::Critical:
    case TraitType::Initiative:
        trait.value = points();
        break;
    case TraitType::TargetRate:
        trait.value = percent();
        break;
    }
    return trait;
}

std::vector<Trait> traitsField(const Json& object, const std::string& path) {
    std::vector<Trait> traits;
    const Json* list = optionalField(object, "traits");
    if (list == nullptr) {
        return traits;
    }
    const std::string listPath = child(path, "traits");
    requireArray(*list, listPath);
    for (std::size_t i = 0; i < list->size(); ++i) {
        traits.push_back(parseTrait((*list)[i], element(listPath, i)));
    }
    return traits;
}

TurnCondition parseTurnCondition(const Json& value, const std::string& path) {
    requireObject(value, path);
    TurnCondition turn;
    turn.a = asIntInRange(field(value, "a", path), child(path, "a"), 0, 9999);
    if (const Json* b = optionalField(value, "b")) {
        turn.b = asIntInRange(*b, child(path, "b"), 0, 9999);
    }
    return turn;
}

// Общий разбор раздела: документ формата format, массив listKey из записей с уникальным "id".
template <typename T, typename ParseOne>
LoadResult<std::vector<T>> parseRecords(std::span<const std::uint8_t> bytes, std::string_view sourceName,
                                        std::string_view format, std::string_view listKey, ParseOne parseOne) {
    return guard<std::vector<T>>(sourceName, [&] {
        const Json document = parseDocument(bytes, format);
        const std::string listPath(listKey);
        const Json& list = requireArray(field(document, listKey, {}), listPath);
        std::vector<T> records;
        records.reserve(list.size());
        for (std::size_t i = 0; i < list.size(); ++i) {
            const std::string path = element(listPath, i);
            requireObject(list[i], path);
            T record = parseOne(list[i], path);
            const bool duplicate =
                std::any_of(records.begin(), records.end(), [&](const T& other) { return other.id == record.id; });
            if (duplicate) {
                fail(child(path, "id"), core::msg("db.duplicateId", "запись с ID {0} уже есть", record.id));
            }
            records.push_back(std::move(record));
        }
        return records;
    });
}

ClassDef parseClass(const Json& object, const std::string& path) {
    ClassDef def;
    def.id = recordId(object, path);
    def.name = asNonEmptyString(field(object, "name", path), child(path, "name"));
    def.exp = parseCurve(field(object, "exp", path), child(path, "exp"));
    if (def.exp.base < 1) {
        fail(child(child(path, "exp"), "base"), core::msg("db.expBase", "опыта до 2-го уровня нужно хотя бы 1"));
    }
    // Опыт до следующего уровня — base + growth × (k − 1); при отрицательном росте он убывает, и на
    // каком-то уровне шаг стал бы меньше 1: суммарный опыт перестал бы расти, а партия — терять
    // уровни при получении опыта. Проверяется последний шаг — до kMaxLevel.
    if (def.exp.growth < 0.0 && def.exp.base + def.exp.growth * (kMaxLevel - 2) < 1.0) {
        fail(child(child(path, "exp"), "growth"),
             core::msg("db.expGrowth",
                       "при таком росте опыт до {0}-го уровня перестаёт расти: шаг base + growth × {1} должен быть "
                       "не меньше 1",
                       kMaxLevel, kMaxLevel - 2));
    }
    const std::string paramsPath = child(path, "params");
    const Json& params = requireObject(field(object, "params", path), paramsPath);
    for (const auto& [key, value] : params.items()) {
        if (!paramByKey(key)) {
            fail(child(paramsPath, key), unknownParam());
        }
        (void)value;
    }
    for (const auto& [key, param] : kParamKeys) {
        def.params[static_cast<std::size_t>(param)] =
            parseCurve(field(params, key, paramsPath), child(paramsPath, key));
    }
    if (const Json* learnings = optionalField(object, "learnings")) {
        const std::string learningsPath = child(path, "learnings");
        requireArray(*learnings, learningsPath);
        for (std::size_t i = 0; i < learnings->size(); ++i) {
            const std::string entryPath = element(learningsPath, i);
            const Json& entry = requireObject((*learnings)[i], entryPath);
            Learning learning;
            learning.level = asIntInRange(field(entry, "level", entryPath), child(entryPath, "level"), 1, kMaxLevel);
            learning.skill = asIntInRange(field(entry, "skill", entryPath), child(entryPath, "skill"), 1, kMaxRecordId);
            def.learnings.push_back(learning);
        }
    }
    def.traits = traitsField(object, path);
    return def;
}

ActorDef parseActor(const Json& object, const std::string& path) {
    ActorDef def;
    def.id = recordId(object, path);
    def.name = asNonEmptyString(field(object, "name", path), child(path, "name"));
    def.classId = asIntInRange(field(object, "class", path), child(path, "class"), 1, kMaxRecordId);
    if (const Json* level = optionalField(object, "level")) {
        def.initialLevel = asIntInRange(*level, child(path, "level"), 1, kMaxLevel);
    }
    if (const Json* maxLevel = optionalField(object, "maxLevel")) {
        def.maxLevel = asIntInRange(*maxLevel, child(path, "maxLevel"), 1, kMaxLevel);
    }
    if (def.initialLevel > def.maxLevel) {
        fail(child(path, "level"),
             core::msg("db.levelAboveMax", "начальный уровень больше максимального ({0})", def.maxLevel));
    }
    def.sheet = stringField(object, "sheet", path, {});
    def.portrait = stringField(object, "portrait", path, {});
    if (const Json* equipment = optionalField(object, "equipment")) {
        const std::string equipmentPath = child(path, "equipment");
        requireObject(*equipment, equipmentPath);
        for (const auto& [slot, value] : equipment->items()) {
            def.equipment.emplace(slot, asIntInRange(value, child(equipmentPath, slot), 1, kMaxRecordId));
        }
    }
    def.skills = idList(object, "skills", path);
    def.traits = traitsField(object, path);
    return def;
}

ItemEffect parseEffect(const Json& object, const std::string& path) {
    requireObject(object, path);
    ItemEffect effect;
    const std::string typePath = child(path, "type");
    const std::string type = asNonEmptyString(field(object, "type", path), typePath);
    if (type == "recover-hp" || type == "recover-mp") {
        effect.type = type == "recover-hp" ? EffectType::RecoverHp : EffectType::RecoverMp;
        if (const Json* value = optionalField(object, "value")) {
            effect.value = asIntInRange(*value, child(path, "value"), 0, kMaxParamValue);
        }
        if (const Json* percent = optionalField(object, "percent")) {
            effect.percent = asIntInRange(*percent, child(path, "percent"), 0, 100);
        }
        if (effect.value == 0 && effect.percent == 0) {
            fail(path, core::msg("db.recoverEmpty", "восстановление без \"value\" и \"percent\" ничего не делает"));
        }
    } else if (type == "common-event") {
        effect.type = EffectType::CommonEvent;
        effect.commonEvent = asIntInRange(field(object, "id", path), child(path, "id"), 1, 9999);
    } else if (type == "add-state" || type == "remove-state") {
        effect.type = type == "add-state" ? EffectType::AddState : EffectType::RemoveState;
        effect.state = asIntInRange(field(object, "state", path), child(path, "state"), 1, kMaxRecordId);
        effect.chance = intRange(object, "chance", path, 0, 100, 100);
    } else if (type == "buff" || type == "debuff") {
        effect.type = type == "buff" ? EffectType::Buff : EffectType::Debuff;
        effect.param = paramField(object, path);
        effect.turns = intRange(object, "turns", path, 1, 99, 3);
        effect.chance = intRange(object, "chance", path, 0, 100, 100);
    } else if (type == "grow") {
        effect.type = EffectType::Grow;
        effect.param = paramField(object, path);
        effect.value = asIntInRange(field(object, "value", path), child(path, "value"), -9999, 9999);
    } else if (type == "learn-skill") {
        effect.type = EffectType::LearnSkill;
        effect.skill = asIntInRange(field(object, "skill", path), child(path, "skill"), 1, kMaxRecordId);
    } else {
        fail(typePath, core::msg("db.effectType", "ожидалось одно из: {0}",
                                 "\"recover-hp\", \"recover-mp\", \"common-event\", \"add-state\", \"remove-state\", "
                                 "\"buff\", \"debuff\", \"grow\", \"learn-skill\""));
    }
    return effect;
}

ItemDef parseItem(const Json& object, const std::string& path) {
    ItemDef def;
    def.id = recordId(object, path);
    def.name = asNonEmptyString(field(object, "name", path), child(path, "name"));
    def.description = stringField(object, "description", path, {});
    def.icon = iconField(object, path);
    def.price = priceField(object, path);
    def.consumable = boolField(object, "consumable", path, true);
    if (const Json* occasion = optionalField(object, "occasion")) {
        const std::string occasionPath = child(path, "occasion");
        const std::string name = asString(*occasion, occasionPath);
        if (name == "always") {
            def.occasion = ItemOccasion::Always;
        } else if (name == "menu") {
            def.occasion = ItemOccasion::Menu;
        } else if (name == "battle") {
            def.occasion = ItemOccasion::Battle;
        } else if (name == "never") {
            def.occasion = ItemOccasion::Never;
        } else {
            fail(occasionPath, core::msg("db.occasion", "ожидалось \"always\", \"menu\", \"battle\" или \"never\""));
        }
    }
    if (const Json* scope = optionalField(object, "scope")) {
        const std::string scopePath = child(path, "scope");
        const std::string name = asString(*scope, scopePath);
        if (name == "actor") {
            def.scope = ItemScope::Actor;
        } else if (name == "party") {
            def.scope = ItemScope::Party;
        } else if (name == "none") {
            def.scope = ItemScope::None;
        } else if (name == "dead-actor") {
            def.scope = ItemScope::DeadActor;
        } else {
            fail(scopePath, core::msg("db.menuScope", "ожидалось \"actor\", \"dead-actor\", \"party\" или \"none\""));
        }
    }
    if (const Json* effects = optionalField(object, "effects")) {
        const std::string effectsPath = child(path, "effects");
        requireArray(*effects, effectsPath);
        for (std::size_t i = 0; i < effects->size(); ++i) {
            def.effects.push_back(parseEffect((*effects)[i], element(effectsPath, i)));
        }
    }
    def.animation = intRange(object, "animation", path, 0, kMaxRecordId, 0);
    return def;
}

// Необязательные прибавки к параметрам: "params": { "attack": 4, "agility": -1 }.
ParamArray paramBonuses(const Json& object, const std::string& path) {
    ParamArray result{};
    if (const Json* params = optionalField(object, "params")) {
        const std::string paramsPath = child(path, "params");
        requireObject(*params, paramsPath);
        for (const auto& [key, value] : params->items()) {
            const std::optional<Param> param = paramByKey(key);
            if (!param) {
                fail(child(paramsPath, key), unknownParam());
            }
            result[static_cast<std::size_t>(*param)] =
                asIntInRange(value, child(paramsPath, key), -kMaxParamValue, kMaxParamValue);
        }
    }
    return result;
}

// Вещь: ровно одно из полей "item", "weapon", "armor", "accessory" (allowItem — можно ли предмет).
ItemRef itemRefOf(const Json& object, const std::string& path, bool allowItem) {
    if (optionalField(object, "equipment") != nullptr) {
        fail(child(path, "equipment"),
             core::msg(
                 "db.equipmentSplit",
                 "снаряжение разделено на три вида: вместо \"equipment\" — \"weapon\", \"armor\" или \"accessory\""));
    }
    std::optional<ItemRef> found;
    for (std::size_t k = allowItem ? 0 : 1; k < kItemKindCount; ++k) {
        const auto kind = static_cast<ItemKind>(k);
        const std::string key(itemKindKey(kind));
        if (const Json* value = optionalField(object, key)) {
            if (found) {
                fail(path, core::msg("db.itemKindMany", "у вещи несколько полей вида — нужно одно"));
            }
            found = ItemRef{kind, asIntInRange(*value, child(path, key), 1, kMaxRecordId)};
        }
    }
    if (!found) {
        fail(path,
             allowItem
                 ? core::msg("db.itemKindNone", "нужно одно из полей: \"item\" (ID предмета), \"weapon\" (оружия), "
                                                "\"armor\" (экипировки) или \"accessory\" (аксессуара)")
                 : core::msg("db.equipmentKindNone", "нужно одно из полей: \"weapon\" (ID оружия), "
                                                     "\"armor\" (экипировки) или \"accessory\" (аксессуара)"));
    }
    return *found;
}

SetDef parseSet(const Json& object, const std::string& path) {
    SetDef def;
    def.id = recordId(object, path);
    def.name = asNonEmptyString(field(object, "name", path), child(path, "name"));
    def.description = stringField(object, "description", path, {});
    const std::string itemsPath = child(path, "items");
    const Json& items = requireArray(field(object, "items", path), itemsPath);
    for (std::size_t i = 0; i < items.size(); ++i) {
        const std::string itemPath = element(itemsPath, i);
        def.items.push_back(itemRefOf(requireObject(items[i], itemPath), itemPath, false));
    }
    def.params = paramBonuses(object, path);
    def.traits = traitsField(object, path);
    return def;
}

EquipmentDef parseEquipmentRecord(ItemKind kind, const Json& object, const std::string& path) {
    EquipmentDef def;
    def.kind = kind;
    def.id = recordId(object, path);
    def.name = asNonEmptyString(field(object, "name", path), child(path, "name"));
    def.description = stringField(object, "description", path, {});
    def.icon = iconField(object, path);
    def.price = priceField(object, path);
    def.slot = asNonEmptyString(field(object, "slot", path), child(path, "slot"));
    def.params = paramBonuses(object, path);
    if (const Json* classes = optionalField(object, "classes")) {
        const std::string classesPath = child(path, "classes");
        requireArray(*classes, classesPath);
        for (std::size_t i = 0; i < classes->size(); ++i) {
            def.classes.push_back(asIntInRange((*classes)[i], element(classesPath, i), 1, kMaxRecordId));
        }
    }
    def.traits = traitsField(object, path);
    def.animation = intRange(object, "animation", path, 0, kMaxRecordId, 0);
    return def;
}

constexpr std::pair<std::string_view, ItemOccasion> kOccasions[] = {{"always", ItemOccasion::Always},
                                                                    {"menu", ItemOccasion::Menu},
                                                                    {"battle", ItemOccasion::Battle},
                                                                    {"never", ItemOccasion::Never}};

constexpr std::pair<std::string_view, SkillScope> kSkillScopes[] = {
    {"enemy", SkillScope::Enemy},       {"all-enemies", SkillScope::AllEnemies},
    {"ally", SkillScope::Ally},         {"all-allies", SkillScope::AllAllies},
    {"user", SkillScope::User},         {"none", SkillScope::None},
    {"dead-ally", SkillScope::DeadAlly}};

constexpr std::pair<std::string_view, DamageType> kDamageTypes[] = {{"none", DamageType::None},
                                                                    {"hp-damage", DamageType::HpDamage},
                                                                    {"hp-recover", DamageType::HpRecover},
                                                                    {"mp-damage", DamageType::MpDamage},
                                                                    {"mp-recover", DamageType::MpRecover}};

constexpr std::pair<std::string_view, HitType> kHitTypes[] = {
    {"certain", HitType::Certain}, {"physical", HitType::Physical}, {"magical", HitType::Magical}};

constexpr std::pair<std::string_view, FormulaStat> kFormulaStats[] = {
    {"maxHp", FormulaStat::MaxHp},
    {"maxMp", FormulaStat::MaxMp},
    {"attack", FormulaStat::Attack},
    {"defense", FormulaStat::Defense},
    {"magicAttack", FormulaStat::MagicAttack},
    {"magicDefense", FormulaStat::MagicDefense},
    {"agility", FormulaStat::Agility},
    {"luck", FormulaStat::Luck},
    {"hp", FormulaStat::Hp},
    {"mp", FormulaStat::Mp},
    {"level", FormulaStat::Level},
};

SkillDef parseSkill(const Json& object, const std::string& path) {
    SkillDef def;
    def.id = recordId(object, path);
    def.name = asNonEmptyString(field(object, "name", path), child(path, "name"));
    def.description = stringField(object, "description", path, {});
    def.icon = iconField(object, path);
    def.mpCost = intRange(object, "mpCost", path, 0, kMaxParamValue, 0);
    def.scope = enumField(object, "scope", path, kSkillScopes, SkillScope::Enemy);
    def.hitType = enumField(object, "hitType", path, kHitTypes, HitType::Certain);
    def.successRate = intRange(object, "successRate", path, 0, 100, 100);
    def.occasion = enumField(object, "occasion", path, kOccasions, ItemOccasion::Battle);
    if (const Json* damage = optionalField(object, "damage")) {
        const std::string damagePath = child(path, "damage");
        requireObject(*damage, damagePath);
        def.damage.type = enumField(*damage, "type", damagePath, kDamageTypes, DamageType::None);
        if (def.damage.type == DamageType::None) {
            fail(child(damagePath, "type"),
                 core::msg("db.damageType",
                           "у урона нужен тип: \"hp-damage\", \"hp-recover\", \"mp-damage\" или \"mp-recover\""));
        }
        def.damage.formula = asNonEmptyString(field(*damage, "formula", damagePath), child(damagePath, "formula"));
        def.damage.variance = intRange(*damage, "variance", damagePath, 0, 100, 20);
        def.damage.critical = boolField(*damage, "critical", damagePath, false);
        def.damage.element = stringField(*damage, "element", damagePath, {});
    }
    if (const Json* effects = optionalField(object, "effects")) {
        const std::string effectsPath = child(path, "effects");
        requireArray(*effects, effectsPath);
        for (std::size_t i = 0; i < effects->size(); ++i) {
            def.effects.push_back(parseEffect((*effects)[i], element(effectsPath, i)));
        }
    }
    def.message = stringField(object, "message", path, {});
    def.animation = intRange(object, "animation", path, -1, kMaxRecordId, 0);
    return def;
}

EnemyActionCondition parseActionCondition(const Json& object, const std::string& path, const Database* database) {
    requireObject(object, path);
    EnemyActionCondition condition;
    if (const Json* turn = optionalField(object, "turn")) {
        condition.turn = parseTurnCondition(*turn, child(path, "turn"));
    }
    const auto range = [&](std::string_view key, int& min, int& max) {
        const Json* value = optionalField(object, key);
        if (value == nullptr) {
            return;
        }
        const std::string rangePath = child(path, key);
        requireObject(*value, rangePath);
        min = intRange(*value, "min", rangePath, 0, 100, 0);
        max = intRange(*value, "max", rangePath, 0, 100, 100);
        if (min > max) {
            fail(rangePath, core::msg("db.minAboveMax", "\"min\" больше \"max\""));
        }
    };
    range("hp", condition.hpMin, condition.hpMax);
    range("mp", condition.mpMin, condition.mpMax);
    condition.state = intRange(object, "state", path, 1, kMaxRecordId, 0);
    condition.partyLevel = intRange(object, "partyLevel", path, 1, kMaxLevel, 0);
    if (const Json* sw = optionalField(object, "switch")) {
        condition.switchId = parseSwitchId(*sw, child(path, "switch"), database);
    }
    return condition;
}

EnemyDef parseEnemy(const Json& object, const std::string& path, const Database* database) {
    EnemyDef def;
    def.id = recordId(object, path);
    def.name = asNonEmptyString(field(object, "name", path), child(path, "name"));
    def.image = stringField(object, "image", path, {});
    def.level = intRange(object, "level", path, 1, kMaxLevel, 1);
    const std::string paramsPath = child(path, "params");
    const Json& params = requireObject(field(object, "params", path), paramsPath);
    for (const auto& [key, value] : params.items()) {
        if (!paramByKey(key)) {
            fail(child(paramsPath, key), unknownParam());
        }
        (void)value;
    }
    for (const auto& [key, param] : kParamKeys) {
        const int min = param == Param::MaxHp ? 1 : 0;
        def.params[static_cast<std::size_t>(param)] =
            asIntInRange(field(params, key, paramsPath), child(paramsPath, key), min, kMaxParamValue);
    }
    def.exp = intRange(object, "exp", path, 0, kMaxParamValue, 0);
    def.gold = intRange(object, "gold", path, 0, kMaxGold, 0);
    if (const Json* drops = optionalField(object, "drops")) {
        const std::string dropsPath = child(path, "drops");
        requireArray(*drops, dropsPath);
        for (std::size_t i = 0; i < drops->size(); ++i) {
            const std::string dropPath = element(dropsPath, i);
            const Json& entry = requireObject((*drops)[i], dropPath);
            const ItemRef ref = itemRefOf(entry, dropPath, true);
            EnemyDrop drop;
            drop.kind = ref.kind;
            drop.id = ref.id;
            drop.chance = intRange(entry, "chance", dropPath, 1, 100, 100);
            def.drops.push_back(drop);
        }
    }
    if (const Json* actions = optionalField(object, "actions")) {
        const std::string actionsPath = child(path, "actions");
        requireArray(*actions, actionsPath);
        for (std::size_t i = 0; i < actions->size(); ++i) {
            const std::string actionPath = element(actionsPath, i);
            const Json& entry = requireObject((*actions)[i], actionPath);
            EnemyAction action;
            action.skill = asIntInRange(field(entry, "skill", actionPath), child(actionPath, "skill"), 1, kMaxRecordId);
            action.weight = intRange(entry, "weight", actionPath, 1, 100, 5);
            if (const Json* condition = optionalField(entry, "condition")) {
                action.condition = parseActionCondition(*condition, child(actionPath, "condition"), database);
            }
            constexpr std::pair<std::string_view, EnemyTargeting> kTargeting[] = {{"random", EnemyTargeting::Random},
                                                                                  {"weakest", EnemyTargeting::Weakest}};
            action.targeting = enumField(entry, "target", actionPath, kTargeting, EnemyTargeting::Random);
            def.actions.push_back(action);
        }
    }
    def.traits = traitsField(object, path);
    def.attackAnimation = intRange(object, "attackAnimation", path, 0, kMaxRecordId, 0);
    return def;
}

double fractionField(const Json& object, std::string_view key, const std::string& path, double fallback) {
    const Json* value = optionalField(object, key);
    if (value == nullptr) {
        return fallback;
    }
    const std::string valuePath = child(path, key);
    const double number = asNumber(*value, valuePath);
    if (!(number >= 0.0 && number <= 1.0)) {
        fail(valuePath, core::msg("db.fraction", "ожидалась доля от 0 до 1"));
    }
    return number;
}

TroopPage parseTroopPage(const Json& object, const std::string& path, const Database* database) {
    requireObject(object, path);
    TroopPage page;
    if (const Json* conditions = optionalField(object, "conditions")) {
        const std::string condPath = child(path, "conditions");
        requireObject(*conditions, condPath);
        TroopPageConditions& c = page.conditions;
        if (const Json* turn = optionalField(*conditions, "turn")) {
            c.turn = parseTurnCondition(*turn, child(condPath, "turn"));
        }
        if (const Json* enemyHp = optionalField(*conditions, "enemyHp")) {
            const std::string hpPath = child(condPath, "enemyHp");
            requireObject(*enemyHp, hpPath);
            c.enemy = asIntInRange(field(*enemyHp, "enemy", hpPath), child(hpPath, "enemy"), 0, 7);
            c.enemyHpMax = intRange(*enemyHp, "max", hpPath, 0, 100, 100);
        }
        if (const Json* actorHp = optionalField(*conditions, "actorHp")) {
            const std::string hpPath = child(condPath, "actorHp");
            requireObject(*actorHp, hpPath);
            c.actor = asIntInRange(field(*actorHp, "actor", hpPath), child(hpPath, "actor"), 1, kMaxRecordId);
            c.actorHpMax = intRange(*actorHp, "max", hpPath, 0, 100, 100);
        }
        if (const Json* sw = optionalField(*conditions, "switch")) {
            c.switchId = parseSwitchId(*sw, child(condPath, "switch"), database);
        }
    }
    constexpr std::pair<std::string_view, TroopSpan> kSpans[] = {
        {"battle", TroopSpan::Battle}, {"turn", TroopSpan::Turn}, {"moment", TroopSpan::Moment}};
    page.span = enumField(object, "span", path, kSpans, TroopSpan::Battle);
    if (const Json* commands = optionalField(object, "commands")) {
        page.commands = parseCommandList(*commands, child(path, "commands"), database, /*troopsKnown=*/false);
    }
    return page;
}

TroopDef parseTroop(const Json& object, const std::string& path, const Database* database) {
    TroopDef def;
    def.id = recordId(object, path);
    def.name = stringField(object, "name", path, {});
    def.background = stringField(object, "background", path, {});
    def.music = stringField(object, "music", path, {});
    const std::string membersPath = child(path, "members");
    const Json& members = requireArray(field(object, "members", path), membersPath);
    if (members.empty() || members.size() > 8) {
        fail(membersPath, core::msg("db.troopSize", "в группе от 1 до 8 врагов"));
    }
    for (std::size_t i = 0; i < members.size(); ++i) {
        const std::string memberPath = element(membersPath, i);
        const Json& entry = requireObject(members[i], memberPath);
        TroopMember member;
        member.enemy = asIntInRange(field(entry, "enemy", memberPath), child(memberPath, "enemy"), 1, kMaxRecordId);
        // Без "x" враги стоят поровну по ширине.
        member.x =
            fractionField(entry, "x", memberPath, (static_cast<double>(i) + 0.5) / static_cast<double>(members.size()));
        member.y = fractionField(entry, "y", memberPath, 0.85);
        def.members.push_back(member);
    }
    if (const Json* pages = optionalField(object, "pages")) {
        const std::string pagesPath = child(path, "pages");
        requireArray(*pages, pagesPath);
        for (std::size_t i = 0; i < pages->size(); ++i) {
            def.pages.push_back(parseTroopPage((*pages)[i], element(pagesPath, i), database));
        }
    }
    return def;
}

StateDef parseState(const Json& object, const std::string& path) {
    StateDef def;
    def.id = recordId(object, path);
    def.name = asNonEmptyString(field(object, "name", path), child(path, "name"));
    def.icon = iconField(object, path);
    def.priority = intRange(object, "priority", path, 0, 100, 50);
    constexpr std::pair<std::string_view, StateRestriction> kRestrictions[] = {
        {"none", StateRestriction::None},
        {"cannot-act", StateRestriction::CannotAct},
        {"attack-enemy", StateRestriction::AttackEnemy},
        {"attack-anyone", StateRestriction::AttackAnyone},
        {"attack-ally", StateRestriction::AttackAlly},
    };
    def.restriction = enumField(object, "restriction", path, kRestrictions, StateRestriction::None);
    def.removeAtBattleEnd = boolField(object, "removeAtBattleEnd", path, false);
    if (const Json* turns = optionalField(object, "turns")) {
        const std::string turnsPath = child(path, "turns");
        requireObject(*turns, turnsPath);
        def.minTurns = asIntInRange(field(*turns, "min", turnsPath), child(turnsPath, "min"), 1, 99);
        def.maxTurns = intRange(*turns, "max", turnsPath, def.minTurns, 99, def.minTurns);
    }
    def.removeByDamage = intRange(object, "removeByDamage", path, 0, 100, 0);
    def.removeBySteps = intRange(object, "removeBySteps", path, 0, 99999, 0);
    if (const Json* slip = optionalField(object, "slip")) {
        const std::string slipPath = child(path, "slip");
        requireObject(*slip, slipPath);
        def.slipHp = intRange(*slip, "hp", slipPath, -100, 100, 0);
        def.slipMp = intRange(*slip, "mp", slipPath, -100, 100, 0);
    }
    def.traits = traitsField(object, path);
    if (const Json* messages = optionalField(object, "messages")) {
        const std::string messagesPath = child(path, "messages");
        requireObject(*messages, messagesPath);
        def.messageInflicted = stringField(*messages, "inflicted", messagesPath, {});
        def.messagePersist = stringField(*messages, "persist", messagesPath, {});
        def.messageRemoved = stringField(*messages, "removed", messagesPath, {});
    }
    return def;
}

BattleSystemDef parseBattleSystem(const Json& object, const std::string& path) {
    requireObject(object, path);
    BattleSystemDef battle;
    constexpr std::pair<std::string_view, BattleView> kViews[] = {{"front", BattleView::Front}};
    constexpr std::pair<std::string_view, TurnOrder> kOrders[] = {{"d20", TurnOrder::D20}};
    battle.view = enumField(object, "view", path, kViews, BattleView::Front);
    battle.turnOrder = enumField(object, "turnOrder", path, kOrders, TurnOrder::D20);
    battle.attackSkill = intRange(object, "attackSkill", path, 1, kMaxRecordId, 1);
    battle.criticalRate = intRange(object, "criticalRate", path, 0, 100, 5);
    battle.background = stringField(object, "background", path, {});
    battle.knockoutState = intRange(object, "knockoutState", path, 1, kMaxRecordId, 0);
    battle.slipDeathOnMap = boolField(object, "slipDeathOnMap", path, false);
    battle.rumbleOnHit = boolField(object, "rumbleOnHit", path, true);
    battle.attackAnimation = intRange(object, "attackAnimation", path, 0, kMaxRecordId, 0);
    battle.music = stringField(object, "music", path, {});
    battle.defeatMusic = stringField(object, "defeatMusic", path, {});
    if (const Json* sounds = optionalField(object, "sounds")) {
        const std::string soundsPath = child(path, "sounds");
        requireObject(*sounds, soundsPath);
        BattleSounds& out = battle.sounds;
        const std::pair<std::string_view, std::string*> kSounds[] = {{"start", &out.start},
                                                                     {"enemyDamage", &out.enemyDamage},
                                                                     {"enemyCollapse", &out.enemyCollapse},
                                                                     {"actorDamage", &out.actorDamage},
                                                                     {"actorCollapse", &out.actorCollapse},
                                                                     {"recovery", &out.recovery},
                                                                     {"miss", &out.miss},
                                                                     {"evade", &out.evade},
                                                                     {"escape", &out.escape}};
        for (const auto& [key, value] : sounds->items()) {
            const auto known = std::find_if(std::begin(kSounds), std::end(kSounds),
                                            [&key](const auto& entry) { return entry.first == key; });
            if (known == std::end(kSounds)) {
                fail(child(soundsPath, key), core::msg("db.unknownBattleSound",
                                                       "неизвестный звук боя (есть: start, enemyDamage, enemyCollapse, "
                                                       "actorDamage, actorCollapse, recovery, miss, evade, escape)"));
            }
            *known->second = asString(value, child(soundsPath, key));
        }
    }
    const Json* params = optionalField(object, "params");
    if (params == nullptr) {
        battle.params = defaultFormulaParams();
        return battle;
    }
    const std::string paramsPath = child(path, "params");
    requireArray(*params, paramsPath);
    for (std::size_t i = 0; i < params->size(); ++i) {
        const std::string entryPath = element(paramsPath, i);
        const Json& entry = requireObject((*params)[i], entryPath);
        FormulaParam param;
        param.key = asNonEmptyString(field(entry, "key", entryPath), child(entryPath, "key"));
        if (!validGameName(param.key)) {
            fail(child(entryPath, "key"),
                 core::msg("db.formulaName", "имя в формулах — латинские буквы, цифры и «_», не с цифры"));
        }
        for (const FormulaParam& other : battle.params) {
            if (other.key == param.key) {
                fail(child(entryPath, "key"),
                     core::msg("db.formulaNameTaken", "имя \"{0}\" уже есть в таблице", param.key));
            }
        }
        (void)field(entry, "stat", entryPath); // обязательное
        param.stat = enumField(entry, "stat", entryPath, kFormulaStats, FormulaStat::Attack);
        param.name = stringField(entry, "name", entryPath, {});
        battle.params.push_back(std::move(param));
    }
    return battle;
}

std::map<int, std::string> parseNameMap(const Json& document, std::string_view key) {
    std::map<int, std::string> names;
    const Json* object = optionalField(document, key);
    if (object == nullptr) {
        return names;
    }
    const std::string path(key);
    requireObject(*object, path);
    for (const auto& [idText, value] : object->items()) {
        const std::string entryPath = child(path, idText);
        const std::optional<int> number = numberKey(idText);
        if (!number || *number < 1 || *number > kMaxRecordId) {
            fail(entryPath, core::msg("db.nameKey", "ключ — номер от 1 до {0} без нулей впереди", kMaxRecordId));
        }
        const int id = *number;
        std::string name = asNonEmptyString(value, entryPath);
        if (!validGameName(name)) {
            fail(entryPath, core::msg("db.gameName", "имя — латинские буквы, цифры и «_», не с цифры"));
        }
        for (const auto& [otherId, otherName] : names) {
            if (otherName == name) {
                fail(entryPath, core::msg("db.nameTaken", "имя \"{0}\" уже занято номером {1}", name, otherId));
            }
        }
        names.emplace(id, std::move(name));
    }
    return names;
}

template <typename T> const T* findRecord(const std::vector<T>& records, int id) noexcept {
    for (const T& record : records) {
        if (record.id == id) {
            return &record;
        }
    }
    return nullptr;
}

DataIssue issue(const std::string& source, const std::string& path, const std::string& what) {
    return fieldIssue(source, path, what);
}

// Ссылки на записи других разделов: «состояния 9 нет в states.json».
std::string noState(int id, const std::string& source) {
    return core::msg("db.noState", "состояния {0} нет в {1}", id, source);
}
std::string noSkill(int id, const std::string& source) {
    return core::msg("db.noSkill", "навыка {0} нет в {1}", id, source);
}
std::string noClass(int id, const std::string& source) {
    return core::msg("db.noClass", "класса {0} нет в {1}", id, source);
}
std::string noActor(int id, const std::string& source) {
    return core::msg("db.noActor", "персонажа {0} нет в {1}", id, source);
}
std::string noElement(const std::string& id, const std::string& source) {
    return core::msg("db.noElement", "стихии \"{0}\" нет в {1} (поле «elements»)", id, source);
}

// Вещи по виду: «оружия 3 нет в weapons.json», «слот — для экипировки», «а это аксессуар».
std::string kindMissing(ItemKind kind, int id, const std::string& source) {
    switch (kind) {
    case ItemKind::Weapon:
        return core::msg("db.noWeapon", "оружия {0} нет в {1}", id, source);
    case ItemKind::Armor:
        return core::msg("db.noArmor", "экипировки {0} нет в {1}", id, source);
    case ItemKind::Accessory:
        return core::msg("db.noAccessory", "аксессуара {0} нет в {1}", id, source);
    case ItemKind::Item:
        break;
    }
    return core::msg("db.noItem", "предмета {0} нет в {1}", id, source);
}
std::string kindNoun(ItemKind kind) {
    switch (kind) {
    case ItemKind::Weapon:
        return core::msg("db.forWeapons", "оружия");
    case ItemKind::Armor:
        return core::msg("db.forArmors", "экипировки");
    case ItemKind::Accessory:
        return core::msg("db.forAccessories", "аксессуаров");
    case ItemKind::Item:
        break;
    }
    return core::msg("db.forItems", "предметов");
}
std::string kindName(ItemKind kind) {
    switch (kind) {
    case ItemKind::Weapon:
        return core::msg("db.isWeapon", "оружие");
    case ItemKind::Armor:
        return core::msg("db.isArmor", "экипировка");
    case ItemKind::Accessory:
        return core::msg("db.isAccessory", "аксессуар");
    case ItemKind::Item:
        break;
    }
    return core::msg("db.isItem", "предмет");
}
std::string_view kindList(ItemKind kind) {
    constexpr std::string_view kList[] = {"items", "weapons", "armors", "accessories"};
    return kList[static_cast<std::size_t>(kind)];
}
const std::string& kindSource(const DatabaseSources& sources, ItemKind kind) {
    switch (kind) {
    case ItemKind::Weapon:
        return sources.weapons;
    case ItemKind::Armor:
        return sources.armors;
    case ItemKind::Accessory:
        return sources.accessories;
    case ItemKind::Item:
        break;
    }
    return sources.items;
}

// Ссылки особенностей: состояния и стихии.
DataIssue checkTraits(const Database& db, const std::vector<Trait>& traits, const std::string& source,
                      const std::string& path, const DatabaseSources& sources) {
    for (std::size_t i = 0; i < traits.size(); ++i) {
        const Trait& trait = traits[i];
        const std::string traitPath = element(child(path, "traits"), i);
        if ((trait.type == TraitType::StateRate || trait.type == TraitType::StateResist) &&
            db.state(trait.state) == nullptr) {
            return issue(source, child(traitPath, "state"), noState(trait.state, sources.states));
        }
        if ((trait.type == TraitType::ElementRate || trait.type == TraitType::AttackElement) &&
            db.system.element(trait.element) == nullptr) {
            return issue(source, child(traitPath, "element"), noElement(trait.element, sources.system));
        }
    }
    return {};
}

// Ссылки эффектов: состояния и навыки.
DataIssue checkEffects(const Database& db, const std::vector<ItemEffect>& effects, const std::string& source,
                       const std::string& path, const DatabaseSources& sources) {
    for (std::size_t i = 0; i < effects.size(); ++i) {
        const ItemEffect& effect = effects[i];
        const std::string effectPath = element(child(path, "effects"), i);
        if ((effect.type == EffectType::AddState || effect.type == EffectType::RemoveState) &&
            db.state(effect.state) == nullptr) {
            return issue(source, child(effectPath, "state"), noState(effect.state, sources.states));
        }
        if (effect.type == EffectType::LearnSkill && db.skill(effect.skill) == nullptr) {
            return issue(source, child(effectPath, "skill"), noSkill(effect.skill, sources.skills));
        }
    }
    return {};
}

DataIssue validateTraitsAndEffects(const Database& db, const DatabaseSources& sources) {
    DataIssue problem;
    const auto check = [&problem](DataIssue found) {
        if (problem.empty()) {
            problem = std::move(found);
        }
        return problem.empty();
    };
    for (std::size_t i = 0; i < db.classes.size() && problem.empty(); ++i) {
        const ClassDef& def = db.classes[i];
        const std::string path = element("classes", i);
        check(checkTraits(db, def.traits, sources.classes, path, sources));
        for (std::size_t k = 0; k < def.learnings.size() && problem.empty(); ++k) {
            if (db.skill(def.learnings[k].skill) == nullptr) {
                check(issue(sources.classes, child(element(child(path, "learnings"), k), "skill"),
                            noSkill(def.learnings[k].skill, sources.skills)));
            }
        }
    }
    for (std::size_t i = 0; i < db.actors.size() && problem.empty(); ++i) {
        check(checkTraits(db, db.actors[i].traits, sources.actors, element("actors", i), sources));
    }
    for (const ItemKind kind : kEquipmentKinds) {
        const std::vector<EquipmentDef>& list = db.equipmentList(kind);
        for (std::size_t i = 0; i < list.size() && problem.empty(); ++i) {
            check(checkTraits(db, list[i].traits, kindSource(sources, kind), element(std::string(kindList(kind)), i),
                              sources));
        }
    }
    for (std::size_t i = 0; i < db.sets.size() && problem.empty(); ++i) {
        check(checkTraits(db, db.sets[i].traits, sources.sets, element("sets", i), sources));
    }
    for (std::size_t i = 0; i < db.states.size() && problem.empty(); ++i) {
        check(checkTraits(db, db.states[i].traits, sources.states, element("states", i), sources));
    }
    for (std::size_t i = 0; i < db.enemies.size() && problem.empty(); ++i) {
        const EnemyDef& enemy = db.enemies[i];
        const std::string path = element("enemies", i);
        check(checkTraits(db, enemy.traits, sources.enemies, path, sources));
        for (std::size_t k = 0; k < enemy.actions.size() && problem.empty(); ++k) {
            const int state = enemy.actions[k].condition.state;
            if (state != 0 && db.state(state) == nullptr) {
                check(issue(sources.enemies, child(child(element(child(path, "actions"), k), "condition"), "state"),
                            noState(state, sources.states)));
            }
        }
    }
    for (std::size_t i = 0; i < db.items.size() && problem.empty(); ++i) {
        check(checkEffects(db, db.items[i].effects, sources.items, element("items", i), sources));
    }
    for (std::size_t i = 0; i < db.skills.size() && problem.empty(); ++i) {
        const SkillDef& skill = db.skills[i];
        const std::string path = element("skills", i);
        check(checkEffects(db, skill.effects, sources.skills, path, sources));
        const std::string& elementId = skill.damage.element;
        if (problem.empty() && !elementId.empty() && elementId != "attack" && db.system.element(elementId) == nullptr) {
            check(issue(sources.skills, child(child(path, "damage"), "element"), noElement(elementId, sources.system)));
        }
    }
    for (std::size_t i = 0; i < db.troops.size() && problem.empty(); ++i) {
        const TroopDef& troop = db.troops[i];
        for (std::size_t k = 0; k < troop.pages.size() && problem.empty(); ++k) {
            const TroopPageConditions& c = troop.pages[k].conditions;
            const std::string condPath = child(element(child(element("troops", i), "pages"), k), "conditions");
            if (c.enemy && *c.enemy >= static_cast<int>(troop.members.size())) {
                check(issue(
                    sources.troops, child(child(condPath, "enemyHp"), "enemy"),
                    core::msg("db.troopMemberIndex", "в группе врагов только {0} (номера с 0)", troop.members.size())));
            } else if (c.actor && db.actor(*c.actor) == nullptr) {
                check(issue(sources.troops, child(child(condPath, "actorHp"), "actor"),
                            noActor(*c.actor, sources.actors)));
            }
        }
    }
    const int knockout = db.system.battle.knockoutState;
    if (problem.empty() && knockout != 0 && db.state(knockout) == nullptr) {
        check(issue(sources.system, "battle.knockoutState", noState(knockout, sources.states)));
    }
    return problem;
}

// Ссылки на анимации: навыки (-1 — анимация атаки), предметы, оружие, враги, система.
DataIssue validateAnimations(const Database& db, const DatabaseSources& sources) {
    const auto missing = [&](int id, const std::string& source, const std::string& path, bool allowAttack) {
        if (id == 0 || (allowAttack && id == -1) || db.animation(id) != nullptr) {
            return DataIssue{};
        }
        return issue(source, path, core::msg("db.noAnimation", "анимации {0} нет в {1}", id, sources.animations));
    };
    for (std::size_t i = 0; i < db.skills.size(); ++i) {
        if (DataIssue problem =
                missing(db.skills[i].animation, sources.skills, child(element("skills", i), "animation"), true);
            !problem.empty()) {
            return problem;
        }
    }
    for (std::size_t i = 0; i < db.items.size(); ++i) {
        if (DataIssue problem =
                missing(db.items[i].animation, sources.items, child(element("items", i), "animation"), false);
            !problem.empty()) {
            return problem;
        }
    }
    for (const ItemKind kind : kEquipmentKinds) {
        const std::vector<EquipmentDef>& list = db.equipmentList(kind);
        for (std::size_t i = 0; i < list.size(); ++i) {
            if (DataIssue problem = missing(list[i].animation, kindSource(sources, kind),
                                            child(element(std::string(kindList(kind)), i), "animation"), false);
                !problem.empty()) {
                return problem;
            }
        }
    }
    for (std::size_t i = 0; i < db.enemies.size(); ++i) {
        if (DataIssue problem = missing(db.enemies[i].attackAnimation, sources.enemies,
                                        child(element("enemies", i), "attackAnimation"), false);
            !problem.empty()) {
            return problem;
        }
    }
    return missing(db.system.battle.attackAnimation, sources.system, "battle.attackAnimation", false);
}

DataIssue validateBattle(const Database& db, const DatabaseSources& sources) {
    if (DataIssue problem = validateTraitsAndEffects(db, sources); !problem.empty()) {
        return problem;
    }
    for (std::size_t i = 0; i < db.actors.size(); ++i) {
        const ActorDef& actor = db.actors[i];
        for (std::size_t k = 0; k < actor.skills.size(); ++k) {
            if (db.skill(actor.skills[k]) == nullptr) {
                return issue(sources.actors, element(child(element("actors", i), "skills"), k),
                             noSkill(actor.skills[k], sources.skills));
            }
        }
    }
    for (std::size_t i = 0; i < db.enemies.size(); ++i) {
        const EnemyDef& enemy = db.enemies[i];
        const std::string path = element("enemies", i);
        for (std::size_t k = 0; k < enemy.actions.size(); ++k) {
            if (db.skill(enemy.actions[k].skill) == nullptr) {
                return issue(sources.enemies, child(element(child(path, "actions"), k), "skill"),
                             noSkill(enemy.actions[k].skill, sources.skills));
            }
        }
        for (std::size_t k = 0; k < enemy.drops.size(); ++k) {
            const EnemyDrop& drop = enemy.drops[k];
            const bool exists = drop.kind == ItemKind::Item ? db.item(drop.id) != nullptr
                                                            : db.equipmentDef(drop.kind, drop.id) != nullptr;
            if (!exists) {
                return issue(sources.enemies,
                             child(element(child(path, "drops"), k), std::string(itemKindKey(drop.kind))),
                             kindMissing(drop.kind, drop.id, kindSource(sources, drop.kind)));
            }
        }
    }
    for (std::size_t i = 0; i < db.troops.size(); ++i) {
        const TroopDef& troop = db.troops[i];
        for (std::size_t k = 0; k < troop.members.size(); ++k) {
            if (db.enemy(troop.members[k].enemy) == nullptr) {
                return issue(sources.troops, child(element(child(element("troops", i), "members"), k), "enemy"),
                             core::msg("db.noEnemy", "врага {0} нет в {1}", troop.members[k].enemy, sources.enemies));
            }
        }
    }
    if (DataIssue problem = validateAnimations(db, sources); !problem.empty()) {
        return problem;
    }
    // Навык атаки нужен, как только есть с кем драться.
    if (!db.troops.empty() && db.skill(db.system.battle.attackSkill) == nullptr) {
        return issue(sources.system, "battle.attackSkill",
                     core::msg("db.noAttackSkill",
                               "навыка {0} нет в {1} (команда «Атака» и действие врага по умолчанию)",
                               db.system.battle.attackSkill, sources.skills));
    }
    return {};
}

} // namespace

std::string_view paramKey(Param param) noexcept {
    for (const auto& [key, value] : kParamKeys) {
        if (value == param) {
            return key;
        }
    }
    return {};
}

std::optional<Param> paramByKey(std::string_view key) noexcept {
    for (const auto& [name, param] : kParamKeys) {
        if (name == key) {
            return param;
        }
    }
    return std::nullopt;
}

int Curve::at(int level) const noexcept {
    return clampToInt(static_cast<double>(base) + growth * static_cast<double>(level - 1));
}

int ClassDef::expForLevel(int level) const noexcept {
    if (level <= 1) {
        return 0;
    }
    // Сумма base + growth × (k − 1) по k от 1 до level − 1.
    const auto steps = static_cast<double>(level - 1);
    const double total = static_cast<double>(exp.base) * steps + exp.growth * steps * (steps - 1.0) / 2.0;
    return std::max(0, clampToInt(total));
}

int ClassDef::param(Param which, int level) const noexcept {
    return params[static_cast<std::size_t>(which)].at(level);
}

bool EquipmentDef::allowedFor(int classId) const noexcept {
    return classes.empty() || std::find(classes.begin(), classes.end(), classId) != classes.end();
}

const EquipSlotDef* SystemDef::slot(std::string_view id) const noexcept {
    for (const EquipSlotDef& slotDef : equipSlots) {
        if (slotDef.id == id) {
            return &slotDef;
        }
    }
    return nullptr;
}

bool validGameName(std::string_view name) noexcept {
    if (name.empty() || (name.front() >= '0' && name.front() <= '9')) {
        return false;
    }
    return std::all_of(name.begin(), name.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
    });
}

std::optional<int> NameTable::variableId(std::string_view name) const noexcept {
    for (const auto& [id, value] : variables) {
        if (value == name) {
            return id;
        }
    }
    return std::nullopt;
}

std::optional<int> NameTable::switchId(std::string_view name) const noexcept {
    for (const auto& [id, value] : switches) {
        if (value == name) {
            return id;
        }
    }
    return std::nullopt;
}

std::string rccfrgValidate(const FootstepSound& step) {
    if (step.file.empty()) {
        return core::msg("system.footstepNoFile", "у звука шага нет файла (\"file\")");
    }
    return {};
}

const EffectPresetDef* AudioSystemDef::effectPreset(std::string_view id) const noexcept {
    const auto it =
        std::find_if(effects.begin(), effects.end(), [&](const EffectPresetDef& def) { return def.id == id; });
    return it != effects.end() ? &*it : defaultEffectPreset(id);
}

std::vector<EffectPresetDef> AudioSystemDef::effectPresets() const {
    std::vector<EffectPresetDef> list;
    list.reserve(defaultEffectPresets().size() + effects.size());
    for (const EffectPresetDef& def : defaultEffectPresets()) {
        list.push_back(*effectPreset(def.id));
    }
    for (const EffectPresetDef& def : effects) {
        if (defaultEffectPreset(def.id) == nullptr) {
            list.push_back(def);
        }
    }
    return list;
}

const FootstepSound* SystemDef::footstep(int terrainTag) const noexcept {
    for (const FootstepSound& step : footsteps) {
        if (step.tag == terrainTag) {
            return &step;
        }
    }
    return nullptr;
}

std::string_view formulaStatKey(FormulaStat stat) noexcept {
    for (const auto& [key, value] : kFormulaStats) {
        if (value == stat) {
            return key;
        }
    }
    return {};
}

std::optional<FormulaStat> formulaStatByKey(std::string_view key) noexcept {
    for (const auto& [name, stat] : kFormulaStats) {
        if (name == key) {
            return stat;
        }
    }
    return std::nullopt;
}

std::vector<FormulaParam> defaultFormulaParams() {
    return {{"mhp", FormulaStat::MaxHp, "str:param.maxHp"},
            {"mmp", FormulaStat::MaxMp, "str:param.maxMp"},
            {"atk", FormulaStat::Attack, "str:param.attack"},
            {"def", FormulaStat::Defense, "str:param.defense"},
            {"mat", FormulaStat::MagicAttack, "str:param.magicAttack"},
            {"mdf", FormulaStat::MagicDefense, "str:param.magicDefense"},
            {"agi", FormulaStat::Agility, "str:param.agility"},
            {"luk", FormulaStat::Luck, "str:param.luck"},
            {"hp", FormulaStat::Hp, {}},
            {"mp", FormulaStat::Mp, {}},
            {"level", FormulaStat::Level, {}}};
}

const SkillDef* Database::skill(int id) const noexcept {
    return findRecord(skills, id);
}

const EnemyDef* Database::enemy(int id) const noexcept {
    return findRecord(enemies, id);
}

const TroopDef* Database::troop(int id) const noexcept {
    return findRecord(troops, id);
}

const StateDef* Database::state(int id) const noexcept {
    return findRecord(states, id);
}

const AnimationDef* Database::animation(int id) const noexcept {
    return findRecord(animations, id);
}

const ParticleEffectDef* Database::particleEffect(int id) const noexcept {
    return findRecord(particles, id);
}

const ElementDef* SystemDef::element(std::string_view id) const noexcept {
    for (const ElementDef& def : elements) {
        if (def.id == id) {
            return &def;
        }
    }
    return nullptr;
}

const ActorDef* Database::actor(int id) const noexcept {
    return findRecord(actors, id);
}

const ClassDef* Database::classDef(int id) const noexcept {
    return findRecord(classes, id);
}

const ItemDef* Database::item(int id) const noexcept {
    return findRecord(items, id);
}

const std::vector<EquipmentDef>& Database::equipmentList(ItemKind kind) const noexcept {
    static const std::vector<EquipmentDef> kNone;
    switch (kind) {
    case ItemKind::Weapon:
        return weapons;
    case ItemKind::Armor:
        return armors;
    case ItemKind::Accessory:
        return accessories;
    case ItemKind::Item:
        break;
    }
    return kNone;
}

const EquipmentDef* Database::equipmentDef(ItemKind kind, int id) const noexcept {
    return findRecord(equipmentList(kind), id);
}

const SetDef* Database::set(int id) const noexcept {
    return findRecord(sets, id);
}

const SetDef* Database::setOf(ItemRef item) const noexcept {
    for (const SetDef& def : sets) {
        if (std::find(def.items.begin(), def.items.end(), item) != def.items.end()) {
            return &def;
        }
    }
    return nullptr;
}

ItemKind defaultSlotKind(std::string_view slotId) noexcept {
    return slotId == "weapon" ? ItemKind::Weapon : slotId == "accessory" ? ItemKind::Accessory : ItemKind::Armor;
}

ItemKind SystemDef::slotKind(std::string_view id) const noexcept {
    const EquipSlotDef* def = slot(id);
    return def != nullptr ? def->kind : defaultSlotKind(id);
}

LoadResult<std::vector<ActorDef>> parseActors(std::span<const std::uint8_t> bytes, std::string_view sourceName) {
    return parseRecords<ActorDef>(bytes, sourceName, "rccfrg.actors", "actors", parseActor);
}

LoadResult<std::vector<ClassDef>> parseClasses(std::span<const std::uint8_t> bytes, std::string_view sourceName) {
    return parseRecords<ClassDef>(bytes, sourceName, "rccfrg.classes", "classes", parseClass);
}

LoadResult<std::vector<ItemDef>> parseItems(std::span<const std::uint8_t> bytes, std::string_view sourceName) {
    return parseRecords<ItemDef>(bytes, sourceName, "rccfrg.items", "items", parseItem);
}

LoadResult<std::vector<EquipmentDef>> parseEquipment(ItemKind kind, std::span<const std::uint8_t> bytes,
                                                     std::string_view sourceName) {
    constexpr std::string_view kFormats[] = {"", "rccfrg.weapons", "rccfrg.armors", "rccfrg.accessories"};
    constexpr std::string_view kLists[] = {"", "weapons", "armors", "accessories"};
    const auto index = static_cast<std::size_t>(kind);
    return parseRecords<EquipmentDef>(
        bytes, sourceName, kFormats[index], kLists[index],
        [kind](const Json& object, const std::string& path) { return parseEquipmentRecord(kind, object, path); });
}

LoadResult<std::vector<EquipmentDef>> parseWeapons(std::span<const std::uint8_t> bytes, std::string_view sourceName) {
    return parseEquipment(ItemKind::Weapon, bytes, sourceName);
}

LoadResult<std::vector<EquipmentDef>> parseArmors(std::span<const std::uint8_t> bytes, std::string_view sourceName) {
    return parseEquipment(ItemKind::Armor, bytes, sourceName);
}

LoadResult<std::vector<EquipmentDef>> parseAccessories(std::span<const std::uint8_t> bytes,
                                                       std::string_view sourceName) {
    return parseEquipment(ItemKind::Accessory, bytes, sourceName);
}

LoadResult<std::vector<SetDef>> parseSets(std::span<const std::uint8_t> bytes, std::string_view sourceName) {
    return parseRecords<SetDef>(bytes, sourceName, "rccfrg.sets", "sets", parseSet);
}

LoadResult<std::vector<SkillDef>> parseSkills(std::span<const std::uint8_t> bytes, std::string_view sourceName) {
    return parseRecords<SkillDef>(bytes, sourceName, "rccfrg.skills", "skills", parseSkill);
}

LoadResult<std::vector<EnemyDef>> parseEnemies(std::span<const std::uint8_t> bytes, std::string_view sourceName,
                                               const Database* database) {
    return parseRecords<EnemyDef>(
        bytes, sourceName, "rccfrg.enemies", "enemies",
        [database](const Json& object, const std::string& path) { return parseEnemy(object, path, database); });
}

LoadResult<std::vector<TroopDef>> parseTroops(std::span<const std::uint8_t> bytes, std::string_view sourceName,
                                              const Database* database) {
    return parseRecords<TroopDef>(
        bytes, sourceName, "rccfrg.troops", "troops",
        [database](const Json& object, const std::string& path) { return parseTroop(object, path, database); });
}

LoadResult<std::vector<StateDef>> parseStates(std::span<const std::uint8_t> bytes, std::string_view sourceName) {
    return parseRecords<StateDef>(bytes, sourceName, "rccfrg.states", "states", parseState);
}

LoadResult<SystemDef> parseSystem(std::span<const std::uint8_t> bytes, std::string_view sourceName) {
    return guard<SystemDef>(sourceName, [&] {
        const Json document = parseDocument(bytes, "rccfrg.system");
        SystemDef system;
        if (const Json* party = optionalField(document, "party")) {
            requireArray(*party, "party");
            for (std::size_t i = 0; i < party->size(); ++i) {
                system.party.push_back(asIntInRange((*party)[i], element("party", i), 1, kMaxRecordId));
            }
        }
        if (const Json* gold = optionalField(document, "gold")) {
            system.gold = asIntInRange(*gold, "gold", 0, kMaxGold);
        }
        system.currency = stringField(document, "currency", {}, {});
        if (const Json* slots = optionalField(document, "equipSlots")) {
            requireArray(*slots, "equipSlots");
            for (std::size_t i = 0; i < slots->size(); ++i) {
                const std::string path = element("equipSlots", i);
                const Json& slot = requireObject((*slots)[i], path);
                EquipSlotDef def;
                def.id = asNonEmptyString(field(slot, "id", path), child(path, "id"));
                if (!validSlotId(def.id)) {
                    fail(child(path, "id"), core::msg("db.slotId", "ID слота — латинские буквы, цифры, «-» и «_»"));
                }
                if (system.slot(def.id) != nullptr) {
                    fail(child(path, "id"), core::msg("db.slotTaken", "слот \"{0}\" уже есть", def.id));
                }
                def.name = stringField(slot, "name", path, def.id);
                def.kind = defaultSlotKind(def.id);
                if (const Json* kind = optionalField(slot, "kind")) {
                    const std::string kindPath = child(path, "kind");
                    const std::optional<ItemKind> parsed = itemKindByKey(asString(*kind, kindPath));
                    if (!parsed || !isEquipment(*parsed)) {
                        fail(kindPath, core::msg("db.slotKind", "ожидалось \"weapon\", \"armor\" или \"accessory\""));
                    }
                    def.kind = *parsed;
                }
                system.equipSlots.push_back(std::move(def));
            }
        }
        if (const Json* sounds = optionalField(document, "sounds")) {
            requireObject(*sounds, "sounds");
            system.sounds.buy = stringField(*sounds, "buy", "sounds", {});
            system.sounds.use = stringField(*sounds, "use", "sounds", {});
            system.sounds.equip = stringField(*sounds, "equip", "sounds", {});
            system.sounds.error = stringField(*sounds, "error", "sounds", {});
            system.sounds.thunder = stringField(*sounds, "thunder", "sounds", {});
        }
        if (const Json* slots = optionalField(document, "saveSlots")) {
            system.saveSlots = asIntInRange(*slots, "saveSlots", 1, 99);
        }
        system.saveInMenu = boolField(document, "saveInMenu", {}, true);
        if (const Json* icons = optionalField(document, "icons")) {
            requireObject(*icons, "icons");
            system.icons.image = asNonEmptyString(field(*icons, "image", "icons"), "icons.image");
            if (const Json* size = optionalField(*icons, "size")) {
                system.icons.size = asIntInRange(*size, "icons.size", 8, 512);
            }
        }
        if (const Json* elements = optionalField(document, "elements")) {
            requireArray(*elements, "elements");
            for (std::size_t i = 0; i < elements->size(); ++i) {
                const std::string path = element("elements", i);
                const Json& entry = requireObject((*elements)[i], path);
                ElementDef def;
                def.id = asNonEmptyString(field(entry, "id", path), child(path, "id"));
                if (!validSlotId(def.id) || def.id == "attack") {
                    fail(
                        child(path, "id"),
                        core::msg("db.elementId", "ID стихии — латинские буквы, цифры, «-» и «_» (\"attack\" занято)"));
                }
                if (system.element(def.id) != nullptr) {
                    fail(child(path, "id"), core::msg("db.elementTaken", "стихия \"{0}\" уже есть", def.id));
                }
                def.name = stringField(entry, "name", path, def.id);
                system.elements.push_back(std::move(def));
            }
        }
        if (const Json* battle = optionalField(document, "battle")) {
            system.battle = parseBattleSystem(*battle, "battle");
        } else {
            system.battle.params = defaultFormulaParams();
        }
        if (const Json* camera = optionalField(document, "camera")) {
            requireObject(*camera, "camera");
            if (const Json* time = optionalField(*camera, "smoothTime")) {
                system.camera.smoothTime = asIntInRange(*time, "camera.smoothTime", 0, kMaxCameraSmoothTime);
            }
            if (const Json* zone = optionalField(*camera, "deadZone")) {
                system.camera.deadZone = asIntInRange(*zone, "camera.deadZone", 0, kMaxCameraDeadZone);
            }
        }
        if (const Json* time = optionalField(document, "time")) {
            requireObject(*time, "time");
            readJson(*time, system.time, "time");
        }
        if (const Json* audio = optionalField(document, "audio")) {
            requireObject(*audio, "audio");
            if (const Json* jingles = optionalField(*audio, "jingles")) {
                requireObject(*jingles, "audio.jingles");
                system.audio.jingles.victory = stringField(*jingles, "victory", "audio.jingles", {});
                system.audio.jingles.levelUp = stringField(*jingles, "levelUp", "audio.jingles", {});
            }
            // SoundFont мелодий MIDI (M15d).
            system.audio.soundFont = stringField(*audio, "soundFont", "audio", {});
            // Качество Ogg при переводе звука в редакторе (M15e).
            system.audio.oggQuality = intRange(*audio, "oggQuality", "audio", 0, 10, 5);
            if (const Json* volumes = optionalField(*audio, "volumes")) {
                requireObject(*volumes, "audio.volumes");
                AudioSystemDef::Volumes& out = system.audio.volumes;
                out.master = intRange(*volumes, "master", "audio.volumes", 0, 100, 100);
                out.music = intRange(*volumes, "music", "audio.volumes", 0, 100, 100);
                out.ambience = intRange(*volumes, "ambience", "audio.volumes", 0, 100, 100);
                out.jingle = intRange(*volumes, "jingle", "audio.volumes", 0, 100, 100);
                out.sound = intRange(*volumes, "sound", "audio.volumes", 0, 100, 100);
            }
            // Пресеты эффектов (M15c): ID — один раз.
            if (const Json* effects = optionalField(*audio, "effects")) {
                const Json& list = requireArray(*effects, "audio.effects");
                if (list.size() > static_cast<std::size_t>(kMaxEffectPresets)) {
                    fail("audio.effects",
                         core::msg("system.effectCount", "пресетов эффектов больше {0}", kMaxEffectPresets));
                }
                for (std::size_t i = 0; i < list.size(); ++i) {
                    const std::string at = element("audio.effects", i);
                    requireObject(list[i], at);
                    EffectPresetDef preset;
                    readJson(list[i], preset, at);
                    const bool taken = std::any_of(system.audio.effects.begin(), system.audio.effects.end(),
                                                   [&](const EffectPresetDef& def) { return def.id == preset.id; });
                    if (taken) {
                        fail(child(at, "id"),
                             core::msg("system.effectTaken", "пресет эффектов \"{0}\" уже есть", preset.id));
                    }
                    system.audio.effects.push_back(std::move(preset));
                }
            }
            if (const Json* acoustics = optionalField(*audio, "acoustics")) {
                requireObject(*acoustics, "audio.acoustics");
                readJson(*acoustics, system.audio.acoustics, "audio.acoustics");
                if (!system.audio.acoustics.preset.empty() &&
                    system.audio.effectPreset(system.audio.acoustics.preset) == nullptr) {
                    fail("audio.acoustics.preset",
                         core::msg("system.noEffect", "пресета эффектов \"{0}\" нет", system.audio.acoustics.preset));
                }
            }
        }
        // Звуки шагов (M15b): тег — один раз.
        if (const Json* footsteps = optionalField(document, "footsteps")) {
            const Json& list = requireArray(*footsteps, "footsteps");
            for (std::size_t i = 0; i < list.size(); ++i) {
                const std::string at = element("footsteps", i);
                requireObject(list[i], at);
                FootstepSound step;
                readJson(list[i], step, at);
                if (system.footstep(step.tag) != nullptr) {
                    fail(child(at, "tag"),
                         core::msg("system.footstepTag", "тег {0} уже есть в таблице шагов", step.tag));
                }
                system.footsteps.push_back(std::move(step));
            }
        }
        // Фанфары победы до M15a — "battle.victoryMusic": теперь это джингл победы.
        if (const Json* battle = optionalField(document, "battle");
            battle != nullptr && system.audio.jingles.victory.empty()) {
            system.audio.jingles.victory = stringField(*battle, "victoryMusic", "battle", {});
        }
        return system;
    });
}

LoadResult<NameTable> parseNames(std::span<const std::uint8_t> bytes, std::string_view sourceName) {
    return guard<NameTable>(sourceName, [&] {
        const Json document = parseDocument(bytes, "rccfrg.names");
        NameTable names;
        names.variables = parseNameMap(document, "variables");
        names.switches = parseNameMap(document, "switches");
        return names;
    });
}

DataIssue validateDatabase(const Database& db, const DatabaseSources& sources) {
    for (std::size_t i = 0; i < db.actors.size(); ++i) {
        const ActorDef& actor = db.actors[i];
        const std::string path = element("actors", i);
        const ClassDef* classDef = db.classDef(actor.classId);
        if (classDef == nullptr) {
            return issue(sources.actors, child(path, "class"), noClass(actor.classId, sources.classes));
        }
        for (const auto& [slot, equipmentId] : actor.equipment) {
            const std::string slotPath = child(child(path, "equipment"), slot);
            if (db.system.slot(slot) == nullptr) {
                return issue(sources.actors, slotPath,
                             core::msg("db.noSlot", "слота \"{0}\" нет в {1}", slot, sources.system));
            }
            const ItemKind kind = db.system.slotKind(slot);
            const EquipmentDef* equipment = db.equipmentDef(kind, equipmentId);
            if (equipment == nullptr) {
                return issue(sources.actors, slotPath,
                             core::msg("db.slotEquipmentMissing", "{0} (слот \"{1}\" — для {2})",
                                       kindMissing(kind, equipmentId, kindSource(sources, kind)), slot,
                                       kindNoun(kind)));
            }
            if (equipment->slot != slot) {
                return issue(sources.actors, slotPath,
                             core::msg("db.equipmentOtherSlot",
                                       "снаряжение {0} надевается в слот \"{1}\", а не \"{2}\"", equipmentId,
                                       equipment->slot, slot));
            }
            if (!equipment->allowedFor(actor.classId)) {
                return issue(sources.actors, slotPath,
                             core::msg("db.equipmentOtherClass", "снаряжение {0} не для класса {1}", equipmentId,
                                       actor.classId));
            }
        }
    }
    for (const ItemKind kind : kEquipmentKinds) {
        const std::vector<EquipmentDef>& list = db.equipmentList(kind);
        const std::string& source = kindSource(sources, kind);
        for (std::size_t i = 0; i < list.size(); ++i) {
            const EquipmentDef& equipment = list[i];
            const std::string path = element(std::string(kindList(kind)), i);
            const EquipSlotDef* slot = db.system.slot(equipment.slot);
            if (slot == nullptr) {
                return issue(source, child(path, "slot"),
                             core::msg("db.noEquipSlot", "слота \"{0}\" нет в {1} (поле «equipSlots»)", equipment.slot,
                                       sources.system));
            }
            if (slot->kind != kind) {
                return issue(source, child(path, "slot"),
                             core::msg("db.slotOtherKind", "слот \"{0}\" — для {1}, а это {2}", equipment.slot,
                                       kindNoun(slot->kind), kindName(kind)));
            }
            for (std::size_t c = 0; c < equipment.classes.size(); ++c) {
                if (db.classDef(equipment.classes[c]) == nullptr) {
                    return issue(source, element(child(path, "classes"), c),
                                 noClass(equipment.classes[c], sources.classes));
                }
            }
        }
    }
    // Наборы: вещи есть, не оружие, от двух (пустой набор — заготовка, не действует), без повторов,
    // вещь — только в одном наборе.
    for (std::size_t i = 0; i < db.sets.size(); ++i) {
        const SetDef& set = db.sets[i];
        const std::string path = element("sets", i);
        if (set.items.size() == 1) {
            return issue(sources.sets, child(path, "items"),
                         core::msg("db.setTooSmall", "в наборе нужно хотя бы две вещи"));
        }
        for (std::size_t k = 0; k < set.items.size(); ++k) {
            const ItemRef& item = set.items[k];
            const std::string itemPath = child(element(child(path, "items"), k), std::string(itemKindKey(item.kind)));
            if (item.kind == ItemKind::Weapon) {
                return issue(sources.sets, itemPath,
                             core::msg("db.setNoWeapons", "оружие в набор не входит — только экипировка и аксессуары"));
            }
            if (db.equipmentDef(item.kind, item.id) == nullptr) {
                return issue(sources.sets, itemPath, kindMissing(item.kind, item.id, kindSource(sources, item.kind)));
            }
            for (std::size_t j = 0; j < k; ++j) {
                if (set.items[j] == item) {
                    return issue(sources.sets, itemPath, core::msg("db.setDuplicate", "вещь уже есть в этом наборе"));
                }
            }
            for (std::size_t other = 0; other < i; ++other) {
                const std::vector<ItemRef>& items = db.sets[other].items;
                if (std::find(items.begin(), items.end(), item) != items.end()) {
                    return issue(sources.sets, itemPath,
                                 core::msg("db.setTaken", "вещь уже входит в набор {0} (вещь — только в одном наборе)",
                                           db.sets[other].id));
                }
            }
        }
    }
    for (std::size_t i = 0; i < db.system.party.size(); ++i) {
        const int id = db.system.party[i];
        const std::string path = element("party", i);
        if (db.actor(id) == nullptr) {
            return issue(sources.system, path, noActor(id, sources.actors));
        }
        if (std::find(db.system.party.begin(), db.system.party.begin() + static_cast<std::ptrdiff_t>(i), id) !=
            db.system.party.begin() + static_cast<std::ptrdiff_t>(i)) {
            return issue(sources.system, path, core::msg("db.partyDuplicate", "персонаж {0} уже в партии", id));
        }
    }
    return validateBattle(db, sources);
}

LoadResult<Database> loadDatabase(const ProjectPaths& paths) {
    using Result = LoadResult<Database>;
    Database db;
    db.system.battle.params = defaultFormulaParams(); // system.json может не быть
    DatabaseSources sources;
    sources.actors = paths.database("actors.json");
    sources.classes = paths.database("classes.json");
    sources.items = paths.database("items.json");
    sources.weapons = paths.database("weapons.json");
    sources.armors = paths.database("armors.json");
    sources.accessories = paths.database("accessories.json");
    sources.sets = paths.database("sets.json");
    sources.system = paths.database("system.json");
    sources.skills = paths.database("skills.json");
    sources.enemies = paths.database("enemies.json");
    sources.troops = paths.database("troops.json");
    sources.states = paths.database("states.json");
    sources.animations = paths.database("animations.json");
    sources.particles = paths.database("particles.json");
    if (core::fileExists(paths.database("equipment.json"))) {
        return Result::failure(fieldIssue(
            paths.database("equipment.json"), {},
            core::msg("db.equipmentFileSplit",
                      "снаряжение разделено на weapons.json, armors.json и accessories.json (M5d) — откройте проект в "
                      "редакторе, он переведёт его сам (или rccfrg-editor --migrate)")));
    }

    // Раздел из файла, если файл есть. false — ошибка (в error).
    DataIssue error;
    const auto section = [&error](const std::string& path, auto parse, auto& target) {
        if (!core::fileExists(path)) {
            return true;
        }
        auto loaded = loadFile(path, parse);
        if (!loaded) {
            error = loaded.issue();
            return false;
        }
        target = std::move(*loaded.value);
        return true;
    };
    // Враги и группы — последними: в условиях и командах боевых событий есть имена переключателей
    // и ссылки на персонажей, предметы и состояния.
    const auto withDatabase = [&db](auto parse) {
        return [&db, parse](std::span<const std::uint8_t> bytes, std::string_view sourceName) {
            return parse(bytes, sourceName, &db);
        };
    };
    if (!section(paths.database("names.json"), parseNames, db.names) ||
        !section(sources.classes, parseClasses, db.classes) || !section(sources.actors, parseActors, db.actors) ||
        !section(sources.items, parseItems, db.items) || !section(sources.weapons, parseWeapons, db.weapons) ||
        !section(sources.armors, parseArmors, db.armors) ||
        !section(sources.accessories, parseAccessories, db.accessories) || !section(sources.sets, parseSets, db.sets) ||
        !section(sources.skills, parseSkills, db.skills) || !section(sources.states, parseStates, db.states) ||
        !section(sources.animations, parseAnimations, db.animations) ||
        !section(sources.particles, parseParticles, db.particles) || !section(sources.system, parseSystem, db.system) ||
        !section(sources.enemies, withDatabase(parseEnemies), db.enemies) ||
        !section(sources.troops, withDatabase(parseTroops), db.troops)) {
        return Result::failure(std::move(error));
    }
    if (DataIssue problem = validateDatabase(db, sources); !problem.empty()) {
        return Result::failure(std::move(problem));
    }
    return Result::success(std::move(db));
}

} // namespace rccfrg::data
