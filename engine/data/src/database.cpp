#include <rccfrg/data/database.hpp>

#include <rccfrg/core/file.hpp>
#include <rccfrg/data/project.hpp>

#include "json_reader.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <limits>
#include <utility>

namespace rccfrg::data {

using namespace detail;

namespace {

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

// Имя переменной или переключателя: латинские буквы, цифры и «_», не с цифры.
bool validName(std::string_view name) {
    if (name.empty() || (name.front() >= '0' && name.front() <= '9')) {
        return false;
    }
    return std::all_of(name.begin(), name.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
    });
}

int recordId(const Json& object, const std::string& path) {
    return asIntInRange(field(object, "id", path), child(path, "id"), 1, kMaxRecordId);
}

int iconField(const Json& object, const std::string& path) {
    const Json* icon = optionalField(object, "icon");
    return icon == nullptr ? -1 : asIntInRange(*icon, child(path, "icon"), -1, 9999);
}

int priceField(const Json& object, const std::string& path) {
    const Json* price = optionalField(object, "price");
    return price == nullptr ? 0 : asIntInRange(*price, child(path, "price"), 0, kMaxPrice);
}

// Необязательное целое поле в диапазоне.
int intRange(const Json& object, std::string_view key, const std::string& path, int min, int max, int fallback) {
    const Json* value = optionalField(object, key);
    return value == nullptr ? fallback : asIntInRange(*value, child(path, key), min, max);
}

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
    fail(valuePath, "ожидалось одно из: " + known);
}

Curve parseCurve(const Json& value, const std::string& path) {
    requireObject(value, path);
    Curve curve;
    curve.base = asIntInRange(field(value, "base", path), child(path, "base"), -kMaxParamValue, kMaxParamValue);
    if (const Json* growth = optionalField(value, "growth")) {
        const std::string growthPath = child(path, "growth");
        curve.growth = asNumber(*growth, growthPath);
        if (std::abs(curve.growth) > 100000.0) {
            fail(growthPath, "рост больше 100000 по модулю");
        }
    }
    return curve;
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
                fail(child(path, "id"), "запись с ID " + std::to_string(record.id) + " уже есть");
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
        fail(child(child(path, "exp"), "base"), "опыта до 2-го уровня нужно хотя бы 1");
    }
    const std::string paramsPath = child(path, "params");
    const Json& params = requireObject(field(object, "params", path), paramsPath);
    for (const auto& [key, value] : params.items()) {
        if (!paramByKey(key)) {
            fail(child(paramsPath, key), "неизвестный параметр (есть: maxHp, maxMp, attack, defense, magicAttack, "
                                         "magicDefense, agility, luck)");
        }
        (void)value;
    }
    for (const auto& [key, param] : kParamKeys) {
        def.params[static_cast<std::size_t>(param)] = parseCurve(field(params, key, paramsPath), child(paramsPath, key));
    }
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
        fail(child(path, "level"), "начальный уровень больше максимального (" + std::to_string(def.maxLevel) + ")");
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
            fail(path, "восстановление без \"value\" и \"percent\" ничего не делает");
        }
    } else if (type == "common-event") {
        effect.type = EffectType::CommonEvent;
        effect.commonEvent = asIntInRange(field(object, "id", path), child(path, "id"), 1, 9999);
    } else {
        fail(typePath, "ожидалось \"recover-hp\", \"recover-mp\" или \"common-event\"");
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
            fail(occasionPath, "ожидалось \"always\", \"menu\", \"battle\" или \"never\"");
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
        } else {
            fail(scopePath, "ожидалось \"actor\", \"party\" или \"none\"");
        }
    }
    if (const Json* effects = optionalField(object, "effects")) {
        const std::string effectsPath = child(path, "effects");
        requireArray(*effects, effectsPath);
        for (std::size_t i = 0; i < effects->size(); ++i) {
            def.effects.push_back(parseEffect((*effects)[i], element(effectsPath, i)));
        }
    }
    return def;
}

