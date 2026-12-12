#pragma once

#include <rccfrg/core/reflect.hpp>
#include <rccfrg/data/direction.hpp>
#include <rccfrg/data/features.hpp>
#include <rccfrg/data/lighting.hpp>
#include <rccfrg/data/load_result.hpp>
#include <rccfrg/data/sound.hpp>
#include <rccfrg/data/weather.hpp>

#include <array>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace rccfrg::data {

struct Database;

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
// Переключатели и переменные задаются числовым ID или именем из data/database/names.json:
// "id": 1 и "id": "garden_answer" — одно и то же. Имена раскрываются при разборе, дальше — только ID.
// Персонажи, предметы и снаряжение — по ID записи БД; если база данных передана в разбор, ссылки
// проверяются сразу (ошибка называет поле).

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

// Вид вещи: предмет или снаряжение одного из трёх видов (решение 2 плана M5d) — у каждого свой файл
// и свои ID: items.json, weapons.json, armors.json, accessories.json. В данных вид — ключ поля:
// "item", "weapon", "armor", "accessory".
enum class ItemKind : std::uint8_t { Item, Weapon, Armor, Accessory };
RCCFRG_ENUM(ItemKind, {ItemKind::Item, "item"}, {ItemKind::Weapon, "weapon"}, {ItemKind::Armor, "armor"},
            {ItemKind::Accessory, "accessory"})

inline constexpr std::size_t kItemKindCount = 4;
inline constexpr ItemKind kEquipmentKinds[] = {ItemKind::Weapon, ItemKind::Armor, ItemKind::Accessory};

[[nodiscard]] constexpr bool isEquipment(ItemKind kind) noexcept {
    return kind != ItemKind::Item;
}
// "item", "weapon", "armor", "accessory".
[[nodiscard]] std::string_view itemKindKey(ItemKind kind) noexcept;
[[nodiscard]] std::optional<ItemKind> itemKindByKey(std::string_view key) noexcept;
// Файл раздела вида: "items.json", "weapons.json", "armors.json", "accessories.json".
[[nodiscard]] std::string_view itemKindFile(ItemKind kind) noexcept;

// Вещь: вид и ID в файле вида.
struct ItemRef {
    ItemKind kind = ItemKind::Item;
    int id = 0;

    friend bool operator==(const ItemRef&, const ItemRef&) = default;
    friend auto operator<=>(const ItemRef&, const ItemRef&) = default;
};

// "item": 3 или { "id": 3, "count": 2 } — в инвентаре не меньше count.
// "weapon": 1 (так же "armor", "accessory") или { "id": 1, "count": 1, "includeEquipped": false } —
// снаряжение в инвентаре; надетое на персонажей партии по умолчанию тоже считается.
struct ItemCondition {
    ItemKind kind = ItemKind::Item;
    int id = 0;
    int count = 1;
    bool includeEquipped = true;
};

// "gold": 100 (не меньше 100) или { "op": "<", "value": 50 }.
struct GoldCondition {
    CompareOp op = CompareOp::GreaterEqual;
    int value = 0;
};

// "actor": 2 — персонаж в партии; { "id": 2, "inParty": false } — не в партии.
struct ActorCondition {
    int id = 0;
    bool inParty = true;
};

// Условие страницы или команды "if": выполнено, когда выполнены все заданные части.
//
//   { "switch": 3, "variable": { "id": 2, "op": ">=", "value": 1 }, "selfSwitch": "A" }
//
// Переключатель можно проверить и на «выключен»: "switch": { "id": 3, "value": false },
// локальный — так же: "selfSwitch": { "id": "A", "value": false }. Ещё части: "item", "weapon",
// "armor", "accessory", "gold", "actor" (см. выше).
struct Condition {
    std::optional<SwitchCondition> switchCheck;
    std::optional<VariableCondition> variable;
    std::optional<SelfSwitchCondition> selfSwitch;
    // Части «вещь в инвентаре» — по виду (ItemKind): предмет, оружие, экипировка, аксессуар.
    std::array<std::optional<ItemCondition>, kItemKindCount> items;
    std::optional<GoldCondition> gold;
    std::optional<ActorCondition> actor;

    [[nodiscard]] const std::optional<ItemCondition>& item(ItemKind kind) const noexcept {
        return items[static_cast<std::size_t>(kind)];
    }
    [[nodiscard]] bool empty() const noexcept {
        bool anyItem = false;
        for (const std::optional<ItemCondition>& part : items) {
            anyItem = anyItem || part.has_value();
        }
        return !switchCheck && !variable && !selfSwitch && !anyItem && !gold && !actor;
    }
};

struct EventCommand;
using CommandList = std::vector<EventCommand>;

