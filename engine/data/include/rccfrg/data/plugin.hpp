#pragma once

// Манифест плагина (plugins/<id>/plugin.json) и список плагинов проекта — модуль 12, план M6c.
//
// Версия 1 (M2c): { "format": "rccfrg.plugin", "version": 1, "id": "chatter", "name": "Болтовня",
//                   "main": "main.js", "description": "…" }
//
// Версия 2 (M6c, решения 1 и 9 плана M6c):
//
//   { "format": "rccfrg.plugin", "version": 2,
//     "id": "chatter", "name": "Болтовня", "description": "…", "main": "main.js",
//     "pluginVersion": "2.0.0", "author": "…",
//     "api": 2,                    // уровень API плагинов, под который плагин написан
//     "engine": ">=0.1",           // подходящие версии движка (необязательно)
//     "requires": [ { "id": "core-utils", "version": ">=1.0" } ],
//     "permissions": ["state", "inventory"],
//     "params": [ { "id": "stepsVariable", "type": "variable", "default": 5, "label": "Переменная шагов" } ],
//     "commands": [ { "id": "chatter.phrase", "label": "Фраза", "description": "…",
//                     "args": [ { "id": "topic", "type": "choice", "values": [ … ], "default": "any" } ] } ] }
//
// Версия 3 (M13e, решение 15 плана M13) — то же и шейдеры плагина (нужно разрешение "shaders"):
//
//     "shaders": [ { "id": "daynight-grade.grade", "label": "Краски суток", "file": "shaders/grade.frag",
//                    "kind": "filter", "target": "world",
//                    "params": [ { "id": "strength", "type": "number", "default": 1, "min": 0, "max": 1 } ],
//                    "textures": ["shaders/grade_lut.png"] } ]
//
//   "kind" — "filter" (фильтр: "target" — "world", мир, или "screen", весь кадр с окнами) или "material" (материал
//   персонажа или тайла события); "file" — исходник GLSL от папки плагина, SPIR-V — рядом, с расширением .spv
//   (его пишут редактор и сборщик, render/shader.hpp); "params" — до 8 параметров вида "number" (в шейдере —
//   params[i].x) или "color" (params[i] — RGBA), поля — как у параметров плагина; "textures" — до 2 картинок PNG от
//   папки плагина (rccfrg_texture0, rccfrg_texture1). ID шейдера — "<id плагина>.<имя>", как у команд.
//
// С API 5 (M14b) — необязательное поле "features": возможности движка, без которых плагин не работает
// ("features": ["weather", "battle"]; ID — data/features.hpp). Выключена в проекте — плагин грузится, а «Проверка» и
// окно «Плагины» предупреждают.
//
// С API 7 (M16d, решение 11 плана M16) — необязательное поле "actions": свои действия плагина — в раскладках, на экране
// «Управление» игрока и в «Технологии → Управление» редактора, плагин читает их input.pressed и input.triggered:
//
//     "actions": [ { "id": "camera.snap", "label": "Снимок", "description": "…", "keys": ["p"], "button": "back" } ]
//
//   ID — "<id плагина>.<имя>" (имя — латинские буквы, цифры и «_»), как у команд; "label" — текст или ключ строки
//   "str:…"; "keys" — до двух клавиш по умолчанию, "button" — кнопка геймпада по умолчанию (имена —
//   input/bindings.hpp); занятые встроенной раскладкой или другим плагином не назначаются (проект назначит их в
//   «Технологии → Управление»). Действий у плагина — не больше kMaxPluginActionsPerPlugin.
//
// Поля параметров и аргументов: "id", "type", "label", "description", "default" и по типу:
//   int — "min", "max" (целые); number — "min", "max"; bool; text; string-key (текст или ключ "str:…");
//   choice — "values": [ "a", "b" ] или [ { "value": "a", "label": "А" } ]; switch, variable — ID 1…9999;
//   record — "record": "actor" | "item" | "weapon" | "armor" | "accessory" | "skill" | "state" | "enemy" |
//   "troop" | "common-event" (ID записи); file — "folder": "assets/…" (путь файла от корня проекта,
//   пусто — без файла); color — "#rrggbb" или "#rrggbbaa".
// Без "default" — значение по типу: 0 (или "min"), false, "", первое значение выбора, ID 1, "#ffffff".
// ID команды — "<id плагина>.<имя>": по нему видно, чей это плагин.
//
// Уровень API (решение 9): у движка — kPluginApiLevel; каждое изменение API плагинов (функция, событие,
// разрешение, тип параметра, другое поведение) поднимает его. Таблицы ниже (типы значений,
// разрешения) и таблица API в engine/script (plugin_api.hpp) помечают каждую строку уровнем, с
// которого она есть. Плагин уровня выше движка не загружается; ниже kOldestPluginApiLevel — тоже.
// Манифест версии 1 — уровень 1.

