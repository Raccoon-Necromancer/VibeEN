#include <rccfrg/editor/database_documents.hpp>

#include <rccfrg/data/animation.hpp>
#include <rccfrg/data/particles.hpp>
#include <rccfrg/data/reflect_json.hpp>
#include <rccfrg/data/strings.hpp>
#include <rccfrg/editor/inspector.hpp>

#include <algorithm>

namespace rccfrg::editor {

namespace {

using K = DbFieldKind;
using S = DbSection;

constexpr int kMaxPrice = 9'999'999;

constexpr DbField field(std::string_view key, DbFieldKind kind, std::string_view label) {
    return {key, kind, label, 0, 0, 0, {}, S::Actors, {}, false, {}, {}};
}
constexpr DbField optional(std::string_view key, DbFieldKind kind, std::string_view label) {
    return {key, kind, label, 0, 0, 0, {}, S::Actors, {}, true, {}, {}};
}
constexpr DbField number(std::string_view key, std::string_view label, int min, int max, int fallback) {
    return {key, K::Int, label, min, max, fallback, {}, S::Actors, {}, false, {}, {}};
}
constexpr DbField flag(std::string_view key, std::string_view label, bool fallback) {
    return {key, K::Bool, label, 0, 1, fallback ? 1 : 0, {}, S::Actors, {}, false, {}, {}};
}
constexpr DbField choice(std::string_view key, std::string_view label, std::string_view values) {
    return {key, K::Choice, label, 0, 0, 0, values, S::Actors, {}, false, {}, {}};
}
constexpr DbField ref(std::string_view key, std::string_view label, DbSection section, bool none) {
    return {key, K::Ref, label, 0, 0, 0, {}, section, {}, none, {}, {}};
}
constexpr DbField refList(std::string_view key, std::string_view label, DbSection section) {
    return {key, K::RefList, label, 0, 0, 0, {}, section, {}, true, {}, {}};
}
constexpr DbField image(std::string_view key, std::string_view label, std::string_view folder, bool none) {
    return {key, K::Image, label, 0, 0, 0, {}, S::Actors, folder, none, {}, {}};
}
constexpr DbField object(std::string_view key, std::string_view label, std::span<const DbField> children,
                         std::span<const std::string_view> order) {
    return {key, K::Object, label, 0, 0, 0, {}, S::Actors, {}, true, children, order};
}

constexpr std::string_view kParamKeys[] = {"maxHp",       "maxMp",        "attack",  "defense",
                                           "magicAttack", "magicDefense", "agility", "luck"};

// --- персонажи
constexpr std::string_view kActorOrder[] = {"id",    "name",     "class",     "level",  "maxLevel",
                                            "sheet", "portrait", "equipment", "skills", "traits"};
constexpr DbField kActorFields[] = {
    field("id", K::Id, "id"),
    field("name", K::Text, "name"),
    ref("class", "class", S::Classes, false),
    number("level", "level", 1, data::kMaxLevel, 1),
    number("maxLevel", "maxLevel", 1, data::kMaxLevel, data::kMaxLevel),
    optional("sheet", K::Sheet, "sheet"),
    image("portrait", "portrait", "assets/portraits", true),
    optional("equipment", K::StartEquipment, "equipment"),
    refList("skills", "skills", S::Skills),
    optional("traits", K::Traits, "traits"),
};

// --- классы
constexpr std::string_view kClassOrder[] = {"id", "name", "exp", "params", "learnings", "traits"};
constexpr DbField kClassFields[] = {
    field("id", K::Id, "id"),
    field("name", K::Text, "name"),
    field("exp", K::Curve, "exp"),
    field("params", K::ParamCurves, "paramCurves"),
    optional("learnings", K::Learnings, "learnings"),
    optional("traits", K::Traits, "traits"),
};

// --- предметы
constexpr std::string_view kItemOrder[] = {"id",         "name",     "description", "icon",    "price",
                                           "consumable", "occasion", "scope",       "effects", "animation"};
constexpr DbField kItemFields[] = {
    field("id", K::Id, "id"),
    field("name", K::Text, "name"),
    optional("description", K::Multiline, "description"),
    optional("icon", K::Icon, "icon"),
    number("price", "price", 0, kMaxPrice, 0),
    flag("consumable", "consumable", true),
    choice("occasion", "occasion", "always|menu|battle|never"),
    choice("scope", "scope", "actor|dead-actor|party|none"),
    optional("effects", K::Effects, "effects"),
    ref("animation", "animation", S::Animations, true),
};

// --- оружие, экипировка, аксессуары (поля одни; слот — только своего вида)
constexpr std::string_view kEquipmentOrder[] = {"id",   "name",   "description", "icon",   "price",
                                                "slot", "params", "classes",     "traits", "animation"};
constexpr DbField kEquipmentFields[] = {
    field("id", K::Id, "id"),
    field("name", K::Text, "name"),
    optional("description", K::Multiline, "description"),
    optional("icon", K::Icon, "icon"),
    number("price", "price", 0, kMaxPrice, 0),
    field("slot", K::Slot, "slot"),
    optional("params", K::Params, "params"),
    refList("classes", "classes", S::Classes),
    optional("traits", K::Traits, "traits"),
    ref("animation", "animation", S::Animations, true),
};

// --- наборы
constexpr std::string_view kSetOrder[] = {"id", "name", "description", "items", "params", "traits"};
constexpr DbField kSetFields[] = {
    field("id", K::Id, "id"),
    field("name", K::Text, "name"),
    optional("description", K::Multiline, "description"),
    field("items", K::SetItems, "setItems"),
    optional("params", K::Params, "setParams"),
    optional("traits", K::Traits, "setTraits"),
};

// --- система
constexpr std::string_view kSystemSoundsOrder[] = {"buy", "use", "equip", "error", "thunder"};
constexpr DbField kSystemSounds[] = {
    optional("buy", K::Sound, "soundBuy"),         optional("use", K::Sound, "soundUse"),
    optional("equip", K::Sound, "soundEquip"),     optional("error", K::Sound, "soundError"),
    optional("thunder", K::Sound, "soundThunder"),
};
constexpr std::string_view kIconsOrder[] = {"image", "size"};
constexpr DbField kIcons[] = {
    image("image", "iconSheet", "assets/system", false),
    number("size", "iconSize", 8, 512, 64),
};
constexpr std::string_view kBattleSoundsOrder[] = {
    "start", "enemyDamage", "enemyCollapse", "actorDamage", "actorCollapse", "recovery", "miss", "evade", "escape"};
constexpr DbField kBattleSounds[] = {
    optional("start", K::Sound, "soundStart"),
    optional("enemyDamage", K::Sound, "soundEnemyDamage"),
    optional("enemyCollapse", K::Sound, "soundEnemyCollapse"),
    optional("actorDamage", K::Sound, "soundActorDamage"),
    optional("actorCollapse", K::Sound, "soundActorCollapse"),
    optional("recovery", K::Sound, "soundRecovery"),
    optional("miss", K::Sound, "soundMiss"),
    optional("evade", K::Sound, "soundEvade"),
    optional("escape", K::Sound, "soundEscape"),
};
constexpr std::string_view kBattleOrder[] = {
    "view",        "turnOrder", "attackSkill",     "criticalRate", "background",  "knockoutState", "slipDeathOnMap",
    "rumbleOnHit", "params",    "attackAnimation", "music",        "defeatMusic", "sounds"};
constexpr DbField kBattle[] = {
    choice("view", "battleView", "front"),
    choice("turnOrder", "turnOrder", "d20"),
    ref("attackSkill", "attackSkill", S::Skills, false),
    number("criticalRate", "criticalRate", 0, 100, 5),
    image("background", "battleBackground", "assets/battlebacks", true),
    ref("knockoutState", "knockoutState", S::States, true),
    flag("slipDeathOnMap", "slipDeathOnMap", false),
    flag("rumbleOnHit", "battleRumble", true), // M16e: удар по партии — вибрация
    ref("attackAnimation", "attackAnimation", S::Animations, true),
    optional("music", K::Music, "battleMusic"),
    optional("defeatMusic", K::Music, "defeatMusic"),
    object("sounds", "battleSounds", kBattleSounds, kBattleSoundsOrder),
    optional("params", K::FormulaParams, "formulaParams"),
};
constexpr std::string_view kCameraOrder[] = {"smoothTime", "deadZone"};
constexpr DbField kCamera[] = {
    number("smoothTime", "cameraSmoothTime", 0, data::kMaxCameraSmoothTime, 0),
    number("deadZone", "cameraDeadZone", 0, data::kMaxCameraDeadZone, 0),
};
// Звук игры (M15a, блок "audio"): джинглы — из assets/audio/jingles, громкости настроек у нового игрока.
constexpr std::string_view kJinglesOrder[] = {"victory", "levelUp"};
constexpr DbField kJingles[] = {
    {"victory", K::Sound, "jingleVictory", 0, 0, 0, {}, S::Actors, "assets/audio/jingles", true, {}, {}},
    {"levelUp", K::Sound, "jingleLevelUp", 0, 0, 0, {}, S::Actors, "assets/audio/jingles", true, {}, {}},
};
constexpr std::string_view kVolumesOrder[] = {"master", "music", "ambience", "jingle", "sound"};
constexpr DbField kVolumes[] = {
    number("master", "volumeMaster", 0, 100, 100),     number("music", "volumeMusic", 0, 100, 100),
    number("ambience", "volumeAmbience", 0, 100, 100), number("jingle", "volumeJingle", 0, 100, 100),
    number("sound", "volumeSound", 0, 100, 100),
};
// Эффекты (M15c): пресеты и акустика карт без своей.
// Качество Ogg (M15e) — перевод звука в редакторе (AAC при импорте, «Перевести в Ogg» в «Ресурсах»).
constexpr std::string_view kAudioOrder[] = {"jingles", "soundFont", "oggQuality", "volumes", "effects", "acoustics"};
constexpr DbField kAudio[] = {
    object("jingles", "jingles", kJingles, kJinglesOrder), object("volumes", "defaultVolumes", kVolumes, kVolumesOrder),
    optional("soundFont", K::SoundFont, "soundFont"), // M15d
    number("oggQuality", "oggQuality", 0, 10, 5), // M15e
    optional("effects", K::SoundEffects, "soundEffects"),  optional("acoustics", K::Acoustics, "defaultAcoustics"),
};
constexpr std::string_view kSystemOrder[] = {"format", "version", "party",     "gold",       "currency", "equipSlots",
                                             "sounds", "icons",   "saveSlots", "saveInMenu", "battle",   "elements",
                                             "camera", "time",    "audio",     "footsteps"};
constexpr DbField kSystemFields[] = {
    optional("party", K::Party, "party"), number("gold", "gold", 0, data::kMaxGold, 0),
    optional("currency", K::Text, "currency"), optional("equipSlots", K::EquipSlots, "equipSlots"),
    object("sounds", "systemSounds", kSystemSounds, kSystemSoundsOrder), object("icons", "icons", kIcons, kIconsOrder),
    number("saveSlots", "saveSlots", 1, 99, 8), flag("saveInMenu", "saveInMenu", true),
    object("battle", "battle", kBattle, kBattleOrder), optional("elements", K::Elements, "elements"),
    object("camera", "camera", kCamera, kCameraOrder),
    // Блок "time" — два поля: часы и кривая суток в разных разделах окон (M14a, section_windows.hpp).
    optional("time", K::DayClock, "dayTime"), optional("time", K::DayCurve, "dayCurve"),
    object("audio", "audioSystem", kAudio, kAudioOrder), optional("footsteps", K::Footsteps, "footsteps"), // M15b
};

// --- навыки (M6a)
constexpr std::string_view kSkillOrder[] = {"id",     "name",    "description", "icon",     "mpCost",
                                            "scope",  "hitType", "successRate", "occasion", "message",
                                            "damage", "effects", "animation"};
constexpr DbField kSkillFields[] = {
    field("id", K::Id, "id"),
    field("name", K::Text, "name"),
    optional("description", K::Multiline, "description"),
    optional("icon", K::Icon, "icon"),
    number("mpCost", "mpCost", 0, 999'999, 0),
    choice("scope", "skillScope", "enemy|all-enemies|ally|all-allies|user|dead-ally|none"),
    choice("hitType", "hitType", "certain|physical|magical"),
    number("successRate", "successRate", 0, 100, 100),
    choice("occasion", "occasion", "battle|always|menu|never"),
    optional("message", K::Text, "skillMessage"),
    optional("damage", K::Damage, "damage"),
    optional("effects", K::Effects, "effects"),
    optional("animation", K::SkillAnimation, "skillAnimation"),
};
constexpr std::string_view kDamageOrder[] = {"type", "formula", "variance", "critical", "element"};

// --- враги (M6a)
constexpr std::string_view kEnemyOrder[] = {"id",   "name",  "image",   "level",  "params",         "exp",
                                            "gold", "drops", "actions", "traits", "attackAnimation"};
constexpr DbField kEnemyFields[] = {
    field("id", K::Id, "id"),
    field("name", K::Text, "name"),
    optional("image", K::EnemyImage, "enemyImage"),
    number("level", "enemyLevel", 1, data::kMaxLevel, 1),
    field("params", K::EnemyParams, "enemyParams"),
    number("exp", "enemyExp", 0, 999'999, 0),
    number("gold", "enemyGold", 0, data::kMaxGold, 0),
    optional("drops", K::Drops, "drops"),
    optional("actions", K::EnemyActions, "actions"),
    optional("traits", K::Traits, "traits"),
    ref("attackAnimation", "enemyAttackAnimation", S::Animations, true),
};
constexpr std::string_view kDropOrder[] = {"item", "weapon", "armor", "accessory", "chance"};
constexpr std::string_view kActionOrder[] = {"skill", "weight", "condition", "target"};
constexpr std::string_view kConditionOrder[] = {"turn", "hp", "mp", "state", "partyLevel", "switch"};
constexpr std::string_view kTurnOrder[] = {"a", "b"};
constexpr std::string_view kRangeOrder[] = {"min", "max"};

// --- состояния (M6a)
constexpr std::string_view kStateOrder[] = {
    "id",    "name",           "icon",          "priority", "restriction", "removeAtBattleEnd",
    "turns", "removeByDamage", "removeBySteps", "slip",     "traits",      "messages"};
constexpr std::string_view kStateMessagesOrder[] = {"inflicted", "persist", "removed"};
constexpr DbField kStateMessages[] = {
    optional("inflicted", K::Text, "messageInflicted"),
    optional("persist", K::Text, "messagePersist"),
    optional("removed", K::Text, "messageRemoved"),
};
constexpr DbField kStateFields[] = {
    field("id", K::Id, "id"),
    field("name", K::Text, "name"),
    optional("icon", K::Icon, "icon"),
    number("priority", "priority", 0, 100, 50),
    choice("restriction", "restriction", "none|cannot-act|attack-enemy|attack-anyone|attack-ally"),
    flag("removeAtBattleEnd", "removeAtBattleEnd", false),
    optional("turns", K::StateTurns, "stateTurns"),
    number("removeByDamage", "removeByDamage", 0, 100, 0),
    number("removeBySteps", "removeBySteps", 0, 99'999, 0),
    optional("slip", K::Slip, "slip"),
    optional("traits", K::Traits, "traits"),
    object("messages", "stateMessages", kStateMessages, kStateMessagesOrder),
};
constexpr std::string_view kSlipOrder[] = {"hp", "mp"};

// --- группы врагов (M6b)
constexpr std::string_view kTroopOrder[] = {"id", "name", "background", "music", "members", "pages"};
constexpr DbField kTroopFields[] = {
    field("id", K::Id, "id"),
    optional("name", K::Text, "name"),
    optional("background", K::BattleBack, "troopBackground"),
    optional("music", K::Music, "troopMusic"),
    field("members", K::TroopMembers, "troopMembers"),
    optional("pages", K::TroopPages, "troopPages"),
};
constexpr std::string_view kTroopPageOrder[] = {"conditions", "span", "commands"};
constexpr std::string_view kTroopConditionOrder[] = {"turn", "enemyHp", "actorHp", "switch"};
// --- анимации (M6b)
constexpr std::string_view kAnimationOrder[] = {"id",       "name",  "image", "cellWidth", "cellHeight", "frameSteps",
                                                "position", "scale", "hit",   "frames",    "events"};
constexpr DbField kAnimationFields[] = {
    field("id", K::Id, "id"),
    field("name", K::Text, "name"),
    image("image", "animationSheet", "assets/animations", true),
    optional("cellWidth", K::CellSize, "cellSize"),
    number("frameSteps", "frameSteps", 1, 120, 4),
    choice("position", "animationPosition", "target|screen"),
    number("scale", "animationScale", 1, 1000, 100),
    field("frames", K::AnimationFrames, "frames"),
};
constexpr std::string_view kAnimationEventOrder[] = {"frame", "type",  "file",  "volume",
                                                     "pitch", "color", "steps", "power"};
// --- частицы (M13a)
constexpr std::string_view kParticleOrder[] = {"id", "name", "emitter"};
constexpr DbField kParticleFields[] = {
    field("id", K::Id, "id"),
    field("name", K::Text, "name"),
    field("emitter", K::Emitter, "emitter"),
};
constexpr std::string_view kNamesOrder[] = {"format", "version", "variables", "switches"};

constexpr DbSectionDesc kSections[] = {
    {S::Actors, "actors", "rccfrg.actors", "actors", kActorFields, kActorOrder},
    {S::Classes, "classes", "rccfrg.classes", "classes", kClassFields, kClassOrder},
    {S::Items, "items", "rccfrg.items", "items", kItemFields, kItemOrder},
    {S::Weapons, "weapons", "rccfrg.weapons", "weapons", kEquipmentFields, kEquipmentOrder},
    {S::Armors, "armors", "rccfrg.armors", "armors", kEquipmentFields, kEquipmentOrder},
    {S::Accessories, "accessories", "rccfrg.accessories", "accessories", kEquipmentFields, kEquipmentOrder},
    {S::Sets, "sets", "rccfrg.sets", "sets", kSetFields, kSetOrder},
    {S::Skills, "skills", "rccfrg.skills", "skills", kSkillFields, kSkillOrder},
    {S::Enemies, "enemies", "rccfrg.enemies", "enemies", kEnemyFields, kEnemyOrder},
    {S::Troops, "troops", "rccfrg.troops", "troops", kTroopFields, kTroopOrder},
    {S::States, "states", "rccfrg.states", "states", kStateFields, kStateOrder},
    {S::Animations, "animations", "rccfrg.animations", "animations", kAnimationFields, kAnimationOrder},
    {S::Particles, "particles", "rccfrg.particles", "particles", kParticleFields, kParticleOrder},
    {S::System, "system", "rccfrg.system", {}, kSystemFields, kSystemOrder},
    {S::Names, "names", "rccfrg.names", {}, {}, kNamesOrder},
};

std::span<const std::uint8_t> bytesOf(const std::string& text) {
    return {reinterpret_cast<const std::uint8_t*>(text.data()), text.size()};
}

// Строки "str:…" записи — текстом (рекурсивно).
void detach(JsonDocument& value, const std::function<std::string(std::string_view)>& text) {
    if (value.is_string()) {
        const std::string current = value.get<std::string>();
        if (current.starts_with(data::kStringKeyPrefix)) {
            value = text(current);
        }
    } else if (value.is_structured()) {
        for (JsonDocument& child : value) {
            detach(child, text);
        }
    }
}

// Эмиттер по умолчанию (новая запись «Частиц»): все поля, в порядке описания.
JsonDocument defaultEmitterDocument() {
    JsonDocument emitter = JsonDocument::parse(data::toJson(data::ParticleEmitter{}).dump());
    orderLike(emitter, core::typeInfo<data::ParticleEmitter>());
    wholeNumbers(emitter);
    return emitter;
}

template <typename T> data::DataIssue errorOf(const data::LoadResult<T>& result) {
    return result.ok() ? data::DataIssue{} : result.issue();
}

} // namespace

std::span<const DbSectionDesc> databaseSections() {
    return kSections;
}

const DbSectionDesc& sectionDesc(DbSection section) {
    return kSections[static_cast<std::size_t>(section)];
}

std::string sectionPath(DbSection section) {
    return "data/database/" + std::string(sectionDesc(section).id) + ".json";
}

std::optional<DbSection> sectionByPath(std::string_view path) {
    for (const DbSectionDesc& desc : kSections) {
        if (path == sectionPath(desc.section)) {
            return desc.section;
        }
    }
    return std::nullopt;
}

std::span<const std::string_view> paramKeys() {
    return kParamKeys;
}

std::span<const std::string_view> damageKeyOrder() {
    return kDamageOrder;
}
std::span<const std::string_view> dropKeyOrder() {
    return kDropOrder;
}
std::span<const std::string_view> actionKeyOrder() {
    return kActionOrder;
}
std::span<const std::string_view> conditionKeyOrder() {
    return kConditionOrder;
}
std::span<const std::string_view> turnKeyOrder() {
    return kTurnOrder;
}
std::span<const std::string_view> rangeKeyOrder() {
    return kRangeOrder;
}
std::span<const std::string_view> slipKeyOrder() {
    return kSlipOrder;
}
std::span<const std::string_view> troopConditionKeyOrder() {
    return kTroopConditionOrder;
}
std::span<const std::string_view> troopPageKeyOrder() {
    return kTroopPageOrder;
}
std::span<const std::string_view> animationEventKeyOrder() {
    return kAnimationEventOrder;
}

std::optional<data::ItemKind> sectionItemKind(DbSection section) noexcept {
    switch (section) {
    case S::Weapons:
        return data::ItemKind::Weapon;
    case S::Armors:
        return data::ItemKind::Armor;
    case S::Accessories:
        return data::ItemKind::Accessory;
    default:
        return std::nullopt;
    }
}

DbSection itemKindSection(data::ItemKind kind) noexcept {
    switch (kind) {
    case data::ItemKind::Weapon:
        return S::Weapons;
    case data::ItemKind::Armor:
        return S::Armors;
    case data::ItemKind::Accessory:
        return S::Accessories;
    case data::ItemKind::Item:
        break;
    }
    return S::Items;
}

std::vector<std::string_view> dbChoiceValues(const DbField& field) {
    std::vector<std::string_view> values;
    std::string_view rest = field.values;
    while (!rest.empty()) {
        const std::size_t bar = rest.find('|');
        values.push_back(rest.substr(0, bar));
        rest = bar == std::string_view::npos ? std::string_view() : rest.substr(bar + 1);
    }
    return values;
}

bool upgradeSystemDocument(JsonDocument& system) {
    if (!system.is_object() || !system.contains("battle") || !system["battle"].is_object()) {
        return false;
    }
    JsonDocument& battle = system["battle"];
    const auto legacy = battle.find("victoryMusic");
    if (legacy == battle.end()) {
        return false;
    }
    JsonDocument music = *legacy;
    battle.erase("victoryMusic");
    if (!music.is_string() || music.get<std::string>().empty()) {
        return true;
    }
    JsonDocument audio =
        system.contains("audio") && system["audio"].is_object() ? system["audio"] : JsonDocument::object();
    JsonDocument jingles =
        audio.contains("jingles") && audio["jingles"].is_object() ? audio["jingles"] : JsonDocument::object();
    if (!jingles.contains("victory")) {
        setOrdered(jingles, "victory", std::move(music), kJinglesOrder);
    }
    setOrdered(audio, "jingles", std::move(jingles), kAudioOrder);
    setOrdered(system, "audio", std::move(audio), kSystemOrder);
    return true;
}

JsonDocument newSectionDocument(DbSection section) {
    const DbSectionDesc& desc = sectionDesc(section);
    JsonDocument document = JsonDocument::object();
    document["format"] = desc.format;
    document["version"] = 1;
    if (desc.isList()) {
        document[std::string(desc.listKey)] = JsonDocument::array();
    }
    return document;
}

int recordIndex(const JsonDocument& document, DbSection section, int id) {
    const DbSectionDesc& desc = sectionDesc(section);
    const JsonDocument* list = fieldOf(document, desc.listKey);
    if (list == nullptr || !list->is_array()) {
        return -1;
    }
    for (std::size_t i = 0; i < list->size(); ++i) {
        if (intOr((*list)[i], "id", 0) == id) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

std::vector<int> recordIds(const JsonDocument& document, DbSection section) {
    std::vector<int> ids;
    const JsonDocument* list = fieldOf(document, sectionDesc(section).listKey);
    if (list != nullptr && list->is_array()) {
        for (const JsonDocument& record : *list) {
            ids.push_back(intOr(record, "id", 0));
        }
    }
    return ids;
}

int nextRecordId(const JsonDocument& document, DbSection section) {
    const std::vector<int> ids = recordIds(document, section);
    int maxId = 0;
    for (const int id : ids) {
        maxId = std::max(maxId, id);
    }
    if (maxId < data::kMaxRecordId) {
        return maxId + 1;
    }
    // Запись 9999 уже есть: первый свободный номер (раньше — снова 9999, вторая запись с тем же ID).
    for (int id = 1; id <= data::kMaxRecordId; ++id) {
        if (std::find(ids.begin(), ids.end(), id) == ids.end()) {
            return id;
        }
    }
    return 0;
}

RecordDefaults recordDefaults(const data::Database& database, std::string name) {
    RecordDefaults defaults;
    defaults.name = std::move(name);
    if (!database.classes.empty()) {
        defaults.classId = database.classes.front().id;
    }
    bool found[data::kItemKindCount] = {};
    for (const data::EquipSlotDef& slot : database.system.equipSlots) {
        std::string* target = slot.kind == data::ItemKind::Weapon  ? &defaults.weaponSlot
                              : slot.kind == data::ItemKind::Armor ? &defaults.armorSlot
                                                                   : &defaults.accessorySlot;
        bool& seen = found[static_cast<std::size_t>(slot.kind)];
        if (!seen) {
            *target = slot.id;
            seen = true;
        }
    }
    if (!database.enemies.empty()) {
        defaults.enemy = database.enemies.front().id;
    }
    return defaults;
}

JsonDocument newRecord(DbSection section, int id, const RecordDefaults& defaults) {
    JsonDocument record = JsonDocument::object();
    record["id"] = id;
    record["name"] = defaults.name;
    const auto curve = [](int base, double growth) {
        return JsonDocument::object({{"base", base}, {"growth", growth}});
    };
    switch (section) {
    case S::Actors:
        record["class"] = defaults.classId;
        record["level"] = 1;
        break;
    case S::Classes: {
        record["exp"] = curve(30, 20);
        JsonDocument params = JsonDocument::object();
        constexpr int kBase[] = {100, 20, 10, 10, 10, 10, 10, 10};
        constexpr int kGrowth[] = {15, 3, 2, 2, 2, 2, 2, 1};
        for (std::size_t i = 0; i < std::size(kParamKeys); ++i) {
            params[std::string(kParamKeys[i])] = curve(kBase[i], kGrowth[i]);
        }
        record["params"] = std::move(params);
        break;
    }
    case S::Items:
        record["price"] = 0;
        break;
    case S::Weapons:
        record["price"] = 0;
        record["slot"] = defaults.weaponSlot;
        break;
    case S::Armors:
        record["price"] = 0;
        record["slot"] = defaults.armorSlot;
        break;
    case S::Accessories:
        record["price"] = 0;
        record["slot"] = defaults.accessorySlot;
        break;
    case S::Sets:
        record["items"] = JsonDocument::array();
        break;
    case S::Skills:
        record["scope"] = "enemy";
        break;
    case S::Enemies: {
        JsonDocument params = JsonDocument::object();
        constexpr int kValues[] = {30, 0, 10, 5, 5, 5, 5, 5};
        for (std::size_t i = 0; i < std::size(kParamKeys); ++i) {
            params[std::string(kParamKeys[i])] = kValues[i];
        }
        record["params"] = std::move(params);
        record["exp"] = 0;
        record["gold"] = 0;
        break;
    }
    case S::Troops:
        record["members"] = JsonDocument::array({JsonDocument::object({{"enemy", defaults.enemy}})});
        break;
    case S::States:
        break;
    case S::Animations:
        record["frames"] = JsonDocument::array({-1});
        break;
    case S::Particles:
        record["emitter"] = defaultEmitterDocument();
        break;
    case S::System:
    case S::Names:
        return newSectionDocument(section);
    }
    return record;
}

JsonDocument copyRecord(const JsonDocument& record, int id, const std::function<std::string(std::string_view)>& text) {
    JsonDocument copy = record;
    if (text) {
        detach(copy, text);
    }
    if (copy.is_object()) {
        copy["id"] = id;
    }
    return copy;
}

std::size_t appendRecord(JsonDocument& document, DbSection section, JsonDocument record) {
    const DbSectionDesc& desc = sectionDesc(section);
    if (!document.is_object()) {
        document = newSectionDocument(section);
    }
    JsonDocument& list = document[std::string(desc.listKey)];
    if (!list.is_array()) {
        list = JsonDocument::array();
    }
    list.push_back(std::move(record));
    return list.size() - 1;
}

bool removeRecord(JsonDocument& document, DbSection section, int id) {
    const int index = recordIndex(document, section, id);
    if (index < 0) {
        return false;
    }
    document[std::string(sectionDesc(section).listKey)].erase(static_cast<std::size_t>(index));
    return true;
}

void setRecordField(JsonDocument& record, DbSection section, std::string_view key, JsonDocument value) {
    setOrdered(record, key, std::move(value), sectionDesc(section).keyOrder);
}

std::string explainFormula(std::string_view formula, std::span<const FormulaWord> words, std::string_view user,
                           std::string_view target, std::string_view unknown) {
    const auto fill = [](std::string_view pattern, std::string_view value) {
        std::string result(pattern);
        if (const std::size_t at = result.find("{0}"); at != std::string::npos) {
            result.replace(at, 3, value);
        }
        return result;
    };
    const auto identChar = [](char c, bool first) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || (!first && c >= '0' && c <= '9');
    };
    std::string result;
    std::size_t i = 0;
    while (i < formula.size()) {
        const char c = formula[i];
        if (identChar(c, true)) {
            std::size_t end = i;
            while (end < formula.size() && identChar(formula[end], false)) {
                ++end;
            }
            const std::string_view word = formula.substr(i, end - i);
            // user.<ключ> и target.<ключ> — характеристика того, кто действует, и цели.
            if ((word == "user" || word == "target") && end + 1 < formula.size() && formula[end] == '.' &&
                identChar(formula[end + 1], true)) {
                std::size_t keyEnd = end + 1;
                while (keyEnd < formula.size() && identChar(formula[keyEnd], false)) {
                    ++keyEnd;
                }
                const std::string_view key = formula.substr(end + 1, keyEnd - end - 1);
                const auto it =
                    std::find_if(words.begin(), words.end(), [&](const FormulaWord& w) { return w.key == key; });
                const std::string name =
                    it != words.end() ? (it->name.empty() ? it->key : it->name) : fill(unknown, key);
                result += fill(word == "user" ? user : target, name);
                i = keyEnd;
                continue;
            }
            result += word;
            i = end;
            continue;
        }
        switch (c) {
        case '*':
            result += "×";
            break;
        case '-':
            result += "−";
            break;
        case '/':
            result += "÷";
            break;
        default:
            result += c;
            break;
        }
        ++i;
    }
    return result;
}

std::string recordLabel(const JsonDocument& record, const std::function<std::string(std::string_view)>& text) {
    const std::string name = stringOr(record, "name");
    std::string label = "#" + std::to_string(intOr(record, "id", 0));
    if (!name.empty()) {
        label += " " + (text ? text(name) : name);
    }
    return label;
}

data::DataIssue checkSection(DbSection section, const JsonDocument& document, std::string_view path,
                             const data::Database* database) {
    const std::string text = data::writeJson(document, data::JsonStyle::Expanded);
    const std::span<const std::uint8_t> bytes = bytesOf(text);
    switch (section) {
    case S::Actors:
        return errorOf(data::parseActors(bytes, path));
    case S::Classes:
        return errorOf(data::parseClasses(bytes, path));
    case S::Items:
        return errorOf(data::parseItems(bytes, path));
    case S::Weapons:
        return errorOf(data::parseWeapons(bytes, path));
    case S::Armors:
        return errorOf(data::parseArmors(bytes, path));
    case S::Accessories:
        return errorOf(data::parseAccessories(bytes, path));
    case S::Sets:
        return errorOf(data::parseSets(bytes, path));
    case S::Skills:
        return errorOf(data::parseSkills(bytes, path));
    case S::Enemies:
        return errorOf(data::parseEnemies(bytes, path, database));
    case S::Troops:
        return errorOf(data::parseTroops(bytes, path, database));
    case S::States:
        return errorOf(data::parseStates(bytes, path));
    case S::Animations:
        return errorOf(data::parseAnimations(bytes, path));
    case S::Particles:
        return errorOf(data::parseParticles(bytes, path));
    case S::System:
        return errorOf(data::parseSystem(bytes, path));
    case S::Names:
        return errorOf(data::parseNames(bytes, path));
    }
    return {};
}

} // namespace rccfrg::editor