// { "cmd": "text", "speaker": "str:npc.gardener", "text": "str:gardener.hello" }
struct TextCommand {
    std::string speaker; // пусто — без имени
    std::string text; // с разметкой (docs/architecture/11-ui.md, 11.4)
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

// Вид перехода между картами (M13a): затемнение, растворение (снимок старой карты тает над новой), без перехода.
enum class Transition : std::uint8_t { Fade, Dissolve, None };
[[nodiscard]] std::string_view transitionName(Transition transition) noexcept;
[[nodiscard]] std::optional<Transition> transitionByName(std::string_view name) noexcept;

// { "cmd": "transfer", "map": "house", "x": 5, "y": 8, "direction": "up", "transition": "dissolve" }
// Перенос героя на карту (можно на ту же). Без "direction" герой смотрит, куда смотрел. "transition" — "fade" (по
// умолчанию), "dissolve" или "none"; прежнее поле "fade": false (до M13a) читается как "none".
struct TransferCommand {
    std::string map;
    int x = 0;
    int y = 0;
    std::optional<Direction> direction;
    Transition transition = Transition::Fade;
};

// Шаг маршрута движения — объект с одним полем:
//   { "move": "down" | "left" | "right" | "up" | "forward" | "random" | "toward-player" | "away-from-player" }
//   { "turn": то же, что у "move" }   { "wait": 30 }   { "speed": 4 }   { "through": true }
enum class RouteStepKind : std::uint8_t { Move, Turn, Wait, Speed, Through };
enum class RouteDirection : std::uint8_t { Down, Left, Right, Up, Forward, Random, TowardPlayer, AwayFromPlayer };

struct RouteStep {
    RouteStepKind kind = RouteStepKind::Move;
    RouteDirection direction = RouteDirection::Down; // для Move и Turn
    int value = 0; // шаги для Wait, 1…6 для Speed, 0/1 для Through
};

// Маршрут: "repeat" — по кругу; "skip" — шаг, которому мешают, пропускается (иначе персонаж ждёт).
struct MoveRoute {
    std::vector<RouteStep> steps;
    bool repeat = false;
    bool skip = true;
};

// Кому задают маршрут: герой, само событие или событие карты по ID.
inline constexpr int kRoutePlayer = -1;
inline constexpr int kRouteThisEvent = 0;

// { "cmd": "move-route", "target": "player" | "this" | 3, "route": [ … ], "repeat": false,
//   "skip": true, "wait": true } — "wait": ждать конца маршрута (у повторяющегося — не ждать).
struct MoveRouteCommand {
    int target = kRouteThisEvent;
    MoveRoute route;
    bool wait = true;
};

// { "cmd": "call-common", "id": 1 } — выполнить общее событие и вернуться.
struct CallCommonCommand {
    int id = 0;
};

// { "cmd": "loop", "commands": [ … ] } — повторять, пока не встретится "break".
struct LoopCommand {
    CommandList body;
};

// { "cmd": "break" } — выйти из ближайшего "loop". Вне цикла — ошибка разбора.
struct BreakCommand {};

// { "cmd": "play-music", "file": "assets/audio/music/meadow.ogg", "volume": 80, "fade": 60, "pitch": 100, "pan": 0 }
// Без "file" (или пустой) — музыка затихает. "volume" — проценты, "fade" — шаги (60 = 1 с); "pitch" (50–150 %) и
// "pan" (−100…100) — с M15a, необязательные (data/sound.hpp).
struct PlayMusicCommand {
    std::string file;
    int volume = 100;
    int fadeFrames = 60;
    int pitch = 100;
    int pan = 0;
};
RCCFRG_REFLECT(PlayMusicCommand, RCCFRG_FIELD(file), RCCFRG_FIELD(volume), RCCFRG_FIELD(fadeFrames),
               RCCFRG_FIELD(pitch), RCCFRG_FIELD(pan))

// { "cmd": "play-sound", "file": "assets/audio/sounds/ok.ogg", "volume": 100, "pitch": 100, "pan": 0 }
// "pitch" — 50–200 %, "pan" — −100…100 (M15a).
// Позиция (M15b, позиционный звук): "target": "player" | "this" | 3 | "cell" (с "x" и "y"), "radius": 8 — звук из
// клетки героя, события или клетки: громкость падает до нуля на радиусе (клетки), панорама — по горизонтали от центра
// камеры (тогда "pan" не действует). Без "target" — звук без позиции.
inline constexpr int kSoundNoTarget = -3; // звук без позиции
inline constexpr int kSoundAtCell = -2; // как kParticlesAtCell
inline constexpr int kMinSoundRadius = 1;
inline constexpr int kMaxSoundRadius = 64;
inline constexpr int kDefaultSoundRadius = 8; // "radius" команды по умолчанию
struct PlaySoundCommand {
    std::string file;
    int volume = 100;
    int pitch = 100;
    int pan = 0;
    int target = kSoundNoTarget; // kSoundNoTarget, kRoutePlayer, kRouteThisEvent, ID события или kSoundAtCell
    int x = 0; // клетка (kSoundAtCell)
    int y = 0;
    int radius = kDefaultSoundRadius; // клетки