#include <rccfrg/data/json_writer.hpp>
#include <rccfrg/data/load_result.hpp>
#include <rccfrg/data/project.hpp>

#include <array>
#include <compare>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace rccfrg::data {

// Уровень API плагинов: 1 — API M2c–M6b (команды, frame, mapEnter, state, storage, log);
// 2 — M6c (манифест v2, params, разрешения, inventory, party, хуки боя, теги разметки);
// 3 — M12e (события движка на шине, свои события events.emit, settings);
// 4 — M13 (эффекты экрана screen.*, частицы particles.*, разрешение screen; с M13e — шейдеры shaders.*, разрешение
// shaders, манифест версии 3);
// 5 — M14b (выключатели возможностей: features.enabled и features.list, поле манифеста "features"; функции
// выключенной возможности ничего не делают и возвращают undefined);
// 6 — M15 (звук audio.*: музыка, фон, джинглы, звуки, разрешение audio; события musicChanged и jingleEnded);
// 7 — M16 (запись ввода в собранной игре — возможность inputRecording; действия плагинов: поле манифеста "actions",
// input.pressed, input.triggered, input.longPressed, input.lastDevice, событие deviceChanged; снимок кадра
// screen.screenshot; с M16e — вибрация input.rumble, разрешение input).
inline constexpr int kPluginApiLevel = 7;
// С какого уровня API — поле манифеста "actions" (M16d).
inline constexpr int kPluginActionsApiLevel = 7;
inline constexpr std::size_t kMaxPluginActionsPerPlugin = 16;
// Самый старый уровень, который движок ещё поддерживает.
inline constexpr int kOldestPluginApiLevel = 1;

// --- версии -----------------------------------------------------------------------------------

// Версия "1.2.0" (одно–три числа через точку; недостающие — 0).
struct Version {
    int major = 0;
    int minor = 0;
    int patch = 0;

    friend auto operator<=>(const Version&, const Version&) = default;
};

[[nodiscard]] std::optional<Version> parseVersion(std::string_view text);
[[nodiscard]] std::string versionText(const Version& version);

// Диапазон версий: условия через пробел, все вместе — ">=1.0 <2", "^1.2" (та же старшая цифра, не
// ниже), "~1.2" (те же две цифры, не ниже), "1.2.0" или "=1.2.0" (ровно), ">", "<", ">=", "<=".
// Пусто или "*" — любая версия.
struct VersionRange {
    enum class Op : std::uint8_t { Eq, Gt, Ge, Lt, Le, Caret, Tilde };
    struct Term {
        Op op = Op::Ge;
        Version version;
        int parts = 3; // сколько частей версии написано: "^1" — 1, "^1.2" — 2 (от этого зависит «^» и «~»)
    };
    std::vector<Term> terms;
    std::string text; // как в файле

    [[nodiscard]] bool contains(const Version& version) const;
    [[nodiscard]] bool any() const noexcept { return terms.empty(); }
};

// nullopt — строка не диапазон (что не так — в error).
[[nodiscard]] std::optional<VersionRange> parseVersionRange(std::string_view text, std::string& error);

// --- таблицы формата -------------------------------------------------------------------------

enum class PluginValueType : std::uint8_t {
    Int,
    Number,
    Bool,
    Text,
    StringKey, // текст или ключ строки "str:…"
    Choice,
    Switch,
    Variable,
    Record,
    File,
    Color,
};

// Раздел базы данных для параметров вида record.
enum class PluginRecord : std::uint8_t {
    Actor,
    Item,
    Weapon,
    Armor,
    Accessory,
    Skill,
    State,
    Enemy,
    Troop,
    CommonEvent,
};
[[nodiscard]] std::string_view pluginRecordKey(PluginRecord record);

