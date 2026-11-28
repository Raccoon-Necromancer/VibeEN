#pragma once

#include <rccfrg/data/direction.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace rccfrg::data {

// События карты: страницы с условиями и команды-деревья (docs/architecture/04-gameplay-scripting.md).
// Команды — вложенные списки JSON, а не плоский список с отступами (ADR-0003):
//
//   [ { "cmd": "text", "speaker": "str:npc.gardener", "text": "str:gardener.hello" },
//     { "cmd": "choice", "options": ["str:yes", "str:no"], "cancel": 1,
//       "branches": [ [ { "cmd": "set-var", "id": 1, "op": "=", "value": 1 } ],
//                     [ { "cmd": "text", "text": "str:gardener.sad" } ] ] },
//     { "cmd": "if", "cond": { "variable": { "id": 1, "op": "==", "value": 1 } },
//       "then": [ ... ], "else": [ ... ] } ]
//
// Переключатели и переменные пока задаются только числовым ID (имена — вместе со схемой БД в M3).

inline constexpr int kMaxSwitchId = 9999;
inline constexpr int kMaxVariableId = 9999;
// Локальные переключатели события: буквы A–D.
inline constexpr char kSelfSwitchFirst = 'A';
inline constexpr char kSelfSwitchLast = 'D';
// Больше вариантов выбора не помещается в окно на телефоне.
inline constexpr int kMaxChoiceOptions = 6;

enum class CompareOp : std::uint8_t { Equal, NotEqual, Less, LessEqual, Greater, GreaterEqual };
enum class AssignOp : std::uint8_t { Set, Add, Subtract, Multiply, Divide, Modulo };

[[nodiscard]] bool compare(int left, CompareOp op, int right) noexcept;
// Деление и остаток на 0 оставляют значение как есть.
[[nodiscard]] int assign(int current, AssignOp op, int operand) noexcept;

struct SwitchCondition {
    int id = 0;
    bool value = true;
};

struct VariableCondition {
    int id = 0;
    CompareOp op = CompareOp::GreaterEqual;
    int value = 0;
};

struct SelfSwitchCondition {
    char letter = kSelfSwitchFirst;
    bool value = true;
};

// Условие страницы или команды "if": выполнено, когда выполнены все заданные части.
//
//   { "switch": 3, "variable": { "id": 2, "op": ">=", "value": 1 }, "selfSwitch": "A" }
//
// Переключатель можно проверить и на «выключен»: "switch": { "id": 3, "value": false },
// локальный — так же: "selfSwitch": { "id": "A", "value": false }.
struct Condition {
    std::optional<SwitchCondition> switchCheck;
    std::optional<VariableCondition> variable;
    std::optional<SelfSwitchCondition> selfSwitch;

    [[nodiscard]] bool empty() const noexcept { return !switchCheck && !variable && !selfSwitch; }
};

struct EventCommand;
using CommandList = std::vector<EventCommand>;

// { "cmd": "text", "speaker": "str:npc.gardener", "text": "str:gardener.hello" }
struct TextCommand {
    std::string speaker; // пусто — без имени
    std::string text;    // с разметкой (docs/architecture/11-ui.md, 11.4)
};

// { "cmd": "choice", "options": [...], "cancel": 1, "branches": [[...], [...]] }
// Ветвей столько же, сколько вариантов. "cancel" — какой вариант выбирает отмена;
// без него отменить выбор нельзя.
struct ChoiceCommand {
    std::vector<std::string> options;
    int cancel = -1;
    std::vector<CommandList> branches;
};

// { "cmd": "if", "cond": { ... }, "then": [...], "else": [...] }
struct IfCommand {
    Condition condition;
    CommandList thenBranch;
    CommandList elseBranch;
};

// { "cmd": "set-switch", "id": 3, "value": true }
struct SetSwitchCommand {
    int id = 0;
    bool value = true;
};

// { "cmd": "set-var", "id": 1, "op": "+=", "value": 5 }
struct SetVariableCommand {
    int id = 0;
    AssignOp op = AssignOp::Set;
    int value = 0;
};

// { "cmd": "self-switch", "id": "A", "value": true }
struct SelfSwitchCommand {
    char letter = kSelfSwitchFirst;
    bool value = true;
};

// { "cmd": "wait", "frames": 30 } — пауза в логических шагах (1/60 с).
struct WaitCommand {
    int frames = 0;
};

// { "cmd": "comment", "text": "…" } — заметка автора, ничего не делает.
struct CommentCommand {
    std::string text;
};

struct EventCommand {
    std::variant<TextCommand, ChoiceCommand, IfCommand, SetSwitchCommand, SetVariableCommand, SelfSwitchCommand,
                 WaitCommand, CommentCommand>
        body;
};

// Когда запускается страница события.
enum class EventTrigger : std::uint8_t {
    Action,     // кнопка действия рядом и лицом к событию (или тап по нему)
    Touch,      // игрок наступил на событие или упёрся в него
    EventTouch, // событие коснулось игрока (M2b)
    Autorun,    // запускается само и останавливает игру, пока идёт (M2b)
    Parallel    // идёт параллельно с игрой (M2b)
};

// Как событие расположено относительно персонажей.
enum class EventPriority : std::uint8_t {
    Below, // ниже персонажей, не мешает ходить (люк, надпись на полу)
    Same,  // на уровне персонажей, сталкивается с ними
    Above  // выше персонажей, не мешает ходить
};

enum class MovementType : std::uint8_t { Fixed, Random, TowardPlayer, AwayFromPlayer };

// Самостоятельное движение события (работает с M2b).
struct MovementDef {
    MovementType type = MovementType::Fixed;
    int speed = 3;     // 1…6
    int frequency = 3; // 1…5
};

struct EventGraphic {
    std::string sheet; // лист персонажа; пусто — без графики
    Direction direction = Direction::Down;
};

// Страница события:
//
//   { "conditions": { ... }, "graphic": { "sheet": "villager", "direction": "down" },
//     "trigger": "action", "priority": "same", "through": false,
//     "movement": { "type": "fixed", "speed": 3, "frequency": 3 },
//     "commands": [ ... ] }
//
// Все поля необязательны.
struct EventPage {
    Condition conditions;
    EventGraphic graphic;
    EventTrigger trigger = EventTrigger::Action;
    EventPriority priority = EventPriority::Same;
    bool through = false;
    MovementDef movement;
    CommandList commands;
};

} // namespace rccfrg::data
