#include "event_reader.hpp"

#include <rccfrg/core/message.hpp>

#include <rccfrg/data/database.hpp>
#include <rccfrg/data/parallax.hpp>
#include <rccfrg/data/reflect_json.hpp>
#include <rccfrg/data/tilemap.hpp>
#include <rccfrg/data/window_skin.hpp>

#include <algorithm>
#include <array>
#include <limits>
#include <string_view>
#include <utility>

namespace rccfrg::data {

bool compare(int left, CompareOp op, int right) noexcept {
    switch (op) {
    case CompareOp::Equal:
        return left == right;
    case CompareOp::NotEqual:
        return left != right;
    case CompareOp::Less:
        return left < right;
    case CompareOp::LessEqual:
        return left <= right;
    case CompareOp::Greater:
        return left > right;
    case CompareOp::GreaterEqual:
        return left >= right;
    }
    return false;
}

int assign(int current, AssignOp op, int operand) noexcept {
    // Считаем в 64 битах и зажимаем в диапазон int: переполнение не должно давать мусор.
    const auto a = static_cast<std::int64_t>(current);
    const auto b = static_cast<std::int64_t>(operand);
    std::int64_t result = 0;
    switch (op) {
    case AssignOp::Set:
        result = b;
        break;
    case AssignOp::Add:
        result = a + b;
        break;
    case AssignOp::Subtract:
        result = a - b;
        break;
    case AssignOp::Multiply:
        result = a * b;
        break;
    case AssignOp::Divide:
        result = b == 0 ? a : a / b;
        break;
    case AssignOp::Modulo:
        result = b == 0 ? a : a % b;
        break;
    }
    constexpr auto kMin = static_cast<std::int64_t>(std::numeric_limits<int>::min());
    constexpr auto kMax = static_cast<std::int64_t>(std::numeric_limits<int>::max());
    return static_cast<int>(result < kMin ? kMin : result > kMax ? kMax : result);
}

namespace detail {

namespace {

MoveRoute parseRoute(const Json& object, const std::string& path, bool repeatByDefault);

CompareOp parseCompareOp(const Json& value, const std::string& path) {
    const std::string op = asString(value, path);
    if (op == "==") {
        return CompareOp::Equal;
    }
    if (op == "!=") {
        return CompareOp::NotEqual;
    }
    if (op == "<") {
        return CompareOp::Less;
    }
    if (op == "<=") {
        return CompareOp::LessEqual;
    }
    if (op == ">") {
        return CompareOp::Greater;
    }
    if (op == ">=") {
        return CompareOp::GreaterEqual;
    }
    fail(path, core::msg("event.compareOp", "ожидалось \"==\", \"!=\", \"<\", \"<=\", \">\" или \">=\""));
}

AssignOp parseAssignOp(const Json& value, const std::string& path) {
    const std::string op = asString(value, path);
    if (op == "=") {
        return AssignOp::Set;
    }
    if (op == "+=") {
        return AssignOp::Add;
    }
    if (op == "-=") {
        return AssignOp::Subtract;
    }
    if (op == "*=") {
        return AssignOp::Multiply;
    }
    if (op == "/=") {
        return AssignOp::Divide;
    }
    if (op == "%=") {
        return AssignOp::Modulo;
    }
    fail(path, core::msg("event.assignOp", "ожидалось \"=\", \"+=\", \"-=\", \"*=\", \"/=\" или \"%=\""));
}

} // namespace

SoundSetting readSoundSetting(const Json& object, const std::string& path, bool needFile) {
    SoundSetting sound;
    sound.file = needFile ? asNonEmptyString(field(object, "file", path), child(path, "file"))
                          : stringField(object, "file", path, {});
    sound.volume = intRange(object, "volume", path, 0, 100, 100);
    sound.pitch = intRange(object, "pitch", path, kMinSoundPitch, kMaxSoundPitch, 100);
    sound.pan = intRange(object, "pan", path, kMinSoundPan, kMaxSoundPan, 0);
    return sound;
}

WeatherSetting readWeatherSetting(const Json& object, const std::string& path, const Database* database) {
    WeatherSetting setting;
    if (const Json* kind = optionalField(object, "kind")) {
        const std::string kindPath = child(path, "kind");
        const std::optional<WeatherKind> parsed = core::enumFromName<WeatherKind>(asString(*kind, kindPath));
        if (!parsed) {
            fail(kindPath,
                 core::msg("event.weatherKind", "ожидалось \"none\", \"rain\", \"storm\", \"snow\" или \"effect\""));
        }
        setting.kind = *parsed;
    }
    setting.power = intRange(object, "power", path, kMinWeatherPower, kMaxWeatherPower, kDefaultWeatherPower);
    if (setting.kind != WeatherKind::Effect) {
        return setting; // "effect" у других видов не действует
    }
    const std::string effectPath = child(path, "effect");
    setting.effect = asIntInRange(field(object, "effect", path), effectPath, 1, 999999);
    if (database != nullptr) {
        const ParticleEffectDef* def = database->particleEffect(setting.effect);
        if (def == nullptr) {
            fail(effectPath, core::msg("event.noParticles", "эффекта частиц {0} нет в data/database/particles.json",
                                       setting.effect));
        }
        if (!def->emitter.fullScreen) {
            fail(effectPath, core::msg("event.weatherEffect",
                                       "у эффекта частиц {0} нет флажка «на весь экран» — погодой он идти не может",
                                       setting.effect));
        }
    }
    return setting;
}

// Переключатель или переменная: числовой ID или имя из names.json.
int parseSwitchId(const Json& value, const std::string& path, const Database* database) {
    if (value.is_string()) {
        const std::string name = asNonEmptyString(value, path);
        if (database == nullptr) {
            fail(path, core::msg("event.switchNameNoDb",
                                 "имя переключателя \"{0}\" раскрывается только с базой данных (names.json)", name));
        }
        if (const std::optional<int> id = database->names.switchId(name)) {
            return *id;
        }
        fail(path,
             core::msg("event.noSwitchName", "переключателя с именем \"{0}\" нет в data/database/names.json", name));
    }
    return asIntInRange(value, path, 1, kMaxSwitchId);
}

namespace {

int switchId(const Json& value, const std::string& path, const Database* database) {
    return parseSwitchId(value, path, database);
}

int variableId(const Json& value, const std::string& path, const Database* database) {
    if (value.is_string()) {
        const std::string name = asNonEmptyString(value, path);
        if (database == nullptr) {
            fail(path, core::msg("event.variableNameNoDb",
                                 "имя переменной \"{0}\" раскрывается только с базой данных (names.json)", name));
        }
        if (const std::optional<int> id = database->names.variableId(name)) {
            return *id;
        }
        fail(path,
             core::msg("event.noVariableName", "переменной с именем \"{0}\" нет в data/database/names.json", name));
    }
    return asIntInRange(value, path, 1, kMaxVariableId);
}

int actorId(const Json& value, const std::string& path, const Database* database) {
    const int id = asIntInRange(value, path, 1, kMaxRecordId);
    if (database != nullptr && database->actor(id) == nullptr) {
        fail(path, core::msg("event.noActor", "персонажа {0} нет в data/database/actors.json", id));
    }
    return id;
}

int itemId(ItemKind kind, const Json& value, const std::string& path, const Database* database) {
    const int id = asIntInRange(value, path, 1, kMaxRecordId);
    if (database == nullptr) {
        return id;
    }
    const bool exists =
        kind == ItemKind::Item ? database->item(id) != nullptr : database->equipmentDef(kind, id) != nullptr;
    if (!exists) {
        const std::string file = "data/database/" + std::string(itemKindFile(kind));
        switch (kind) {
        case ItemKind::Weapon:
            fail(path, core::msg("db.noWeapon", "оружия {0} нет в {1}", id, file));
        case ItemKind::Armor:
            fail(path, core::msg("db.noArmor", "экипировки {0} нет в {1}", id, file));
        case ItemKind::Accessory:
            fail(path, core::msg("db.noAccessory", "аксессуара {0} нет в {1}", id, file));
        case ItemKind::Item:
            break;
        }
        fail(path, core::msg("db.noItem", "предмета {0} нет в {1}", id, file));
    }
    return id;
}

// Вещь в объекте: ровно одно из полей "item", "weapon", "armor", "accessory" (ID в файле вида).
// Старое поле "equipment" — ошибка с подсказкой (снаряжение разделено в M5d).
ItemRef itemRefField(const Json& object, const std::string& path, const Database* database) {
    if (optionalField(object, "equipment") != nullptr) {
        fail(child(path, "equipment"),
             core::msg("event.equipmentSplit",
                       "снаряжение разделено на три вида: вместо \"equipment\" — \"weapon\", \"armor\" или "
                       "\"accessory\" (файлы weapons.json, armors.json, accessories.json)"));
    }
    std::optional<ItemRef> found;
    for (std::size_t k = 0; k < kItemKindCount; ++k) {
        const auto kind = static_cast<ItemKind>(k);
        const std::string key(itemKindKey(kind));
        if (const Json* value = optionalField(object, key)) {
            if (found) {
                fail(path,
                     core::msg("event.itemKindMany",
                               "нужно одно из полей \"item\", \"weapon\", \"armor\", \"accessory\", а их несколько"));
            }
            found = ItemRef{kind, itemId(kind, *value, child(path, key), database)};
        }
    }
    if (!found) {
        fail(path, core::msg("db.itemKindNone", "нужно одно из полей: \"item\" (ID предмета), \"weapon\" (оружия), "
                                                "\"armor\" (экипировки) или \"accessory\" (аксессуара)"));
    }
    return *found;
}

// "actor": ID персонажа или "party" (вся партия); без поля — fallback.
int actorTarget(const Json& object, const std::string& path, const Database* database, std::optional<int> fallback) {
    const Json* value = optionalField(object, "actor");
    const std::string actorPath = child(path, "actor");
    if (value == nullptr) {
        if (!fallback) {
            fail(actorPath,
                 core::msg("event.actorRequired", "обязательное поле отсутствует (ID персонажа или \"party\")"));
        }
        return *fallback;
    }
    if (value->is_string()) {
        if (asString(*value, actorPath) != "party") {
            fail(actorPath, core::msg("event.actorExpected", "ожидался ID персонажа или \"party\""));
        }
        return kWholeParty;
    }
    return actorId(*value, actorPath, database);
}

// "op": "+" или "-" и "amount" от 0 до max (по умолчанию fallback) → число со знаком.
int signedAmount(const Json& object, const std::string& path, int max, std::optional<int> fallback) {
    int sign = 1;
    if (const Json* op = optionalField(object, "op")) {
        const std::string opPath = child(path, "op");
        const std::string name = asString(*op, opPath);
        if (name == "-") {
            sign = -1;
        } else if (name != "+") {
            fail(opPath, core::msg("event.signOp", "ожидалось \"+\" или \"-\""));
        }
    }
    const Json* amount = optionalField(object, "amount");
    if (amount == nullptr) {
        if (!fallback) {
            fail(child(path, "amount"), core::msg("data.requiredField", "обязательное поле отсутствует"));
        }
        return sign * *fallback;
    }
    return sign * asIntInRange(*amount, child(path, "amount"), 0, max);
}

char selfSwitchLetter(const Json& value, const std::string& path) {
    const std::string letter = asString(value, path);
    if (letter.size() != 1 || letter[0] < kSelfSwitchFirst || letter[0] > kSelfSwitchLast) {
        fail(path, core::msg("event.selfSwitchLetter", "ожидалась буква локального переключателя от \"A\" до \"D\""));
    }
    return letter[0];
}

// "switch": 3 или { "id": 3, "value": false }
SwitchCondition parseSwitchCondition(const Json& value, const std::string& path, const Database* database) {
    if (value.is_object()) {
        return {switchId(field(value, "id", path), child(path, "id"), database), boolField(value, "value", path, true)};
    }
    if (!value.is_number_integer() && !value.is_string()) {
        fail(path,
             core::msg("event.switchCondition", "ожидался ID или имя переключателя или объект { \"id\", \"value\" }"));
    }
    return {switchId(value, path, database), true};
}

// "item": 3 или { "id": 3, "count": 2, "includeEquipped": true }
ItemCondition parseItemCondition(ItemKind kind, const Json& value, const std::string& path, const Database* database) {
    ItemCondition condition;
    condition.kind = kind;
    if (value.is_object()) {
        condition.id = itemId(kind, field(value, "id", path), child(path, "id"), database);
        if (const Json* count = optionalField(value, "count")) {
            condition.count = asIntInRange(*count, child(path, "count"), 1, kMaxItemCount);
        }
        condition.includeEquipped = boolField(value, "includeEquipped", path, true);
        return condition;
    }
    condition.id = itemId(kind, value, path, database);
    return condition;
}

// "selfSwitch": "A" или { "id": "A", "value": false }
SelfSwitchCondition parseSelfSwitchCondition(const Json& value, const std::string& path) {
    if (value.is_object()) {
        return {selfSwitchLetter(field(value, "id", path), child(path, "id")), boolField(value, "value", path, true)};
    }
    if (!value.is_string()) {
        fail(path, core::msg("event.selfSwitchCondition",
                             "ожидалась буква локального переключателя или объект { \"id\", \"value\" }"));
    }
    return {selfSwitchLetter(value, path), true};
}

EventTrigger parseTrigger(const Json& value, const std::string& path) {
    const std::string name = asString(value, path);
    if (name == "action") {
        return EventTrigger::Action;
    }
    if (name == "touch") {
        return EventTrigger::Touch;
    }
    if (name == "event-touch") {
        return EventTrigger::EventTouch;
    }
    if (name == "autorun") {
        return EventTrigger::Autorun;
    }
    if (name == "parallel") {
        return EventTrigger::Parallel;
    }
    fail(path,
         core::msg("event.trigger", "ожидалось \"action\", \"touch\", \"event-touch\", \"autorun\" или \"parallel\""));
}

MovementDef parseMovement(const Json& object, const std::string& path) {
    requireObject(object, path);
    MovementDef movement;
    if (const Json* type = optionalField(object, "type")) {
        const std::string typePath = child(path, "type");
        const std::string name = asString(*type, typePath);
        if (name == "fixed") {
            movement.type = MovementType::Fixed;
        } else if (name == "random") {
            movement.type = MovementType::Random;
        } else if (name == "toward-player") {
            movement.type = MovementType::TowardPlayer;
        } else if (name == "away-from-player") {
            movement.type = MovementType::AwayFromPlayer;
        } else if (name == "route") {
            movement.type = MovementType::Route;
        } else {
            fail(typePath,
                 core::msg("event.moveType",
                           "ожидалось \"fixed\", \"random\", \"toward-player\", \"away-from-player\" или \"route\""));
        }
    }
    if (movement.type == MovementType::Route) {
        movement.route = parseRoute(object, path, true);
    }
    if (const Json* speed = optionalField(object, "speed")) {
        movement.speed = asIntInRange(*speed, child(path, "speed"), 1, 6);
    }
    if (const Json* frequency = optionalField(object, "frequency")) {
        movement.frequency = asIntInRange(*frequency, child(path, "frequency"), 1, 5);
    }
    return movement;
}

EventGraphic parseGraphic(const Json& object, const std::string& path) {
    requireObject(object, path);
    EventGraphic graphic;
    graphic.sheet = stringField(object, "sheet", path, {});
    graphic.direction = directionField(object, "direction", path, Direction::Down);
    if (const Json* tile = optionalField(object, "tile")) {
        const std::string tilePath = child(path, "tile");
        requireObject(*tile, tilePath);
        EventTileRef& ref = graphic.tile;
        ref.tilemap = asNonEmptyString(field(*tile, "tilemap", tilePath), child(tilePath, "tilemap"));
        if (const Json* anitile = optionalField(*tile, "anitile")) {
            ref.anitile = asIntInRange(*anitile, child(tilePath, "anitile"), 1, kMaxTilemapItemId);
            if (optionalField(*tile, "tileset") != nullptr) {
                fail(tilePath, core::msg("event.tileKind", "тайл события — ячейка тайлсета (\"tileset\" и \"at\") "
                                                           "или анитайл (\"anitile\"), не оба сразу"));
            }
        } else {
            ref.tileset =
                asIntInRange(field(*tile, "tileset", tilePath), child(tilePath, "tileset"), 1, kMaxTilemapTilesets);
            const std::string atPath = child(tilePath, "at");
            const Json& at = requireArray(field(*tile, "at", tilePath), atPath);
            if (at.size() != 2) {
                fail(atPath, core::msg("tilemap.place", "ожидалось [столбец, строка]"));
            }
            ref.column = asIntInRange(at[0], element(atPath, 0), 0, kMaxPaletteSide - 1);
            ref.row = asIntInRange(at[1], element(atPath, 1), 0, kMaxPaletteSide - 1);
        }
        if (!graphic.sheet.empty()) {
            fail(path, core::msg("event.pageGraphic",
                                 "графика страницы — лист персонажа (\"sheet\") или тайл (\"tile\"), не оба сразу"));
        }
    }
    return graphic;
}

// Где идёт разбор: внутри скольких "loop" (для проверки "break").
struct ParseContext {
    int loopDepth = 0;
    const Database* database = nullptr;
    // false — группы врагов ещё не прочитаны (идёт разбор самих групп: команды их боевых страниц).
    bool troopsKnown = true;
};

CommandList parseCommands(const Json& array, const std::string& path, ParseContext& context);

using CommandParser = EventCommand (*)(const Json&, const std::string&, ParseContext&);

EventCommand parseText(const Json& object, const std::string& path, [[maybe_unused]] ParseContext& context) {
    TextCommand command;
    command.speaker = stringField(object, "speaker", path, {});
    command.text = stringField(object, "text", path);
    return {std::move(command)};
}

EventCommand parseChoice(const Json& object, const std::string& path, [[maybe_unused]] ParseContext& context) {
    ChoiceCommand command;
    const std::string optionsPath = child(path, "options");
    const Json& options = requireArray(field(object, "options", path), optionsPath);
    if (options.empty() || options.size() > static_cast<std::size_t>(kMaxChoiceOptions)) {
        fail(optionsPath, core::msg("event.choiceCount", "ожидалось от 1 до {0} вариантов", kMaxChoiceOptions));
    }
    for (std::size_t i = 0; i < options.size(); ++i) {
        command.options.push_back(asNonEmptyString(options[i], element(optionsPath, i)));
    }
    const int count = static_cast<int>(command.options.size());
    if (const Json* cancel = optionalField(object, "cancel")) {
        command.cancel = asIntInRange(*cancel, child(path, "cancel"), -1, count - 1);
    }
    const std::string branchesPath = child(path, "branches");
    const Json& branches = requireArray(field(object, "branches", path), branchesPath);
    if (branches.size() != options.size()) {
        fail(branchesPath,
             core::msg("event.choiceBranches", "ветвей должно быть столько же, сколько вариантов ({0}), а в файле {1}",
                       count, branches.size()));
    }
    for (std::size_t i = 0; i < branches.size(); ++i) {
        command.branches.push_back(parseCommands(branches[i], element(branchesPath, i), context));
    }
    return {std::move(command)};
}

EventCommand parseIf(const Json& object, const std::string& path, [[maybe_unused]] ParseContext& context) {
    IfCommand command;
    const std::string condPath = child(path, "cond");
    command.condition = parseCondition(field(object, "cond", path), condPath, context.database);
    if (command.condition.empty()) {
        fail(condPath, core::msg("event.conditionEmpty",
                                 "условие пустое: нужно хотя бы одно из \"switch\", \"variable\", \"selfSwitch\", "
                                 "\"item\", \"weapon\", \"armor\", \"accessory\", \"gold\", \"actor\""));
    }
    if (const Json* thenBranch = optionalField(object, "then")) {
        command.thenBranch = parseCommands(*thenBranch, child(path, "then"), context);
    }
    if (const Json* elseBranch = optionalField(object, "else")) {
        command.elseBranch = parseCommands(*elseBranch, child(path, "else"), context);
    }
    return {std::move(command)};
}

EventCommand parseSetSwitch(const Json& object, const std::string& path, ParseContext& context) {
    SetSwitchCommand command;
    command.id = switchId(field(object, "id", path), child(path, "id"), context.database);
    command.value = boolField(object, "value", path, true);
    return {command};
}

EventCommand parseSetVariable(const Json& object, const std::string& path, ParseContext& context) {
    SetVariableCommand command;
    command.id = variableId(field(object, "id", path), child(path, "id"), context.database);
    if (const Json* op = optionalField(object, "op")) {
        command.op = parseAssignOp(*op, child(path, "op"));
    }
    command.value = intField(object, "value", path);
    return {command};
}

EventCommand parseSelfSwitch(const Json& object, const std::string& path, [[maybe_unused]] ParseContext& context) {
    SelfSwitchCommand command;
    command.letter = selfSwitchLetter(field(object, "id", path), child(path, "id"));
    command.value = boolField(object, "value", path, true);
    return {command};
}

EventCommand parseWait(const Json& object, const std::string& path, [[maybe_unused]] ParseContext& context) {
    WaitCommand command;
    command.frames = asIntInRange(field(object, "frames", path), child(path, "frames"), 1, 60 * 60 * 10);
    return {command};
}

EventCommand parseComment(const Json& object, const std::string& path, [[maybe_unused]] ParseContext& context) {
    return {CommentCommand{stringField(object, "text", path, {})}};
}

RouteDirection parseRouteDirection(const Json& value, const std::string& path) {
    const std::string name = asString(value, path);
    constexpr std::pair<std::string_view, RouteDirection> kNames[] = {
        {"down", RouteDirection::Down},
        {"left", RouteDirection::Left},
        {"right", RouteDirection::Right},
        {"up", RouteDirection::Up},
        {"forward", RouteDirection::Forward},
        {"random", RouteDirection::Random},
        {"toward-player", RouteDirection::TowardPlayer},
        {"away-from-player", RouteDirection::AwayFromPlayer},
    };
    for (const auto& [key, direction] : kNames) {
        if (key == name) {
            return direction;
        }
    }
    fail(path, core::msg("event.direction", "ожидалось направление: \"down\", \"left\", \"right\", \"up\", "
                                            "\"forward\", \"random\", \"toward-player\" или \"away-from-player\""));
}

RouteStep parseRouteStep(const Json& object, const std::string& path) {
    requireObject(object, path);
    if (object.size() != 1) {
        fail(path,
             core::msg("event.routeStep",
                       "шаг маршрута — объект с одним полем: \"move\", \"turn\", \"wait\", \"speed\" или \"through\""));
    }
    RouteStep step;
    if (const Json* move = optionalField(object, "move")) {
        step.kind = RouteStepKind::Move;
        step.direction = parseRouteDirection(*move, child(path, "move"));
    } else if (const Json* turn = optionalField(object, "turn")) {
        step.kind = RouteStepKind::Turn;
        step.direction = parseRouteDirection(*turn, child(path, "turn"));
        if (step.direction == RouteDirection::Forward) {
            fail(child(path, "turn"), core::msg("event.turnForward", "повернуться «вперёд» нельзя"));
        }
    } else if (const Json* wait = optionalField(object, "wait")) {
        step.kind = RouteStepKind::Wait;
        step.value = asIntInRange(*wait, child(path, "wait"), 1, 60 * 60 * 10);
    } else if (const Json* speed = optionalField(object, "speed")) {
        step.kind = RouteStepKind::Speed;
        step.value = asIntInRange(*speed, child(path, "speed"), 1, 6);
    } else if (const Json* through = optionalField(object, "through")) {
        step.kind = RouteStepKind::Through;
        step.value = asBool(*through, child(path, "through")) ? 1 : 0;
    } else {
        fail(path,
             core::msg("event.routeStep",
                       "шаг маршрута — объект с одним полем: \"move\", \"turn\", \"wait\", \"speed\" или \"through\""));
    }
    return step;
}

// Поля маршрута в объекте: "route", "repeat", "skip".
MoveRoute parseRoute(const Json& object, const std::string& path, bool repeatByDefault) {
    MoveRoute route;
    const std::string routePath = child(path, "route");
    const Json& steps = requireArray(field(object, "route", path), routePath);
    if (steps.empty()) {
        fail(routePath, core::msg("event.routeEmpty", "маршрут пустой"));
    }
    for (std::size_t i = 0; i < steps.size(); ++i) {
        route.steps.push_back(parseRouteStep(steps[i], element(routePath, i)));
    }
    route.repeat = boolField(object, "repeat", path, repeatByDefault);
    route.skip = boolField(object, "skip", path, true);
    if (route.repeat) {
        // Бесконечный маршрут без движения и ожидания завис бы в одном шаге.
        const bool advances = std::any_of(route.steps.begin(), route.steps.end(), [](const RouteStep& step) {
            return step.kind == RouteStepKind::Move || step.kind == RouteStepKind::Wait;
        });
        if (!advances) {
            fail(routePath, core::msg("event.routeRepeat",
                                      "в повторяющемся маршруте нужен хотя бы один шаг \"move\" или \"wait\""));
        }
    }
    return route;
}

EventCommand parseTransfer(const Json& object, const std::string& path, ParseContext&) {
    TransferCommand command;
    command.map = asNonEmptyString(field(object, "map", path), child(path, "map"));
    command.x = asIntInRange(field(object, "x", path), child(path, "x"), 0, 1023);
    command.y = asIntInRange(field(object, "y", path), child(path, "y"), 0, 1023);
    if (const Json* direction = optionalField(object, "direction")) {
        command.direction = asDirection(*direction, child(path, "direction"));
    }
    if (const Json* transition = optionalField(object, "transition")) {
        const std::string transitionPath = child(path, "transition");
        const std::optional<Transition> kind = transitionByName(asString(*transition, transitionPath));
        if (!kind) {
            fail(transitionPath,
                 core::msg("event.transition", "ожидался вид перехода \"fade\", \"dissolve\" или \"none\""));
        }
        command.transition = *kind;
    } else if (!boolField(object, "fade", path, true)) {
        command.transition = Transition::None; // "fade": false — до M13a
    }
    return {std::move(command)};
}

EventCommand parseMoveRoute(const Json& object, const std::string& path, ParseContext&) {
    MoveRouteCommand command;
    if (const Json* target = optionalField(object, "target")) {
        const std::string targetPath = child(path, "target");
        if (target->is_string()) {
            const std::string name = asString(*target, targetPath);
            if (name == "player") {
                command.target = kRoutePlayer;
            } else if (name == "this") {
                command.target = kRouteThisEvent;
            } else {
                fail(targetPath, core::msg("event.moveTarget", "ожидалось \"player\", \"this\" или ID события"));
            }
        } else {
            command.target = asIntInRange(*target, targetPath, 1, 1 << 20);
        }
    }
    command.route = parseRoute(object, path, false);
    command.wait = boolField(object, "wait", path, true);
    return {std::move(command)};
}

EventCommand parseCallCommon(const Json& object, const std::string& path, ParseContext&) {
    return {CallCommonCommand{asIntInRange(field(object, "id", path), child(path, "id"), 1, 9999)}};
}

EventCommand parseLoop(const Json& object, const std::string& path, ParseContext& context) {
    LoopCommand command;
    ++context.loopDepth;
    command.body = parseCommands(field(object, "commands", path), child(path, "commands"), context);
    --context.loopDepth;
    if (command.body.empty()) {
        fail(child(path, "commands"), core::msg("event.loopEmpty", "пустой цикл никогда не закончится"));
    }
    return {std::move(command)};
}

EventCommand parseBreak(const Json&, const std::string& path, ParseContext& context) {
    if (context.loopDepth == 0) {
        fail(path, core::msg("event.breakOutside", "\"break\" вне цикла \"loop\""));
    }
    return {BreakCommand{}};
}

EventCommand parsePlayMusic(const Json& object, const std::string& path, ParseContext&) {
    PlayMusicCommand command;
    command.file = stringField(object, "file", path, {});
    command.volume = intRange(object, "volume", path, 0, 100, 100);
    command.fadeFrames = intRange(object, "fade", path, 0, 60 * 60, 60);
    command.pitch = intRange(object, "pitch", path, kMinSoundPitch, kMaxSoundPitch, 100);
    command.pan = intRange(object, "pan", path, kMinSoundPan, kMaxSoundPan, 0);
    return {std::move(command)};
}

EventCommand parsePlaySound(const Json& object, const std::string& path, ParseContext&) {
    PlaySoundCommand command;
    command.file = asNonEmptyString(field(object, "file", path), child(path, "file"));
    command.volume = intRange(object, "volume", path, 0, 100, 100);
    command.pitch = intRange(object, "pitch", path, 50, 200, 100);
    command.pan = intRange(object, "pan", path, kMinSoundPan, kMaxSoundPan, 0);
    // Позиция (M15b).
    if (const Json* target = optionalField(object, "target")) {
        const std::string targetPath = child(path, "target");
        if (target->is_string()) {
            const std::string name = asString(*target, targetPath);
            if (name == "player") {
                command.target = kRoutePlayer;
            } else if (name == "this") {
                command.target = kRouteThisEvent;
            } else if (name == "cell") {
                command.target = kSoundAtCell;
                command.x = asIntInRange(field(object, "x", path), child(path, "x"), 0, 1023);
                command.y = asIntInRange(field(object, "y", path), child(path, "y"), 0, 1023);
            } else {
                fail(targetPath,
                     core::msg("event.soundTarget", "ожидалось \"player\", \"this\", \"cell\" или ID события"));
            }
        } else {
            command.target = asIntInRange(*target, targetPath, 1, 1 << 20);
        }
        command.radius = intRange(object, "radius", path, kMinSoundRadius, kMaxSoundRadius, kDefaultSoundRadius);
    }
    return {std::move(command)};
}

EventCommand parsePlayAmbience(const Json& object, const std::string& path, ParseContext&) {
    PlayAmbienceCommand command;
    command.track = intRange(object, "track", path, 1, kAmbienceTracks, 1);
    command.sound = readSoundSetting(object, path, false);
    command.fadeFrames = intRange(object, "fade", path, 0, 60 * 60, 60);
    return {std::move(command)};
}

EventCommand parseStopAmbience(const Json& object, const std::string& path, ParseContext&) {
    StopAmbienceCommand command;
    command.track = intRange(object, "track", path, 0, kAmbienceTracks, 0);
    command.fadeFrames = intRange(object, "fade", path, 0, 60 * 60, 60);
    return {command};
}

EventCommand parsePlayJingle(const Json& object, const std::string& path, ParseContext&) {
    PlayJingleCommand command;
    command.sound = readSoundSetting(object, path, true);
    command.duck = boolField(object, "duck", path, false);
    command.wait = boolField(object, "wait", path, false);
    return {std::move(command)};
}

EventCommand parseAudioEffect(const Json& object, const std::string& path, ParseContext& context) {
    AudioEffectCommand command;
    if (const Json* bus = optionalField(object, "bus")) {
        const std::string busPath = child(path, "bus");
        const std::optional<EffectTarget> parsed = core::enumFromName<EffectTarget>(asString(*bus, busPath));
        if (!parsed) {
            fail(busPath, core::msg("event.effectBus", "ожидалось \"all\", \"music\", \"ambience\" или \"world\""));
        }
        command.bus = *parsed;
    }
    command.effect.preset = stringField(object, "preset", path, {});
    command.effect.share = intRange(object, "share", path, 0, 100, 100);
    if (context.database != nullptr && !command.effect.preset.empty() &&
        context.database->system.audio.effectPreset(command.effect.preset) == nullptr) {
        fail(child(path, "preset"),
             core::msg("system.noEffect", "пресета эффектов \"{0}\" нет", command.effect.preset));
    }
    command.frames = intRange(object, "frames", path, 0, 60 * 60, 60);
    command.wait = boolField(object, "wait", path, false);
    return {std::move(command)};
}

EventCommand parseFadeMusic(const Json& object, const std::string& path, ParseContext&) {
    return {FadeMusicCommand{intRange(object, "fade", path, 0, 60 * 60, 60)}};
}

EventCommand parseSaveMusic(const Json&, const std::string&, ParseContext&) {
    return {SaveMusicCommand{}};
}

EventCommand parseRestoreMusic(const Json& object, const std::string& path, ParseContext&) {
    return {RestoreMusicCommand{intRange(object, "fade", path, 0, 60 * 60, 30)}};
}

EventCommand parseStopSounds(const Json&, const std::string&, ParseContext&) {
    return {StopSoundsCommand{}};
}

EventCommand parsePlugin(const Json& object, const std::string& path, ParseContext&) {
    PluginCommand command;
    command.id = asNonEmptyString(field(object, "id", path), child(path, "id"));
    if (const Json* args = optionalField(object, "args")) {
        command.argsJson = args->dump();
    }
    command.speaker = stringField(object, "speaker", path, {});
    return {std::move(command)};
}

EventCommand parseScript(const Json& object, const std::string& path, ParseContext&) {
    return {ScriptCommand{asNonEmptyString(field(object, "code", path), child(path, "code"))}};
}

EventCommand parseChangeGold(const Json& object, const std::string& path, ParseContext&) {
    return {ChangeGoldCommand{signedAmount(object, path, kMaxGold, std::nullopt)}};
}

EventCommand parseChangeItems(const Json& object, const std::string& path, ParseContext& context) {
    ChangeItemsCommand command;
    const ItemRef ref = itemRefField(object, path, context.database);
    command.kind = ref.kind;
    command.id = ref.id;
    command.delta = signedAmount(object, path, kMaxItemCount, 1);
    return {command};
}

EventCommand parseChangeParty(const Json& object, const std::string& path, ParseContext& context) {
    ChangePartyCommand command;
    command.actor = actorId(field(object, "actor", path), child(path, "actor"), context.database);
    if (const Json* op = optionalField(object, "op")) {
        const std::string opPath = child(path, "op");
        const std::string name = asString(*op, opPath);
        if (name == "remove") {
            command.add = false;
        } else if (name != "add") {
            fail(opPath, core::msg("event.addRemove", "ожидалось \"add\" или \"remove\""));
        }
    }
    command.initialize = boolField(object, "initialize", path, false);
    return {command};
}

EventCommand parseChangeExp(const Json& object, const std::string& path, ParseContext& context) {
    return {ChangeExpCommand{actorTarget(object, path, context.database, std::nullopt),
                             signedAmount(object, path, 9'999'999, std::nullopt)}};
}

EventCommand parseChangeLevel(const Json& object, const std::string& path, ParseContext& context) {
    return {ChangeLevelCommand{actorTarget(object, path, context.database, std::nullopt),
                               signedAmount(object, path, kMaxLevel, 1)}};
}

EventCommand parseRecoverAll(const Json& object, const std::string& path, ParseContext& context) {
    return {RecoverAllCommand{actorTarget(object, path, context.database, kWholeParty)}};
}

EventCommand parseShop(const Json& object, const std::string& path, ParseContext& context) {
    ShopCommand command;
    const std::string goodsPath = child(path, "goods");
    const Json& goods = requireArray(field(object, "goods", path), goodsPath);
    if (goods.empty()) {
        fail(goodsPath, core::msg("event.shopEmpty", "в магазине нет ни одного товара"));
    }
    for (std::size_t i = 0; i < goods.size(); ++i) {
        const std::string goodPath = element(goodsPath, i);
        const Json& entry = requireObject(goods[i], goodPath);
        const ItemRef ref = itemRefField(entry, goodPath, context.database);
        ShopGood good;
        good.kind = ref.kind;
        good.id = ref.id;
        good.price = intRange(entry, "price", goodPath, 0, kMaxGold, -1);
        command.goods.push_back(good);
    }
    command.purchaseOnly = boolField(object, "purchaseOnly", path, false);
    return {std::move(command)};
}

EventCommand parseOpenMenu(const Json&, const std::string&, ParseContext&) {
    return {OpenMenuCommand{}};
}

EventCommand parseMenuAccess(const Json& object, const std::string& path, ParseContext&) {
    return {MenuAccessCommand{asBool(field(object, "enabled", path), child(path, "enabled"))}};
}

EventCommand parseSaveMenu(const Json&, const std::string&, ParseContext&) {
    return {SaveMenuCommand{}};
}

EventCommand parseNameInput(const Json& object, const std::string& path, ParseContext& context) {
    NameInputCommand command;
    command.actor = actorId(field(object, "actor", path), child(path, "actor"), context.database);
    command.maxLength = intRange(object, "maxLength", path, 1, kMaxNameLength, kDefaultNameLength);
    return {command};
}

EventCommand parseSaveAccess(const Json& object, const std::string& path, ParseContext&) {
    return {SaveAccessCommand{asBool(field(object, "enabled", path), child(path, "enabled"))}};
}

EventCommand parseBattle(const Json& object, const std::string& path, ParseContext& context) {
    BattleCommand command;
    const std::string troopPath = child(path, "troop");
    command.troop = asIntInRange(field(object, "troop", path), troopPath, 1, 9999);
    if (context.database != nullptr && context.troopsKnown && context.database->troop(command.troop) == nullptr) {
        fail(troopPath, core::msg("event.noTroop", "группы врагов {0} нет в data/database/troops.json", command.troop));
    }
    command.canEscape = boolField(object, "canEscape", path, true);
    command.canLose = boolField(object, "canLose", path, false);
    if (const Json* win = optionalField(object, "win")) {
        command.win = parseCommands(*win, child(path, "win"), context);
    }
    if (const Json* escape = optionalField(object, "escape")) {
        if (!command.canEscape) {
            fail(child(path, "escape"),
                 core::msg("event.escapeBranch", "ветвь побега без \"canEscape\": true никогда не выполнится"));
        }
        command.escape = parseCommands(*escape, child(path, "escape"), context);
    }
    if (const Json* lose = optionalField(object, "lose")) {
        if (!command.canLose) {
            fail(child(path, "lose"),
                 core::msg("event.loseBranch", "ветвь поражения без \"canLose\": true никогда не выполнится"));
        }
        command.lose = parseCommands(*lose, child(path, "lose"), context);
    }
    return {std::move(command)};
}

// "actor": ID | "party" или "enemy": номер | "all" — ровно одно из полей.
BattlerTarget battlerTarget(const Json& object, const std::string& path, const Database* database) {
    const Json* actor = optionalField(object, "actor");
    const Json* enemy = optionalField(object, "enemy");
    if ((actor == nullptr) == (enemy == nullptr)) {
        fail(path, core::msg("event.battlerTarget", "нужно одно из полей: \"actor\" (ID персонажа или \"party\") или "
                                                    "\"enemy\" (номер врага с 0 или \"all\")"));
    }
    BattlerTarget target;
    if (actor != nullptr) {
        target.id = actorTarget(object, path, database, std::nullopt);
        return target;
    }
    target.enemy = true;
    const std::string enemyPath = child(path, "enemy");
    if (enemy->is_string()) {
        if (asString(*enemy, enemyPath) != "all") {
            fail(enemyPath, core::msg("event.enemyIndex", "ожидался номер врага в группе (с 0) или \"all\""));
        }
        target.id = kAllEnemies;
    } else {
        target.id = asIntInRange(*enemy, enemyPath, 0, 7);
    }
    return target;
}

int stateId(const Json& value, const std::string& path, const Database* database) {
    const int id = asIntInRange(value, path, 1, 9999);
    if (database != nullptr && database->state(id) == nullptr) {
        fail(path, core::msg("event.noState", "состояния {0} нет в data/database/states.json", id));
    }
    return id;
}

EventCommand parseChangeHp(const Json& object, const std::string& path, ParseContext& context) {
    ChangeHpCommand command;
    command.target = battlerTarget(object, path, context.database);
    command.delta = signedAmount(object, path, 999'999, std::nullopt);
    command.canKnockOut = boolField(object, "canKnockOut", path, false);
    return {command};
}

EventCommand parseChangeState(const Json& object, const std::string& path, ParseContext& context) {
    ChangeStateCommand command;
    command.target = battlerTarget(object, path, context.database);
    const std::string opPath = child(path, "op");
    const std::string op = stringField(object, "op", path, "add");
    if (op != "add" && op != "remove") {
        fail(opPath, core::msg("event.addRemove", "ожидалось \"add\" или \"remove\""));
    }
    command.add = op == "add";
    command.state = stateId(field(object, "state", path), child(path, "state"), context.database);
    return {command};
}

EventCommand parseEnemyEscape(const Json& object, const std::string& path, ParseContext&) {
    EnemyEscapeCommand command;
    const Json* enemy = optionalField(object, "enemy");
    if (enemy == nullptr || enemy->is_string()) {
        if (enemy != nullptr && asString(*enemy, child(path, "enemy")) != "all") {
            fail(child(path, "enemy"),
                 core::msg("event.enemyIndex", "ожидался номер врага в группе (с 0) или \"all\""));
        }
        command.enemy = kAllEnemies;
    } else {
        command.enemy = asIntInRange(*enemy, child(path, "enemy"), 0, 7);
    }
    return {command};
}

EventCommand parseScreenTone(const Json& object, const std::string& path, ParseContext&) {
    ScreenToneCommand command;
    command.red = intRange(object, "red", path, -255, 255, 0);
    command.green = intRange(object, "green", path, -255, 255, 0);
    command.blue = intRange(object, "blue", path, -255, 255, 0);
    command.gray = intRange(object, "gray", path, 0, 255, 0);
    command.frames = intRange(object, "frames", path, 0, 60 * 60, 60);
    command.wait = boolField(object, "wait", path, false);
    return {command};
}

EventCommand parseScreenFlash(const Json& object, const std::string& path, ParseContext&) {
    ScreenFlashCommand command;
    if (const Json* color = optionalField(object, "color")) {
        const std::string colorPath = child(path, "color");
        const std::optional<Rgba8> parsed = parseHexColor(asString(*color, colorPath));
        if (!parsed) {
            fail(colorPath, core::msg("event.color", "ожидался цвет \"#rrggbb\""));
        }
        command.red = parsed->r;
        command.green = parsed->g;
        command.blue = parsed->b;
    }
    command.strength = intRange(object, "strength", path, 0, 255, 170);
    command.frames = intRange(object, "frames", path, 1, 60 * 60, 30);
    command.wait = boolField(object, "wait", path, false);
    return {command};
}

EventCommand parseScreenEffect(const Json& object, const std::string& path, ParseContext&) {
    ScreenEffectCommand command;
    const std::string effectPath = child(path, "effect");
    const std::string effect = asString(field(object, "effect", path), effectPath);
    if (effect == "blur") {
        command.effect = ScreenEffectKind::Blur;
    } else if (effect == "wave") {
        command.effect = ScreenEffectKind::Wave;
    } else {
        fail(effectPath, core::msg("event.screenEffect", "ожидался эффект \"blur\" или \"wave\""));
    }
    command.strength = intRange(object, "strength", path, 0, kMaxScreenEffectStrength, 4);
    command.frames = intRange(object, "frames", path, 0, 60 * 60, 60);
    command.wait = boolField(object, "wait", path, false);
    return {command};
}

EventCommand parseParticles(const Json& object, const std::string& path, ParseContext& context) {
    ParticlesCommand command;
    if (const Json* mode = optionalField(object, "mode")) {
        const std::string modePath = child(path, "mode");
        const std::string name = asString(*mode, modePath);
        if (name == "once") {
            command.mode = ParticlesMode::Once;
        } else if (name == "loop") {
            command.mode = ParticlesMode::Loop;
        } else if (name == "stop") {
            command.mode = ParticlesMode::Stop;
        } else {
            fail(modePath, core::msg("event.particlesMode", "ожидалось \"once\", \"loop\" или \"stop\""));
        }
    }
    const std::string effectPath = child(path, "effect");
    command.effect = command.mode == ParticlesMode::Stop
                         ? intRange(object, "effect", path, 0, 999999, 0)
                         : asIntInRange(field(object, "effect", path), effectPath, 1, 999999);
    if (command.effect != 0 && context.database != nullptr &&
        context.database->particleEffect(command.effect) == nullptr) {
        fail(effectPath,
             core::msg("event.noParticles", "эффекта частиц {0} нет в data/database/particles.json", command.effect));
    }
    if (const Json* target = optionalField(object, "target")) {
        const std::string targetPath = child(path, "target");
        if (target->is_string()) {
            const std::string name = asString(*target, targetPath);
            if (name == "player") {
                command.target = kRoutePlayer;
            } else if (name == "this") {
                command.target = kRouteThisEvent;
            } else if (name == "cell") {
                command.target = kParticlesAtCell;
                command.x = asIntInRange(field(object, "x", path), child(path, "x"), 0, 1023);
                command.y = asIntInRange(field(object, "y", path), child(path, "y"), 0, 1023);
            } else {
                fail(targetPath,
                     core::msg("event.particlesTarget", "ожидалось \"player\", \"this\", \"cell\" или ID события"));
            }
        } else {
            command.target = asIntInRange(*target, targetPath, 1, 1 << 20);
        }
    }
    return {command};
}

EventCommand parseWeather(const Json& object, const std::string& path, ParseContext& context) {
    WeatherCommand command;
    (void)field(object, "kind", path); // вид обязателен, остальное — по умолчанию
    command.weather = readWeatherSetting(object, path, context.database);
    command.frames = intRange(object, "frames", path, 0, 60 * 60, 60);
    command.wait = boolField(object, "wait", path, false);
    return {command};
}

// Необязательное дробное поле в [min, max]; нет поля — fallback.
double numberRange(const Json& object, std::string_view key, const std::string& path, double min, double max,
                   double fallback) {
    const Json* value = optionalField(object, key);
    if (value == nullptr) {
        return fallback;
    }
    core::Attributes range;
    range.hasRange = true;
    range.min = min;
    range.max = max;
    return reflect_detail::readNumber(*value, child(path, key), range);
}

EventCommand parseScrollMap(const Json& object, const std::string& path, ParseContext&) {
    ScrollMapCommand command;
    if (const Json* mode = optionalField(object, "mode")) {
        const std::string modePath = child(path, "mode");
        const std::string name = asString(*mode, modePath);
        if (name == "by") {
            command.mode = ScrollMode::By;
        } else if (name == "to") {
            command.mode = ScrollMode::To;
        } else if (name == "back") {
            command.mode = ScrollMode::Back;
        } else {
            fail(modePath, core::msg("event.scrollMode", "ожидалось \"by\", \"to\" или \"back\""));
        }
    }
    if (command.mode == ScrollMode::By) {
        command.direction = asDirection(field(object, "direction", path), child(path, "direction"));
        command.distance = intRange(object, "distance", path, 0, kMaxScrollDistance, 5);
    } else if (command.mode == ScrollMode::To) {
        command.x = asIntInRange(field(object, "x", path), child(path, "x"), 0, 1023);
        command.y = asIntInRange(field(object, "y", path), child(path, "y"), 0, 1023);
    }
    command.speed = intRange(object, "speed", path, 1, 6, 4);
    command.wait = boolField(object, "wait", path, true);
    return {command};
}

EventCommand parseCamera(const Json& object, const std::string& path, ParseContext&) {
    CameraCommand command;
    const std::string targetPath = child(path, "target");
    const Json& target = field(object, "target", path);
    if (target.is_string()) {
        const std::string name = asString(target, targetPath);
        if (name == "player") {
            command.target = kRoutePlayer;
        } else if (name == "this") {
            command.target = kRouteThisEvent;
        } else if (name == "stay") {
            command.target = kCameraStay;
        } else {
            fail(targetPath,
                 core::msg("event.cameraTarget", "ожидалось \"player\", \"this\", \"stay\" или ID события"));
        }
    } else {
        command.target = asIntInRange(target, targetPath, 1, 1 << 20);
    }
    return {command};
}

EventCommand parseCameraZoom(const Json& object, const std::string& path, ParseContext&) {
    CameraZoomCommand command;
    command.zoom = numberRange(object, "zoom", path, kMinCameraZoom, kMaxCameraZoom, 1.0);
    command.frames = intRange(object, "frames", path, 0, 60 * 60, 60);
    command.wait = boolField(object, "wait", path, false);
    return {command};
}

EventCommand parseScreenShake(const Json& object, const std::string& path, ParseContext&) {
    ScreenShakeCommand command;
    command.power = intRange(object, "power", path, 1, 9, 5);
    command.speed = intRange(object, "speed", path, 1, 9, 5);
    command.frames = intRange(object, "frames", path, 0, 60 * 60, 60);
    command.wait = boolField(object, "wait", path, false);
    return {command};
}

EventCommand parseRumble(const Json& object, const std::string& path, ParseContext&) {
    RumbleCommand command;
    command.power = intRange(object, "power", path, 1, 100, 60);
    command.frames = intRange(object, "frames", path, 1, kMaxRumbleFrames, 20);
    return {command};
}

EventCommand parseParallax(const Json& object, const std::string& path, ParseContext&) {
    ParallaxCommand command;
    command.layer = intRange(object, "layer", path, 1, static_cast<int>(kMaxParallaxLayers), 1);
    command.image = stringField(object, "image", path, {});
    command.scrollX = numberRange(object, "scrollX", path, -kMaxParallaxScroll, kMaxParallaxScroll, 0.5);
    command.scrollY = numberRange(object, "scrollY", path, -kMaxParallaxScroll, kMaxParallaxScroll, 0.5);
    command.autoX = numberRange(object, "autoX", path, -kMaxParallaxAuto, kMaxParallaxAuto, 0.0);
    command.autoY = numberRange(object, "autoY", path, -kMaxParallaxAuto, kMaxParallaxAuto, 0.0);
    return {command};
}

EventCommand parseTime(const Json& object, const std::string& path, ParseContext&) {
    TimeCommand command;
    if (const Json* mode = optionalField(object, "mode")) {
        const std::string modePath = child(path, "mode");
        const std::string name = asString(*mode, modePath);
        if (name == "set") {
            command.mode = TimeMode::Set;
        } else if (name == "run") {
            command.mode = TimeMode::Run;
        } else if (name == "stop") {
            command.mode = TimeMode::Stop;
        } else if (name == "speed") {
            command.mode = TimeMode::Speed;
        } else {
            fail(modePath, core::msg("event.timeMode", "ожидалось \"set\", \"run\", \"stop\" или \"speed\""));
        }
    }
    if (command.mode == TimeMode::Set) {
        command.hour = intRange(object, "hour", path, 0, 23, 7);
        command.minute = intRange(object, "minute", path, 0, 59, 0);
    } else if (command.mode == TimeMode::Speed) {
        command.speed = intRange(object, "speed", path, 0, kMaxClockSpeed, 100);
    }
    return {command};
}

EventCommand parseLight(const Json& object, const std::string& path, ParseContext&) {
    LightCommand command;
    if (const Json* target = optionalField(object, "target")) {
        const std::string targetPath = child(path, "target");
        if (target->is_string()) {
            const std::string name = asString(*target, targetPath);
            if (name == "player") {
                command.target = kRoutePlayer;
            } else if (name == "this") {
                command.target = kRouteThisEvent;
            } else {
                fail(targetPath, core::msg("event.lightTarget", "ожидалось \"player\", \"this\" или ID события"));
            }
        } else {
            command.target = asIntInRange(*target, targetPath, 1, 1 << 20);
        }
    }
    if (const Json* mode = optionalField(object, "mode")) {
        const std::string modePath = child(path, "mode");
        const std::string name = asString(*mode, modePath);
        if (name == "off") {
            command.on = false;
        } else if (name != "on") {
            fail(modePath, core::msg("event.lightMode", "ожидалось \"on\" или \"off\""));
        }
    }
    if (command.on) {
        readJson(object, command.light, path); // поля света — в самой команде
    }
    return {command};
}

// Параметры шейдера плагина ("params" команды "screen-filter" и материала): объект, значения — числа или цвета
// "#rrggbb[aa]"; есть ли такие параметры у шейдера — проверяют проверка проекта и игра (по манифесту). Нет поля —
// "{}".
std::string shaderParamsField(const Json& object, const std::string& path) {
    const Json* params = optionalField(object, "params");
    if (params == nullptr || params->is_null()) {
        return "{}";
    }
    const std::string paramsPath = child(path, "params");
    requireObject(*params, paramsPath);
    for (const auto& [key, value] : params->items()) {
        const bool color = value.is_string() && parseHexColor(value.get<std::string>()).has_value();
        if (!value.is_number() && !color) {
            fail(child(paramsPath, key), core::msg("event.shaderParam", "ожидалось число или цвет \"#rrggbb\""));
        }
    }
    return params->dump();
}

EventCommand parseScreenFilter(const Json& object, const std::string& path, ParseContext&) {
    ScreenFilterCommand command;
    command.shader = asNonEmptyString(field(object, "shader", path), child(path, "shader"));
    if (const Json* mode = optionalField(object, "mode")) {
        const std::string modePath = child(path, "mode");
        const std::string name = asString(*mode, modePath);
        if (name == "off") {
            command.mode = ScreenFilterMode::Off;
        } else if (name == "set") {
            command.mode = ScreenFilterMode::Set;
        } else if (name != "on") {
            fail(modePath, core::msg("event.filterMode", "ожидалось \"on\", \"off\" или \"set\""));
        }
    }
    command.paramsJson = shaderParamsField(object, path);
    command.frames = intRange(object, "frames", path, 0, 60 * 60, 30);
    command.wait = boolField(object, "wait", path, false);
    return {std::move(command)};
}

struct CommandEntry {
    std::string_view name;
    CommandParser parse;
};

constexpr CommandEntry kCommands[] = {
    {"text", parseText},
    {"choice", parseChoice},
    {"if", parseIf},
    {"set-switch", parseSetSwitch},
    {"set-var", parseSetVariable},
    {"self-switch", parseSelfSwitch},
    {"wait", parseWait},
    {"comment", parseComment},
    {"transfer", parseTransfer},
    {"move-route", parseMoveRoute},
    {"call-common", parseCallCommon},
    {"loop", parseLoop},
    {"break", parseBreak},
    {"play-music", parsePlayMusic},
    {"play-sound", parsePlaySound},
    {"plugin", parsePlugin},
    {"script", parseScript},
    {"change-gold", parseChangeGold},
    {"change-items", parseChangeItems},
    {"change-party", parseChangeParty},
    {"change-exp", parseChangeExp},
    {"change-level", parseChangeLevel},
    {"recover-all", parseRecoverAll},
    {"shop", parseShop},
    {"open-menu", parseOpenMenu},
    {"menu-access", parseMenuAccess},
    {"save-menu", parseSaveMenu},
    {"save-access", parseSaveAccess},
    {"battle", parseBattle},
    {"change-hp", parseChangeHp},
    {"change-state", parseChangeState},
    {"enemy-escape", parseEnemyEscape},
    {"screen-tone", parseScreenTone},
    {"screen-flash", parseScreenFlash},
    {"screen-effect", parseScreenEffect},
    {"particles", parseParticles},
    {"weather", parseWeather},
    {"scroll-map", parseScrollMap},
    {"camera", parseCamera},
    {"camera-zoom", parseCameraZoom},
    {"screen-shake", parseScreenShake},
    {"parallax", parseParallax},
    {"time", parseTime},
    {"light", parseLight},
    {"screen-filter", parseScreenFilter},
    {"play-ambience", parsePlayAmbience},
    {"stop-ambience", parseStopAmbience},
    {"play-jingle", parsePlayJingle},
    {"fade-music", parseFadeMusic},
    {"save-music", parseSaveMusic},
    {"restore-music", parseRestoreMusic},
    {"stop-sounds", parseStopSounds},
    {"audio-effect", parseAudioEffect},
    {"name-input", parseNameInput},
    {"rumble", parseRumble},
};

// Порядок таблицы — порядок видов EventCommand::body: по номеру вида — имя команды (commandName).
static_assert(std::size(kCommands) == std::variant_size_v<decltype(EventCommand::body)>,
              "kCommands: строка на каждый вид команды, в порядке EventCommand::body");

EventCommand parseCommand(const Json& object, const std::string& path, ParseContext& context) {
    requireObject(object, path);
    const std::string cmdPath = child(path, "cmd");
    const std::string name = asNonEmptyString(field(object, "cmd", path), cmdPath);
    for (const CommandEntry& entry : kCommands) {
        if (entry.name == name) {
            return entry.parse(object, path, context);
        }
    }
    std::string known;
    for (const CommandEntry& entry : kCommands) {
        known += known.empty() ? "" : ", ";
        known += entry.name;
    }
    fail(cmdPath, core::msg("event.unknownCommand", "неизвестная команда \"{0}\" (есть: {1})", name, known));
}

CommandList parseCommands(const Json& array, const std::string& path, ParseContext& context) {
    requireArray(array, path);
    CommandList commands;
    commands.reserve(array.size());
    for (std::size_t i = 0; i < array.size(); ++i) {
        commands.push_back(parseCommand(array[i], element(path, i), context));
    }
    return commands;
}

} // namespace

EventPriority parsePriority(const Json& value, const std::string& path) {
    const std::string name = asString(value, path);
    if (name == "below") {
        return EventPriority::Below;
    }
    if (name == "same") {
        return EventPriority::Same;
    }
    if (name == "above") {
        return EventPriority::Above;
    }
    fail(path, core::msg("event.priority", "ожидалось \"below\", \"same\" или \"above\""));
}

Condition parseCondition(const Json& object, const std::string& path, const Database* database) {
    requireObject(object, path);
    Condition condition;
    if (const Json* value = optionalField(object, "switch")) {
        condition.switchCheck = parseSwitchCondition(*value, child(path, "switch"), database);
    }
    if (const Json* value = optionalField(object, "variable")) {
        const std::string varPath = child(path, "variable");
        requireObject(*value, varPath);
        VariableCondition variable;
        variable.id = variableId(field(*value, "id", varPath), child(varPath, "id"), database);
        if (const Json* op = optionalField(*value, "op")) {
            variable.op = parseCompareOp(*op, child(varPath, "op"));
        }
        variable.value = intField(*value, "value", varPath);
        condition.variable = variable;
    }
    if (const Json* value = optionalField(object, "selfSwitch")) {
        condition.selfSwitch = parseSelfSwitchCondition(*value, child(path, "selfSwitch"));
    }
    if (optionalField(object, "equipment") != nullptr) {
        fail(child(path, "equipment"),
             core::msg(
                 "db.equipmentSplit",
                 "снаряжение разделено на три вида: вместо \"equipment\" — \"weapon\", \"armor\" или \"accessory\""));
    }
    for (std::size_t k = 0; k < kItemKindCount; ++k) {
        const auto kind = static_cast<ItemKind>(k);
        const std::string key(itemKindKey(kind));
        if (const Json* value = optionalField(object, key)) {
            condition.items[k] = parseItemCondition(kind, *value, child(path, key), database);
        }
    }
    if (const Json* value = optionalField(object, "gold")) {
        const std::string goldPath = child(path, "gold");
        GoldCondition gold;
        if (value->is_object()) {
            if (const Json* op = optionalField(*value, "op")) {
                gold.op = parseCompareOp(*op, child(goldPath, "op"));
            }
            gold.value = asIntInRange(field(*value, "value", goldPath), child(goldPath, "value"), 0, kMaxGold);
        } else {
            gold.value = asIntInRange(*value, goldPath, 0, kMaxGold);
        }
        condition.gold = gold;
    }
    if (const Json* value = optionalField(object, "actor")) {
        const std::string actorPath = child(path, "actor");
        ActorCondition actor;
        if (value->is_object()) {
            actor.id = actorId(field(*value, "id", actorPath), child(actorPath, "id"), database);
            actor.inParty = boolField(*value, "inParty", actorPath, true);
        } else {
            actor.id = actorId(*value, actorPath, database);
        }
        condition.actor = actor;
    }
    return condition;
}

CommandList parseCommandList(const Json& array, const std::string& path, const Database* database, bool troopsKnown) {
    ParseContext context;
    context.database = database;
    context.troopsKnown = troopsKnown;
    return parseCommands(array, path, context);
}

EventPage parseEventPage(const Json& object, const std::string& path, const Database* database) {
    requireObject(object, path);
    EventPage page;
    if (const Json* conditions = optionalField(object, "conditions")) {
        page.conditions = parseCondition(*conditions, child(path, "conditions"), database);
    }
    if (const Json* graphic = optionalField(object, "graphic")) {
        page.graphic = parseGraphic(*graphic, child(path, "graphic"));
    }
    if (const Json* trigger = optionalField(object, "trigger")) {
        page.trigger = parseTrigger(*trigger, child(path, "trigger"));
    }
    if (const Json* priority = optionalField(object, "priority")) {
        page.priority = parsePriority(*priority, child(path, "priority"));
    }
    page.through = boolField(object, "through", path, false);
    page.directionFix = boolField(object, "directionFix", path, false);
    if (const Json* movement = optionalField(object, "movement")) {
        page.movement = parseMovement(*movement, child(path, "movement"));
    }
    if (const Json* particles = optionalField(object, "particles")) {
        const std::string particlesPath = child(path, "particles");
        page.particles = asIntInRange(*particles, particlesPath, 0, 999999);
        if (page.particles != 0 && database != nullptr && database->particleEffect(page.particles) == nullptr) {
            fail(particlesPath, core::msg("event.noParticles", "эффекта частиц {0} нет в data/database/particles.json",
                                          page.particles));
        }
    }
    if (const Json* light = optionalField(object, "light")) {
        const std::string lightPath = child(path, "light");
        requireObject(*light, lightPath);
        readJson(*light, page.light.emplace(), lightPath);
    }
    if (const Json* shadow = optionalField(object, "shadow")) {
        page.shadow = asBool(*shadow, child(path, "shadow"));
    }
    if (const Json* sound = optionalField(object, "sound"); sound != nullptr && !sound->is_null()) {
        const std::string soundPath = child(path, "sound");
        requireObject(*sound, soundPath);
        readJson(*sound, page.sound.emplace(), soundPath);
    }
    if (const Json* material = optionalField(object, "material"); material != nullptr && !material->is_null()) {
        const std::string materialPath = child(path, "material");
        requireObject(*material, materialPath);
        MaterialSetting setting;
        setting.shader = asNonEmptyString(field(*material, "shader", materialPath), child(materialPath, "shader"));
        setting.paramsJson = shaderParamsField(*material, materialPath);
        page.material = std::move(setting);
    }
    if (const Json* commands = optionalField(object, "commands")) {
        page.commands = parseCommandList(*commands, child(path, "commands"), database);
    }
    return page;
}

} // namespace detail

std::string rccfrgValidate(const SoundSource& source) {
    if (source.file.empty()) {
        return core::msg("event.soundNoFile", "у источника звука нет файла (\"file\")");
    }
    return {};
}

std::string_view commandName(const EventCommand& command) noexcept {
    return detail::kCommands[command.body.index()].name;
}

const FeatureInfo* commandFeature(const EventCommand& command) noexcept {
    // Таблица «вид команды → возможность» — один раз, по именам команд (из любого потока: статическая инициализация).
    static const auto kByKind = [] {
        std::array<const FeatureInfo*, std::size(detail::kCommands)> table{};
        for (std::size_t i = 0; i < table.size(); ++i) {
            table[i] = commandFeature(detail::kCommands[i].name);
        }
        return table;
    }();
    return kByKind[command.body.index()];
}

namespace {
constexpr std::string_view kItemKindKeys[] = {"item", "weapon", "armor", "accessory"};
constexpr std::string_view kItemKindFiles[] = {"items.json", "weapons.json", "armors.json", "accessories.json"};
} // namespace

std::string_view transitionName(Transition transition) noexcept {
    switch (transition) {
    case Transition::Dissolve:
        return "dissolve";
    case Transition::None:
        return "none";
    case Transition::Fade:
        break;
    }
    return "fade";
}

std::optional<Transition> transitionByName(std::string_view name) noexcept {
    for (const Transition kind : {Transition::Fade, Transition::Dissolve, Transition::None}) {
        if (transitionName(kind) == name) {
            return kind;
        }
    }
    return std::nullopt;
}

std::string_view itemKindKey(ItemKind kind) noexcept {
    return kItemKindKeys[static_cast<std::size_t>(kind)];
}

std::optional<ItemKind> itemKindByKey(std::string_view key) noexcept {
    for (std::size_t k = 0; k < kItemKindCount; ++k) {
        if (kItemKindKeys[k] == key) {
            return static_cast<ItemKind>(k);
        }
    }
    return std::nullopt;
}

std::string_view itemKindFile(ItemKind kind) noexcept {
    return kItemKindFiles[static_cast<std::size_t>(kind)];
}

LoadResult<CommonEventDef> parseCommonEvent(std::span<const std::uint8_t> bytes, std::string_view sourceName,
                                            const Database* database) {
    using namespace detail;
    return guard<CommonEventDef>(sourceName, [&] {
        const Json document = parseDocument(bytes, "rccfrg.common-event");
        CommonEventDef event;
        event.id = asIntInRange(field(document, "id", {}), "id", 1, 9999);
        event.name = stringField(document, "name", {}, {});
        const std::string trigger = stringField(document, "trigger", {}, "none");
        if (trigger == "none") {
            event.trigger = CommonTrigger::None;
        } else if (trigger == "autorun") {
            event.trigger = CommonTrigger::Autorun;
        } else if (trigger == "parallel") {
            event.trigger = CommonTrigger::Parallel;
        } else {
            fail("trigger", core::msg("event.commonTrigger", "ожидалось \"none\", \"autorun\" или \"parallel\""));
        }
        if (const Json* sw = optionalField(document, "switch")) {
            event.switchId = switchId(*sw, "switch", database);
        } else if (event.trigger != CommonTrigger::None) {
            fail("switch", core::msg("event.commonSwitch",
                                     "для \"autorun\" и \"parallel\" нужен переключатель, который их включает"));
        }
        event.commands = parseCommandList(field(document, "commands", {}), "commands", database);
        return event;
    });
}

LoadResult<std::vector<int>> parseCommonEventIndex(std::span<const std::uint8_t> bytes, std::string_view sourceName) {
    using namespace detail;
    return guard<std::vector<int>>(sourceName, [&] {
        const Json document = parseDocument(bytes, "rccfrg.common-events");
        const Json& list = requireArray(field(document, "events", {}), "events");
        std::vector<int> ids;
        for (std::size_t i = 0; i < list.size(); ++i) {
            const int id = asIntInRange(list[i], element("events", i), 1, 9999);
            if (std::find(ids.begin(), ids.end(), id) != ids.end()) {
                fail(element("events", i), core::msg("event.commonDuplicate", "общее событие {0} уже есть", id));
            }
            ids.push_back(id);
        }
        return ids;
    });
}

int stepTicksForSpeed(int speed) noexcept {
    constexpr int kTicks[] = {64, 32, 20, 12, 6, 3};
    return kTicks[std::clamp(speed, 1, 6) - 1];
}

int idleTicksForFrequency(int frequency) noexcept {
    constexpr int kTicks[] = {120, 80, 48, 24, 0};
    return kTicks[std::clamp(frequency, 1, 5) - 1];
}

} // namespace rccfrg::data
