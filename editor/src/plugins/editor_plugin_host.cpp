#include <rccfrg/editor/editor_plugin_host.hpp>

#include <rccfrg/core/file.hpp>
#include <rccfrg/core/log.hpp>
#include <rccfrg/core/version.hpp>
#include <rccfrg/data/json_writer.hpp>
#include <rccfrg/editor/database_documents.hpp>
#include <rccfrg/editor/editor_plugin_api.hpp>
#include <rccfrg/editor/plugin_documents.hpp>

#include <algorithm>
#include <map>
#include <set>
#include <system_error>
#include <tuple>
#include <utility>

namespace rccfrg::editor {

namespace {

std::string dump(const JsonDocument& value) {
    return value.dump(-1, ' ', false, JsonDocument::error_handler_t::replace);
}

std::optional<JsonDocument> parse(std::string_view text, std::string& error) {
    return data::parseJsonDocument({reinterpret_cast<const std::uint8_t*>(text.data()), text.size()}, error);
}

std::filesystem::file_time_type stamp(const std::filesystem::path& path) {
    std::error_code ec;
    const auto time = std::filesystem::last_write_time(path, ec);
    return ec ? std::filesystem::file_time_type{} : time;
}

// Путь от корня без выхода наружу: относительный, через «/», без «..» и пустых частей.
bool safeRelative(std::string_view path) {
    if (path.empty() || path.front() == '/' || path.find('\\') != std::string_view::npos ||
        path.find(':') != std::string_view::npos || path.find("//") != std::string_view::npos) {
        return false;
    }
    std::size_t start = 0;
    while (start <= path.size()) {
        const std::size_t end = std::min(path.find('/', start), path.size());
        const std::string_view part = path.substr(start, end - start);
        if (part.empty() || part == "." || part == "..") {
            return false;
        }
        start = end + 1;
    }
    return true;
}

std::optional<data::PluginDef> readManifest(const EditorProject& project, std::string_view id, std::string& error) {
    const std::string path = project.paths().pluginDir(id) + "plugin.json";
    const std::optional<std::vector<std::uint8_t>> bytes = core::fileExists(path) ? core::readFile(path) : std::nullopt;
    if (!bytes) {
        error = "нет plugins/" + std::string(id) + "/plugin.json";
        return std::nullopt;
    }
    auto parsed = data::parsePlugin(*bytes, "plugins/" + std::string(id) + "/plugin.json");
    if (!parsed.ok()) {
        error = parsed.error;
        return std::nullopt;
    }
    return std::move(*parsed.value);
}

} // namespace

bool editorPluginWritablePath(std::string_view path, std::string_view projectFileName) {
    if (!safeRelative(path)) {
        return false;
    }
    if (path == projectFileName) {
        return true;
    }
    if (path.starts_with("data/") && path.ends_with(".json")) {
        return true;
    }
    constexpr std::string_view kSheets = "assets/characters/";
    return path.starts_with(kSheets) && path.ends_with(".meta.json") &&
           path.find('/', kSheets.size()) == std::string_view::npos;
}

// ---------------------------------------------------------------------------------------------

struct EditorPluginHost::Plugin {
    EditorPluginHost* host = nullptr;
    EditorPluginInfo info;
    std::optional<data::PluginDef> def;
    std::string paramsJson = "{}";
    std::unique_ptr<wasm::Instance> instance;
    std::string reply;  // ответ последней функции с данными (reply_read)
    std::string result; // результат обработчика (result_set)
    bool inCheck = false;
    bool userAction = false; // идёт обработчик пункта меню или формы — только тогда можно править
    std::optional<Transaction> edit;
    std::vector<gameplay::ProjectIssue> editBefore;
    std::filesystem::file_time_type manifestStamp{};
    std::filesystem::file_time_type moduleStamp{};
    std::uint64_t generation = 0; // растёт при каждом запуске — ответы старых форм не доходят

    [[nodiscard]] std::string name() const { return info.name.empty() ? info.id : info.name; }
};

namespace {

using Plugin = EditorPluginHost::Plugin;

Plugin& pluginOf(wasm::HostCall& call) {
    return *static_cast<Plugin*>(call.instance().userData());
}

// Ответ функции с данными: текст в reply, длина — результат.
void replyWith(wasm::HostCall& call, std::string text) {
    Plugin& plugin = pluginOf(call);
    plugin.reply = std::move(text);
    call.setI32(0, static_cast<std::int32_t>(plugin.reply.size()));
}

void replyError(wasm::HostCall& call, std::string text) {
    pluginOf(call).reply = std::move(text);
    call.setI32(0, kEditorReplyError);
}

void replyNone(wasm::HostCall& call) {
    pluginOf(call).reply.clear();
    call.setI32(0, kEditorReplyNone);
}

// Строковый аргумент; за границей памяти — ловушка (ошибка в коде плагина).
std::optional<std::string> stringArg(wasm::HostCall& call, std::size_t index) {
    std::optional<std::string> text = call.string(index);
    if (!text) {
        call.trap("аргумент — за границей памяти плагина");
    }
    return text;
}

} // namespace

// Реализации импортов "rccfrg" (по таблице editorPluginApi()).
struct HostApi {
    static EditorProject& project(wasm::HostCall& call) { return pluginOf(call).host->m_project; }

