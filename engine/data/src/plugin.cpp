#include <rccfrg/data/plugin.hpp>

#include <rccfrg/data/project.hpp>
#include <rccfrg/data/strings.hpp>
#include <rccfrg/data/window_skin.hpp>

#include "json_reader.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <limits>
#include <utility>

namespace rccfrg::data {

using namespace detail;

namespace {

constexpr int kMaxGameId = 9999; // переключатели и переменные — как в данных

constexpr PluginValueTypeInfo kValueTypes[] = {
    {PluginValueType::Int, "int", 2},        {PluginValueType::Number, "number", 2},
    {PluginValueType::Bool, "bool", 2},      {PluginValueType::Text, "text", 2},
    {PluginValueType::StringKey, "string-key", 2}, {PluginValueType::Choice, "choice", 2},
    {PluginValueType::Switch, "switch", 2},  {PluginValueType::Variable, "variable", 2},
    {PluginValueType::Record, "record", 2},  {PluginValueType::File, "file", 2},
    {PluginValueType::Color, "color", 2},
};

constexpr std::string_view kRecordKeys[] = {"actor", "item",  "weapon", "armor", "accessory",
                                            "skill", "state", "enemy",  "troop", "common-event"};

constexpr PluginPermissionInfo kPermissions[] = {
    {"state", PluginKind::Game, 2, "переключатели и переменные"},
    {"inventory", PluginKind::Game, 2, "золото и вещи"},
    {"party", PluginKind::Game, 2, "состав партии, уровень, HP и MP, состояния"},
    {"storage", PluginKind::Game, 2, "свои данные в сохранении"},
    {"battle", PluginKind::Game, 2, "хуки боя и изменение урона"},
    {"project.read", PluginKind::Editor, 3, "чтение проекта, выбора и свои проверки"},
    {"project.write", PluginKind::Editor, 3, "правка данных проекта (шагом истории, с проверкой движком)"},
    {"ui", PluginKind::Editor, 3, "пункты меню «Плагины», формы и сообщения"},
};

// Поле объекта (в parseField имя field занято самим полем плагина).
const Json& field_(const Json& object, std::string_view key, const std::string& path) {
    return field(object, key, path);
}

bool identifier(std::string_view id) {
    if (id.empty() || (id.front() >= '0' && id.front() <= '9')) {
        return false;
    }
    return std::all_of(id.begin(), id.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
    });
}

JsonDocument toDocument(const Json& value) {
    return JsonDocument::parse(value.dump());
}

std::string numberText(double value) {
    if (std::floor(value) == value && std::abs(value) < 1e15) {
        return std::to_string(static_cast<long long>(value));
    }
    std::string text = std::to_string(value);
    while (!text.empty() && text.back() == '0') {
        text.pop_back();
    }
    return text;
}

std::string rangeText(const PluginField& field) {
    if (field.min && field.max) {
        return " от " + numberText(*field.min) + " до " + numberText(*field.max);
    }
    if (field.min) {
        return " не меньше " + numberText(*field.min);
    }
    if (field.max) {
        return " не больше " + numberText(*field.max);
    }
    return {};
}

std::string inQuotes(std::string_view text) {
    return "«" + std::string(text) + "»";
}

PluginField parseField(const Json& object, const std::string& path, int api) {
    requireObject(object, path);
    PluginField field;
    field.id = asNonEmptyString(field_(object, "id", path), child(path, "id"));
    if (!identifier(field.id)) {
        fail(child(path, "id"), "ID — латинские буквы, цифры и «_» (не с цифры): по нему значение видно в коде");
    }
    const std::string typePath = child(path, "type");
    const std::string typeKey = asNonEmptyString(field_(object, "type", path), typePath);
    const auto type = std::find_if(std::begin(kValueTypes), std::end(kValueTypes),
                                   [&](const PluginValueTypeInfo& info) { return info.key == typeKey; });
    if (type == std::end(kValueTypes)) {
        std::string known;
        for (const PluginValueTypeInfo& info : kValueTypes) {
            known += (known.empty() ? "" : ", ") + std::string(info.key);
        }
        fail(typePath, "неизвестный тип \"" + typeKey + "\" (есть " + known + ")");
    }
    if (type->since > api) {
        fail(typePath, "тип \"" + typeKey + "\" появился в API " + std::to_string(type->since) + ", а у плагина \"api\": " +
                           std::to_string(api));
    }
    field.type = type->type;
    field.label = stringField(object, "label", path, {});
    field.description = stringField(object, "description", path, {});
    switch (field.type) {
    case PluginValueType::Int:
        if (const Json* min = optionalField(object, "min")) {
            field.min = asInt(*min, child(path, "min"));
        }
        if (const Json* max = optionalField(object, "max")) {
            field.max = asInt(*max, child(path, "max"));
        }
        break;
    case PluginValueType::Number:
        if (const Json* min = optionalField(object, "min")) {
            field.min = asNumber(*min, child(path, "min"));
        }
        if (const Json* max = optionalField(object, "max")) {
            field.max = asNumber(*max, child(path, "max"));
        }
        break;
    case PluginValueType::Choice: {
        const std::string valuesPath = child(path, "values");
        const Json& values = requireArray(field_(object, "values", path), valuesPath);
        if (values.empty()) {
            fail(valuesPath, "нужно хотя бы одно значение");
        }
        for (std::size_t i = 0; i < values.size(); ++i) {
            const std::string itemPath = element(valuesPath, i);
            PluginChoice choice;
            if (values[i].is_object()) {
                choice.value = asNonEmptyString(field_(values[i], "value", itemPath), child(itemPath, "value"));
                choice.label = stringField(values[i], "label", itemPath, {});
            } else {
                choice.value = asNonEmptyString(values[i], itemPath);
            }
            if (std::any_of(field.values.begin(), field.values.end(),
                            [&](const PluginChoice& other) { return other.value == choice.value; })) {
                fail(itemPath, "значение \"" + choice.value + "\" уже есть");
            }
            field.values.push_back(std::move(choice));
        }
        break;
    }
    case PluginValueType::Record: {
        const std::string recordPath = child(path, "record");
        const std::string key = asNonEmptyString(field_(object, "record", path), recordPath);
        const auto it = std::find(std::begin(kRecordKeys), std::end(kRecordKeys), key);
        if (it == std::end(kRecordKeys)) {
            fail(recordPath, "раздел базы данных — actor, item, weapon, armor, accessory, skill, state, enemy, troop "
                             "или common-event");
        }
        field.record = static_cast<PluginRecord>(it - std::begin(kRecordKeys));
        break;
    }
    case PluginValueType::File:
        field.folder = stringField(object, "folder", path, {});
        while (!field.folder.empty() && field.folder.back() == '/') {
            field.folder.pop_back();
        }
        if (field.folder.find("..") != std::string::npos || (!field.folder.empty() && field.folder.front() == '/')) {
            fail(child(path, "folder"), "папка — путь от корня проекта, например \"assets/audio/sounds\"");
        }
        break;
    default:
        break;
    }
    if (field.min && field.max && *field.min > *field.max) {
        fail(child(path, "min"), "«min» больше «max»");
    }
    if (const Json* value = optionalField(object, "default")) {
        field.defaultValue = toDocument(*value);
        if (std::string error = checkPluginValue(field, field.defaultValue); !error.empty()) {
            fail(child(path, "default"), error);
        }
    } else {
        field.defaultValue = defaultPluginValue(field);
    }
    return field;
}

std::vector<PluginField> parseFields(const Json& object, std::string_view key, const std::string& path, int api) {
    std::vector<PluginField> fields;
    const Json* list = optionalField(object, key);
    if (list == nullptr) {
        return fields;
    }
    const std::string listPath = child(path, key);
    requireArray(*list, listPath);
    for (std::size_t i = 0; i < list->size(); ++i) {
        const std::string itemPath = element(listPath, i);
        PluginField field = parseField((*list)[i], itemPath, api);
        if (std::any_of(fields.begin(), fields.end(), [&](const PluginField& other) { return other.id == field.id; })) {
            fail(child(itemPath, "id"), "\"" + field.id + "\" уже есть");
        }
        fields.push_back(std::move(field));
    }
    return fields;
}

const std::string& nameOrId(const PluginDef* plugin, const std::string& id) {
    return plugin != nullptr && !plugin->name.empty() ? plugin->name : id;
}

std::string pluginLabel(const PluginDef* plugin, const std::string& id) {
    const std::string& name = nameOrId(plugin, id);
    return name == id ? inQuotes(id) : inQuotes(name) + " (" + id + ")";
}

} // namespace

