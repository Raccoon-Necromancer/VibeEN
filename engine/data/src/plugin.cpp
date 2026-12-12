#include <rccfrg/data/plugin.hpp>

#include <rccfrg/core/message.hpp>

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

struct PluginValueTypeInfo {
    PluginValueType type;
    std::string_view key; // как в манифесте: "int", "string-key"…
    int since = 2; // уровень API
};

constexpr PluginValueTypeInfo kValueTypes[] = {
    {PluginValueType::Int, "int", 2},
    {PluginValueType::Number, "number", 2},
    {PluginValueType::Bool, "bool", 2},
    {PluginValueType::Text, "text", 2},
    {PluginValueType::StringKey, "string-key", 2},
    {PluginValueType::Choice, "choice", 2},
    {PluginValueType::Switch, "switch", 2},
    {PluginValueType::Variable, "variable", 2},
    {PluginValueType::Record, "record", 2},
    {PluginValueType::File, "file", 2},
    {PluginValueType::Color, "color", 2},
};

constexpr std::string_view kRecordKeys[] = {"actor", "item",  "weapon", "armor", "accessory",
                                            "skill", "state", "enemy",  "troop", "common-event"};

constexpr PluginPermissionInfo kPermissions[] = {
    {"state", 2},  {"inventory", 2}, {"party", 2}, {"storage", 2}, {"battle", 2},
    {"screen", 4}, {"shaders", 4},   {"audio", 6}, {"input", 7},
};

constexpr std::string_view kShaderKindKeys[] = {"filter", "material"};
constexpr std::string_view kShaderTargetKeys[] = {"world", "screen"};

// Путь файла от папки плагина: не пустой, без «..» и не от корня.
bool insidePlugin(std::string_view path) {
    return !path.empty() && path.find("..") == std::string_view::npos && path.front() != '/' &&
           path.find('\\') == std::string_view::npos && path.find(':') == std::string_view::npos;
}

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
        return core::msg("plugin.rangeFromTo", " от {0} до {1}", numberText(*field.min), numberText(*field.max));
    }
    if (field.min) {
        return core::msg("plugin.rangeMin", " не меньше {0}", numberText(*field.min));
    }
    if (field.max) {
        return core::msg("plugin.rangeMax", " не больше {0}", numberText(*field.max));
    }
    return {};
}

std::string inQuotes(std::string_view text) {
    return core::msg("plugin.quoted", "«{0}»", text);
}

