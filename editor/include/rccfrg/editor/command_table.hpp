#pragma once

// Таблица описаний команд событий (решение 3 плана M5b): ID, группа, поля с видами. Из неё
// редактор строит формы, палитру с поиском, команду по умолчанию и строку-сводку в списке.
// Формат команд — engine/data/include/rccfrg/data/event.hpp; тест сверяет таблицу с разборщиком
// движка (каждая команда по умолчанию разбирается, все команды движка описаны).
//
// Надписи — ключи терминов редактора (editor/lang/<язык>.json): "cmd.<id>" — название команды,
// "cmdgroup.<группа>" — группа палитры, "field.<label>" — подпись поля, "value.<label>.<значение>" —
// значение поля-выбора.

#include <rccfrg/editor/json_utils.hpp>

#include <rccfrg/data/event.hpp>

#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <string_view>

namespace rccfrg::gameplay {
struct GameData;
}

namespace rccfrg::editor {

enum class FieldKind : std::uint8_t {
    Text, // строка в одну строку; ключ "str:…" правится в таблице строк
    Multiline, // текст в несколько строк (заметка)
    Markup, // текст сообщения с разметкой (несколько строк)
    Int, // целое в пределах [min, max]
    Bool, // флажок
    Choice, // одно из значений values (строки)
    Switch, // переключатель: ID или имя из names.json
    Variable, // переменная: ID или имя
    SelfSwitch, // локальный переключатель A–D
    Actor, // персонаж БД
    ActorOrParty, // персонаж или вся партия ("party")
    ItemOrEquipment, // вещь: одно из полей "item", "weapon", "armor", "accessory" (вид — ключ поля)
    BattlerTarget, // "actor": ID | "party" или "enemy": номер | "all" — одно из двух
    Enemy, // враг группы: номер с 0 или "all"
    Troop, // группа врагов
    State, // состояние
    CommonEvent, // общее событие
    Map, // карта проекта
    Direction, // направление: down, left, right, up; пусто — поле убирается
    Music, // файл музыки (пусто — тишина)
    Sound, // файл звука
    Ambience, // файл фона из assets/audio/ambience (пусто — дорожка молчит, M15a)
    Jingle, // файл джингла из assets/audio/jingles (M15a)
    Pitch, // высота звука в процентах [min, max], по умолчанию 100 — поля нет (M15a)
    Pan, // панорама −100…100, по умолчанию 0 — поля нет (M15a)
    Code, // код JavaScript
    Json, // любой JSON (аргументы плагина)
    Color, // цвет "#rrggbb" (вспышка экрана)
    ParticleEffect, // эффект частиц БД (раздел «Частицы»)
    ParticleTarget, // где частицы: "this", "player", "cell" (с полями x, y) или ID события
    WeatherEffect, // эффект частиц с флажком «на весь экран» — только при "kind": "effect" (погода)
    Number, // дробное число в пределах [min, max] сотых: 50…400 — 0,5…4 (масштаб камеры, M13c)
    CameraTarget, // за кем камера: "player", "this", "stay" или ID события (M13c)
    CharacterTarget, // персонаж: "player", "this" или ID события (свет, M13d)
    ParallaxImage, // картинка слоя параллакса из assets/parallax; пусто — слой скрыт (M13c)
    FilterShader, // фильтр плагина: ID шейдера вида "filter" включённого плагина (M13e)
    ShaderParams, // параметры шейдера поля "shader" по манифесту плагина: объект; нет поля — по умолчанию (M13e)
    // Где звучит звук (M15b): нет поля — без позиции; "player", "this", "cell" (с полями x, y) или ID события — с
    // позицией и радиусом "radius" (по умолчанию 8 — поля нет).
    SoundTarget,
    EffectPreset, // пресет эффектов звука: стандартный или свой из system.json; "" — снять эффект (M15c)
};

struct FieldDesc {
    std::string_view key;
    FieldKind kind = FieldKind::Text;
    std::string_view label; // термин "field.<label>"
    int min = 0; // для Int
    int max = 0;
    std::string_view values; // для Choice: значения через '|'
    bool removeWhenEmpty = false; // пустое значение — поле убирается из данных (необязательное поле)
    // Поле есть, только когда поле-выбор имеет одно из значений: "mode=by|to" (M13c); пусто — всегда. Скрытое поле
    // убирается из данных, появившееся — получает значение по умолчанию (min или первое значение выбора).
    std::string_view visibleWhen;
};
// Поле видно при этих значениях команды (FieldDesc::visibleWhen).
[[nodiscard]] bool fieldVisible(const FieldDesc& field, const JsonDocument& command);

enum class CommandGroup : std::uint8_t { Message, Flow, Variables, Party, Map, Screens, Battle, Audio, Advanced };
inline constexpr std::string_view kCommandGroupNames[] = {"message", "flow",   "variables", "party",   "map",
                                                          "screens", "battle", "audio",     "advanced"};

// Свои формы у сложных команд; у остальных форма строится по полям.
enum class CustomForm : std::uint8_t { None, Text, Choice, If, Transfer, MoveRoute, Shop, NameInput };

struct CommandDesc {
    std::string_view id;
    CommandGroup group = CommandGroup::Flow;
    std::span<const FieldDesc> fields;
    CustomForm form = CustomForm::None;
    bool loopOnly = false; // только внутри "loop" ("break")
    // Ключи команды в привычном порядке (для новых полей, json_utils.hpp: setOrdered).
    std::span<const std::string_view> keyOrder;