    static void replyRead(wasm::HostCall& call) {
        const std::string& reply = pluginOf(call).reply;
        if (!call.write(static_cast<std::uint32_t>(call.i32(0)),
                        {reinterpret_cast<const std::uint8_t*>(reply.data()), reply.size()})) {
            call.trap("reply_read: буфер — за границей памяти плагина");
        }
    }

    static void replySize(wasm::HostCall& call) {
        call.setI32(0, static_cast<std::int32_t>(pluginOf(call).reply.size()));
    }

    static void resultSet(wasm::HostCall& call) {
        if (std::optional<std::string> text = stringArg(call, 0)) {
            pluginOf(call).result = std::move(*text);
        }
    }

    static void log(wasm::HostCall& call) {
        const std::optional<std::string> text = stringArg(call, 1);
        if (!text) {
            return;
        }
        const std::string& id = pluginOf(call).info.id;
        switch (call.i32(0)) {
        case 2:
            RCCFRG_LOG_ERROR("plugin", "[%s] %s", id.c_str(), text->c_str());
            break;
        case 1:
            RCCFRG_LOG_WARN("plugin", "[%s] %s", id.c_str(), text->c_str());
            break;
        default:
            RCCFRG_LOG_INFO("plugin", "[%s] %s", id.c_str(), text->c_str());
            break;
        }
    }

    static void params(wasm::HostCall& call) { replyWith(call, pluginOf(call).paramsJson); }

    static void engineInfo(wasm::HostCall& call) {
        JsonDocument info = JsonDocument::object();
        info["api"] = data::kPluginApiLevel;
        info["version"] = core::versionString();
        replyWith(call, dump(info));
    }

    static void projectFiles(wasm::HostCall& call) {
        const std::optional<std::string> prefix = stringArg(call, 0);
        if (!prefix) {
            return;
        }
        JsonDocument list = JsonDocument::array();
        for (const std::string& path : project(call).jsonFiles()) {
            if (path.starts_with(*prefix) && !path.starts_with("plugins/")) {
                list.push_back(path);
            }
        }
        replyWith(call, dump(list));
    }

    static void projectRead(wasm::HostCall& call) {
        const std::optional<std::string> path = stringArg(call, 0);
        if (!path) {
            return;
        }
        EditorProject& owner = project(call);
        if (!safeRelative(*path) || (!path->ends_with(".json") && *path != owner.projectFileName())) {
            replyError(call, "\"" + *path + "\": читать можно только файлы JSON проекта (путь от корня)");
            return;
        }
        std::string error;
        const JsonDocument* document = owner.document(*path, &error);
        if (document == nullptr) {
            if (error.empty()) {
                replyNone(call);
            } else {
                replyError(call, error);
            }
            return;
        }
        replyWith(call, dump(*document));
    }

    static void projectMaps(wasm::HostCall& call) {
        EditorProject& owner = project(call);
        JsonDocument list = JsonDocument::array();
        for (const data::MapIndexEntry& entry : owner.mapIndex().maps) {
            JsonDocument map = JsonDocument::object();
            map["id"] = entry.id;
            map["file"] = entry.file;
            map["parent"] = entry.parent;
            map["path"] = owner.mapPath(entry.id);
            list.push_back(std::move(map));
        }
        replyWith(call, dump(list));
    }

    static const DbSectionDesc* section(wasm::HostCall& call, const std::string& id) {
        for (const DbSectionDesc& desc : databaseSections()) {
            if (desc.id == id) {
                return &desc;
            }
        }
        std::string known;
        for (const DbSectionDesc& desc : databaseSections()) {
            known += (known.empty() ? "" : ", ") + std::string(desc.id);
        }
        replyError(call, "нет раздела базы данных \"" + id + "\" (есть: " + known + ")");
        return nullptr;
    }

    static const JsonDocument* sectionDocument(wasm::HostCall& call, const DbSectionDesc& desc) {
        std::string error;
        const JsonDocument* document = project(call).document(sectionPath(desc.section), &error);
        if (document == nullptr) {
            replyError(call, error.empty() ? "нет файла " + sectionPath(desc.section) : error);
        }
        return document;
    }