// --- версии -----------------------------------------------------------------------------------

std::optional<Version> parseVersion(std::string_view text) {
    Version version;
    int* parts[] = {&version.major, &version.minor, &version.patch};
    std::size_t part = 0;
    const char* at = text.data();
    const char* end = text.data() + text.size();
    if (at == end) {
        return std::nullopt;
    }
    while (true) {
        if (part >= 3) {
            return std::nullopt;
        }
        const auto [next, error] = std::from_chars(at, end, *parts[part]);
        if (error != std::errc{} || next == at || *parts[part] < 0) {
            return std::nullopt;
        }
        ++part;
        at = next;
        if (at == end) {
            return version;
        }
        if (*at != '.') {
            return std::nullopt;
        }
        ++at;
    }
}

std::string versionText(const Version& version) {
    return std::to_string(version.major) + "." + std::to_string(version.minor) + "." + std::to_string(version.patch);
}

std::optional<VersionRange> parseVersionRange(std::string_view text, std::string& error) {
    VersionRange range;
    range.text = std::string(text);
    std::size_t at = 0;
    while (at < text.size()) {
        while (at < text.size() && text[at] == ' ') {
            ++at;
        }
        std::size_t end = at;
        while (end < text.size() && text[end] != ' ') {
            ++end;
        }
        std::string_view token = text.substr(at, end - at);
        at = end;
        if (token.empty() || token == "*") {
            continue;
        }
        VersionRange::Term term;
        term.op = VersionRange::Op::Eq;
        constexpr std::pair<std::string_view, VersionRange::Op> kOps[] = {
            {">=", VersionRange::Op::Ge}, {"<=", VersionRange::Op::Le}, {">", VersionRange::Op::Gt},
            {"<", VersionRange::Op::Lt},  {"=", VersionRange::Op::Eq},  {"^", VersionRange::Op::Caret},
            {"~", VersionRange::Op::Tilde}};
        for (const auto& [prefix, op] : kOps) {
            if (token.starts_with(prefix)) {
                term.op = op;
                token.remove_prefix(prefix.size());
                break;
            }
        }
        const std::optional<Version> version = parseVersion(token);
        if (!version) {
            error = "диапазон версий — например \">=1.0\", \"^1.2\", \">=1.0 <2\" (а не \"" + std::string(text) + "\")";
            return std::nullopt;
        }
        term.version = *version;
        // ~1 — те же старшие цифры, сколько их написано: ~1 → 1.x, ~1.2 → 1.2.x.
        if (term.op == VersionRange::Op::Tilde && token.find('.') == std::string_view::npos) {
            term.op = VersionRange::Op::Caret;
        }
        range.terms.push_back(term);
    }
    return range;
}