EquipmentDef parseEquipmentRecord(const Json& object, const std::string& path) {
    EquipmentDef def;
    def.id = recordId(object, path);
    def.name = asNonEmptyString(field(object, "name", path), child(path, "name"));
    def.description = stringField(object, "description", path, {});
    def.icon = iconField(object, path);
    def.price = priceField(object, path);
    def.slot = asNonEmptyString(field(object, "slot", path), child(path, "slot"));
    if (const Json* params = optionalField(object, "params")) {
        const std::string paramsPath = child(path, "params");
        requireObject(*params, paramsPath);
        for (const auto& [key, value] : params->items()) {
            const std::optional<Param> param = paramByKey(key);
            if (!param) {
                fail(child(paramsPath, key), "неизвестный параметр (есть: maxHp, maxMp, attack, defense, "
                                             "magicAttack, magicDefense, agility, luck)");
            }
            def.params[static_cast<std::size_t>(*param)] =
                asIntInRange(value, child(paramsPath, key), -kMaxParamValue, kMaxParamValue);
        }
    }
    if (const Json* classes = optionalField(object, "classes")) {
        const std::string classesPath = child(path, "classes");
        requireArray(*classes, classesPath);
        for (std::size_t i = 0; i < classes->size(); ++i) {
            def.classes.push_back(asIntInRange((*classes)[i], element(classesPath, i), 1, kMaxRecordId));
        }
    }
    return def;
}

constexpr std::pair<std::string_view, ItemOccasion> kOccasions[] = {
    {"always", ItemOccasion::Always}, {"menu", ItemOccasion::Menu}, {"battle", ItemOccasion::Battle},
    {"never", ItemOccasion::Never}};

constexpr std::pair<std::string_view, SkillScope> kSkillScopes[] = {
    {"enemy", SkillScope::Enemy}, {"all-enemies", SkillScope::AllEnemies}, {"ally", SkillScope::Ally},
    {"all-allies", SkillScope::AllAllies}, {"user", SkillScope::User}, {"none", SkillScope::None}};

constexpr std::pair<std::string_view, DamageType> kDamageTypes[] = {
    {"none", DamageType::None},           {"hp-damage", DamageType::HpDamage}, {"hp-recover", DamageType::HpRecover},
    {"mp-damage", DamageType::MpDamage}, {"mp-recover", DamageType::MpRecover}};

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
            fail(child(damagePath, "type"), "у урона нужен тип: \"hp-damage\", \"hp-recover\", \"mp-damage\" или "
                                             "\"mp-recover\"");
        }
        def.damage.formula = asNonEmptyString(field(*damage, "formula", damagePath), child(damagePath, "formula"));
        def.damage.variance = intRange(*damage, "variance", damagePath, 0, 100, 20);
        def.damage.critical = boolField(*damage, "critical", damagePath, false);
    }
    if (const Json* effects = optionalField(object, "effects")) {
        const std::string effectsPath = child(path, "effects");
        requireArray(*effects, effectsPath);
        for (std::size_t i = 0; i < effects->size(); ++i) {
            def.effects.push_back(parseEffect((*effects)[i], element(effectsPath, i)));
        }
    }
    def.message = stringField(object, "message", path, {});
    return def;
}

EnemyDef parseEnemy(const Json& object, const std::string& path) {
    EnemyDef def;
    def.id = recordId(object, path);
    def.name = asNonEmptyString(field(object, "name", path), child(path, "name"));
    def.image = stringField(object, "image", path, {});
    def.level = intRange(object, "level", path, 1, kMaxLevel, 1);
    const std::string paramsPath = child(path, "params");
    const Json& params = requireObject(field(object, "params", path), paramsPath);
    for (const auto& [key, value] : params.items()) {
        if (!paramByKey(key)) {
            fail(child(paramsPath, key), "неизвестный параметр (есть: maxHp, maxMp, attack, defense, magicAttack, "
                                         "magicDefense, agility, luck)");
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
            const Json* item = optionalField(entry, "item");
            const Json* equipment = optionalField(entry, "equipment");
            if ((item == nullptr) == (equipment == nullptr)) {
                fail(dropPath, "нужно одно из полей: \"item\" (ID предмета) или \"equipment\" (ID снаряжения)");
            }
            EnemyDrop drop;
            drop.kind = item != nullptr ? ItemKind::Item : ItemKind::Equipment;
            drop.id = asIntInRange(item != nullptr ? *item : *equipment,
                                   child(dropPath, item != nullptr ? "item" : "equipment"), 1, kMaxRecordId);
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
            def.actions.push_back(action);
        }
    }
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
        fail(valuePath, "ожидалась доля от 0 до 1");
    }
    return number;
}