PluginField parseField(const Json& object, const std::string& path, int api) {
    requireObject(object, path);
    PluginField field;
    field.id = asNonEmptyString(field_(object, "id", path), child(path, "id"));
    if (!identifier(field.id)) {
        fail(child(path, "id"),
             core::msg("plugin.fieldId",
                       "ID — латинские буквы, цифры и «_» (не с цифры): по нему значение видно в коде"));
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
        fail(typePath, core::msg("plugin.unknownType", "неизвестный тип \"{0}\" (есть {1})", typeKey, known));
    }
    if (type->since > api) {
        fail(typePath, core::msg("plugin.typeApi", "тип \"{0}\" появился в API {1}, а у плагина \"api\": {2}", typeKey,
                                 type->since, api));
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
            fail(valuesPath, core::msg("plugin.noValues", "нужно хотя бы одно значение"));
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
                fail(itemPath, core::msg("plugin.valueTaken", "значение \"{0}\" уже есть", choice.value));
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
            fail(recordPath,
                 core::msg("plugin.recordSection", "раздел базы данных — actor, item, weapon, armor, accessory, skill, "
                                                   "state, enemy, troop или common-event"));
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
            fail(child(path, "folder"),
                 core::msg("plugin.folder", "папка — путь от корня проекта, например \"assets/audio/sounds\""));
        }
        break;
    default:
        break;
    }
    if (field.min && field.max && *field.min > *field.max) {
        fail(child(path, "min"), core::msg("plugin.minAboveMax", "«min» больше «max»"));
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
            fail(child(itemPath, "id"), core::msg("plugin.fieldTaken", "\"{0}\" уже есть", field.id));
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

namespace {

constexpr int kMaxVersionPart = 999999;

} // namespace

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
        // Части — до kMaxVersionPart: «следующая версия» (^, ~) прибавляет 1 и не должна переполнить int.
        if (error != std::errc{} || next == at || *parts[part] < 0 || *parts[part] > kMaxVersionPart) {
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
            {">=", VersionRange::Op::Ge},  {"<=", VersionRange::Op::Le}, {">", VersionRange::Op::Gt},
            {"<", VersionRange::Op::Lt},   {"=", VersionRange::Op::Eq},  {"^", VersionRange::Op::Caret},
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
            error = core::msg("plugin.versionRange",
                              "диапазон версий — например \">=1.0\", \"^1.2\", \">=1.0 <2\" (а не \"{0}\")",
                              std::string(text));
            return std::nullopt;
        }
        term.version = *version;
        term.parts = 1 + static_cast<int>(std::count(token.begin(), token.end(), '.'));
        // ~1 — те же старшие цифры, сколько их написано: ~1 → 1.x, ~1.2 → 1.2.x.
        if (term.op == VersionRange::Op::Tilde && term.parts == 1) {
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
            // Та же первая ненулевая цифра, не ниже (как в npm): ^1.2 — от 1.2.0 до 2; ^0.1 — от 0.1.0
            // до 0.2; ^0.0.3 — до 0.0.4. Написаны одни нули — растёт последняя написанная часть: ^0 — до 1,
            // ^0.0 — до 0.1.
            const Version upper = v.major > 0 || term.parts == 1   ? Version{v.major + 1, 0, 0}
                                  : v.minor > 0 || term.parts == 2 ? Version{0, v.minor + 1, 0}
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

std::string_view pluginRecordKey(PluginRecord record) {
    return kRecordKeys[static_cast<std::size_t>(record)];
}

std::span<const PluginPermissionInfo> pluginPermissions() {
    return kPermissions;
}

const PluginPermissionInfo* findPluginPermission(std::string_view key) {
    for (const PluginPermissionInfo& info : kPermissions) {
        if (info.key == key) {
            return &info;
        }
    }
    return nullptr;
}

std::string pluginPermissionDescription(std::string_view key) {
    if (key == "state") {
        return core::msg("plugin.permission.state", "переключатели и переменные");
    }
    if (key == "inventory") {
        return core::msg("plugin.permission.inventory", "золото и вещи");
    }
    if (key == "party") {
        return core::msg("plugin.permission.party", "состав партии, уровень, HP и MP, состояния");
    }
    if (key == "storage") {
        return core::msg("plugin.permission.storage", "свои данные в сохранении");
    }
    if (key == "battle") {
        return core::msg("plugin.permission.battle", "хуки боя и изменение урона");
    }
    if (key == "screen") {
        return core::msg("plugin.permission.screen", "тон, вспышка и эффекты экрана, частицы");
    }
    if (key == "shaders") {
        return core::msg("plugin.permission.shaders",
                         "свои шейдеры: фильтры экрана и материалы персонажей (код на GPU)");
    }
    if (key == "audio") {
        return core::msg("plugin.permission.audio", "музыка, фон, джинглы и звуки");
    }
    return {};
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

const PluginActionDef* PluginDef::action(std::string_view actionId) const {
    for (const PluginActionDef& def : actions) {
        if (def.id == actionId) {
            return &def;
        }
    }
    return nullptr;
}

const PluginShaderDef* PluginDef::shader(std::string_view shaderId) const {
    for (const PluginShaderDef& def : shaders) {
        if (def.id == shaderId) {
            return &def;
        }
    }
    return nullptr;
}

const PluginField* PluginShaderDef::param(std::string_view paramId) const {
    for (const PluginField& field : params) {
        if (field.id == paramId) {
            return &field;
        }
    }
    return nullptr;
}

std::optional<std::size_t> PluginShaderDef::paramIndex(std::string_view paramId) const {
    for (std::size_t i = 0; i < params.size(); ++i) {
        if (params[i].id == paramId) {
            return i;
        }
    }
    return std::nullopt;
}

std::string PluginShaderDef::spvFile() const {
    const std::size_t slash = file.rfind('/');
    const std::size_t dot = file.rfind('.');
    const bool hasExtension = dot != std::string::npos && (slash == std::string::npos || dot > slash);
    return (hasExtension ? file.substr(0, dot) : file) + ".spv";
}

std::string_view pluginShaderKindKey(PluginShaderKind kind) noexcept {
    return kShaderKindKeys[static_cast<std::size_t>(kind)];
}

std::string_view pluginShaderTargetKey(PluginShaderTarget target) noexcept {
    return kShaderTargetKeys[static_cast<std::size_t>(target)];
}

std::array<float, 4> shaderParamValue(const PluginField& field, const JsonDocument& value) {
    const JsonDocument& used = checkPluginValue(field, value).empty() ? value : field.defaultValue;
    if (field.type == PluginValueType::Color) {
        const std::optional<Rgba8> color = used.is_string() ? parseHexColor(used.get<std::string>()) : std::nullopt;
        if (!color) {
            return {1.0f, 1.0f, 1.0f, 1.0f};
        }
        return {static_cast<float>(color->r) / 255.0f, static_cast<float>(color->g) / 255.0f,
                static_cast<float>(color->b) / 255.0f, static_cast<float>(color->a) / 255.0f};
    }
    return {used.is_number() ? used.get<float>() : 0.0f, 0.0f, 0.0f, 0.0f};
}

bool PluginDef::allows(std::string_view permission) const {
    if (std::find(permissions.begin(), permissions.end(), permission) != permissions.end()) {
        return true;
    }
    const std::vector<std::string> implicit = implicitPluginPermissions(api);
    return std::find(implicit.begin(), implicit.end(), permission) != implicit.end();
}

std::vector<std::string> disabledPluginFeatures(const PluginDef& plugin, const Features& features) {
    std::vector<std::string> disabled;
    for (const std::string& id : plugin.features) {
        if (!featureEnabled(features, id)) {
            disabled.push_back(id);
        }
    }
    return disabled;
}

bool validPluginId(std::string_view id) noexcept {
    // "script" занят: так в движке называется код команды script (место 0 с полным API) — плагин с этим
    // ID получил бы его место, а код script — разрешения плагина.
    return !id.empty() && id != "script" && std::all_of(id.begin(), id.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_';
    });
}

std::string pluginOfCommand(std::string_view commandId) {
    const std::size_t dot = commandId.find('.');
    return dot == std::string_view::npos ? std::string() : std::string(commandId.substr(0, dot));
}

LoadResult<PluginDef> parsePlugin(std::span<const std::uint8_t> bytes, std::string_view sourceName) {
    return guard<PluginDef>(sourceName, [&] {
        const Json document = parseDocument(bytes, "rccfrg.plugin", 3);
        PluginDef plugin;
        plugin.manifestVersion = intField(document, "version", {});
        plugin.id = asNonEmptyString(field(document, "id", {}), "id");
        if (plugin.id == "script") {
            fail("id", core::msg("project.pluginScriptId", "ID «script» занят: так называется код команды script"));
        }
        if (!validPluginId(plugin.id)) {
            fail("id", core::msg("project.pluginId", "ID плагина — латинские буквы, цифры, «-» и «_»"));
        }
        plugin.name = stringField(document, "name", {}, plugin.id);
        plugin.main = stringField(document, "main", {}, "main.js");
        if (plugin.main.empty() || plugin.main.find("..") != std::string::npos || plugin.main.front() == '/') {
            fail("main", core::msg("plugin.mainPath", "путь к модулю — внутри папки плагина"));
        }
        plugin.description = stringField(document, "description", {}, {});
        if (plugin.manifestVersion < 2) {
            plugin.api = 1; // манифест M2c: API 1, разрешения — как тогда (implicitPluginPermissions)
            return plugin;
        }
        plugin.version = stringField(document, "pluginVersion", {}, {});
        if (!plugin.version.empty() && !parseVersion(plugin.version)) {
            fail("pluginVersion",
                 core::msg("plugin.pluginVersion", "версия плагина — числа через точку, например \"1.2.0\""));
        }
        plugin.author = stringField(document, "author", {}, {});
        plugin.api = intField(document, "api", {}, 2);
        if (plugin.api < 1) {
            fail("api", core::msg("plugin.apiLevel", "уровень API плагинов — целое не меньше 1"));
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
                        std::optional<VersionRange> range =
                            parseVersionRange(asString(*version, child(path, "version")), error);
                        if (!range) {
                            fail(child(path, "version"), error);
                        }
                        dependency.version = std::move(*range);
                    }
                } else {
                    dependency.id = asNonEmptyString(entry, path);
                }
                if (!validPluginId(dependency.id) || dependency.id == plugin.id) {
                    fail(path, dependency.id == plugin.id
                                   ? core::msg("plugin.dependsOnSelf", "плагин не может зависеть от себя")
                                   : core::msg("project.pluginId", "ID плагина — латинские буквы, цифры, «-» и «_»"));
                }
                if (std::any_of(plugin.dependencies.begin(), plugin.dependencies.end(),
                                [&](const PluginDependency& other) { return other.id == dependency.id; })) {
                    fail(path, core::msg("plugin.dependencyTaken", "зависимость \"{0}\" уже есть", dependency.id));
                }
                plugin.dependencies.push_back(std::move(dependency));
            }
        }
        if (const Json* permissions = optionalField(document, "permissions")) {
            requireArray(*permissions, "permissions");
            for (std::size_t i = 0; i < permissions->size(); ++i) {
                const std::string path = element("permissions", i);
                std::string key = asNonEmptyString((*permissions)[i], path);
                const PluginPermissionInfo* info = findPluginPermission(key);
                if (info != nullptr && info->since > plugin.api) {
                    // Разрешение есть, но с уровня новее плагина (уровню 1 переключатели, переменные и
                    // хранилище даны без объявления — implicitPluginPermissions).
                    fail(path, core::msg("plugin.permissionApi",
                                         "разрешение \"{0}\" появилось в API {1}, а у плагина \"api\": {2}", key,
                                         info->since, plugin.api));
                }
                if (info == nullptr) {
                    std::string known;
                    for (const PluginPermissionInfo& candidate : kPermissions) {
                        if (candidate.since <= plugin.api) {
                            known += (known.empty() ? "" : ", ") + std::string(candidate.key);
                        }
                    }
                    fail(path, known.empty()
                                   ? core::msg("plugin.unknownPermission", "неизвестное разрешение \"{0}\"", key)
                                   : core::msg("plugin.unknownPermissionKnown",
                                               "неизвестное разрешение \"{0}\" (есть {1})", key, known));
                }
                if (std::find(plugin.permissions.begin(), plugin.permissions.end(), key) != plugin.permissions.end()) {
                    fail(path, core::msg("plugin.permissionTaken", "разрешение \"{0}\" уже есть", key));
                }
                plugin.permissions.push_back(std::move(key));
            }
        }
        if (const Json* features = optionalField(document, "features")) {
            if (plugin.api < kFeaturesApiLevel) {
                fail("features", core::msg("plugin.featuresApi", "поле \"features\" — с API {0} (\"api\": {0})",
                                           kFeaturesApiLevel));
            }
            requireArray(*features, "features");
            for (std::size_t i = 0; i < features->size(); ++i) {
                const std::string path = element("features", i);
                std::string id = asNonEmptyString((*features)[i], path);
                const FeatureInfo* info = findFeature(id);
                if (info == nullptr) {
                    std::string known;
                    for (const FeatureInfo& candidate : featureTable()) {
                        if (candidate.since <= plugin.api) {
                            known += (known.empty() ? "" : ", ") + std::string(candidate.id);
                        }
                    }
                    fail(path,
                         core::msg("plugin.unknownFeature", "неизвестная возможность \"{0}\" (есть {1})", id, known));
                }
                if (info->since > plugin.api) {
                    fail(path, core::msg("plugin.featureApi",
                                         "возможность \"{0}\" появилась в API {1}, а у плагина \"api\": {2}", id,
                                         info->since, plugin.api));
                }
                if (std::find(plugin.features.begin(), plugin.features.end(), id) != plugin.features.end()) {
                    fail(path, core::msg("plugin.featureTaken", "возможность \"{0}\" уже есть", id));
                }
                plugin.features.push_back(std::move(id));
            }
        }
        plugin.params = parseFields(document, "params", {}, plugin.api);
        if (const Json* commands = optionalField(document, "commands")) {
            requireArray(*commands, "commands");
            for (std::size_t i = 0; i < commands->size(); ++i) {
                const std::string path = element("commands", i);
                const Json& entry = requireObject((*commands)[i], path);
                PluginCommandDef command;
                command.id = asNonEmptyString(field(entry, "id", path), child(path, "id"));
                const std::string prefix = plugin.id + ".";
                if (!command.id.starts_with(prefix) || command.id.size() == prefix.size() ||
                    command.id.find(' ') != std::string::npos) {
                    fail(child(path, "id"),
                         core::msg("plugin.commandId", "ID команды — \"{0}<имя>\" (по нему видно, чей это плагин)",
                                   prefix));
                }
                if (plugin.command(command.id) != nullptr) {
                    fail(child(path, "id"), core::msg("plugin.commandTaken", "команда \"{0}\" уже есть", command.id));
                }
                command.label = stringField(entry, "label", path, command.id.substr(prefix.size()));
                command.description = stringField(entry, "description", path, {});
                command.args = parseFields(entry, "args", path, plugin.api);
                plugin.commands.push_back(std::move(command));
            }
        }
        if (const Json* actions = optionalField(document, "actions")) {
            if (plugin.api < kPluginActionsApiLevel) {
                fail("actions", core::msg("plugin.actionsApi", "поле \"actions\" — с API {0} (\"api\": {0})",
                                          kPluginActionsApiLevel));
            }
            requireArray(*actions, "actions");
            if (actions->size() > kMaxPluginActionsPerPlugin) {
                fail("actions", core::msg("plugin.actionsCount", "действий у плагина — не больше {0}",
                                          kMaxPluginActionsPerPlugin));
            }
            for (std::size_t i = 0; i < actions->size(); ++i) {
                const std::string path = element("actions", i);
                const Json& entry = requireObject((*actions)[i], path);
                PluginActionDef action;
                action.id = asNonEmptyString(field(entry, "id", path), child(path, "id"));
                const std::string prefix = plugin.id + ".";
                if (!action.id.starts_with(prefix) || !identifier(std::string_view(action.id).substr(prefix.size()))) {
                    fail(child(path, "id"),
                         core::msg("plugin.actionId", "ID действия — \"{0}<имя>\" (имя — латинские буквы, цифры и «_»)",
                                   prefix));
                }
                if (plugin.action(action.id) != nullptr) {
                    fail(child(path, "id"), core::msg("plugin.actionTaken", "действие \"{0}\" уже есть", action.id));
                }
                action.label = stringField(entry, "label", path, {});
                action.description = stringField(entry, "description", path, {});
                if (const Json* keys = optionalField(entry, "keys")) {
                    const std::string keysPath = child(path, "keys");
                    requireArray(*keys, keysPath);
                    if (keys->size() > 2) {
                        fail(keysPath, core::msg("plugin.actionKeys", "клавиш у действия — не больше двух"));
                    }
                    for (std::size_t k = 0; k < keys->size(); ++k) {
                        action.keys.push_back(asNonEmptyString((*keys)[k], element(keysPath, k)));
                    }
                }
                action.button = stringField(entry, "button", path, {});
                plugin.actions.push_back(std::move(action));
            }
        }
        if (const Json* shaders = optionalField(document, "shaders")) {
            if (plugin.manifestVersion < 3) {
                fail("shaders", core::msg("plugin.shadersVersion", "шейдеры — с манифеста версии 3 (\"version\": 3)"));
            }
            if (!plugin.allows("shaders")) {
                fail("shaders", core::msg("plugin.shadersPermission", "шейдерам нужно разрешение \"shaders\""));
            }
            requireArray(*shaders, "shaders");
            for (std::size_t i = 0; i < shaders->size(); ++i) {
                const std::string path = element("shaders", i);
                const Json& entry = requireObject((*shaders)[i], path);
                PluginShaderDef shader;
                shader.id = asNonEmptyString(field(entry, "id", path), child(path, "id"));
                const std::string prefix = plugin.id + ".";
                if (!shader.id.starts_with(prefix) || !identifier(std::string_view(shader.id).substr(prefix.size()))) {
                    fail(child(path, "id"),
                         core::msg("plugin.shaderId", "ID шейдера — \"{0}<имя>\" (имя — латинские буквы, цифры и «_»)",
                                   prefix));
                }
                if (plugin.shader(shader.id) != nullptr) {
                    fail(child(path, "id"), core::msg("plugin.shaderTaken", "шейдер \"{0}\" уже есть", shader.id));
                }
                shader.label = stringField(entry, "label", path, {});
                shader.description = stringField(entry, "description", path, {});
                shader.file = asNonEmptyString(field(entry, "file", path), child(path, "file"));
                if (!insidePlugin(shader.file) || shader.file.ends_with(".spv")) {
                    fail(child(path, "file"),
                         core::msg("plugin.shaderFile", "исходник шейдера — файл GLSL внутри папки плагина, не .spv"));
                }
                const std::string kind = stringField(entry, "kind", path, "filter");
                const auto kindIt = std::find(std::begin(kShaderKindKeys), std::end(kShaderKindKeys), kind);
                if (kindIt == std::end(kShaderKindKeys)) {
                    fail(child(path, "kind"),
                         core::msg("plugin.shaderKind", "вид шейдера — \"filter\" или \"material\""));
                }
                shader.kind = static_cast<PluginShaderKind>(kindIt - std::begin(kShaderKindKeys));
                if (const Json* target = optionalField(entry, "target")) {
                    const std::string key = asString(*target, child(path, "target"));
                    const auto targetIt = std::find(std::begin(kShaderTargetKeys), std::end(kShaderTargetKeys), key);
                    if (targetIt == std::end(kShaderTargetKeys) || shader.kind != PluginShaderKind::Filter) {
                        fail(child(path, "target"),
                             core::msg("plugin.shaderTarget",
                                       "цель — у фильтра: \"world\" (мир) или \"screen\" (весь кадр)"));
                    }
                    shader.target = static_cast<PluginShaderTarget>(targetIt - std::begin(kShaderTargetKeys));
                }
                shader.params = parseFields(entry, "params", path, plugin.api);
                if (shader.params.size() > static_cast<std::size_t>(kMaxPluginShaderParams)) {
                    fail(child(path, "params"), core::msg("plugin.shaderParams", "у шейдера не больше {0} параметров",
                                                          kMaxPluginShaderParams));
                }
                for (std::size_t p = 0; p < shader.params.size(); ++p) {
                    const PluginValueType type = shader.params[p].type;
                    if (type != PluginValueType::Number && type != PluginValueType::Color) {
                        fail(child(element(child(path, "params"), p), "type"),
                             core::msg("plugin.shaderParamType", "параметр шейдера — \"number\" или \"color\""));
                    }
                }
                if (const Json* textures = optionalField(entry, "textures")) {
                    const std::string listPath = child(path, "textures");
                    requireArray(*textures, listPath);
                    if (textures->size() > static_cast<std::size_t>(kMaxPluginShaderTextures)) {
                        fail(listPath, core::msg("plugin.shaderTextures", "у шейдера не больше {0} своих текстур",
                                                 kMaxPluginShaderTextures));
                    }
                    for (std::size_t t = 0; t < textures->size(); ++t) {
                        std::string texture = asNonEmptyString((*textures)[t], element(listPath, t));
                        if (!insidePlugin(texture) || !texture.ends_with(".png")) {
                            fail(element(listPath, t),
                                 core::msg("plugin.shaderTexture",
                                           "текстура шейдера — картинка PNG внутри папки плагина"));
                        }
                        shader.textures.push_back(std::move(texture));
                    }
                }
                plugin.shaders.push_back(std::move(shader));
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
            return core::msg("plugin.intExpected", "ожидалось целое число{0}", rangeText(field));
        }
        // Как double: целое без знака больше LLONG_MAX get<long long>() превратил бы в отрицательное.
        const double number = value.get<double>();
        const double min = field.min.value_or(std::numeric_limits<int>::min());
        const double max = field.max.value_or(std::numeric_limits<int>::max());
        if (number < min || number > max) {
            return core::msg("plugin.intValue", "ожидалось целое{0}, а не {1}",
                             rangeText(field).empty() ? core::msg("plugin.intRange", " в пределах int")
                                                      : rangeText(field),
                             value.dump());
        }
        return {};
    }
    case PluginValueType::Number: {
        if (!value.is_number()) {
            return core::msg("plugin.numberExpected", "ожидалось число{0}", rangeText(field));
        }
        const double number = value.get<double>();
        if ((field.min && number < *field.min) || (field.max && number > *field.max) || !std::isfinite(number)) {
            return core::msg("plugin.numberValue", "ожидалось число{0}, а не {1}", rangeText(field),
                             numberText(number));
        }
        return {};
    }
    case PluginValueType::Bool:
        return value.is_boolean() ? std::string() : core::msg("data.expectedBool", "ожидалось true или false");
    case PluginValueType::Text:
        return value.is_string() ? std::string() : core::msg("data.expectedString", "ожидалась строка");
    case PluginValueType::StringKey:
        if (!value.is_string()) {
            return core::msg("plugin.stringKeyExpected", "ожидался текст или ключ строки \"str:…\"");
        }
        if (value.get<std::string>() == kStringKeyPrefix) {
            return core::msg("plugin.stringKeyEmpty", "пустой ключ строки");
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
        return core::msg("plugin.choiceValue", "ожидалось одно из значений: {0}", known);
    }
    case PluginValueType::Switch:
    case PluginValueType::Variable: {
        if (!value.is_number_integer() || value.get<long long>() < 1 || value.get<long long>() > kMaxGameId) {
            return field.type == PluginValueType::Switch
                       ? core::msg("plugin.switchValue", "ожидался ID переключателя от 1 до {0}", kMaxGameId)
                       : core::msg("plugin.variableValue", "ожидался ID переменной от 1 до {0}", kMaxGameId);
        }
        return {};
    }
    case PluginValueType::Record:
        if (!value.is_number_integer() || value.get<long long>() < 1 || value.get<long long>() > 1'000'000) {
            return core::msg("plugin.recordValue", "ожидался ID записи раздела «{0}» (целое от 1)",
                             std::string(pluginRecordKey(field.record)));
        }
        return {};
    case PluginValueType::File: {
        if (!value.is_string()) {
            return core::msg("plugin.fileExpected", "ожидался путь файла от корня проекта (пусто — без файла)");
        }
        const std::string path = value.get<std::string>();
        if (path.empty()) {
            return {};
        }
        if (path.find("..") != std::string::npos || path.front() == '/' || path.find('\\') != std::string::npos) {
            return core::msg("plugin.filePath", "путь файла — от корня проекта через «/»");
        }
        if (!field.folder.empty() && !path.starts_with(field.folder + "/")) {
            return core::msg("plugin.fileFolder", "файл — из папки «{0}»", field.folder);
        }
        return {};
    }
    case PluginValueType::Color:
        if (!value.is_string() || !parseHexColor(value.get<std::string>())) {
            return core::msg("animation.color", "цвет — \"#rrggbb\" или \"#rrggbbaa\"");
        }
        return {};
    }
    return core::msg("plugin.unknownValueType", "неизвестный тип");
}