bool VersionRange::contains(const Version& version) const {
    for (const Term& term : terms) {
        const Version& v = term.version;
        bool ok = true;
        switch (term.op) {
        case Op::Eq:
            ok = version == v;
            break;
        case Op::Gt:
            ok = version > v;
            break;
        case Op::Ge:
            ok = version >= v;
            break;
        case Op::Lt:
            ok = version < v;
            break;
        case Op::Le:
            ok = version <= v;
            break;
        case Op::Caret: {
            // Та же первая ненулевая цифра, не ниже: ^1.2 — от 1.2.0 до 2; ^0.1 — от 0.1.0 до 0.2.
            Version upper = v.major > 0   ? Version{v.major + 1, 0, 0}
                            : v.minor > 0 ? Version{0, v.minor + 1, 0}
                                          : Version{0, 0, v.patch + 1};
            ok = version >= v && version < upper;
            break;
        }
        case Op::Tilde:
            ok = version >= v && version < Version{v.major, v.minor + 1, 0};
            break;
        }
        if (!ok) {
            return false;
        }
    }
    return true;
}

// --- таблицы ----------------------------------------------------------------------------------

std::span<const PluginValueTypeInfo> pluginValueTypes() {
    return kValueTypes;
}

std::string_view pluginValueTypeKey(PluginValueType type) {
    for (const PluginValueTypeInfo& info : kValueTypes) {
        if (info.type == type) {
            return info.key;
        }
    }
    return "?";
}

std::span<const std::string_view> pluginRecordKeys() {
    return kRecordKeys;
}

std::string_view pluginRecordKey(PluginRecord record) {
    return kRecordKeys[static_cast<std::size_t>(record)];
}