    static void projectRecords(wasm::HostCall& call) {
        const std::optional<std::string> id = stringArg(call, 0);
        const DbSectionDesc* desc = id ? section(call, *id) : nullptr;
        const JsonDocument* document = desc != nullptr ? sectionDocument(call, *desc) : nullptr;
        if (document == nullptr) {
            return;
        }
        if (!desc->isList()) {
            replyWith(call, dump(*document)); // раздел из одного объекта (system, names)
            return;
        }
        const auto it = document->find(std::string(desc->listKey));
        replyWith(call, it != document->end() && it->is_array() ? dump(*it) : "[]");
    }

    static void projectRecord(wasm::HostCall& call) {
        const std::optional<std::string> id = stringArg(call, 0);
        const DbSectionDesc* desc = id ? section(call, *id) : nullptr;
        const JsonDocument* document = desc != nullptr ? sectionDocument(call, *desc) : nullptr;
        if (document == nullptr) {
            return;
        }
        const auto it = desc->isList() ? document->find(std::string(desc->listKey)) : document->end();
        if (it != document->end() && it->is_array()) {
            for (const JsonDocument& record : *it) {
                const auto recordId = record.find("id");
                if (recordId != record.end() && recordId->is_number_integer() && recordId->get<std::int64_t>() == call.i32(2)) {
                    replyWith(call, dump(record));
                    return;
                }
            }
        }
        replyNone(call);
    }

    static void projectText(wasm::HostCall& call) {
        if (const std::optional<std::string> key = stringArg(call, 0)) {
            replyWith(call, project(call).text(*key));
        }
    }

    static void projectIssues(wasm::HostCall& call) {
        JsonDocument list = JsonDocument::array();
        for (const gameplay::ProjectIssue& issue : project(call).issues()) {
            JsonDocument item = JsonDocument::object();
            item["file"] = issue.file;
            item["field"] = issue.field;
            item["message"] = issue.message;
            item["severity"] = issue.severity == gameplay::IssueSeverity::Warning ? "warning" : "error";
            list.push_back(std::move(item));
        }
        replyWith(call, dump(list));
    }

    static void editorSelection(wasm::HostCall& call) {
        const EditorPluginHost& host = *pluginOf(call).host;
        replyWith(call, dump(host.m_selection ? host.m_selection() : JsonDocument::object()));
    }

    static void addAction(wasm::HostCall& call, bool check) {
        const std::optional<std::string> id = stringArg(call, 0);
        const std::optional<std::string> label = id ? stringArg(call, 2) : std::nullopt;
        if (!label) {
            return;
        }
        Plugin& plugin = pluginOf(call);
        std::vector<EditorPluginAction>& list = check ? plugin.info.checks : plugin.info.menu;
        const auto same = std::find_if(list.begin(), list.end(), [&](const EditorPluginAction& a) { return a.id == *id; });
        EditorPluginAction action{*id, label->empty() ? *id : *label, call.i32(4)};
        if (same != list.end()) {
            *same = std::move(action);
        } else {
            list.push_back(std::move(action));
        }
    }
    static void checkAdd(wasm::HostCall& call) { addAction(call, true); }
    static void menuAdd(wasm::HostCall& call) { addAction(call, false); }

    // --- правка (решение 8) ---

    static void editBegin(wasm::HostCall& call) {
        const std::optional<std::string> label = stringArg(call, 0);
        if (!label) {
            return;
        }
        Plugin& plugin = pluginOf(call);
        if (plugin.inCheck) {
            replyError(call, "в проверке проект не правят");
            return;
        }
        if (!plugin.userAction) {
            replyError(call, "править можно только по действию пользователя — из пункта меню или ответа формы");
            return;
        }
        if (plugin.edit) {
            replyError(call, "правка уже начата (edit_end не вызван)");
            return;
        }
        EditorProject& owner = project(call);
        plugin.editBefore = owner.checkErrors();
        plugin.edit.emplace(owner, plugin.name() + ": " + (label->empty() ? std::string("правка") : *label),
                            std::vector<std::string>{});
        call.setI32(0, 0);
    }

    static bool editing(wasm::HostCall& call) {
        if (!pluginOf(call).edit) {
            replyError(call, "правка не начата (edit_begin)");
            return false;
        }
        return true;
    }

    static bool writable(wasm::HostCall& call, const std::string& path) {
        if (!editorPluginWritablePath(path, project(call).projectFileName())) {
            replyError(call, "\"" + path +
                                 "\": плагин редактора пишет только файлы данных — файл проекта, data/**/*.json, "
                                 "assets/characters/*.meta.json");
            return false;
        }
        return true;
    }

