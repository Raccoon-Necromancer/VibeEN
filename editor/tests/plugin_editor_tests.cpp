// Плагины в редакторе (план M6c): список проекта — включение, порядок, параметры, «Исправить порядок»;
// команды плагинов для палитры и их строки; новый плагин из шаблона редактора.

#include <rccfrg/editor/plugin_documents.hpp>

#include <rccfrg/data/plugin.hpp>

#include <doctest/doctest.h>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <string>

using namespace rccfrg;
using namespace rccfrg::editor;

namespace {

data::PluginDef manifest(std::string_view json) {
    const auto parsed =
        data::parsePlugin({reinterpret_cast<const std::uint8_t*>(json.data()), json.size()}, "plugin.json");
    REQUIRE_MESSAGE(parsed.ok(), parsed.error);
    return *parsed.value;
}

std::vector<std::string> ids(const std::vector<PluginEntry>& entries) {
    std::vector<std::string> result;
    result.reserve(entries.size());
    for (const PluginEntry& entry : entries) {
        result.push_back(entry.id + (entry.listed ? "" : "?") + (entry.enabled ? "" : "-"));
    }
    return result;
}

} // namespace

TEST_CASE("Список плагинов проекта: чтение, запись, папки не из списка") {
    JsonDocument project = JsonDocument::parse(R"({ "format": "rccfrg.project", "plugins": [
        "chatter", { "id": "reward", "enabled": false, "params": { "bonus": 20 } } ], "font": "x" })");
    std::vector<PluginEntry> entries = pluginPanelEntries(project, {"alpha", "chatter", "reward"});
    CHECK(ids(entries) == std::vector<std::string>{"chatter", "reward-", "alpha?-"});
    CHECK(entries[1].params["bonus"] == 20);

    // Включить плагин папки — он встаёт в конец списка проекта.
    setPluginEnabled(entries, 2, true);
    CHECK(ids(entries) == std::vector<std::string>{"chatter", "reward-", "alpha"});
    writePluginEntries(project, entries);
    CHECK(data::writeJsonLine(project["plugins"]) ==
          R"(["chatter", {"id": "reward", "enabled": false, "params": {"bonus": 20}}, "alpha"])");
    // Порядок ключей проекта не меняется.
    CHECK(project.begin().key() == "format");
    CHECK((++project.begin()).key() == "plugins");

    // Перестановка; пустой список — поле убирается.
    movePluginEntry(entries, 2, 0);
    CHECK(ids(entries) == std::vector<std::string>{"alpha", "chatter", "reward-"});
    writePluginEntries(project, {});
    CHECK_FALSE(project.contains("plugins"));
}

TEST_CASE("Параметры: значение по умолчанию убирается из проекта") {
    const data::PluginDef def = manifest(R"({ "format": "rccfrg.plugin", "version": 2, "id": "p",
        "params": [ { "id": "bonus", "type": "int", "default": 10 } ] })");
    PluginEntry entry{"p"};
    setPluginParam(entry, def.params[0], 25);
    CHECK(entry.params["bonus"] == 25);
    setPluginParam(entry, def.params[0], 10);
    CHECK(entry.params.empty());
}

TEST_CASE("«Исправить порядок»: зависимости — выше, остальное — как было") {
    std::map<std::string, data::PluginDef, std::less<>> manifests;
    manifests["chatter"] = manifest(R"({ "format": "rccfrg.plugin", "version": 2, "id": "chatter" })");
    manifests["solo"] = manifest(R"({ "format": "rccfrg.plugin", "version": 2, "id": "solo" })");
    manifests["reward"] =
        manifest(R"({ "format": "rccfrg.plugin", "version": 2, "id": "reward", "requires": ["chatter"] })");
    manifests["extra"] =
        manifest(R"({ "format": "rccfrg.plugin", "version": 2, "id": "extra", "requires": ["reward"] })");
    const data::PluginManifests lookup = [&](std::string_view id) -> const data::PluginDef* {
        const auto it = manifests.find(id);
        return it == manifests.end() ? nullptr : &it->second;
    };
    std::vector<PluginEntry> entries{{"extra"}, {"solo"}, {"reward"}, {"chatter"}};
    CHECK(data::pluginListProblem(projectPlugins(entries), 2, lookup, "0.1.0").kind ==
          data::PluginProblem::DependencyOrder);
    CHECK(fixPluginOrder(entries, lookup));
    CHECK(ids(entries) == std::vector<std::string>{"solo", "chatter", "reward", "extra"});
    for (std::size_t i = 0; i < entries.size(); ++i) {
        CHECK(data::pluginListProblem(projectPlugins(entries), i, lookup, "0.1.0").kind == data::PluginProblem::None);
    }
    CHECK_FALSE(fixPluginOrder(entries, lookup));
}

