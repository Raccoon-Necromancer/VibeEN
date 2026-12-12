#include <rccfrg/editor/plugin_documents.hpp>

#include <rccfrg/core/message.hpp>

#include <rccfrg/core/file.hpp>
#include <rccfrg/data/json_writer.hpp>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <sstream>

namespace rccfrg::editor {

namespace {

std::string readText(const std::filesystem::path& path, std::string& error) {
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        error = core::msg("data.readFailed", "{0}: не удалось прочитать файл", core::utf8Path(path));
        return {};
    }
    std::ostringstream text;
    text << file.rdbuf();
    return text.str();
}

void replaceAll(std::string& text, std::string_view from, std::string_view to) {
    for (std::size_t at = text.find(from); at != std::string::npos; at = text.find(from, at + to.size())) {
        text.replace(at, from.size(), to);
    }
}

// Строка для подстановки внутрь строки JSON или JS ("…"): кавычки и обратная косая черта.
std::string escaped(std::string_view text) {
    std::string result;
    for (const char c : text) {
        if (c == '"' || c == '\\') {
            result += '\\';
        }
        result += c;
    }
    return result;
}

std::string numberText(const JsonDocument& value) {
    if (value.is_number_integer()) {
        return std::to_string(value.get<long long>());
    }
    if (value.is_number()) {
        std::string text = data::writeJsonLine(value);
        return text;
    }
    return data::writeJsonLine(value);
}

} // namespace

std::vector<PluginEntry> pluginEntries(const JsonDocument& project) {
    std::vector<PluginEntry> entries;
    const JsonDocument* list = fieldOf(project, "plugins");
    if (list == nullptr || !list->is_array()) {
        return entries;
    }
    for (const JsonDocument& item : *list) {
        PluginEntry entry;
        if (item.is_string()) {
            entry.id = item.get<std::string>();
        } else if (item.is_object()) {
            entry.id = stringOr(item, "id");
            entry.enabled = boolOr(item, "enabled", true);
            if (const JsonDocument* params = fieldOf(item, "params"); params != nullptr && params->is_object()) {
                entry.params = *params;
            }
        } else {
            continue;
        }
        if (!entry.id.empty()) {
            entries.push_back(std::move(entry));
        }
    }
    return entries;
}

void writePluginEntries(JsonDocument& project, const std::vector<PluginEntry>& entries) {
    JsonDocument list = JsonDocument::array();
    for (const PluginEntry& entry : entries) {
        if (!entry.listed) {
            continue;
        }
        const bool params = entry.params.is_object() && !entry.params.empty();
        if (entry.enabled && !params) {
            list.push_back(entry.id);
            continue;
        }
        JsonDocument object = JsonDocument::object();
        object["id"] = entry.id;
        if (!entry.enabled) {
            object["enabled"] = false;
        }
        if (params) {
            object["params"] = entry.params;
        }
        list.push_back(std::move(object));
    }
    if (list.empty()) {
        project.erase("plugins");
    } else {
        project["plugins"] = std::move(list);
    }
}

std::vector<std::string> pluginFolders(const std::filesystem::path& projectRoot) {
    std::vector<std::string> folders;
    std::error_code ec;
    const std::filesystem::path dir = projectRoot / "plugins";
    for (auto it = std::filesystem::directory_iterator(dir, ec); !ec && it != std::filesystem::directory_iterator();
         it.increment(ec)) {
        const std::string id = core::utf8Path(it->path().filename());
        if (it->is_directory() && data::validPluginId(id) && std::filesystem::exists(it->path() / "plugin.json")) {
            folders.push_back(id);
        }
    }
    std::sort(folders.begin(), folders.end());
    return folders;
}

std::vector<PluginEntry> pluginPanelEntries(const JsonDocument& project, const std::vector<std::string>& folders) {
    std::vector<PluginEntry> entries = pluginEntries(project);
    for (const std::string& id : folders) {
        if (std::none_of(entries.begin(), entries.end(), [&](const PluginEntry& entry) { return entry.id == id; })) {
            entries.push_back({id, false, JsonDocument::object(), false});
        }
    }
    return entries;
}

void setPluginEnabled(std::vector<PluginEntry>& entries, std::size_t index, bool enabled) {
    if (index >= entries.size()) {
        return;
    }
    PluginEntry& entry = entries[index];
    entry.enabled = enabled;
    if (enabled && !entry.listed) {
        // Плагин папки встаёт после последнего из списка проекта.
        PluginEntry moved = std::move(entry);
        moved.listed = true;
        entries.erase(entries.begin() + static_cast<std::ptrdiff_t>(index));
        const auto end = std::find_if(entries.begin(), entries.end(), [](const PluginEntry& e) { return !e.listed; });
        entries.insert(end, std::move(moved));
    }
}