    [[nodiscard]] bool positional() const noexcept { return target != kSoundNoTarget; }
};
RCCFRG_REFLECT(PlaySoundCommand, RCCFRG_FIELD(file), RCCFRG_FIELD(volume), RCCFRG_FIELD(pitch), RCCFRG_FIELD(pan))

// Команды звука M15a (решения 3–5 плана M15). Звук — поля data::SoundSetting в самой команде ("file", "volume",
// "pitch", "pan"), "fade" — шаги (60 = 1 с).
//
// { "cmd": "play-ambience", "track": 1, "file": "assets/audio/ambience/birds.ogg", "volume": 60, "fade": 60 }
// — фон на дорожке 1–4; без "file" — дорожка затихает. Перекрывает фон карты до перехода на другую карту.
struct PlayAmbienceCommand {
    int track = 1;
    SoundSetting sound;
    int fadeFrames = 60;
};

// { "cmd": "stop-ambience", "track": 0, "fade": 60 } — "track" 0 (по умолчанию) — все дорожки.
struct StopAmbienceCommand {
    int track = 0;
    int fadeFrames = 60;
};

// { "cmd": "play-jingle", "file": "assets/audio/me/find.ogg", "volume": 90, "duck": false, "wait": true } — джингл:
// музыка на паузе и потом продолжается с того же места ("duck" — приглушается), фон тише; "wait" — ждать конца.
struct PlayJingleCommand {
    SoundSetting sound;
    bool duck = false;
    bool wait = false;
};

// { "cmd": "fade-music", "fade": 120 } — музыка затихает.
struct FadeMusicCommand {
    int fadeFrames = 60;
};

// { "cmd": "save-music" } — запомнить музыку и место в ней (одна на игру, в сохранении), как в MZ.
struct SaveMusicCommand {};

// { "cmd": "restore-music", "fade": 30 } — вернуть запомненную музыку с того же места; не запоминали — ничего.
struct RestoreMusicCommand {
    int fadeFrames = 30;
};

// { "cmd": "stop-sounds" } — оборвать звуки (не музыку, фон и джингл).
struct StopSoundsCommand {};

// { "cmd": "audio-effect", "bus": "all", "preset": "cave", "share": 100, "frames": 60, "wait": false } — эффект
// звука (M15c, data/sound.hpp): на шинах мира ("bus": "all" — музыка, фон и звуки мира; "music", "ambience",
// "world" — одна), пресет и доля 0–100; меняется плавно за "frames" шагов; "preset": "" — эффект снять. Перекрывает
// акустику карты до перехода на другую карту; "wait" — событие ждёт конца смены.
struct AudioEffectCommand {
    EffectTarget bus = EffectTarget::All;
    AcousticsSetting effect;
    int frames = 60;
    bool wait = false;
};

// { "cmd": "plugin", "id": "chatter.phrase", "args": { … }, "speaker": "str:npc.traveler" }
// Вызвать команду, которую зарегистрировал плагин JavaScript. "args" — любой JSON, его получает
// обработчик. Если обработчик вернул строку, она показывается как сообщение (с "speaker").
struct PluginCommand {
    std::string id;
    std::string argsJson = "null";
    std::string speaker;
};

// { "cmd": "script", "code": "rccfrg.state.setVariable(6, 1)" } — выполнить код JavaScript.
// Объект rccfrg — тот же API, что у плагинов.
struct ScriptCommand {
    std::string code;
};

// Кому адресована команда партии: персонаж по ID или вся партия ("actor": "party").
inline constexpr int kWholeParty = 0;

// { "cmd": "change-gold", "op": "+", "amount": 50 } — "op": "+" (по умолчанию) или "-".
// Золото не уходит ниже 0 и выше kMaxGold.
struct ChangeGoldCommand {
    int delta = 0;
};

// { "cmd": "change-items", "item": 3, "op": "+", "amount": 2 }
// { "cmd": "change-items", "weapon": 1, "op": "-" } — "amount" по умолчанию 1; вместо "item" —
// "weapon", "armor" или "accessory".
// Количество не уходит ниже 0 и выше kMaxItemCount; надетое снаряжение не снимается.
struct ChangeItemsCommand {
    ItemKind kind = ItemKind::Item;
    int id = 0;
    int delta = 0;
};

// { "cmd": "change-party", "actor": 2, "op": "add", "initialize": false } — "op": "add" или "remove".
// "initialize": true — персонаж приходит как в начале игры (уровень, снаряжение, полные HP и MP).
struct ChangePartyCommand {
    int actor = 0;
    bool add = true;
    bool initialize = false;
};

// { "cmd": "change-exp", "actor": 1 | "party", "op": "+", "amount": 30 }
// { "cmd": "change-level", "actor": "party", "op": "+", "amount": 1 }
// Опыт и уровень меняются вместе: новый опыт даёт уровни, новый уровень — опыт его начала.
struct ChangeExpCommand {
    int actor = kWholeParty;
    int delta = 0;
};

struct ChangeLevelCommand {
    int actor = kWholeParty;
    int delta = 0;
};

// { "cmd": "recover-all", "actor": "party" } — полные HP и MP (без "actor" — вся партия).
struct RecoverAllCommand {
    int actor = kWholeParty;
};

// Товар магазина: предмет или снаряжение (вид — ключ поля); price < 0 — цена из БД.
struct ShopGood {
    ItemKind kind = ItemKind::Item;
    int id = 0;
    int price = -1;

