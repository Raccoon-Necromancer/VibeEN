#include "event_reader.hpp"

#include <algorithm>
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
    std::int64_t result = a;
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
    fail(path, "ожидалось \"==\", \"!=\", \"<\", \"<=\", \">\" или \">=\"");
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
    fail(path, "ожидалось \"=\", \"+=\", \"-=\", \"*=\", \"/=\" или \"%=\"");
}

int intRange(const Json& object, std::string_view key, const std::string& path, int min, int max, int fallback) {
    const Json* value = optionalField(object, key);
    return value == nullptr ? fallback : asIntInRange(*value, child(path, key), min, max);
}

int switchId(const Json& value, const std::string& path) {
    return asIntInRange(value, path, 1, kMaxSwitchId);
}

int variableId(const Json& value, const std::string& path) {
    return asIntInRange(value, path, 1, kMaxVariableId);
}

char selfSwitchLetter(const Json& value, const std::string& path) {
    const std::string letter = asString(value, path);
    if (letter.size() != 1 || letter[0] < kSelfSwitchFirst || letter[0] > kSelfSwitchLast) {
        fail(path, "ожидалась буква локального переключателя от \"A\" до \"D\"");
    }
    return letter[0];
}

// "switch": 3 или { "id": 3, "value": false }
SwitchCondition parseSwitchCondition(const Json& value, const std::string& path) {
    if (value.is_object()) {
        return {switchId(field(value, "id", path), child(path, "id")), boolField(value, "value", path, true)};
    }
    if (!value.is_number_integer()) {
        fail(path, "ожидался ID переключателя или объект { \"id\", \"value\" }");
    }
    return {switchId(value, path), true};
}

// "selfSwitch": "A" или { "id": "A", "value": false }
SelfSwitchCondition parseSelfSwitchCondition(const Json& value, const std::string& path) {
    if (value.is_object()) {
        return {selfSwitchLetter(field(value, "id", path), child(path, "id")), boolField(value, "value", path, true)};
    }
    if (!value.is_string()) {
        fail(path, "ожидалась буква локального переключателя или объект { \"id\", \"value\" }");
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
    fail(path, "ожидалось \"action\", \"touch\", \"event-touch\", \"autorun\" или \"parallel\"");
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
            fail(typePath, "ожидалось \"fixed\", \"random\", \"toward-player\", \"away-from-player\" или \"route\"");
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
    return graphic;
}

// Где идёт разбор: внутри скольких "loop" (для проверки "break").
struct ParseContext {
    int loopDepth = 0;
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
        fail(optionsPath, "ожидалось от 1 до " + std::to_string(kMaxChoiceOptions) + " вариантов");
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
        fail(branchesPath, "ветвей должно быть столько же, сколько вариантов (" + std::to_string(count) +
                               "), а в файле " + std::to_string(branches.size()));
    }
    for (std::size_t i = 0; i < branches.size(); ++i) {
        command.branches.push_back(parseCommands(branches[i], element(branchesPath, i), context));
    }
    return {std::move(command)};
}

EventCommand parseIf(const Json& object, const std::string& path, [[maybe_unused]] ParseContext& context) {
    IfCommand command;
    const std::string condPath = child(path, "cond");
    command.condition = parseCondition(field(object, "cond", path), condPath);
    if (command.condition.empty()) {
        fail(condPath, "условие пустое: нужно хотя бы одно из \"switch\", \"variable\", \"selfSwitch\"");
    }
    if (const Json* thenBranch = optionalField(object, "then")) {
        command.thenBranch = parseCommands(*thenBranch, child(path, "then"), context);
    }
    if (const Json* elseBranch = optionalField(object, "else")) {
        command.elseBranch = parseCommands(*elseBranch, child(path, "else"), context);
    }
    return {std::move(command)};
}

EventCommand parseSetSwitch(const Json& object, const std::string& path, [[maybe_unused]] ParseContext& context) {
    SetSwitchCommand command;
    command.id = switchId(field(object, "id", path), child(path, "id"));
    command.value = boolField(object, "value", path, true);
    return {command};
}

EventCommand parseSetVariable(const Json& object, const std::string& path, [[maybe_unused]] ParseContext& context) {
    SetVariableCommand command;
    command.id = variableId(field(object, "id", path), child(path, "id"));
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
        {"down", RouteDirection::Down},       {"left", RouteDirection::Left},
        {"right", RouteDirection::Right},     {"up", RouteDirection::Up},
        {"forward", RouteDirection::Forward}, {"random", RouteDirection::Random},
        {"toward-player", RouteDirection::TowardPlayer}, {"away-from-player", RouteDirection::AwayFromPlayer},
    };
    for (const auto& [key, direction] : kNames) {
        if (key == name) {
            return direction;
        }
    }
    fail(path, "ожидалось направление: \"down\", \"left\", \"right\", \"up\", \"forward\", \"random\", "
               "\"toward-player\" или \"away-from-player\"");
}