void movePluginEntry(std::vector<PluginEntry>& entries, std::size_t from, std::size_t to) {
    if (from >= entries.size() || to >= entries.size() || from == to) {
        return;
    }
    PluginEntry moved = std::move(entries[from]);
    entries.erase(entries.begin() + static_cast<std::ptrdiff_t>(from));
    moved.listed = true; // переставленный — в списке проекта
    entries.insert(entries.begin() + static_cast<std::ptrdiff_t>(to), std::move(moved));
    // Всё выше плагина из списка — тоже в списке (порядок загрузки).
    bool listed = false;
    for (std::size_t i = entries.size(); i-- > 0;) {
        listed = listed || entries[i].listed;
        entries[i].listed = entries[i].listed || listed;
    }
}

bool fixPluginOrder(std::vector<PluginEntry>& entries, const data::PluginManifests& manifests) {
    std::vector<PluginEntry> remaining = std::move(entries);
    std::vector<PluginEntry> ordered;
    // Плагин можно ставить, когда ни одна его зависимость не ждёт в remaining.
    const auto ready = [&](const PluginEntry& entry) {
        const data::PluginDef* plugin = manifests(entry.id);
        if (plugin == nullptr) {
            return true;
        }
        return std::none_of(
            plugin->dependencies.begin(), plugin->dependencies.end(), [&](const data::PluginDependency& d) {
                return std::any_of(remaining.begin(), remaining.end(),
                                   [&](const PluginEntry& other) { return other.id == d.id && &other != &entry; });
            });
    };
    bool changed = false;
    while (!remaining.empty()) {
        auto next = std::find_if(remaining.begin(), remaining.end(), ready);
        if (next == remaining.end()) {
            next = remaining.begin(); // цикл зависимостей — как есть
        }
        changed = changed || next != remaining.begin();
        ordered.push_back(std::move(*next));
        remaining.erase(next);
    }
    // Порядок списка проекта: плагин из списка, ставший ниже папки, тянет её в список.
    bool listed = false;
    for (std::size_t i = ordered.size(); i-- > 0;) {
        listed = listed || ordered[i].listed;
        ordered[i].listed = ordered[i].listed || listed;
    }
    entries = std::move(ordered);
    return changed;
}

void setPluginParam(PluginEntry& entry, const data::PluginField& field, const JsonDocument& value) {
    if (!entry.params.is_object()) {
        entry.params = JsonDocument::object();
    }
    if (value == field.defaultValue) {
        entry.params.erase(field.id);
    } else {
        entry.params[field.id] = value;
    }
}

std::vector<data::ProjectPlugin> projectPlugins(const std::vector<PluginEntry>& entries) {
    std::vector<data::ProjectPlugin> list;
    for (const PluginEntry& entry : entries) {
        if (entry.listed) {
            list.push_back({entry.id, entry.enabled, entry.params.dump()});
        }
    }
    return list;
}

std::vector<PluginCommandItem> pluginPalette(const std::vector<data::ProjectPlugin>& plugins,
                                             const data::PluginManifests& manifests) {
    std::vector<PluginCommandItem> items;
    for (const data::ProjectPlugin& entry : plugins) {
        const data::PluginDef* plugin = entry.enabled ? manifests(entry.id) : nullptr;
        if (plugin == nullptr) {
            continue;
        }
        for (const data::PluginCommandDef& command : plugin->commands) {
            items.push_back({plugin, &command});
        }
    }
    return items;
}

JsonDocument newPluginCommand(const data::PluginCommandDef& command) {
    JsonDocument result = JsonDocument::object();
    result["cmd"] = "plugin";
    result["id"] = command.id;
    if (!command.args.empty()) {
        JsonDocument args = JsonDocument::object();
        for (const data::PluginField& field : command.args) {
            args[field.id] = field.defaultValue;
        }
        result["args"] = std::move(args);
    }
    return result;
}