    friend bool operator==(const ShopGood&, const ShopGood&) = default;
};

// { "cmd": "shop", "goods": [ { "item": 1 }, { "item": 2, "price": 25 }, { "weapon": 1 }, { "armor": 2 } ],
//   "purchaseOnly": false }
// Открыть магазин; событие ждёт, пока игрок из него не выйдет. "purchaseOnly": true — только
// покупка. Продаётся за половину цены из БД (вниз); с ценой 0 — не продаётся.
struct ShopCommand {
    std::vector<ShopGood> goods;
    bool purchaseOnly = false;
};

// { "cmd": "open-menu" } — открыть главное меню; событие ждёт его закрытия.
struct OpenMenuCommand {};

// { "cmd": "menu-access", "enabled": false } — запретить (или снова разрешить) открывать меню
// игроку. Команда "open-menu" работает и при запрете.
struct MenuAccessCommand {
    bool enabled = true;
};

// { "cmd": "save-menu" } — открыть экран сохранения (и при запрете сохранения в меню); событие
// ждёт его закрытия. После загрузки такого сохранения событие не продолжается.
struct SaveMenuCommand {};

// { "cmd": "save-access", "enabled": false } — запретить (или снова разрешить) сохранение из меню.
// Команда "save-menu" работает и при запрете.
struct SaveAccessCommand {
    bool enabled = true;
};

// { "cmd": "name-input", "actor": 1, "maxLength": 8 } — экран «Ввод имени» (M16a): игрок вводит имя персонажа,
// событие ждёт конца ввода. "maxLength" — предел длины в буквах (графемах), 1…kMaxNameLength, по умолчанию 8 (как в
// MZ). Имя, заданное игроком, — в состоянии игры (GameState::actorName) и в снимке сохранения.
inline constexpr int kMaxNameLength = 16;
inline constexpr int kDefaultNameLength = 8;
struct NameInputCommand {
    int actor = 1;
    int maxLength = kDefaultNameLength;
};

// { "cmd": "rumble", "power": 60, "frames": 20 } — вибрация (M16e, сверх MZ): сила в процентах (1–100) на "frames"
// шагов (1–600). Трясётся геймпад, которым играют, а когда играют экранным геймпадом, — сам телефон; с клавиатуры и с
// выключенной вибрацией в настройках игрока — ничего. Событие не ждёт.
inline constexpr int kMaxRumbleFrames = 600;
struct RumbleCommand {
    int power = 60;
    int frames = 20;
};

// { "cmd": "battle", "troop": 1, "canEscape": true, "canLose": false,
//   "win": [ … ], "escape": [ … ], "lose": [ … ] }
// Бой с группой врагов (troops.json); событие ждёт его конца и продолжает ветвью по исходу.
// "canEscape" (по умолчанию true) — в бою есть команда «Побег»; "canLose" (по умолчанию false) —
// поражение не заканчивает игру: выполняется ветвь "lose", партия остаётся с 1 HP. Без "canLose"
// поражение открывает окно «Поражение» (последнее сохранение или титул). Ветви необязательны;
// "escape" без "canEscape" и "lose" без "canLose" — ошибка разбора (они никогда не выполнятся).
struct BattleCommand {
    int troop = 0;
    bool canEscape = true;
    bool canLose = false;
    CommandList win;
    CommandList escape;
    CommandList lose;
};

// Кому адресована команда «HP» или «состояние»: персонаж (ID или вся партия) или враг текущего
// боя (номер в группе с 0 или все враги — kAllEnemies).
inline constexpr int kAllEnemies = -1;
struct BattlerTarget {
    bool enemy = false;
    int id = kWholeParty; // персонаж: ID или kWholeParty; враг: номер или kAllEnemies
};

// { "cmd": "change-hp", "actor": 1 | "party", "op": "-", "amount": 20, "canKnockOut": false }
// { "cmd": "change-hp", "enemy": 0 | "all", "op": "-", "amount": 50 } — только в бою.
// Без "canKnockOut" урон оставляет хотя бы 1 HP; с ним персонаж может стать «Без сил».
struct ChangeHpCommand {
    BattlerTarget target;
    int delta = 0;
    bool canKnockOut = false;
};

// { "cmd": "change-state", "actor": "party", "op": "add" | "remove", "state": 2 }
// { "cmd": "change-state", "enemy": "all", "op": "add", "state": 3 } — враги — только в бою.
struct ChangeStateCommand {
    BattlerTarget target;
    bool add = true;
    int state = 0;
};

// { "cmd": "enemy-escape", "enemy": 0 | "all" } — враг сбегает из боя (вне боя — ничего).
struct EnemyEscapeCommand {
    int enemy = kAllEnemies;
};

// Команды экрана (M13a). Длительность — шаги логики (60 = 1 с); "wait": true — событие ждёт конца.
//
// { "cmd": "screen-tone", "red": -68, "green": -68, "blue": 0, "gray": 0, "frames": 60, "wait": false }
// Тон мира: прибавка к каналам −255…255 и серость 0…255, меняется плавно за "frames" шагов (0 — сразу).
struct ScreenToneCommand {
    int red = 0;
    int green = 0;
    int blue = 0;
    int gray = 0;
    int frames = 60;
    bool wait = false;
};

// { "cmd": "screen-flash", "color": "#ffffff", "strength": 170, "frames": 30, "wait": false }
// Вспышка: цвет поверх мира с непрозрачностью "strength" (0…255), гаснет за "frames" шагов.
struct ScreenFlashCommand {
    std::uint8_t red = 255;
    std::uint8_t green = 255;
    std::uint8_t blue = 255;
    int strength = 170;
    int frames = 30;
    bool wait = false;
};

// { "cmd": "screen-effect", "effect": "blur" | "wave", "strength": 4, "frames": 60, "wait": false }
// Эффект мира: размытие (радиус в пикселях) или волна по строкам (размах в пикселях), сила 0…32 — плавно за
// "frames" шагов; сила 0 — эффект снят.
enum class ScreenEffectKind : std::uint8_t { Blur, Wave };
inline constexpr int kMaxScreenEffectStrength = 32;
struct ScreenEffectCommand {
    ScreenEffectKind effect = ScreenEffectKind::Blur;
    int strength = 4;
    int frames = 60;
    bool wait = false;
};

// { "cmd": "particles", "effect": 2, "target": "player" | "this" | 3 | "cell", "x": 5, "y": 7, "mode": "once" }
// Эффект частиц (data/database/particles.json) на герое, этом событии, событии по ID или в клетке ("cell" — с "x"
// и "y"). "mode": "once" — частицы рождаются в пределах длительности эффекта (без длительности — секунду), "loop" —
// пока эффект не снят, "stop" — снять ("effect" 0 — все эффекты цели, запущенные командами).
enum class ParticlesMode : std::uint8_t { Once, Loop, Stop };
inline constexpr int kParticlesAtCell = -2;
struct ParticlesCommand {
    int effect = 0;
    int target = kRouteThisEvent; // kRoutePlayer, kRouteThisEvent, ID события или kParticlesAtCell
    int x = 0;
    int y = 0;
    ParticlesMode mode = ParticlesMode::Once;
};

// { "cmd": "weather", "kind": "rain", "power": 5, "frames": 120, "wait": false }
// Погода (M13b, data/weather.hpp): "kind" — "none", "rain", "storm", "snow" или "effect" (с "effect" — ID эффекта
// частиц с флажком «на весь экран»), "power" — сила 1–9; меняется плавно за "frames" шагов. Перекрывает погоду
// карты до перехода на другую карту.
struct WeatherCommand {
    WeatherSetting weather;
    int frames = 60;
    bool wait = false;
};

// Команды камеры (M13c, render/camera.hpp). Длительность — шаги логики (60 = 1 с); "wait": true — событие ждёт конца.
// После перехода на другую карту камера снова следует за героем без сдвига и масштаба; состояние — в снимке.
//
// { "cmd": "scroll-map", "mode": "by", "direction": "left", "distance": 5, "speed": 4, "wait": true }
// { "cmd": "scroll-map", "mode": "to", "x": 12, "y": 7, "speed": 4, "wait": true }
// { "cmd": "scroll-map", "mode": "back", "speed": 4, "wait": true }
// Прокрутка карты — сдвиг камеры от цели: "by" — ещё на "distance" клеток в сторону "direction", "to" — так, чтобы
// клетка ("x", "y") была в середине экрана (пока цель стоит), "back" — обратно к цели. "speed" 1–6 — как скорость
// движения персонажей (4 — шаг героя).
enum class ScrollMode : std::uint8_t { By, To, Back };
inline constexpr int kMaxScrollDistance = 100;
struct ScrollMapCommand {
    ScrollMode mode = ScrollMode::By;
    Direction direction = Direction::Right;
    int distance = 5;
    int x = 0;
    int y = 0;
    int speed = 4;
    bool wait = true;
};

// { "cmd": "camera", "target": "player" | "this" | 3 | "stay" }
// За кем следует камера: герой, это событие, событие по ID; "stay" — стоит, где сейчас.
inline constexpr int kCameraStay = -2;
struct CameraCommand {
    int target = kRoutePlayer; // kRoutePlayer, kRouteThisEvent, ID события или kCameraStay
};

// { "cmd": "camera-zoom", "zoom": 2, "frames": 60, "wait": false }
// Масштаб камеры 0,5–4 (1 — обычный), плавно за "frames" шагов (0 — сразу). Окна и текст не масштабируются.
inline constexpr double kMinCameraZoom = 0.5;
inline constexpr double kMaxCameraZoom = 4.0;
struct CameraZoomCommand {
    double zoom = 1.0;
    int frames = 60;
    bool wait = false;
};

// { "cmd": "screen-shake", "power": 5, "speed": 5, "frames": 60, "wait": false }
// Тряска экрана по горизонтали: сила и скорость 1–9, "frames" шагов (0 — снять). На клетки героя и событий не влияет.
struct ScreenShakeCommand {
    int power = 5;
    int speed = 5;
    int frames = 60;
    bool wait = false;
};

// { "cmd": "parallax", "layer": 1, "image": "assets/parallax/sky.png", "scrollX": 0.2, "scrollY": 0.1, "autoX": 0,
//   "autoY": 0 }
// Слой параллакса 1–4 (data/parallax.hpp): новая картинка и скорости; пустая картинка — слой скрыт. Место, повтор,
// прозрачность и смешивание — как у этого слоя карты (у нового — по умолчанию). До перехода на другую карту.
struct ParallaxCommand {
    int layer = 1;
    std::string image;
    double scrollX = 0.5;
    double scrollY = 0.5;
    double autoX = 0.0;
    double autoY = 0.0;
};

// Время суток и свет (M13d, data/lighting.hpp).
//
// { "cmd": "time", "mode": "set", "hour": 7, "minute": 0 }
// { "cmd": "time", "mode": "run" } | { "cmd": "time", "mode": "stop" }
// { "cmd": "time", "mode": "speed", "speed": 200 }
// Часы игры: "set" — поставить время (часы идут, как шли), "run" и "stop" — пустить и остановить, "speed" — скорость
// в процентах (100 — по длине суток проекта, 0 — стоят). Действует и в бою.
enum class TimeMode : std::uint8_t { Set, Run, Stop, Speed };
inline constexpr int kMaxClockSpeed = 100000; // 1000 раз быстрее
struct TimeCommand {
    TimeMode mode = TimeMode::Set;
    int hour = 7;
    int minute = 0;
    int speed = 100;
};

// { "cmd": "light", "target": "player" | "this" | 3, "mode": "on", "radius": 160, "color": "#ffd890", "intensity": 1,
//   "flicker": 0.2, "offsetX": 0, "offsetY": -24 } | { "cmd": "light", "target": "player", "mode": "off" }
// Свет героя (фонарь) или события: "mode": "off" — снять свет команды (свет страницы события остаётся). Поля света —
// как у LightSource. Свет героя переживает переход и лежит в снимке, свет события — до перехода (и в снимке).
struct LightCommand {
    int target = kRoutePlayer; // kRoutePlayer, kRouteThisEvent или ID события
    bool on = true; // "mode": "on" (по умолчанию) или "off"
    LightSource light;
};

// Шейдеры плагинов (M13e, data/plugin.hpp — манифест версии 3).
//
// { "cmd": "screen-filter", "shader": "daynight-grade.grade", "mode": "on", "params": { "strength": 0.6 },
//   "frames": 60, "wait": false }
// Фильтр плагина (шейдер вида "filter"): "on" — включить с параметрами "params" (остальные — по умолчанию манифеста),
// появляется за "frames" шагов; "off" — гаснет за "frames" шагов; "set" — параметры "params" меняются плавно за
// "frames" шагов. Фильтры переживают переход и лежат в снимке; порядок в кадре — по порядку плагинов проекта.
enum class ScreenFilterMode : std::uint8_t { On, Off, Set };
struct ScreenFilterCommand {
    std::string shader;
    ScreenFilterMode mode = ScreenFilterMode::On;
    std::string paramsJson = "{}"; // JSON-объект: ID параметра → число или цвет "#rrggbb[aa]"
    int frames = 30;
    bool wait = false;
};

// Материал персонажа (M13e): шейдер плагина вида "material" рисует кадр персонажа (или тайл события) и параметры:
// "material": { "shader": "daynight-grade.shimmer", "params": { "speed": 2 } }.
struct MaterialSetting {
    std::string shader;
    std::string paramsJson = "{}"; // JSON-объект, как у "screen-filter"