TEST_CASE("Команды плагинов: палитра, новая команда, строка в списке") {
    const data::PluginDef chatter = manifest(R"({ "format": "rccfrg.plugin", "version": 2, "id": "chatter",
        "name": "Болтовня", "commands": [ { "id": "chatter.phrase", "label": "Фраза", "args": [
            { "id": "topic", "type": "choice", "label": "Тема",
              "values": [ { "value": "any", "label": "любая" }, { "value": "pond", "label": "пруд" } ] },
            { "id": "loud", "type": "bool", "label": "Громко" } ] } ] })");
    const data::PluginDef off = manifest(R"({ "format": "rccfrg.plugin", "version": 2, "id": "off",
        "commands": [ { "id": "off.x" } ] })");
    const data::PluginManifests lookup = [&](std::string_view id) -> const data::PluginDef* {
        return id == "chatter" ? &chatter : id == "off" ? &off : nullptr;
    };
    const std::vector<PluginCommandItem> palette =
        pluginPalette({{"chatter", true, "{}"}, {"off", false, "{}"}}, lookup);
    REQUIRE(palette.size() == 1);
    CHECK(palette[0].command->id == "chatter.phrase");

    const JsonDocument command = newPluginCommand(*palette[0].command);
    CHECK(data::writeJsonLine(command) ==
          R"({"cmd": "plugin", "id": "chatter.phrase", "args": {"topic": "any", "loud": false}})");
    JsonDocument args = command["args"];
    args["topic"] = "pond";
    CHECK(pluginCommandSummary(chatter, *palette[0].command, args) == "Болтовня: Фраза · Тема: пруд, Громко: нет");
    CHECK(pluginCommandSummary(chatter, *palette[0].command, nullptr) == "Болтовня: Фраза · Тема: любая, Громко: нет");
}

TEST_CASE("Новый плагин из шаблона редактора: манифест текущего уровня API, команда, d.ts") {
    CHECK_FALSE(newPluginIdProblem("my plugin", {}).empty());
    CHECK_FALSE(newPluginIdProblem("chatter", {"chatter"}).empty());
    CHECK(newPluginIdProblem("battle-reward", {"chatter"}).empty());

    std::string error;
    const std::vector<NewPluginFile> files = newPluginFiles(RCCFRG_PLUGIN_TEMPLATE_DIR, {}, RCCFRG_API_DTS,
                                                            "battle-reward", "Награда \"за бой\"", "Енот", error);
    INFO(error);
    REQUIRE(files.size() == 5);
    CHECK(files[0].path == "plugins/battle-reward/plugin.json");
    const data::PluginDef def = manifest(files[0].content);
    CHECK(def.id == "battle-reward");
    CHECK(def.name == "Награда \"за бой\"");
    CHECK(def.author == "Енот");
    CHECK(def.api == data::kPluginApiLevel); // шаблон пишет текущий уровень API
    REQUIRE(def.commands.size() == 1);
    CHECK(def.commands[0].id == "battle-reward.hello");
    CHECK(files[1].path == "plugins/battle-reward/main.js");
    CHECK(files[1].content.find("commands.register(\"battle-reward.hello\"") != std::string::npos);
    CHECK(files[2].path == "plugins/battle-reward/jsconfig.json");
    CHECK(files[3].path == "plugins/battle-reward/rccfrg.d.ts");
    CHECK(files[3].content.find("declare module \"rccfrg\"") != std::string::npos);
    // Пример шейдера (M13e): фильтр кадра из манифеста.
    CHECK(files[4].path == "plugins/battle-reward/shaders/example.frag");
    CHECK(files[4].content.find("battle-reward.tint") != std::string::npos);
    CHECK(files[4].content.find("vec4 effect(vec2 uv)") != std::string::npos);
    REQUIRE(def.shaders.size() == 1);
    CHECK(def.shaders[0].id == "battle-reward.tint");
    CHECK(def.shaders[0].file == "shaders/example.frag");
    CHECK(def.allows("shaders"));
    // JSON — в стабильном виде проекта: повторная запись — те же байты.
    std::string parseError;
    const auto document = data::parseJsonDocument(
        {reinterpret_cast<const std::uint8_t*>(files[0].content.data()), files[0].content.size()}, parseError);
    REQUIRE(document);
    CHECK(data::writeJson(*document, data::jsonStyleForPath(files[0].path)) == files[0].content);
}