std::span<const PluginPermissionInfo> pluginPermissions() {
    return kPermissions;
}

const PluginPermissionInfo* findPluginPermission(std::string_view key, PluginKind kind) {
    for (const PluginPermissionInfo& info : kPermissions) {
        if (info.key == key && info.kind == kind) {
            return &info;
        }
    }
    return nullptr;
}

std::vector<std::string> implicitPluginPermissions(int level) {
    if (level <= 1) {
        return {"state", "storage"};
    }
    return {};
}

// --- манифест ---------------------------------------------------------------------------------

const PluginField* PluginCommandDef::arg(std::string_view argId) const {
    for (const PluginField& field : args) {
        if (field.id == argId) {
            return &field;
        }
    }
    return nullptr;
}

const PluginField* PluginDef::param(std::string_view paramId) const {
    for (const PluginField& field : params) {
        if (field.id == paramId) {
            return &field;
        }
    }
    return nullptr;
}

const PluginCommandDef* PluginDef::command(std::string_view commandId) const {
    for (const PluginCommandDef& def : commands) {
        if (def.id == commandId) {
            return &def;
        }
    }
    return nullptr;
}

bool PluginDef::allows(std::string_view permission) const {
    if (std::find(permissions.begin(), permissions.end(), permission) != permissions.end()) {
        return true;
    }
    const std::vector<std::string> implicit = implicitPluginPermissions(api);
    return std::find(implicit.begin(), implicit.end(), permission) != implicit.end();
}

bool validPluginId(std::string_view id) noexcept {
    return !id.empty() && std::all_of(id.begin(), id.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_';
    });
}

std::string pluginOfCommand(std::string_view commandId) {
    const std::size_t dot = commandId.find('.');
    return dot == std::string_view::npos ? std::string() : std::string(commandId.substr(0, dot));
}