    [[nodiscard]] bool hasForm() const noexcept { return form != CustomForm::None || !fields.empty(); }
};

[[nodiscard]] std::span<const CommandDesc> commandTable();
[[nodiscard]] const CommandDesc* findCommand(std::string_view id);
// Значения поля-выбора: "a|b|c" → ["a", "b", "c"].
[[nodiscard]] std::vector<std::string_view> choiceValues(const FieldDesc& field);

// Ветви команды — вложенные списки команд, как они показываются в списке: ключ (или путь от команды,
// "branches/1"), термин строки ветви и признак «ветвь показывается всегда» (иначе — только когда
// ключ есть в данных).
struct BranchDesc {
    std::string path;
    std::string term;
    bool always = true;
    std::string label; // текст строки ветви (вариант выбора)
};
// Ветви команды command. headerBranch — ветвь, которую открывает сама строка команды (then у "if",
// commands у "loop"); у остальных первая ветвь — отдельной строкой.
[[nodiscard]] std::vector<BranchDesc> commandBranches(const JsonDocument& command, bool& headerBranch);
// Термин строки конца блока ("end.if", "end.choice"…); пусто — у команды нет блока.
[[nodiscard]] std::string_view blockEndTerm(std::string_view id);

// Значения для команды по умолчанию: ссылки — на первые записи проекта.
struct CommandDefaults {
    std::string map = "map001"; // текущая карта (перенос)
    int actor = 1;
    int item = 1;
    int troop = 1;
    int state = 1;
    int commonEvent = 1;
    std::string sound = "assets/audio/sounds/ok.ogg";
    std::string jingle = "assets/audio/jingles/victory.ogg"; // джингл победы проекта (M15a)
    int particleEffect = 1;
    std::string filterShader = "plugin.filter"; // первый фильтр включённых плагинов (M13e); нет — заглушка
    // Тексты по умолчанию (варианты выбора): термин → надпись. Пусто — ключ термина.
    std::function<std::string(std::string_view)> term;
};
// Папка файлов поля звука (Music, Sound, Ambience, Jingle): assets/audio/music, sounds, ambience, jingles (M15a).
[[nodiscard]] const char* audioFolder(FieldKind kind) noexcept;

[[nodiscard]] CommandDefaults commandDefaults(const gameplay::GameData& game, std::string map,
                                              std::function<std::string(std::string_view)> term);
[[nodiscard]] JsonDocument defaultCommand(std::string_view id, const CommandDefaults& defaults);
// Значение поля по умолчанию — и у поля, которое видно только в другом режиме (FieldDesc::visibleWhen): с ним поле
// появляется в форме. Нет такого — пустой документ (null).
[[nodiscard]] JsonDocument defaultField(std::string_view id, std::string_view key);

// Чем раскрывать ссылки в строках-сводках.
struct SummaryContext {
    std::function<std::string(std::string_view)> term; // ключ термина → надпись
    std::function<std::string(std::string_view)> text; // поле текста ("str:…" или сам текст) → текст
    const gameplay::GameData* game = nullptr; // имена записей БД и переменных; nullptr — номера
    std::function<std::string(std::string_view)> mapName; // ID карты → имя; пусто — ID
};

// Вид перехода команды "transfer": "fade", "dissolve" или "none" (M13a); у прежней команды — по "fade".
[[nodiscard]] std::string transitionOf(const JsonDocument& command);

// Команда ничего не делает в бою — боевые события группы её пропускают (решение 3 плана M6b): перенос,
// маршрут движения, магазин, меню, экран сохранения, ввод имени, бой, команда плагина, код JavaScript, эффекты экрана
// карты и частицы (M13a). Палитра боевых событий её не предлагает, в списке она бледная.
[[nodiscard]] bool skippedInBattle(std::string_view id) noexcept;

// Строка команды в списке: «Название: подробности».
[[nodiscard]] std::string commandSummary(const JsonDocument& command, const SummaryContext& context);
// Вид вещи в объекте команды, товара или условия — по ключу поля ("item", "weapon", "armor",
// "accessory"); нет ни одного — предмет.
[[nodiscard]] data::ItemKind itemKindOf(const JsonDocument& object);
// «#3 Морковка» — вещь вида kind.
[[nodiscard]] std::string itemLabel(data::ItemKind kind, int id, const SummaryContext& context);
// Условие страницы или команды "if": части через «и».
[[nodiscard]] std::string conditionSummary(const JsonDocument& condition, const SummaryContext& context);
// Шаг маршрута движения.
[[nodiscard]] std::string routeStepSummary(const JsonDocument& step, const SummaryContext& context);
// Имена ссылок (для форм и сводок): «#3 clock», «#2 Слайм»…
[[nodiscard]] std::string switchLabel(const JsonDocument& id, const SummaryContext& context);
[[nodiscard]] std::string variableLabel(const JsonDocument& id, const SummaryContext& context);
[[nodiscard]] std::string recordLabel(FieldKind kind, int id, const SummaryContext& context);

// Подстановка {0}, {1}… в термин.
[[nodiscard]] std::string formatTerm(std::string_view pattern, std::span<const std::string> args);

// Название пресета эффектов звука (M15c): своё ("name"), у стандартного — термин "fxPreset.<ID>", иначе — ID.
[[nodiscard]] std::string effectPresetName(const data::EffectPresetDef& preset,
                                           const std::function<std::string(std::string_view)>& term);

} // namespace rccfrg::editor