RouteStep parseRouteStep(const Json& object, const std::string& path) {
    requireObject(object, path);
    if (object.size() != 1) {
        fail(path, "шаг маршрута — объект с одним полем: \"move\", \"turn\", \"wait\", \"speed\" или \"through\"");
    }
    RouteStep step;
    if (const Json* move = optionalField(object, "move")) {
        step.kind = RouteStepKind::Move;
        step.direction = parseRouteDirection(*move, child(path, "move"));
    } else if (const Json* turn = optionalField(object, "turn")) {
        step.kind = RouteStepKind::Turn;
        step.direction = parseRouteDirection(*turn, child(path, "turn"));
        if (step.direction == RouteDirection::Forward) {
            fail(child(path, "turn"), "повернуться «вперёд» нельзя");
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
        fail(path, "шаг маршрута — объект с одним полем: \"move\", \"turn\", \"wait\", \"speed\" или \"through\"");
    }
    return step;
}

// Поля маршрута в объекте: "route", "repeat", "skip".
MoveRoute parseRoute(const Json& object, const std::string& path, bool repeatByDefault) {
    MoveRoute route;
    const std::string routePath = child(path, "route");
    const Json& steps = requireArray(field(object, "route", path), routePath);
    if (steps.empty()) {
        fail(routePath, "маршрут пустой");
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
            fail(routePath, "в повторяющемся маршруте нужен хотя бы один шаг \"move\" или \"wait\"");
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
    command.fade = boolField(object, "fade", path, true);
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
                fail(targetPath, "ожидалось \"player\", \"this\" или ID события");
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
        fail(child(path, "commands"), "пустой цикл никогда не закончится");
    }
    return {std::move(command)};
}

EventCommand parseBreak(const Json&, const std::string& path, ParseContext& context) {
    if (context.loopDepth == 0) {
        fail(path, "\"break\" вне цикла \"loop\"");
    }
    return {BreakCommand{}};
}

EventCommand parsePlayMusic(const Json& object, const std::string& path, ParseContext&) {
    PlayMusicCommand command;
    command.file = stringField(object, "file", path, {});
    command.volume = intRange(object, "volume", path, 0, 100, 100);
    command.fadeFrames = intRange(object, "fade", path, 0, 60 * 60, 60);
    return {std::move(command)};
}

EventCommand parsePlaySound(const Json& object, const std::string& path, ParseContext&) {
    PlaySoundCommand command;
    command.file = asNonEmptyString(field(object, "file", path), child(path, "file"));
    command.volume = intRange(object, "volume", path, 0, 100, 100);
    command.pitch = intRange(object, "pitch", path, 50, 200, 100);
    return {std::move(command)};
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

struct CommandEntry {
    std::string_view name;
    CommandParser parse;
};

constexpr CommandEntry kCommands[] = {
    {"text", parseText},          {"choice", parseChoice},           {"if", parseIf},
    {"set-switch", parseSetSwitch}, {"set-var", parseSetVariable}, {"self-switch", parseSelfSwitch},
    {"wait", parseWait},          {"comment", parseComment},        {"transfer", parseTransfer},
    {"move-route", parseMoveRoute}, {"call-common", parseCallCommon}, {"loop", parseLoop},
    {"break", parseBreak},        {"play-music", parsePlayMusic},   {"play-sound", parsePlaySound},
    {"plugin", parsePlugin},      {"script", parseScript},
};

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
    fail(cmdPath, "неизвестная команда \"" + name + "\" (есть: " + known + ")");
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
    fail(path, "ожидалось \"below\", \"same\" или \"above\"");
}

Condition parseCondition(const Json& object, const std::string& path) {
    requireObject(object, path);
    Condition condition;
    if (const Json* value = optionalField(object, "switch")) {
        condition.switchCheck = parseSwitchCondition(*value, child(path, "switch"));
    }
    if (const Json* value = optionalField(object, "variable")) {
        const std::string varPath = child(path, "variable");
        requireObject(*value, varPath);
        VariableCondition variable;
        variable.id = variableId(field(*value, "id", varPath), child(varPath, "id"));
        if (const Json* op = optionalField(*value, "op")) {
            variable.op = parseCompareOp(*op, child(varPath, "op"));
        }
        variable.value = intField(*value, "value", varPath);
        condition.variable = variable;
    }
    if (const Json* value = optionalField(object, "selfSwitch")) {
        condition.selfSwitch = parseSelfSwitchCondition(*value, child(path, "selfSwitch"));
    }
    return condition;
}

CommandList parseCommandList(const Json& array, const std::string& path) {
    ParseContext context;
    return parseCommands(array, path, context);
}

EventPage parseEventPage(const Json& object, const std::string& path) {
    requireObject(object, path);
    EventPage page;
    if (const Json* conditions = optionalField(object, "conditions")) {
        page.conditions = parseCondition(*conditions, child(path, "conditions"));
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
    if (const Json* movement = optionalField(object, "movement")) {
        page.movement = parseMovement(*movement, child(path, "movement"));
    }
    if (const Json* commands = optionalField(object, "commands")) {
        page.commands = parseCommandList(*commands, child(path, "commands"));
    }
    return page;
}

} // namespace detail

LoadResult<CommonEventDef> parseCommonEvent(std::span<const std::uint8_t> bytes, std::string_view sourceName) {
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
            fail("trigger", "ожидалось \"none\", \"autorun\" или \"parallel\"");
        }
        if (const Json* sw = optionalField(document, "switch")) {
            event.switchId = asIntInRange(*sw, "switch", 1, kMaxSwitchId);
        } else if (event.trigger != CommonTrigger::None) {
            fail("switch", "для \"autorun\" и \"parallel\" нужен переключатель, который их включает");
        }
        event.commands = parseCommandList(field(document, "commands", {}), "commands");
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
                fail(element("events", i), "общее событие " + std::to_string(id) + " уже есть");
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