    friend bool operator==(const MaterialSetting&, const MaterialSetting&) = default;
};

struct EventCommand {
    std::variant<TextCommand, ChoiceCommand, IfCommand, SetSwitchCommand, SetVariableCommand, SelfSwitchCommand,
                 WaitCommand, CommentCommand, TransferCommand, MoveRouteCommand, CallCommonCommand, LoopCommand,
                 BreakCommand, PlayMusicCommand, PlaySoundCommand, PluginCommand, ScriptCommand, ChangeGoldCommand,
                 ChangeItemsCommand, ChangePartyCommand, ChangeExpCommand, ChangeLevelCommand, RecoverAllCommand,
                 ShopCommand, OpenMenuCommand, MenuAccessCommand, SaveMenuCommand, SaveAccessCommand, BattleCommand,
                 ChangeHpCommand, ChangeStateCommand, EnemyEscapeCommand, ScreenToneCommand, ScreenFlashCommand,
                 ScreenEffectCommand, ParticlesCommand, WeatherCommand, ScrollMapCommand, CameraCommand,
                 CameraZoomCommand, ScreenShakeCommand, ParallaxCommand, TimeCommand, LightCommand, ScreenFilterCommand,
                 PlayAmbienceCommand, StopAmbienceCommand, PlayJingleCommand, FadeMusicCommand, SaveMusicCommand,
                 RestoreMusicCommand, StopSoundsCommand, AudioEffectCommand, NameInputCommand, RumbleCommand>
        body;
};

// Имя команды в данных ("cmd"): "text", "weather"… (M14b: по нему — возможность команды, data/features.hpp).
[[nodiscard]] std::string_view commandName(const EventCommand& command) noexcept;
// Возможность команды (data/features.hpp): nullptr — команда есть всегда. По виду команды, без поиска по имени.
[[nodiscard]] const FeatureInfo* commandFeature(const EventCommand& command) noexcept;

// Когда запускается страница события.
enum class EventTrigger : std::uint8_t {
    Action, // кнопка действия рядом и лицом к событию (или тап по нему)
    Touch, // игрок наступил на событие или упёрся в него
    EventTouch, // событие коснулось героя (шагнуло в него) или герой упёрся в событие
    Autorun, // запускается само и останавливает игру, пока идёт; повторяется, пока страница активна
    Parallel // идёт параллельно с игрой, по кругу, пока страница активна
};

// Как событие расположено относительно персонажей.
enum class EventPriority : std::uint8_t {
    Below, // ниже персонажей, не мешает ходить (люк, надпись на полу)
    Same, // на уровне персонажей, сталкивается с ними
    Above // выше персонажей, не мешает ходить
};

enum class MovementType : std::uint8_t { Fixed, Random, TowardPlayer, AwayFromPlayer, Route };

// Самостоятельное движение события:
//   { "type": "random", "speed": 3, "frequency": 3 }
//   { "type": "route", "route": [ { "move": "left" }, { "wait": 30 } ], "repeat": true, "skip": true }
// "speed" 1…6 (4 — как герой шагом), "frequency" 1…5 (5 — без пауз между шагами).
struct MovementDef {
    MovementType type = MovementType::Fixed;
    int speed = 3;
    int frequency = 3;
    MoveRoute route; // для Route; repeat по умолчанию true
};

// Общее событие (data/common-events/<id>.json):
//
//   { "format": "rccfrg.common-event", "version": 1, "id": 1, "name": "Часы",
//     "trigger": "none" | "autorun" | "parallel", "switch": 5, "commands": [ … ] }
//
// "none" — только через команду "call-common"; "autorun" и "parallel" работают, пока включён
// переключатель "switch" (для них он обязателен). Список общих событий —
// data/common-events/index.json: { "format": "rccfrg.common-events", "version": 1, "events": [1, 2] }.
enum class CommonTrigger : std::uint8_t { None, Autorun, Parallel };

struct CommonEventDef {
    int id = 0;
    std::string name;
    CommonTrigger trigger = CommonTrigger::None;
    int switchId = 0;
    CommandList commands;
};

// Тайл графики события (M11a): ячейка палитры тайлсета или анитайл одного из тайлмапов карты.
//   { "tilemap": "field", "tileset": 1, "at": [7, 3] } — тайл; { "tilemap": "house", "anitile": 2 } — анитайл.
struct EventTileRef {
    std::string tilemap; // пусто — нет тайла
    int tileset = 0; // ID тайлсета; 0 — анитайл
    int column = 0;
    int row = 0;
    int anitile = 0; // ID анитайла