    static void editWrite(wasm::HostCall& call) {
        const std::optional<std::string> path = stringArg(call, 0);
        const std::optional<std::string> text = path ? stringArg(call, 2) : std::nullopt;
        if (!text || !editing(call) || !writable(call, *path)) {
            return;
        }
        std::string error;
        std::optional<JsonDocument> document = parse(*text, error);
        if (!document) {
            replyError(call, *path + ": не JSON — " + error);
            return;
        }
        pluginOf(call).edit->touch(*path);
        project(call).setDocument(*path, std::move(*document));
        call.setI32(0, 0);
    }

    static void editSetText(wasm::HostCall& call) {
        const std::optional<std::string> key = stringArg(call, 0);
        const std::optional<std::string> text = key ? stringArg(call, 2) : std::nullopt;
        if (!text || !editing(call)) {
            return;
        }
        if (!key->starts_with("str:") || key->size() <= 4) {
            replyError(call, "\"" + *key + "\": ключ строки — \"str:…\"");
            return;
        }
        EditorProject& owner = project(call);
        pluginOf(call).edit->touch(owner.stringsPath());
        owner.setText(*key, *text);
        call.setI32(0, 0);
    }

    static void editRemove(wasm::HostCall& call) {
        const std::optional<std::string> path = stringArg(call, 0);
        if (!path || !editing(call) || !writable(call, *path)) {
            return;
        }
        if (*path == project(call).projectFileName()) {
            replyError(call, "файл проекта удалить нельзя");
            return;
        }
        pluginOf(call).edit->touch(*path);
        project(call).setDocument(*path, std::nullopt);
        call.setI32(0, 0);
    }

    static void editEnd(wasm::HostCall& call) {
        if (!editing(call)) {
            return;
        }
        Plugin& plugin = pluginOf(call);
        Transaction edit = std::move(*plugin.edit);
        plugin.edit.reset();
        if (call.i32(0) == 0) {
            edit.cancel();
            call.setI32(0, 0);
            return;
        }
        // Новая ошибка движка — правка отменяется целиком (ошибки, что были до неё, не мешают).
        EditorProject& owner = project(call);
        std::multiset<std::tuple<std::string, std::string, std::string>> before;
        for (const gameplay::ProjectIssue& issue : plugin.editBefore) {
            before.emplace(issue.file, issue.field, issue.message);
        }
        for (const gameplay::ProjectIssue& issue : owner.checkErrors()) {
            const auto it = before.find({issue.file, issue.field, issue.message});
            if (it != before.end()) {
                before.erase(it);
                continue;
            }
            edit.cancel();
            JsonDocument error = JsonDocument::object();
            error["message"] = issue.message;
            error["file"] = issue.file;
            error["field"] = issue.field;
            replyError(call, dump(error));
            RCCFRG_LOG_WARN("plugin", "[%s] правка отклонена: %s", plugin.info.id.c_str(), issue.message.c_str());
            return;
        }
        edit.commit(plugin.host->m_history);
        call.setI32(0, 0);
    }

    // --- интерфейс ---

    static void uiForm(wasm::HostCall& call) {
        const std::optional<std::string> title = stringArg(call, 0);
        const std::optional<std::string> fields = title ? stringArg(call, 2) : std::nullopt;
        const std::optional<std::string> values = fields ? stringArg(call, 4) : std::nullopt;
        if (!values) {
            return;
        }
        Plugin& plugin = pluginOf(call);
        // Поля формы — в формате параметров манифеста: разбирает тот же разборщик.
        const std::string manifest = R"({"format":"rccfrg.plugin","version":2,"id":"form","api":)" +
                                     std::to_string(data::kPluginApiLevel) + R"(,"params":)" +
                                     (fields->empty() ? std::string("[]") : *fields) + "}";
        auto parsed = data::parsePlugin({reinterpret_cast<const std::uint8_t*>(manifest.data()), manifest.size()},
                                        "форма");
        if (!parsed.ok()) {
            std::string error = parsed.error;
            for (std::size_t at = error.find("params["); at != std::string::npos; at = error.find("params[", at)) {
                error.replace(at, 6, "fields");
            }
            replyError(call, "поля формы: " + error);
            return;
        }
        std::string error;
        const std::optional<JsonDocument> given = values->empty() ? std::optional<JsonDocument>(JsonDocument::object()) : parse(*values, error);
        if (!given || !given->is_object()) {
            replyError(call, "значения формы — объект JSON" + (error.empty() ? std::string() : ": " + error));
            return;
        }
        EditorPluginHost& host = *plugin.host;
        EditorPluginForm form;
        form.id = host.m_nextForm++;
        form.plugin = plugin.info.id;
        form.pluginName = plugin.name();
        form.title = *title;
        form.values = data::resolvePluginParams(*parsed.value, *given);
        form.fields = std::move(parsed.value->params);
        host.m_pendingForms.push_back({form.id, {plugin.info.id, call.i32(6), plugin.generation}});
        host.m_newForms.push_back(std::move(form));
        call.setI32(0, 0);
    }