LoadResult<PluginDef> parsePlugin(std::span<const std::uint8_t> bytes, std::string_view sourceName) {
    return guard<PluginDef>(sourceName, [&] {
        const Json document = parseDocument(bytes, "rccfrg.plugin", 2);
        PluginDef plugin;
        plugin.manifestVersion = intField(document, "version", {});
        plugin.id = asNonEmptyString(field(document, "id", {}), "id");
        if (!validPluginId(plugin.id)) {
            fail("id", "ID плагина — латинские буквы, цифры, «-» и «_»");
        }
        plugin.name = stringField(document, "name", {}, plugin.id);
        plugin.main = stringField(document, "main", {}, "main.js");
        if (plugin.main.empty() || plugin.main.find("..") != std::string::npos || plugin.main.front() == '/') {
            fail("main", "путь к модулю — внутри папки плагина");
        }
        plugin.description = stringField(document, "description", {}, {});
        if (plugin.manifestVersion < 2) {
            plugin.api = 1; // манифест M2c: API 1, разрешения — как тогда (implicitPluginPermissions)
            return plugin;
        }
        plugin.version = stringField(document, "pluginVersion", {}, {});
        if (!plugin.version.empty() && !parseVersion(plugin.version)) {
            fail("pluginVersion", "версия плагина — числа через точку, например \"1.2.0\"");
        }
        plugin.author = stringField(document, "author", {}, {});
        plugin.api = intField(document, "api", {}, 2);
        if (plugin.api < 1) {
            fail("api", "уровень API плагинов — целое не меньше 1");
        }
        const std::string kind = stringField(document, "kind", {}, "game");
        if (kind == "game") {
            plugin.kind = PluginKind::Game;
        } else if (kind == "editor") {
            plugin.kind = PluginKind::Editor;
        } else {
            fail("kind", "ожидалось \"game\" (плагин игры) или \"editor\" (плагин редактора)");
        }
        if (plugin.kind == PluginKind::Editor) {
            // Плагин редактора — модуль WebAssembly (решение 6 плана M6f).
            if (plugin.api < kEditorPluginApiLevel) {
                fail("api", "плагины редактора — с API " + std::to_string(kEditorPluginApiLevel) +
                                " (модуль WebAssembly)");
            }
            if (optionalField(document, "main") == nullptr) {
                plugin.main = plugin.id + ".wasm";
            } else if (!plugin.main.ends_with(".wasm")) {
                fail("main", "у плагина редактора — модуль WebAssembly (*.wasm)");
            }
        }
        if (const Json* engine = optionalField(document, "engine")) {
            std::string error;
            std::optional<VersionRange> range = parseVersionRange(asString(*engine, "engine"), error);
            if (!range) {
                fail("engine", error);
            }
            plugin.engine = std::move(*range);
        }
        if (plugin.tooNew()) {
            // Плагин для API новее движка: остальное описание может быть в незнакомом формате — не
            // разбирается; загрузка и проверка проекта объяснят, что нужен движок новее.
            return plugin;
        }
        if (const Json* dependencies = optionalField(document, "requires")) {
            requireArray(*dependencies, "requires");
            for (std::size_t i = 0; i < dependencies->size(); ++i) {
                const std::string path = element("requires", i);
                const Json& entry = (*dependencies)[i];
                PluginDependency dependency;
                if (entry.is_object()) {
                    dependency.id = asNonEmptyString(field(entry, "id", path), child(path, "id"));
                    if (const Json* version = optionalField(entry, "version")) {
                        std::string error;
                        std::optional<VersionRange> range = parseVersionRange(asString(*version, child(path, "version")), error);
                        if (!range) {
                            fail(child(path, "version"), error);
                        }
                        dependency.version = std::move(*range);
                    }
                } else {
                    dependency.id = asNonEmptyString(entry, path);
                }
                if (!validPluginId(dependency.id) || dependency.id == plugin.id) {
                    fail(path, dependency.id == plugin.id ? "плагин не может зависеть от себя"
                                                          : "ID плагина — латинские буквы, цифры, «-» и «_»");
                }
                if (std::any_of(plugin.dependencies.begin(), plugin.dependencies.end(),
                                [&](const PluginDependency& other) { return other.id == dependency.id; })) {
                    fail(path, "зависимость \"" + dependency.id + "\" уже есть");
                }
                plugin.dependencies.push_back(std::move(dependency));
            }
        }
        if (const Json* permissions = optionalField(document, "permissions")) {
            requireArray(*permissions, "permissions");
            for (std::size_t i = 0; i < permissions->size(); ++i) {
                const std::string path = element("permissions", i);
                std::string key = asNonEmptyString((*permissions)[i], path);
                const PluginPermissionInfo* info = findPluginPermission(key, plugin.kind);
                if (info == nullptr || info->since > plugin.api) {
                    std::string known;
                    for (const PluginPermissionInfo& candidate : kPermissions) {
                        if (candidate.kind == plugin.kind && candidate.since <= plugin.api) {
                            known += (known.empty() ? "" : ", ") + std::string(candidate.key);
                        }
                    }
                    fail(path, "неизвестное разрешение \"" + key + "\" (есть " + known + ")");
                }
                if (std::find(plugin.permissions.begin(), plugin.permissions.end(), key) != plugin.permissions.end()) {
                    fail(path, "разрешение \"" + key + "\" уже есть");
                }
                plugin.permissions.push_back(std::move(key));
            }
        }
        plugin.params = parseFields(document, "params", {}, plugin.api);
        if (const Json* commands = optionalField(document, "commands")) {
            if (plugin.kind == PluginKind::Editor) {
                fail("commands", "команды событий — только у плагинов игры");
            }
            requireArray(*commands, "commands");
            for (std::size_t i = 0; i < commands->size(); ++i) {
                const std::string path = element("commands", i);
                const Json& entry = requireObject((*commands)[i], path);
                PluginCommandDef command;
                command.id = asNonEmptyString(field(entry, "id", path), child(path, "id"));
                const std::string prefix = plugin.id + ".";
                if (!command.id.starts_with(prefix) || command.id.size() == prefix.size() ||
                    command.id.find(' ') != std::string::npos) {
                    fail(child(path, "id"), "ID команды — \"" + prefix + "<имя>\" (по нему видно, чей это плагин)");
                }
                if (plugin.command(command.id) != nullptr) {
                    fail(child(path, "id"), "команда \"" + command.id + "\" уже есть");
                }
                command.label = stringField(entry, "label", path, command.id.substr(prefix.size()));
                command.description = stringField(entry, "description", path, {});
                command.args = parseFields(entry, "args", path, plugin.api);
                plugin.commands.push_back(std::move(command));
            }
        }
        return plugin;
    });
}