std::string checkPluginArgs(const PluginCommandDef& command, const JsonDocument& args) {
    if (args.is_null()) {
        return {};
    }
    if (!args.is_object()) {
        return core::msg("plugin.argsObject", "аргументы — объект { \"id\": значение }");
    }
    for (const auto& [key, value] : args.items()) {
        const PluginField* field = command.arg(key);
        if (field == nullptr) {
            return core::msg("plugin.noArg", "аргумента {0} у команды нет", inQuotes(key));
        }
        if (std::string error = checkPluginValue(*field, value); !error.empty()) {
            return core::msg("plugin.argError", "аргумент {0}: {1}", inQuotes(field->title()), error);
        }
    }
    return {};
}

JsonDocument resolvePluginParams(const PluginDef& plugin, const JsonDocument& values,
                                 std::vector<std::string>* errors) {
    JsonDocument result = JsonDocument::object();
    const bool object = values.is_object();
    if (!object && !values.is_null() && errors != nullptr) {
        errors->push_back(core::msg("plugin.paramsObject", "параметры — объект { \"id\": значение }"));
    }
    for (const PluginField& field : plugin.params) {
        result[field.id] = field.defaultValue;
        if (!object || !values.contains(field.id)) {
            continue;
        }
        const JsonDocument& value = values[field.id];
        if (std::string error = checkPluginValue(field, value); !error.empty()) {
            if (errors != nullptr) {
                errors->push_back(core::msg("plugin.paramError", "параметр {0}: {1}", inQuotes(field.id), error));
            }
            continue;
        }
        result[field.id] = value;
    }
    if (object && errors != nullptr) {
        for (const auto& [key, value] : values.items()) {
            if (plugin.param(key) == nullptr) {
                errors->push_back(core::msg("plugin.noParam", "параметра {0} нет в манифесте плагина", inQuotes(key)));
            }
        }
    }
    return result;
}