// Разрешение — что плагин может менять (решение 2 плана M6c). Чтение состояния и лог — всегда.
struct PluginPermissionInfo {
    std::string_view key; // "state", "inventory"…
    int since = 2;
};
// state — переключатели и переменные; inventory — золото и вещи; party — состав, уровень, HP и MP,
// состояния; storage — свои данные в сохранении; battle — хуки боя и изменение урона.
[[nodiscard]] std::span<const PluginPermissionInfo> pluginPermissions();
[[nodiscard]] const PluginPermissionInfo* findPluginPermission(std::string_view key);
// Что даёт разрешение — для панели «Плагины» (core::msg); неизвестное — пусто.
[[nodiscard]] std::string pluginPermissionDescription(std::string_view key);
// Разрешения, которые у плагина уровня level есть без объявления: API 1 давал без разрешений
// переключатели, переменные и хранилище — плагины уровня 1 работают как прежде.
[[nodiscard]] std::vector<std::string> implicitPluginPermissions(int level);

// --- манифест --------------------------------------------------------------------------------

struct PluginChoice {
    std::string value;
    std::string label; // пусто — value
};

// Параметр плагина или аргумент команды.
struct PluginField {
    std::string id;
    PluginValueType type = PluginValueType::Int;
    std::string label; // подпись в форме; пусто — id
    std::string description; // подсказка
    JsonDocument defaultValue;
    std::optional<double> min; // int, number
    std::optional<double> max;
    std::vector<PluginChoice> values; // choice
    PluginRecord record = PluginRecord::Actor; // record
    std::string folder; // file: "assets/…"; пусто — любая папка проекта

    [[nodiscard]] const std::string& title() const noexcept { return label.empty() ? id : label; }
};

struct PluginCommandDef {
    std::string id; // "<плагин>.<имя>"
    std::string label;
    std::string description;
    std::vector<PluginField> args;

    [[nodiscard]] const PluginField* arg(std::string_view argId) const;
};

// Действие плагина (API 7, M16d).
struct PluginActionDef {
    std::string id; // "<плагин>.<имя>"
    std::string label; // текст или ключ строки "str:…"; пусто — имя из ID
    std::string description;
    std::vector<std::string> keys; // клавиши по умолчанию (до двух)
    std::string button; // кнопка геймпада по умолчанию; пусто — без

    [[nodiscard]] const std::string& title() const noexcept { return label.empty() ? id : label; }
};

// Шейдер плагина (манифест версии 3, M13e).
enum class PluginShaderKind : std::uint8_t { Filter, Material };
enum class PluginShaderTarget : std::uint8_t { World, Screen };
inline constexpr int kMaxPluginShaderParams = 8;
inline constexpr int kMaxPluginShaderTextures = 2;

struct PluginShaderDef {
    std::string id; // "<плагин>.<имя>"
    std::string label; // пусто — имя из ID
    std::string description;
    std::string file; // исходник GLSL от папки плагина: "shaders/grade.frag"
    PluginShaderKind kind = PluginShaderKind::Filter;
    PluginShaderTarget target = PluginShaderTarget::World; // фильтр: мир или весь кадр
    std::vector<PluginField> params; // "number" и "color", не больше kMaxPluginShaderParams
    std::vector<std::string> textures; // PNG от папки плагина, не больше kMaxPluginShaderTextures

    [[nodiscard]] const PluginField* param(std::string_view paramId) const;
    // Номер параметра (место в params[8] шейдера); nullopt — нет такого.
    [[nodiscard]] std::optional<std::size_t> paramIndex(std::string_view paramId) const;
    // SPIR-V рядом с исходником: file с расширением .spv ("shaders/grade.spv").
    [[nodiscard]] std::string spvFile() const;
    [[nodiscard]] const std::string& title() const noexcept { return label.empty() ? id : label; }
};

// Вид шейдера по ключу ("filter", "material") и обратно.
[[nodiscard]] std::string_view pluginShaderKindKey(PluginShaderKind kind) noexcept;
[[nodiscard]] std::string_view pluginShaderTargetKey(PluginShaderTarget target) noexcept;
// Значение параметра шейдера (число или цвет "#rrggbb[aa]") — четыре числа для params[i] шейдера: число — x, цвет —
// RGBA 0…1. Неверное значение — по умолчанию поля.
[[nodiscard]] std::array<float, 4> shaderParamValue(const PluginField& field, const JsonDocument& value);
// Плагин шейдера по его ID: "daynight-grade.grade" → "daynight-grade" (как у команды).
[[nodiscard]] inline std::string pluginOfShader(std::string_view shaderId);

struct PluginDependency {
    std::string id;
    VersionRange version; // any() — любая
};