JsonDocument defaultPluginValue(const PluginField& field) {
    switch (field.type) {
    case PluginValueType::Int: {
        double value = 0.0;
        value = field.min ? std::max(value, *field.min) : value;
        value = field.max ? std::min(value, *field.max) : value;
        return static_cast<int>(value);
    }
    case PluginValueType::Number: {
        double value = 0.0;
        value = field.min ? std::max(value, *field.min) : value;
        value = field.max ? std::min(value, *field.max) : value;
        return value;
    }
    case PluginValueType::Bool:
        return false;
    case PluginValueType::Choice:
        return field.values.empty() ? std::string() : field.values.front().value;
    case PluginValueType::Switch:
    case PluginValueType::Variable:
    case PluginValueType::Record:
        return 1;
    case PluginValueType::Color:
        return "#ffffff";
    case PluginValueType::Text:
    case PluginValueType::StringKey:
    case PluginValueType::File:
        return "";
    }
    return nullptr;
}

std::string checkPluginValue(const PluginField& field, const JsonDocument& value) {
    switch (field.type) {
    case PluginValueType::Int: {
        if (!value.is_number_integer()) {
            return "ожидалось целое число" + rangeText(field);
        }
        const auto number = value.get<long long>();
        const double min = field.min.value_or(std::numeric_limits<int>::min());
        const double max = field.max.value_or(std::numeric_limits<int>::max());
        if (static_cast<double>(number) < min || static_cast<double>(number) > max) {
            return "ожидалось целое" + (rangeText(field).empty() ? std::string(" в пределах int") : rangeText(field)) +
                   ", а не " + std::to_string(number);
        }
        return {};
    }
    case PluginValueType::Number: {
        if (!value.is_number()) {
            return "ожидалось число" + rangeText(field);
        }
        const double number = value.get<double>();
        if ((field.min && number < *field.min) || (field.max && number > *field.max) || !std::isfinite(number)) {
            return "ожидалось число" + rangeText(field) + ", а не " + numberText(number);
        }
        return {};
    }
    case PluginValueType::Bool:
        return value.is_boolean() ? std::string() : "ожидалось true или false";
    case PluginValueType::Text:
        return value.is_string() ? std::string() : "ожидалась строка";
    case PluginValueType::StringKey:
        if (!value.is_string()) {
            return "ожидался текст или ключ строки \"str:…\"";
        }
        if (value.get<std::string>() == kStringKeyPrefix) {
            return "пустой ключ строки";
        }
        return {};
    case PluginValueType::Choice: {
        std::string known;
        for (const PluginChoice& choice : field.values) {
            if (value.is_string() && value.get<std::string>() == choice.value) {
                return {};
            }
            known += (known.empty() ? "" : ", ") + choice.value;
        }
        return "ожидалось одно из значений: " + known;
    }
    case PluginValueType::Switch:
    case PluginValueType::Variable: {
        if (!value.is_number_integer() || value.get<long long>() < 1 || value.get<long long>() > kMaxGameId) {
            return std::string(field.type == PluginValueType::Switch ? "ожидался ID переключателя" : "ожидался ID переменной") +
                   " от 1 до " + std::to_string(kMaxGameId);
        }
        return {};
    }
    case PluginValueType::Record:
        if (!value.is_number_integer() || value.get<long long>() < 1 || value.get<long long>() > 1'000'000) {
            return "ожидался ID записи раздела «" + std::string(pluginRecordKey(field.record)) + "» (целое от 1)";
        }
        return {};
    case PluginValueType::File: {
        if (!value.is_string()) {
            return "ожидался путь файла от корня проекта (пусто — без файла)";
        }
        const std::string path = value.get<std::string>();
        if (path.empty()) {
            return {};
        }
        if (path.find("..") != std::string::npos || path.front() == '/' || path.find('\\') != std::string::npos) {
            return "путь файла — от корня проекта через «/»";
        }
        if (!field.folder.empty() && !path.starts_with(field.folder + "/")) {
            return "файл — из папки «" + field.folder + "»";
        }
        return {};
    }
    case PluginValueType::Color:
        if (!value.is_string() || !parseHexColor(value.get<std::string>())) {
            return "цвет — \"#rrggbb\" или \"#rrggbbaa\"";
        }
        return {};
    }
    return "неизвестный тип";
}