    static void uiMessage(wasm::HostCall& call) {
        if (const std::optional<std::string> text = stringArg(call, 0)) {
            Plugin& plugin = pluginOf(call);
            plugin.host->m_messages.push_back({plugin.info.id, plugin.name(), *text});
        }
    }

    static void uiStatus(wasm::HostCall& call) {
        if (const std::optional<std::string> text = stringArg(call, 0)) {
            Plugin& plugin = pluginOf(call);
            if (text->empty()) {
                plugin.host->m_status.reset();
            } else {
                plugin.host->m_status = EditorPluginNotice{plugin.info.id, plugin.name(), *text};
            }
        }
    }
};

namespace {

using Implementation = void (*)(wasm::HostCall&);

const std::map<std::string_view, Implementation>& implementations() {
    static const std::map<std::string_view, Implementation> table = {
        {"reply_read", HostApi::replyRead},
        {"reply_size", HostApi::replySize},
        {"result_set", HostApi::resultSet},
        {"log", HostApi::log},
        {"params", HostApi::params},
        {"engine_info", HostApi::engineInfo},
        {"project_files", HostApi::projectFiles},
        {"project_read", HostApi::projectRead},
        {"project_maps", HostApi::projectMaps},
        {"project_records", HostApi::projectRecords},
        {"project_record", HostApi::projectRecord},
        {"project_text", HostApi::projectText},
        {"project_issues", HostApi::projectIssues},
        {"editor_selection", HostApi::editorSelection},
        {"check_add", HostApi::checkAdd},
        {"edit_begin", HostApi::editBegin},
        {"edit_write", HostApi::editWrite},
        {"edit_set_text", HostApi::editSetText},
        {"edit_remove", HostApi::editRemove},
        {"edit_end", HostApi::editEnd},
        {"menu_add", HostApi::menuAdd},
        {"ui_form", HostApi::uiForm},
        {"ui_message", HostApi::uiMessage},
        {"ui_status", HostApi::uiStatus},
    };
    return table;
}

// Импорты по таблице API: функция хоста на каждую строку.
const std::map<std::string_view, wasm::HostImport>& hostImports() {
    static const std::map<std::string_view, wasm::HostImport> imports = [] {
        std::map<std::string_view, wasm::HostImport> result;
        for (const EditorPluginApiEntry& entry : editorPluginApi()) {
            const auto it = implementations().find(entry.name);
            if (it != implementations().end()) {
                result.emplace(entry.name, wasm::HostImport{entry.type(), it->second});
            }
        }
        return result;
    }();
    return imports;
}

} // namespace

// ---------------------------------------------------------------------------------------------

EditorPluginHost::EditorPluginHost(EditorProject& project, History& history, wasm::Limits limits)
    : m_project(project), m_history(history), m_runtime(std::make_unique<wasm::Runtime>(limits)) {}

EditorPluginHost::~EditorPluginHost() {
    stop();
}

std::string EditorPluginHost::listSignature() {
    std::string signature;
    const JsonDocument* document = m_project.document(m_project.projectFileName());
    if (document == nullptr) {
        return signature;
    }
    for (const PluginEntry& entry : pluginEntries(*document)) {
        signature += entry.id + (entry.enabled ? "+" : "-") + dump(entry.params) + "\n";
    }
    return signature;
}

void EditorPluginHost::start() {
    stop();
    m_started = true;
    m_signature = listSignature();
    const JsonDocument* document = m_project.document(m_project.projectFileName());
    if (document == nullptr) {
        return;
    }
    const std::vector<PluginEntry> entries = pluginEntries(*document);
    const std::vector<data::ProjectPlugin> list = projectPlugins(entries);
    std::map<std::string, std::optional<data::PluginDef>, std::less<>> manifests;
    std::map<std::string, std::string, std::less<>> errors;
    for (const PluginEntry& entry : entries) {
        std::string error;
        manifests[entry.id] = readManifest(m_project, entry.id, error);
        errors[entry.id] = error;
    }
    const data::PluginManifests lookup = [&](std::string_view id) -> const data::PluginDef* {
        const auto it = manifests.find(id);
        return it != manifests.end() && it->second ? &*it->second : nullptr;
    };
    for (std::size_t i = 0; i < entries.size(); ++i) {
        const PluginEntry& entry = entries[i];
        const std::optional<data::PluginDef>& def = manifests[entry.id];
        if (!def || def->kind != data::PluginKind::Editor) {
            continue; // плагин игры (или манифест не разобран — тогда не видно, чей он)
        }
        auto plugin = std::make_unique<Plugin>();
        plugin->host = this;
        plugin->info.id = entry.id;
        plugin->info.name = def->name;
        plugin->def = def;
        std::vector<std::string> paramErrors;
        plugin->paramsJson = dump(data::resolvePluginParams(*def, entry.params, &paramErrors));
        const std::filesystem::path dir = m_project.paths().pluginDir(entry.id);
        plugin->manifestStamp = stamp(dir / "plugin.json");
        plugin->moduleStamp = stamp(dir / def->main);
        if (!entry.enabled) {
            plugin->info.state = EditorPluginState::Disabled;
        } else if (const data::PluginListProblem problem = data::pluginListProblem(list, i, lookup, core::versionString());
                   problem.kind != data::PluginProblem::None) {
            plugin->info.state = EditorPluginState::Problem;
            plugin->info.error = problem.message;
        } else {
            load(*plugin);
        }
        m_plugins.push_back(std::move(plugin));
    }
    m_infos.clear();
    for (const auto& plugin : m_plugins) {
        m_infos.push_back(plugin->info);
    }
}

void EditorPluginHost::stop() {
    for (auto& plugin : m_plugins) {
        if (plugin->edit) {
            plugin->edit->cancel();
        }
    }
    m_plugins.clear();
    m_infos.clear();
    m_pendingForms.clear();
    m_newForms.clear();
    m_status.reset();
    m_started = false;
}

EditorPluginHost::Plugin* EditorPluginHost::find(std::string_view id) {
    const auto it = std::find_if(m_plugins.begin(), m_plugins.end(), [&](const auto& p) { return p->info.id == id; });
    return it != m_plugins.end() ? it->get() : nullptr;
}

const EditorPluginInfo* EditorPluginHost::plugin(std::string_view id) const {
    const auto it = std::find_if(m_infos.begin(), m_infos.end(), [&](const EditorPluginInfo& p) { return p.id == id; });
    return it != m_infos.end() ? &*it : nullptr;
}

void EditorPluginHost::syncInfo(const Plugin& plugin) {
    for (EditorPluginInfo& info : m_infos) {
        if (info.id == plugin.info.id) {
            info = plugin.info;
            return;
        }
    }
    m_infos.push_back(plugin.info);
}

void EditorPluginHost::load(Plugin& plugin) {
    plugin.instance.reset();
    plugin.info.menu.clear();
    plugin.info.checks.clear();
    plugin.info.error.clear();
    ++plugin.generation;
    const data::PluginDef& def = *plugin.def;
    const std::string relative = "plugins/" + plugin.info.id + "/" + def.main;
    const std::string modulePath = m_project.paths().resolve(relative);
    const std::optional<std::vector<std::uint8_t>> module =
        core::fileExists(modulePath) ? core::readFile(modulePath) : std::nullopt;
    if (!module) {
        plugin.info.state = EditorPluginState::NotBuilt;
        plugin.info.error = "нет модуля " + relative + " — плагин не собран (кнопка «Собрать» в панели «Плагины»)";
        return;
    }
    // Импорты — по таблице API на уровне плагина и с его разрешениями (решение 3).
    const wasm::ImportResolver resolver = [&def](std::string_view moduleName, std::string_view name,
                                                 const wasm::FuncType&) -> wasm::ResolvedImport {
        if (moduleName != kEditorPluginModule) {
            return {nullptr, "импорт из модуля \"" + std::string(moduleName) + "\": плагину редактора дают только \"rccfrg\""};
        }
        const EditorPluginApiEntry* entry = findEditorPluginApi(name);
        if (entry == nullptr || (entry->until != 0 && entry->until <= data::kPluginApiLevel)) {
            return {nullptr, "нет функции rccfrg." + std::string(name) + " (заголовки SDK другой версии?)"};
        }
        if (!entry->availableAt(def.api)) {
            if (entry->since > def.api) {
                return {nullptr, "функция " + std::string(name) + " — с API " + std::to_string(entry->since) +
                                     ", а плагин написан для API " + std::to_string(def.api) +
                                     " (поднимите \"api\" в plugin.json)"};
            }
            return {nullptr, "функции " + std::string(name) + " на уровне API " + std::to_string(def.api) + " уже нет"};
        }
        if (!entry->permission.empty() && !def.allows(entry->permission)) {
            return {nullptr, "функция " + std::string(name) + " требует разрешения \"" + std::string(entry->permission) +
                                 "\" (\"permissions\" в plugin.json)"};
        }
        const auto it = hostImports().find(entry->name);
        return {it != hostImports().end() ? &it->second : nullptr, "функция " + std::string(name) + " не реализована"};
    };
    const std::string id = plugin.info.id;
    const wasm::OutputSink output = [id](bool error, std::string_view line) {
        const std::string text(line);
        if (error) {
            RCCFRG_LOG_WARN("plugin", "[%s] %s", id.c_str(), text.c_str());
        } else {
            RCCFRG_LOG_INFO("plugin", "[%s] %s", id.c_str(), text.c_str());
        }
    };
    std::string error;
    plugin.instance = m_runtime->instantiate(*module, resolver, output, &plugin, error);
    if (!plugin.instance) {
        stopPlugin(plugin, relative + ": " + error);
        return;
    }
    for (std::string_view name : {std::string_view("rccfrg_start"), std::string_view("rccfrg_invoke")}) {
        if (!plugin.instance->hasExport(name)) {
            stopPlugin(plugin, relative + ": нет экспорта " + std::string(name) + " (плагин собран без SDK?)");
            return;
        }
    }
    plugin.info.state = EditorPluginState::Running;
    if (!plugin.instance->call("rccfrg_start", {}, nullptr, error)) {
        stopPlugin(plugin, "rccfrg_start: " + error);
        return;
    }
    if (plugin.edit) {
        plugin.edit->cancel();
        plugin.edit.reset();
    }
    RCCFRG_LOG_INFO("plugin", "Плагин редактора %s загружен: пунктов меню %zu, проверок %zu", id.c_str(),
                    plugin.info.menu.size(), plugin.info.checks.size());
}

void EditorPluginHost::stopPlugin(Plugin& plugin, const std::string& error) {
    if (plugin.edit) {
        plugin.edit->cancel(); // правка не закончена — её не было
        plugin.edit.reset();
    }
    plugin.instance.reset();
    plugin.inCheck = false;
    plugin.info.state = EditorPluginState::Error;
    plugin.info.error = error;
    RCCFRG_LOG_ERROR("plugin", "Плагин редактора %s остановлен: %s", plugin.info.id.c_str(), error.c_str());
}

bool EditorPluginHost::invoke(Plugin& plugin, std::int32_t handler, const std::string& argument) {
    if (plugin.info.state != EditorPluginState::Running || !plugin.instance) {
        return false;
    }
    plugin.reply = argument;
    plugin.result.clear();
    std::string error;
    const std::int32_t args[] = {handler, static_cast<std::int32_t>(argument.size())};
    const bool ok = plugin.instance->call("rccfrg_invoke", args, nullptr, error);
    if (!ok) {
        stopPlugin(plugin, error);
    } else if (plugin.edit) {
        plugin.edit->cancel();
        plugin.edit.reset();
        RCCFRG_LOG_WARN("plugin", "[%s] правка не закончена (edit_end) — отменена", plugin.info.id.c_str());
    }
    syncInfo(plugin);
    return ok;
}

void EditorPluginHost::restart(std::string_view id) {
    if (!m_started) {
        return;
    }
    if (Plugin* plugin = find(id)) {
        // Манифест и параметры могли измениться — читаются заново.
        std::string error;
        std::optional<data::PluginDef> def = readManifest(m_project, id, error);
        if (!def) {
            plugin->info.state = EditorPluginState::Problem;
            plugin->info.error = error;
            plugin->instance.reset();
            syncInfo(*plugin);
            return;
        }
        plugin->def = std::move(def);
        plugin->info.name = plugin->def->name;
        if (const JsonDocument* document = m_project.document(m_project.projectFileName())) {
            for (const PluginEntry& entry : pluginEntries(*document)) {
                if (entry.id == id) {
                    plugin->paramsJson = dump(data::resolvePluginParams(*plugin->def, entry.params));
                }
            }
        }
        const std::filesystem::path dir = m_project.paths().pluginDir(id);
        plugin->manifestStamp = stamp(dir / "plugin.json");
        plugin->moduleStamp = stamp(dir / plugin->def->main);
        if (plugin->info.state != EditorPluginState::Disabled) {
            load(*plugin);
        }
        syncInfo(*plugin);
    }
}

bool EditorPluginHost::poll(std::chrono::milliseconds interval) {
    if (!m_started) {
        return false;
    }
    const auto now = std::chrono::steady_clock::now();
    if (now - m_lastPoll < interval) {
        return false;
    }
    m_lastPoll = now;
    if (listSignature() != m_signature) {
        start(); // включение, порядок или параметры плагинов изменились
        return true;
    }
    bool restarted = false;
    for (const auto& plugin : m_plugins) {
        if (!plugin->def || plugin->info.state == EditorPluginState::Disabled) {
            continue;
        }
        const std::filesystem::path dir = m_project.paths().pluginDir(plugin->info.id);
        if (stamp(dir / "plugin.json") != plugin->manifestStamp || stamp(dir / plugin->def->main) != plugin->moduleStamp) {
            RCCFRG_LOG_INFO("plugin", "Плагин редактора %s изменился на диске — перезапуск", plugin->info.id.c_str());
            restart(plugin->info.id);
            restarted = true;
        }
    }
    return restarted;
}

bool EditorPluginHost::runMenuItem(std::string_view pluginId, std::string_view item, std::string* error) {
    Plugin* plugin = find(pluginId);
    if (plugin == nullptr || plugin->info.state != EditorPluginState::Running) {
        if (error != nullptr) {
            *error = plugin == nullptr ? "нет плагина редактора " + std::string(pluginId)
                                       : "плагин " + std::string(pluginId) + " не работает: " + plugin->info.error;
        }
        return false;
    }
    const auto action = std::find_if(plugin->info.menu.begin(), plugin->info.menu.end(),
                                     [&](const EditorPluginAction& a) { return a.id == item; });
    if (action == plugin->info.menu.end()) {
        if (error != nullptr) {
            *error = "у плагина " + std::string(pluginId) + " нет пункта " + std::string(item);
        }
        return false;
    }
    const std::int32_t handler = action->handler;
    plugin->userAction = true;
    const bool ok = invoke(*plugin, handler, "{}");
    plugin->userAction = false;
    if (!ok) {
        if (error != nullptr) {
            *error = plugin->info.error;
        }
        return false;
    }
    return true;
}

std::vector<EditorPluginForm> EditorPluginHost::takeForms() {
    return std::exchange(m_newForms, {});
}

void EditorPluginHost::answerForm(std::uint64_t id, const std::optional<JsonDocument>& values) {
    const auto it = std::find_if(m_pendingForms.begin(), m_pendingForms.end(), [&](const auto& p) { return p.first == id; });
    if (it == m_pendingForms.end()) {
        return;
    }
    const PendingForm pending = it->second;
    m_pendingForms.erase(it);
    Plugin* plugin = find(pending.plugin);
    if (plugin == nullptr || plugin->generation != pending.generation) {
        return; // плагин перезапущен — форма прежнего запуска
    }
    plugin->userAction = true;
    invoke(*plugin, pending.handler, values ? dump(*values) : std::string("null"));
    plugin->userAction = false;
}

std::vector<EditorPluginNotice> EditorPluginHost::takeMessages() {
    return std::exchange(m_messages, {});
}

std::vector<gameplay::ProjectIssue> EditorPluginHost::runChecks() {
    std::vector<gameplay::ProjectIssue> warnings;
    for (const auto& owned : m_plugins) {
        Plugin& plugin = *owned;
        const std::vector<EditorPluginAction> checks = plugin.info.checks;
        for (const EditorPluginAction& check : checks) {
            if (plugin.info.state != EditorPluginState::Running) {
                break;
            }
            plugin.inCheck = true;
            const bool ok = invoke(plugin, check.handler, "{}");
            plugin.inCheck = false;
            if (!ok || plugin.result.empty()) {
                continue;
            }
            std::string error;
            const std::optional<JsonDocument> list = parse(plugin.result, error);
            if (!list || !list->is_array()) {
                RCCFRG_LOG_WARN("plugin", "[%s] проверка %s: результат — не массив JSON", plugin.info.id.c_str(),
                                check.id.c_str());
                continue;
            }
            for (const JsonDocument& item : *list) {
                if (!item.is_object()) {
                    continue;
                }
                const auto text = [&](const char* key) {
                    const auto it = item.find(key);
                    return it != item.end() && it->is_string() ? it->get<std::string>() : std::string();
                };
                gameplay::ProjectIssue issue;
                issue.file = text("file");
                issue.field = text("field");
                issue.severity = gameplay::IssueSeverity::Warning;
                // Как у разборщика: «файл: поле «…»: что не так» — «Проверка» показывает место отдельно.
                issue.message = issue.file + (issue.field.empty() ? "" : ": поле «" + issue.field + "»") + ": " +
                                plugin.name() + ": " + text("message");
                warnings.push_back(std::move(issue));
            }
        }
    }
    return warnings;
}

} // namespace rccfrg::editor
