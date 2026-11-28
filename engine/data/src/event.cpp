#include "event_reader.hpp"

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
        } else {
            fail(typePath, "ожидалось \"fixed\", \"random\", \"toward-player\" или \"away-from-player\"");
        }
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

using CommandParser = EventCommand (*)(const Json&, const std::string&);

EventCommand parseText(const Json& object, const std::string& path) {
    TextCommand command;
    command.speaker = stringField(object, "speaker", path, {});
    command.text = stringField(object, "text", path);
    return {std::move(command)};
}

EventCommand parseChoice(const Json& object, const std::string& path) {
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
        command.branches.push_back(parseCommandList(branches[i], element(branchesPath, i)));
    }
    return {std::move(command)};
}

EventCommand parseIf(const Json& object, const std::string& path) {
    IfCommand command;
    const std::string condPath = child(path, "cond");
    command.condition = parseCondition(field(object, "cond", path), condPath);
    if (command.condition.empty()) {
        fail(condPath, "условие пустое: нужно хотя бы одно из \"switch\", \"variable\", \"selfSwitch\"");
    }
    if (const Json* thenBranch = optionalField(object, "then")) {
        command.thenBranch = parseCommandList(*thenBranch, child(path, "then"));
    }
    if (const Json* elseBranch = optionalField(object, "else")) {
        command.elseBranch = parseCommandList(*elseBranch, child(path, "else"));
    }
    return {std::move(command)};
}

EventCommand parseSetSwitch(const Json& object, const std::string& path) {
    SetSwitchCommand command;
    command.id = switchId(field(object, "id", path), child(path, "id"));
    command.value = boolField(object, "value", path, true);
    return {command};
}

EventCommand parseSetVariable(const Json& object, const std::string& path) {
    SetVariableCommand command;
    command.id = variableId(field(object, "id", path), child(path, "id"));
    if (const Json* op = optionalField(object, "op")) {
        command.op = parseAssignOp(*op, child(path, "op"));
    }
    command.value = intField(object, "value", path);
    return {command};
}

EventCommand parseSelfSwitch(const Json& object, const std::string& path) {
    SelfSwitchCommand command;
    command.letter = selfSwitchLetter(field(object, "id", path), child(path, "id"));
    command.value = boolField(object, "value", path, true);
    return {command};
}

EventCommand parseWait(const Json& object, const std::string& path) {
    WaitCommand command;
    command.frames = asIntInRange(field(object, "frames", path), child(path, "frames"), 1, 60 * 60 * 10);
    return {command};
}

EventCommand parseComment(const Json& object, const std::string& path) {
    return {CommentCommand{stringField(object, "text", path, {})}};
}

struct CommandEntry {
    std::string_view name;
    CommandParser parse;
};

constexpr CommandEntry kCommands[] = {
    {"text", parseText},          {"choice", parseChoice},           {"if", parseIf},
    {"set-switch", parseSetSwitch}, {"set-var", parseSetVariable}, {"self-switch", parseSelfSwitch},
    {"wait", parseWait},          {"comment", parseComment},
};

EventCommand parseCommand(const Json& object, const std::string& path) {
    requireObject(object, path);
    const std::string cmdPath = child(path, "cmd");
    const std::string name = asNonEmptyString(field(object, "cmd", path), cmdPath);
    for (const CommandEntry& entry : kCommands) {
        if (entry.name == name) {
            return entry.parse(object, path);
        }
    }
    std::string known;
    for (const CommandEntry& entry : kCommands) {
        known += known.empty() ? "" : ", ";
        known += entry.name;
    }
    fail(cmdPath, "неизвестная команда \"" + name + "\" (есть: " + known + ")");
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
    requireArray(array, path);
    CommandList commands;
    commands.reserve(array.size());
    for (std::size_t i = 0; i < array.size(); ++i) {
        commands.push_back(parseCommand(array[i], element(path, i)));
    }
    return commands;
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

} // namespace rccfrg::data