struct PluginDef {
    int manifestVersion = 1;
    std::string id;
    std::string name;
    std::string main = "main.js";
    std::string description;
    std::string version; // "pluginVersion"; пусто — не указана
    std::string author;
    int api = 1; // уровень API
    VersionRange engine; // any() — любая версия движка
    std::vector<PluginDependency> dependencies;
    std::vector<std::string> permissions; // объявленные
    std::vector<std::string> features; // нужные возможности движка (API 5, M14b)
    std::vector<PluginField> params;
    std::vector<PluginCommandDef> commands;
    std::vector<PluginShaderDef> shaders; // версия 3
    std::vector<PluginActionDef> actions; // API 7

    [[nodiscard]] const PluginField* param(std::string_view paramId) const;
    [[nodiscard]] const PluginCommandDef* command(std::string_view commandId) const;
    [[nodiscard]] const PluginShaderDef* shader(std::string_view shaderId) const;
    [[nodiscard]] const PluginActionDef* action(std::string_view actionId) const;
    // Объявлено или есть без объявления на уровне api.
    [[nodiscard]] bool allows(std::string_view permission) const;
    // Плагин написан для API новее движка: описание параметров, команд и разрешений не разбиралось.
    [[nodiscard]] bool tooNew() const noexcept { return api > kPluginApiLevel; }
};

[[nodiscard]] LoadResult<PluginDef> parsePlugin(std::span<const std::uint8_t> bytes, std::string_view sourceName);

// Нужные плагину возможности, выключенные в проекте (M14b), — по порядку поля "features".
[[nodiscard]] std::vector<std::string> disabledPluginFeatures(const PluginDef& plugin, const Features& features);

// ID плагина — имя папки: латинские буквы, цифры, «-» и «_».
[[nodiscard]] bool validPluginId(std::string_view id) noexcept;
// Плагин команды по её ID: "chatter.phrase" → "chatter"; нет точки — пусто.
[[nodiscard]] std::string pluginOfCommand(std::string_view commandId);
inline std::string pluginOfShader(std::string_view shaderId) {
    return pluginOfCommand(shaderId);
}

// Значение по умолчанию поля (если в манифесте его нет).
[[nodiscard]] JsonDocument defaultPluginValue(const PluginField& field);
// Подходит ли значение полю (тип, пределы, значение выбора, формат цвета, папка файла). Пусто — да,
// иначе — что не так. Есть ли запись БД или файл — проверяет проверка проекта.
[[nodiscard]] std::string checkPluginValue(const PluginField& field, const JsonDocument& value);
// Аргументы команды (объект; null — все по умолчанию): каждый аргумент — checkPluginValue, лишних
// нет. Пусто — подходят, иначе — «аргумент «topic»: …».
[[nodiscard]] std::string checkPluginArgs(const PluginCommandDef& command, const JsonDocument& args);
// Параметры плагина: значения из проекта, остальные — по умолчанию; неверное значение заменяется
// значением по умолчанию, а в errors — «параметр «x»: …» (лишние — «параметра «x» нет в манифесте»).
[[nodiscard]] JsonDocument resolvePluginParams(const PluginDef& plugin, const JsonDocument& values,
                                               std::vector<std::string>* errors = nullptr);

// Совместим ли плагин с движком engineVersion: уровень API и поле "engine". Пусто — да.
[[nodiscard]] std::string pluginCompatibility(const PluginDef& plugin, std::string_view engineVersion);

// Что не так с плагином списка проекта (решение 5 плана M6c: ошибка в панели «Плагины», в проверке
// проекта и при загрузке в игре).
enum class PluginProblem : std::uint8_t {
    None,
    NoManifest, // нет plugins/<id>/plugin.json или он не разбирается
    Incompatible, // уровень API или версия движка
    MissingDependency, // зависимости нет в списке
    DisabledDependency, // зависимость выключена
    DependencyVersion, // не та версия зависимости
    DependencyOrder, // зависимость загружается позже — «Исправить порядок»
};
struct PluginListProblem {
    PluginProblem kind = PluginProblem::None;
    std::string message;
};
// Манифест плагина по ID (nullptr — нет или не разбирается).
using PluginManifests = std::function<const PluginDef*(std::string_view id)>;
// Проблема включённого плагина list[index]; у выключенного — только NoManifest. engineVersion — для
// pluginCompatibility.
[[nodiscard]] PluginListProblem pluginListProblem(std::span<const ProjectPlugin> list, std::size_t index,
                                                  const PluginManifests& manifests, std::string_view engineVersion);

} // namespace rccfrg::data
