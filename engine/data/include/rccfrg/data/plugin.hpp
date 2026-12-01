#pragma once

// Манифест плагина (plugins/<id>/plugin.json) и список плагинов проекта — модуль 12, план M6c.
//
// Версия 1 (M2c): { "format": "rccfrg.plugin", "version": 1, "id": "chatter", "name": "Болтовня",
//                   "main": "main.js", "description": "…" }
//
// Версия 2 (M6c, решения 1, 9 и 10 плана M6c):
//
//   { "format": "rccfrg.plugin", "version": 2,
//     "id": "chatter", "name": "Болтовня", "description": "…", "main": "main.js",
//     "pluginVersion": "2.0.0", "author": "…",
//     "api": 2,                    // уровень API плагинов, под который плагин написан
//     "engine": ">=0.1",           // подходящие версии движка (необязательно)
//     "kind": "game",              // "game" — плагин игры, "editor" — плагин редактора (шаг M6f)
//     "requires": [ { "id": "core-utils", "version": ">=1.0" } ],
//     "permissions": ["state", "inventory"],
//     "params": [ { "id": "stepsVariable", "type": "variable", "default": 5, "label": "Переменная шагов" } ],
//     "commands": [ { "id": "chatter.phrase", "label": "Фраза", "description": "…",
//                     "args": [ { "id": "topic", "type": "choice", "values": [ … ], "default": "any" } ] } ] }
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
// 3 — M6f: плагины редактора на WebAssembly (ADR-0005), API плагинов игры не изменился.
inline constexpr int kPluginApiLevel = 3;
// С какого уровня есть плагины редактора (WebAssembly; решение 6 плана M6f).
inline constexpr int kEditorPluginApiLevel = 3;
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
    };
    std::vector<Term> terms;
    std::string text; // как в файле

    [[nodiscard]] bool contains(const Version& version) const;
    [[nodiscard]] bool any() const noexcept { return terms.empty(); }
};

// nullopt — строка не диапазон (что не так — в error).
[[nodiscard]] std::optional<VersionRange> parseVersionRange(std::string_view text, std::string& error);

// --- таблицы формата -------------------------------------------------------------------------

enum class PluginKind : std::uint8_t { Game, Editor };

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

struct PluginValueTypeInfo {
    PluginValueType type;
    std::string_view key; // как в манифесте: "int", "string-key"…
    int since = 2;        // уровень API
};
[[nodiscard]] std::span<const PluginValueTypeInfo> pluginValueTypes();
[[nodiscard]] std::string_view pluginValueTypeKey(PluginValueType type);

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
[[nodiscard]] std::span<const std::string_view> pluginRecordKeys(); // по порядку PluginRecord
[[nodiscard]] std::string_view pluginRecordKey(PluginRecord record);

// Разрешение — что плагин может менять (решение 2 плана M6c). Чтение состояния и лог — всегда.
struct PluginPermissionInfo {
    std::string_view key; // "state", "inventory"…
    PluginKind kind = PluginKind::Game;
    int since = 2;
    std::string_view description; // для панели «Плагины»
};
// state — переключатели и переменные; inventory — золото и вещи; party — состав, уровень, HP и MP,
// состояния; storage — свои данные в сохранении; battle — хуки боя и изменение урона. Плагины
// редактора (M6f): project.read — чтение проекта и проверки, project.write — правка данных, ui — меню,
// формы и сообщения.
[[nodiscard]] std::span<const PluginPermissionInfo> pluginPermissions();
[[nodiscard]] const PluginPermissionInfo* findPluginPermission(std::string_view key, PluginKind kind);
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
    std::string label;       // подпись в форме; пусто — id
    std::string description; // подсказка
    JsonDocument defaultValue;
    std::optional<double> min; // int, number
    std::optional<double> max;
    std::vector<PluginChoice> values;          // choice
    PluginRecord record = PluginRecord::Actor; // record
    std::string folder;                        // file: "assets/…"; пусто — любая папка проекта

    [[nodiscard]] const std::string& title() const noexcept { return label.empty() ? id : label; }
};

struct PluginCommandDef {
    std::string id; // "<плагин>.<имя>"
    std::string label;
    std::string description;
    std::vector<PluginField> args;

    [[nodiscard]] const PluginField* arg(std::string_view argId) const;
};

struct PluginDependency {
    std::string id;
    VersionRange version; // any() — любая
};

struct PluginDef {
    int manifestVersion = 1;
    std::string id;
    std::string name;
    std::string main = "main.js"; // у плагина редактора по умолчанию — "<id>.wasm"
    std::string description;
    std::string version; // "pluginVersion"; пусто — не указана
    std::string author;
    PluginKind kind = PluginKind::Game;
    int api = 1;          // уровень API
    VersionRange engine;  // any() — любая версия движка
    std::vector<PluginDependency> dependencies;
    std::vector<std::string> permissions; // объявленные
    std::vector<PluginField> params;
    std::vector<PluginCommandDef> commands;

    [[nodiscard]] const PluginField* param(std::string_view paramId) const;
    [[nodiscard]] const PluginCommandDef* command(std::string_view commandId) const;
    // Объявлено или есть без объявления на уровне api.
    [[nodiscard]] bool allows(std::string_view permission) const;
    // Плагин написан для API новее движка: описание параметров, команд и разрешений не разбиралось.
    [[nodiscard]] bool tooNew() const noexcept { return api > kPluginApiLevel; }
};

[[nodiscard]] LoadResult<PluginDef> parsePlugin(std::span<const std::uint8_t> bytes, std::string_view sourceName);

// ID плагина — имя папки: латинские буквы, цифры, «-» и «_».
[[nodiscard]] bool validPluginId(std::string_view id) noexcept;
// Плагин команды по её ID: "chatter.phrase" → "chatter"; нет точки — пусто.
[[nodiscard]] std::string pluginOfCommand(std::string_view commandId);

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
    NoManifest,         // нет plugins/<id>/plugin.json или он не разбирается
    Incompatible,       // уровень API или версия движка
    MissingDependency,  // зависимости нет в списке
    DisabledDependency, // зависимость выключена
    DependencyVersion,  // не та версия зависимости
    DependencyOrder,    // зависимость загружается позже — «Исправить порядок»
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