std::string pluginCompatibility(const PluginDef& plugin, std::string_view engineVersion) {
    if (plugin.api > kPluginApiLevel) {
        return core::msg("plugin.apiNewer",
                         "плагин написан для API плагинов {0}, а движок знает до API {1} — нужен движок новее",
                         plugin.api, kPluginApiLevel);
    }
    if (plugin.api < kOldestPluginApiLevel) {
        return core::msg("plugin.apiOlder", "API плагинов {0} больше не поддерживается (самый старый — {1})",
                         plugin.api, kOldestPluginApiLevel);
    }
    if (!plugin.engine.any()) {
        const std::optional<Version> version = parseVersion(engineVersion);
        if (version && !plugin.engine.contains(*version)) {
            return core::msg("plugin.engineVersion", "нужна версия движка \"{0}\", а у движка — {1}",
                             plugin.engine.text, std::string(engineVersion));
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
                core::msg("plugin.noManifest", "нет манифеста plugins/{0}/plugin.json (или в нём ошибка)", entry.id)};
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
            return {
                PluginProblem::MissingDependency,
                core::msg("plugin.dependencyNotListed", "нужен плагин {0} — его нет в списке плагинов проекта", label)};
        }
        if (required == nullptr) {
            return {PluginProblem::MissingDependency,
                    core::msg("plugin.dependencyNoManifest", "нужен плагин {0} — нет его манифеста", label)};
        }
        if (!found->enabled) {
            return {PluginProblem::DisabledDependency,
                    core::msg("plugin.dependencyDisabled", "нужен плагин {0} — он выключен", label)};
        }
        if (!dependency.version.any()) {
            const std::optional<Version> version = parseVersion(required->version);
            if (!version || !dependency.version.contains(*version)) {
                return {PluginProblem::DependencyVersion,
                        core::msg("plugin.dependencyVersion", "нужен плагин {0} версии \"{1}\", а у него — {2}", label,
                                  dependency.version.text,
                                  required->version.empty() ? core::msg("plugin.noVersion", "версия не указана")
                                                            : required->version)};
            }
        }
        if (static_cast<std::size_t>(found - list.begin()) > index) {
            return {PluginProblem::DependencyOrder,
                    core::msg("plugin.dependencyOrder",
                              "нужен плагин {0}, а он загружается позже — переставьте его выше", label)};
        }
    }
    return {};
}

} // namespace rccfrg::data