    [[nodiscard]] bool empty() const noexcept { return tilemap.empty(); }
    friend bool operator==(const EventTileRef&, const EventTileRef&) = default;
};

// Графика страницы: лист персонажа ("sheet" и "direction") или тайл ("tile" — табличка, рычаг, открытая
// дверь; рисуется в клетке события, анитайл — с анимацией). Оба сразу — ошибка разбора; ни одного —
// событие невидимо.
struct EventGraphic {
    std::string sheet; // лист персонажа; пусто — без графики
    Direction direction = Direction::Down;
    EventTileRef tile;

    [[nodiscard]] bool empty() const noexcept { return sheet.empty() && tile.empty(); }
};

// Источник звука страницы (M15b, решение 7 плана M15): пока страница действует, из клетки события звучит зацикленный
// звук мира. Громкость линейно падает до нуля на радиусе (клетки), панорама — по горизонтали от центра камеры; на
// зацикленной карте расстояние считается и через край. Источник за радиусом не держит голоса.
//   "sound": { "file": "assets/audio/ambience/fire.ogg", "volume": 80, "pitch": 100, "radius": 6, "onScreen": false }
// "onScreen": true — звучит, только пока событие на экране.
struct SoundSource {
    std::string file;
    int volume = 100;
    int pitch = 100;
    int radius = 6;
    bool onScreen = false;