TroopDef parseTroop(const Json& object, const std::string& path) {
    TroopDef def;
    def.id = recordId(object, path);
    def.name = stringField(object, "name", path, {});
    def.background = stringField(object, "background", path, {});
    const std::string membersPath = child(path, "members");
    const Json& members = requireArray(field(object, "members", path), membersPath);
    if (members.empty() || members.size() > 8) {
        fail(membersPath, "в группе от 1 до 8 врагов");
    }
    for (std::size_t i = 0; i < members.size(); ++i) {
        const std::string memberPath = element(membersPath, i);
        const Json& entry = requireObject(members[i], memberPath);
        TroopMember member;
        member.enemy = asIntInRange(field(entry, "enemy", memberPath), child(memberPath, "enemy"), 1, kMaxRecordId);
        // Без "x" враги стоят поровну по ширине.
        member.x = fractionField(entry, "x", memberPath,
                                 (static_cast<double>(i) + 0.5) / static_cast<double>(members.size()));
        member.y = fractionField(entry, "y", memberPath, 0.85);
        def.members.push_back(member);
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
        if (!validName(param.key)) {
            fail(child(entryPath, "key"), "имя в формулах — латинские буквы, цифры и «_», не с цифры");
        }
        for (const FormulaParam& other : battle.params) {
            if (other.key == param.key) {
                fail(child(entryPath, "key"), "имя \"" + param.key + "\" уже есть в таблице");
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
        int id = 0;
        const auto [end, error] = std::from_chars(idText.data(), idText.data() + idText.size(), id);
        if (error != std::errc{} || end != idText.data() + idText.size() || id < 1 || id > kMaxRecordId) {
            fail(entryPath, "ключ — номер от 1 до " + std::to_string(kMaxRecordId));
        }
        std::string name = asNonEmptyString(value, entryPath);
        if (!validName(name)) {
            fail(entryPath, "имя — латинские буквы, цифры и «_», не с цифры");
        }
        for (const auto& [otherId, otherName] : names) {
            if (otherName == name) {
                fail(entryPath, "имя \"" + name + "\" уже занято номером " + std::to_string(otherId));
            }
        }
        names.emplace(id, std::move(name));
    }
    return names;
}

template <typename T>
const T* findRecord(const std::vector<T>& records, int id) noexcept {
    for (const T& record : records) {
        if (record.id == id) {
            return &record;
        }
    }
    return nullptr;
}

std::string issue(const std::string& source, const std::string& path, const std::string& what) {
    return source + ": поле «" + path + "»: " + what;
}

std::string validateBattle(const Database& db, const DatabaseSources& sources) {
    for (std::size_t i = 0; i < db.actors.size(); ++i) {
        const ActorDef& actor = db.actors[i];
        for (std::size_t k = 0; k < actor.skills.size(); ++k) {
            if (db.skill(actor.skills[k]) == nullptr) {
                return issue(sources.actors, element(child(element("actors", i), "skills"), k),
                             "навыка " + std::to_string(actor.skills[k]) + " нет в " + sources.skills);
            }
        }
    }
    for (std::size_t i = 0; i < db.enemies.size(); ++i) {
        const EnemyDef& enemy = db.enemies[i];
        const std::string path = element("enemies", i);
        for (std::size_t k = 0; k < enemy.actions.size(); ++k) {
            if (db.skill(enemy.actions[k].skill) == nullptr) {
                return issue(sources.enemies, child(element(child(path, "actions"), k), "skill"),
                             "навыка " + std::to_string(enemy.actions[k].skill) + " нет в " + sources.skills);
            }
        }
        for (std::size_t k = 0; k < enemy.drops.size(); ++k) {
            const EnemyDrop& drop = enemy.drops[k];
            const bool item = drop.kind == ItemKind::Item;
            const bool exists = item ? db.item(drop.id) != nullptr : db.equipmentDef(drop.id) != nullptr;
            if (!exists) {
                return issue(sources.enemies, child(element(child(path, "drops"), k), item ? "item" : "equipment"),
                             (item ? "предмета " : "снаряжения ") + std::to_string(drop.id) + " нет в " +
                                 (item ? sources.items : sources.equipment));
            }
        }
    }
    for (std::size_t i = 0; i < db.troops.size(); ++i) {
        const TroopDef& troop = db.troops[i];
        for (std::size_t k = 0; k < troop.members.size(); ++k) {
            if (db.enemy(troop.members[k].enemy) == nullptr) {
                return issue(sources.troops, child(element(child(element("troops", i), "members"), k), "enemy"),
                             "врага " + std::to_string(troop.members[k].enemy) + " нет в " + sources.enemies);
            }
        }
    }
    // Навык атаки нужен, как только есть с кем драться.
    if (!db.troops.empty() && db.skill(db.system.battle.attackSkill) == nullptr) {
        return issue(sources.system, "battle.attackSkill",
                     "навыка " + std::to_string(db.system.battle.attackSkill) + " нет в " + sources.skills +
                         " (команда «Атака» и действие врага по умолчанию)");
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

const ActorDef* Database::actor(int id) const noexcept {
    return findRecord(actors, id);
}

const ClassDef* Database::classDef(int id) const noexcept {
    return findRecord(classes, id);
}

const ItemDef* Database::item(int id) const noexcept {
    return findRecord(items, id);
}

const EquipmentDef* Database::equipmentDef(int id) const noexcept {
    return findRecord(equipment, id);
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

LoadResult<std::vector<EquipmentDef>> parseEquipment(std::span<const std::uint8_t> bytes,
                                                     std::string_view sourceName) {
    return parseRecords<EquipmentDef>(bytes, sourceName, "rccfrg.equipment", "equipment", parseEquipmentRecord);
}

LoadResult<std::vector<SkillDef>> parseSkills(std::span<const std::uint8_t> bytes, std::string_view sourceName) {
    return parseRecords<SkillDef>(bytes, sourceName, "rccfrg.skills", "skills", parseSkill);
}

LoadResult<std::vector<EnemyDef>> parseEnemies(std::span<const std::uint8_t> bytes, std::string_view sourceName) {
    return parseRecords<EnemyDef>(bytes, sourceName, "rccfrg.enemies", "enemies", parseEnemy);
}

LoadResult<std::vector<TroopDef>> parseTroops(std::span<const std::uint8_t> bytes, std::string_view sourceName) {
    return parseRecords<TroopDef>(bytes, sourceName, "rccfrg.troops", "troops", parseTroop);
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
                    fail(child(path, "id"), "ID слота — латинские буквы, цифры, «-» и «_»");
                }
                if (system.slot(def.id) != nullptr) {
                    fail(child(path, "id"), "слот \"" + def.id + "\" уже есть");
                }
                def.name = stringField(slot, "name", path, def.id);
                system.equipSlots.push_back(std::move(def));
            }
        }
        if (const Json* sounds = optionalField(document, "sounds")) {
            requireObject(*sounds, "sounds");
            system.sounds.buy = stringField(*sounds, "buy", "sounds", {});
            system.sounds.use = stringField(*sounds, "use", "sounds", {});
            system.sounds.equip = stringField(*sounds, "equip", "sounds", {});
            system.sounds.error = stringField(*sounds, "error", "sounds", {});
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
        if (const Json* battle = optionalField(document, "battle")) {
            system.battle = parseBattleSystem(*battle, "battle");
        } else {
            system.battle.params = defaultFormulaParams();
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

std::string validateDatabase(const Database& db, const DatabaseSources& sources) {
    for (std::size_t i = 0; i < db.actors.size(); ++i) {
        const ActorDef& actor = db.actors[i];
        const std::string path = element("actors", i);
        const ClassDef* classDef = db.classDef(actor.classId);
        if (classDef == nullptr) {
            return issue(sources.actors, child(path, "class"),
                         "класса " + std::to_string(actor.classId) + " нет в " + sources.classes);
        }
        for (const auto& [slot, equipmentId] : actor.equipment) {
            const std::string slotPath = child(child(path, "equipment"), slot);
            if (db.system.slot(slot) == nullptr) {
                return issue(sources.actors, slotPath, "слота \"" + slot + "\" нет в " + sources.system);
            }
            const EquipmentDef* equipment = db.equipmentDef(equipmentId);
            if (equipment == nullptr) {
                return issue(sources.actors, slotPath,
                             "снаряжения " + std::to_string(equipmentId) + " нет в " + sources.equipment);
            }
            if (equipment->slot != slot) {
                return issue(sources.actors, slotPath,
                             "снаряжение " + std::to_string(equipmentId) + " надевается в слот \"" +
                                 equipment->slot + "\", а не \"" + slot + "\"");
            }
            if (!equipment->allowedFor(actor.classId)) {
                return issue(sources.actors, slotPath,
                             "снаряжение " + std::to_string(equipmentId) + " не для класса " +
                                 std::to_string(actor.classId));
            }
        }
    }
    for (std::size_t i = 0; i < db.equipment.size(); ++i) {
        const EquipmentDef& equipment = db.equipment[i];
        const std::string path = element("equipment", i);
        if (db.system.slot(equipment.slot) == nullptr) {
            return issue(sources.equipment, child(path, "slot"),
                         "слота \"" + equipment.slot + "\" нет в " + sources.system + " (поле «equipSlots»)");
        }
        for (std::size_t c = 0; c < equipment.classes.size(); ++c) {
            if (db.classDef(equipment.classes[c]) == nullptr) {
                return issue(sources.equipment, element(child(path, "classes"), c),
                             "класса " + std::to_string(equipment.classes[c]) + " нет в " + sources.classes);
            }
        }
    }
    for (std::size_t i = 0; i < db.system.party.size(); ++i) {
        const int id = db.system.party[i];
        const std::string path = element("party", i);
        if (db.actor(id) == nullptr) {
            return issue(sources.system, path, "персонажа " + std::to_string(id) + " нет в " + sources.actors);
        }
        if (std::find(db.system.party.begin(), db.system.party.begin() + static_cast<std::ptrdiff_t>(i), id) !=
            db.system.party.begin() + static_cast<std::ptrdiff_t>(i)) {
            return issue(sources.system, path, "персонаж " + std::to_string(id) + " уже в партии");
        }
    }
    return validateBattle(db, sources);
}

LoadResult<Database> loadDatabase(const ProjectPaths& paths) {
    using Result = LoadResult<Database>;
    Database db;
    db.system.battle.params = defaultFormulaParams(); // system.json может не быть
    DatabaseSources sources{paths.database("actors.json"), paths.database("classes.json"),
                            paths.database("items.json"), paths.database("equipment.json"),
                            paths.database("system.json"),  paths.database("skills.json"),
                            paths.database("enemies.json"), paths.database("troops.json")};

    // Раздел из файла, если файл есть. false — ошибка (в error).
    std::string error;
    const auto section = [&error](const std::string& path, auto parse, auto& target) {
        if (!core::fileExists(path)) {
            return true;
        }
        auto loaded = loadFile(path, parse);
        if (!loaded) {
            error = std::move(loaded.error);
            return false;
        }
        target = std::move(*loaded.value);
        return true;
    };
    if (!section(sources.classes, parseClasses, db.classes) || !section(sources.actors, parseActors, db.actors) ||
        !section(sources.items, parseItems, db.items) ||
        !section(sources.equipment, parseEquipment, db.equipment) ||
        !section(sources.skills, parseSkills, db.skills) ||
        !section(sources.enemies, parseEnemies, db.enemies) ||
        !section(sources.troops, parseTroops, db.troops) ||
        !section(sources.system, parseSystem, db.system) ||
        !section(paths.database("names.json"), parseNames, db.names)) {
        return Result::failure(std::move(error));
    }
    if (std::string problem = validateDatabase(db, sources); !problem.empty()) {
        return Result::failure(std::move(problem));
    }
    return Result::success(std::move(db));
}

} // namespace rccfrg::data