std::string pluginValueText(const data::PluginField& field, const JsonDocument& value,
                            const PluginValueName& recordName) {
    switch (field.type) {
    case data::PluginValueType::Int:
    case data::PluginValueType::Number:
        return numberText(value);
    case data::PluginValueType::Bool:
        return value.is_boolean() && value.get<bool>() ? core::msg("plugins.yes", "да")
                                                       : core::msg("plugins.no", "нет");
    case data::PluginValueType::Choice:
        for (const data::PluginChoice& choice : field.values) {
            if (value.is_string() && value.get<std::string>() == choice.value) {
                return choice.label.empty() ? choice.value : choice.label;
            }
        }
        return value.is_string() ? value.get<std::string>() : data::writeJsonLine(value);
    case data::PluginValueType::Text:
    case data::PluginValueType::StringKey:
    case data::PluginValueType::Switch:
    case data::PluginValueType::Variable:
    case data::PluginValueType::Record:
        if (recordName) {
            return recordName(field, value);
        }
        if (value.is_string()) {
            return value.get<std::string>();
        }
        return "#" + numberText(value);
    case data::PluginValueType::File: {
        const std::string path = value.is_string() ? value.get<std::string>() : std::string();
        if (path.empty()) {
            return "—";
        }
        const std::size_t slash = path.find_last_of('/');
        return slash == std::string::npos ? path : path.substr(slash + 1);
    }
    case data::PluginValueType::Color:
        return value.is_string() ? value.get<std::string>() : data::writeJsonLine(value);
    }
    return data::writeJsonLine(value);
}

std::string pluginCommandSummary(const data::PluginDef& plugin, const data::PluginCommandDef& command,
                                 const JsonDocument& args, const PluginValueName& recordName) {
    std::string text = (plugin.name.empty() ? plugin.id : plugin.name) + ": " + command.label;
    std::string details;
    for (const data::PluginField& field : command.args) {
        const JsonDocument* value = args.is_object() ? fieldOf(args, field.id) : nullptr;
        details += (details.empty() ? "" : ", ") + field.title() + ": " +
                   pluginValueText(field, value != nullptr ? *value : field.defaultValue, recordName);
    }
    if (!details.empty()) {
        text += " · " + details;
    }
    return text;
}

std::string newPluginIdProblem(std::string_view id, const std::vector<std::string>& folders) {
    if (id.empty()) {
        return core::msg("plugins.enterId", "введите ID");
    }
    if (id == "script") {
        return core::msg("plugins.scriptId", "ID «script» занят: так называется код команды «Скрипт»");
    }
    if (!data::validPluginId(id)) {
        return core::msg("plugins.idChars",
                         "ID — латинские буквы, цифры, «-» и «_» (это имя папки и начало ID команд)");
    }
    if (std::find(folders.begin(), folders.end(), id) != folders.end()) {
        return core::msg("plugins.folderExists", "папка plugins/{0} уже есть", std::string(id));
    }
    return {};
}

std::vector<NewPluginFile> newPluginFiles(const std::filesystem::path& templateDir,
                                          const std::filesystem::path& localizedDir,
                                          const std::filesystem::path& dtsPath, std::string_view id,
                                          std::string_view name, std::string_view author, std::string& error) {
    std::vector<NewPluginFile> files;
    const std::string dir = "plugins/" + std::string(id) + "/";
    for (const char* file : {"plugin.json", "main.js", "jsconfig.json"}) {
        std::error_code ec;
        const std::filesystem::path source =
            !localizedDir.empty() && std::filesystem::is_regular_file(localizedDir / file, ec) ? localizedDir / file
                                                                                               : templateDir / file;
        std::string text = readText(source, error);
        if (!error.empty()) {
            return {};
        }
        replaceAll(text, "{{id}}", escaped(id));
        replaceAll(text, "{{name}}", escaped(name));
        replaceAll(text, "{{author}}", escaped(author));
        const std::string path = dir + file;
        if (std::string_view(file).ends_with(".json")) {
            // JSON — в том виде, в каком его записывает сохранение проекта.
            std::string parseError;
            const std::optional<JsonDocument> document =
                data::parseJsonDocument({reinterpret_cast<const std::uint8_t*>(text.data()), text.size()}, parseError);
            if (!document) {
                error = core::utf8Path(source) + ": " + parseError;
                return {};
            }
            text = data::writeJson(*document, data::jsonStyleForPath(path));
        }
        files.push_back({path, std::move(text)});
    }
    std::string dts = readText(dtsPath, error);
    if (!error.empty()) {
        return {};
    }
    files.push_back({dir + "rccfrg.d.ts", std::move(dts)});
    // Пример шейдера (M13e): фильтр кадра из манифеста шаблона.
    {
        const char* file = "shaders/example.frag";
        std::error_code ec;
        const std::filesystem::path source =
            !localizedDir.empty() && std::filesystem::is_regular_file(localizedDir / file, ec) ? localizedDir / file
                                                                                               : templateDir / file;
        std::string text = readText(source, error);
        if (!error.empty()) {
            return {};
        }
        replaceAll(text, "{{id}}", std::string(id));
        replaceAll(text, "{{name}}", std::string(name));
        files.push_back({dir + file, std::move(text)});
    }
    return files;
}

} // namespace rccfrg::editor