    friend bool operator==(const SoundSource&, const SoundSource&) = default;
};
RCCFRG_REFLECT(SoundSource, RCCFRG_FIELD(file, core::label("source.file"), core::asset("assets/audio/ambience")),
               RCCFRG_FIELD(volume, core::label("source.volume"), core::range(0, 100), core::absent(100)),
               RCCFRG_FIELD(pitch, core::label("source.pitch"), core::range(kMinSoundPitch, kMaxSoundPitch),
                            core::absent(100)),
               RCCFRG_FIELD(radius, core::label("source.radius"), core::hint("source.radiusHint"),
                            core::range(kMinSoundRadius, kMaxSoundRadius), core::absent(6)),
               RCCFRG_FIELD(onScreen, core::label("source.onScreen"), core::hint("source.onScreenHint"),
                            core::omitDefault()))

// Проверка после чтения: файл задан.
[[nodiscard]] std::string rccfrgValidate(const SoundSource& source);

// Страница события:
//
//   { "conditions": { ... }, "graphic": { "sheet": "villager", "direction": "down" } (или { "tile": { ... } }),
//     "trigger": "action", "priority": "same", "through": false, "directionFix": false,
//     "movement": { "type": "fixed", "speed": 3, "frequency": 3 }, "particles": 2,
//     "commands": [ ... ] }
//
// Все поля необязательны. "particles" — эффект частиц, который идёт на событии, пока страница активна (M13a).
// "light" — свет события (M13d, data/lighting.hpp), "shadow" — отбрасывает ли тень (по умолчанию — у персонажа да,
// у тайла нет). "sound" — источник звука (M15b, SoundSource).
// "directionFix": true — событие не поворачивается к герою при разговоре
// (сундук, табличка: направление листа — это их вид, например закрытый и открытый сундук).
struct EventPage {
    Condition conditions;
    EventGraphic graphic;
    EventTrigger trigger = EventTrigger::Action;
    EventPriority priority = EventPriority::Same;
    bool through = false;
    bool directionFix = false;
    MovementDef movement;
    int particles = 0; // постоянный эффект частиц на событии (particles.json, M13a); 0 — нет
    std::optional<LightSource> light; // свет события (M13d); нет — не светит
    // Отбрасывает ли событие тень (M13d); нет поля — да у персонажа (лист), нет у тайла и невидимого.
    std::optional<bool> shadow;
    std::optional<MaterialSetting> material; // материал персонажа (M13e); нет — обычный спрайт
    std::optional<SoundSource> sound; // источник звука (M15b); нет — тихо
    CommandList commands;

    [[nodiscard]] bool castsShadow() const noexcept { return shadow.value_or(!graphic.sheet.empty()); }
};

// database — для имён переменных и проверки ссылок на персонажей и предметы; без неё имена
// не раскрываются (ошибка), а ссылки не проверяются.
[[nodiscard]] LoadResult<CommonEventDef>
parseCommonEvent(std::span<const std::uint8_t> bytes, std::string_view sourceName, const Database* database = nullptr);
// Список ID общих событий из data/common-events/index.json.
[[nodiscard]] LoadResult<std::vector<int>> parseCommonEventIndex(std::span<const std::uint8_t> bytes,
                                                                 std::string_view sourceName);

// Шагов на клетку для скорости движения 1…6 (4 — 12 шагов, как герой шагом).
[[nodiscard]] int stepTicksForSpeed(int speed) noexcept;
// Пауза между шагами для частоты 1…5 (5 — без паузы).
[[nodiscard]] int idleTicksForFrequency(int frequency) noexcept;

} // namespace rccfrg::data