namespace {

std::string readFile(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
}

bool hasCyrillic(std::string_view text) {
    for (const char c : text) {
        const auto byte = static_cast<unsigned char>(c);
        if (byte >= 0xD0 && byte <= 0xD3) {
            return true;
        }
    }
    return false;
}

// Объявления TypeScript без комментариев (// и /** */) и пустых строк — у русского и английского описания
// API они одинаковые.
std::string declarations(const std::string& dts) {
    std::string code;
    for (std::size_t i = 0; i < dts.size();) {
        if (dts.compare(i, 2, "//") == 0) {
            i = std::min(dts.find('\n', i), dts.size());
        } else if (dts.compare(i, 2, "/*") == 0) {
            const std::size_t end = dts.find("*/", i + 2);
            i = end == std::string::npos ? dts.size() : end + 2;
        } else {
            code += dts[i++];
        }
    }
    std::string result;
    std::size_t begin = 0;
    while (begin < code.size()) {
        const std::size_t end = std::min(code.find('\n', begin), code.size());
        std::string line = code.substr(begin, end - begin);
        while (!line.empty() && (line.back() == ' ' || line.back() == '\r')) {
            line.pop_back();
        }
        if (line.find_first_not_of(' ') != std::string::npos) {
            result += line + "\n";
        }
        begin = end + 1;
    }
    return result;
}

} // namespace

TEST_CASE("Новый плагин в английском редакторе: английские подписи и комментарии, тот же манифест") {
    std::string error;
    const std::vector<NewPluginFile> russian =
        newPluginFiles(RCCFRG_PLUGIN_TEMPLATE_DIR, {}, RCCFRG_API_DTS, "greeter", "Greeter", "Raccoon", error);
    const std::vector<NewPluginFile> english =
        newPluginFiles(RCCFRG_PLUGIN_TEMPLATE_DIR, RCCFRG_PLUGIN_TEMPLATE_EN_DIR, RCCFRG_API_DTS_EN, "greeter",
                       "Greeter", "Raccoon", error);
    INFO(error);
    REQUIRE(russian.size() == 5);
    REQUIRE(english.size() == 5);
    for (std::size_t i = 0; i < english.size(); ++i) {
        CAPTURE(english[i].path);
        CHECK(english[i].path == russian[i].path);
        CHECK_FALSE(hasCyrillic(english[i].content));
    }
    // Манифест — тот же, кроме текстов: параметры, команды и аргументы с теми же ID, видами и числами.
    const data::PluginDef ru = manifest(russian[0].content);
    const data::PluginDef en = manifest(english[0].content);
    CHECK(en.id == ru.id);
    CHECK(en.api == ru.api);
    CHECK(en.permissions == ru.permissions);
    REQUIRE(en.params.size() == ru.params.size());
    for (std::size_t i = 0; i < en.params.size(); ++i) {
        CHECK(en.params[i].id == ru.params[i].id);
        CHECK(en.params[i].type == ru.params[i].type);
    }
    REQUIRE(en.commands.size() == ru.commands.size());
    for (std::size_t i = 0; i < en.commands.size(); ++i) {
        CHECK(en.commands[i].id == ru.commands[i].id);
        REQUIRE(en.commands[i].args.size() == ru.commands[i].args.size());
        for (std::size_t a = 0; a < en.commands[i].args.size(); ++a) {
            CHECK(en.commands[i].args[a].id == ru.commands[i].args[a].id);
            CHECK(en.commands[i].args[a].type == ru.commands[i].args[a].type);
        }
    }
    CHECK(english[1].content.find("commands.register(\"greeter.hello\"") != std::string::npos);
    CHECK(english[2].content == russian[2].content); // jsconfig.json — общий
}

TEST_CASE("Описание API по-английски (rccfrg.en.d.ts) — те же объявления, что по-русски") {
    const std::string russian = readFile(RCCFRG_API_DTS);
    const std::string english = readFile(RCCFRG_API_DTS_EN);
    REQUIRE_FALSE(russian.empty());
    REQUIRE_FALSE(english.empty());
    CHECK_FALSE(hasCyrillic(english));
    const std::string code = declarations(russian);
    CHECK(code.find("declare module \"rccfrg\"") != std::string::npos);
    CHECK(declarations(english) == code);
}

TEST_CASE("Демо: плагины версий 2 и 3, описание API у плагина из шаблона — как у движка") {
    const std::filesystem::path demo = RCCFRG_DEMO_DIR;
    const std::vector<std::string> folders = pluginFolders(demo);
    CHECK(folders == std::vector<std::string>{"battle-reward", "camera", "chatter", "daynight-grade"});
    const auto read = [&](const std::filesystem::path& path) {
        std::ifstream file(path, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
    };
    const std::string dts = read(RCCFRG_API_DTS);
    REQUIRE(!dts.empty());
    for (const std::string& id : folders) {
        const data::PluginDef def = manifest(read(demo / "plugins" / id / "plugin.json"));
        CHECK(def.api == data::kPluginApiLevel);
        const std::filesystem::path copy = demo / "plugins" / id / "rccfrg.d.ts";
        if (std::filesystem::exists(copy)) {
            // API менялся — обновите копию: cp engine/script/rccfrg.d.ts samples/demo/plugins/<id>/
            CHECK_MESSAGE(read(copy) == dts, copy.generic_string());
        }
    }
}