std::string checkPluginArgs(const PluginCommandDef& command, const JsonDocument& args) {
    if (args.is_null()) {
        return {};
    }
    if (!args.is_object()) {
        return "аргументы — объект { \"id\": значение }";
    }
    for (const auto& [key, value] : args.items()) {
        const PluginField* field = command.arg(key);
        if (field == nullptr) {
            return "аргумента " + inQuotes(key) + " у команды нет";
        }
        if (std::string error = checkPluginValue(*field, value); !error.empty()) {
            return "аргумент " + inQuotes(field->title()) + ": " + error;
        }
    }
    return {};
}

JsonDocument resolvePluginParams(const PluginDef& plugin, const JsonDocument& values, std::vector<std::string>* errors) {
    JsonDocument result = JsonDocument::object();
    const bool object = values.is_object();
    if (!object && !values.is_null() && errors != nullptr) {
        errors->push_back("параметры — объект { \"id\": значение }");
    }
    for (const PluginField& field : plugin.params) {
        result[field.id] = field.defaultValue;
        if (!object || !values.contains(field.id)) {
            continue;
        }
        const JsonDocument& value = values[field.id];
        if (std::string error = checkPluginValue(field, value); !error.empty()) {
            if (errors != nullptr) {
                errors->push_back("параметр " + inQuotes(field.id) + ": " + error);
            }
            continue;
        }
        result[field.id] = value;
    }
    if (object && errors != nullptr) {
        for (const auto& [key, value] : values.items()) {
            if (plugin.param(key) == nullptr) {
                errors->push_back("параметра " + inQuotes(key) + " нет в манифесте плагина");
            }
        }
    }
    return result;
}

std::string pluginCompatibility(const PluginDef& plugin, std::string_view engineVersion) {
    if (plugin.api > kPluginApiLevel) {
        return "плагин написан для API плагинов " + std::to_string(plugin.api) + ", а движок знает до API " +
               std::to_string(kPluginApiLevel) + " — нужен движок новее";
    }
    if (plugin.api < kOldestPluginApiLevel) {
        return "API плагинов " + std::to_string(plugin.api) + " больше не поддерживается (самый старый — " +
               std::to_string(kOldestPluginApiLevel) + ")";
    }
    if (!plugin.engine.any()) {
        const std::optional<Version> version = parseVersion(engineVersion);
        if (version && !plugin.engine.contains(*version)) {
            return "нужна версия движка \"" + plugin.engine.text + "\", а у движка — " + std::string(engineVersion);
        }
    }
    return {};
}

PluginListProblem pluginListProblem(std::span<const ProjectPlugin> list, std::size_t index,
                                    const PluginManifests& manifests, std::string_view engineVersion) {
    const ProjectPlugin& entry = list[index];
    const PluginDef* plugin = manifests(entry.id);
    if (plugin == nullptr) {
        return {PluginProblem::NoManifest,
                "нет манифеста plugins/" + entry.id + "/plugin.json (или в нём ошибка)"};
    }
    if (!entry.enabled) {
        return {};
    }
    if (std::string error = pluginCompatibility(*plugin, engineVersion); !error.empty()) {
        return {PluginProblem::Incompatible, std::move(error)};
    }
    for (const PluginDependency& dependency : plugin->dependencies) {
        const auto found = std::find_if(list.begin(), list.end(),
                                        [&](const ProjectPlugin& other) { return other.id == dependency.id; });
        const PluginDef* required = manifests(dependency.id);
        const std::string label = pluginLabel(required, dependency.id);
        if (found == list.end()) {
            return {PluginProblem::MissingDependency, "нужен плагин " + label + " — его нет в списке плагинов проекта"};
        }
        if (required == nullptr) {
            return {PluginProblem::MissingDependency, "нужен плагин " + label + " — нет его манифеста"};
        }
        if (!found->enabled) {
            return {PluginProblem::DisabledDependency, "нужен плагин " + label + " — он выключен"};
        }
        if (!dependency.version.any()) {
            const std::optional<Version> version = parseVersion(required->version);
            if (!version || !dependency.version.contains(*version)) {
                return {PluginProblem::DependencyVersion,
                        "нужен плагин " + label + " версии \"" + dependency.version.text + "\", а у него — " +
                            (required->version.empty() ? std::string("версия не указана") : required->version)};
            }
        }
        if (static_cast<std::size_t>(found - list.begin()) > index) {
            return {PluginProblem::DependencyOrder,
                    "нужен плагин " + label + ", а он загружается позже — переставьте его выше"};
        }
    }
    return {};
}

} // namespace rccfrg::data
