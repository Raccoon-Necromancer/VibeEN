// Хост плагинов редактора (план M6f): плагин — модуль WAT на копии демо. Правка одним шагом истории,
// откат при новой ошибке движка, запрещённые пути, правка из проверки, разрешения, ловушка и
// перезапуск, форма и её ответ, предупреждения в проверке проекта.

#include <rccfrg/editor/editor_plugin_host.hpp>
#include <rccfrg/editor/plugin_build.hpp>
#include <rccfrg/editor/plugin_documents.hpp>

#include <rccfrg/data/json_writer.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

using namespace rccfrg;
using namespace rccfrg::editor;

namespace {

std::filesystem::path copyDemo(const char* name) {
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / name;
    std::filesystem::remove_all(dir);
    std::filesystem::copy(RCCFRG_DEMO_DIR, dir, std::filesystem::copy_options::recursive);
    return dir;
}

void writeFile(const std::filesystem::path& path, std::string_view text) {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream file(path, std::ios::binary);
    file.write(text.data(), static_cast<std::streamsize>(text.size()));
}

void writeFile(const std::filesystem::path& path, const std::vector<std::uint8_t>& bytes) {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream file(path, std::ios::binary);
    file.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}

// Модуль плагина на WAT: строки — в сегментах данных, обработчики — ветки rccfrg_invoke.
struct WatPlugin {
    std::string data;
    std::uint32_t next = 1024;
    std::string start;
    std::vector<std::string> handlers;

    // Строка в памяти плагина: "(i32.const адрес) (i32.const длина)".
    std::string str(std::string_view text) {
        std::string escaped;
        static constexpr char kHex[] = "0123456789abcdef";
        for (const char ch : text) {
            const auto c = static_cast<unsigned char>(ch);
            escaped += '\\';
            escaped += kHex[c >> 4];
            escaped += kHex[c & 15];
        }
        const std::uint32_t ptr = next;
        data += "(data (i32.const " + std::to_string(ptr) + ") \"" + escaped + "\")\n";
        next += static_cast<std::uint32_t>(text.size() + 8) & ~7u;
        return "(i32.const " + std::to_string(ptr) + ") (i32.const " + std::to_string(text.size()) + ")";
    }

    std::string module() const {
        std::string body;
        for (std::size_t i = 0; i < handlers.size(); ++i) {
            body += "(if (i32.eq (local.get $h) (i32.const " + std::to_string(i) + ")) (then " + handlers[i] + "))\n";
        }
        return R"((module
  (import "rccfrg" "reply_read" (func $reply_read (param i32)))
  (import "rccfrg" "reply_size" (func $reply_size (result i32)))
  (import "rccfrg" "result_set" (func $result_set (param i32 i32)))
  (import "rccfrg" "menu_add" (func $menu_add (param i32 i32 i32 i32 i32)))
  (import "rccfrg" "check_add" (func $check_add (param i32 i32 i32 i32 i32)))
  (import "rccfrg" "edit_begin" (func $edit_begin (param i32 i32) (result i32)))
  (import "rccfrg" "edit_write" (func $edit_write (param i32 i32 i32 i32) (result i32)))
  (import "rccfrg" "edit_end" (func $edit_end (param i32) (result i32)))
  (import "rccfrg" "ui_message" (func $ui_message (param i32 i32)))
  (import "rccfrg" "ui_form" (func $ui_form (param i32 i32 i32 i32 i32 i32 i32) (result i32)))
  (memory (export "memory") 4)
  (global $r (mut i32) (i32.const 0))
)" + data + R"(
  (func $say_reply (local $n i32)
    (local.set $n (call $reply_size))
    (call $reply_read (i32.const 200000))
    (call $ui_message (i32.const 200000) (local.get $n)))
  (func (export "rccfrg_start") )" + start + R"()
  (func (export "rccfrg_invoke") (param $h i32) (param $n i32)
)" + body + R"()
))";
    }
};

std::string manifest(std::string_view id, std::string_view permissions) {
    return R"({ "format": "rccfrg.plugin", "version": 2, "id": ")" + std::string(id) +
           R"(", "name": "Инструменты", "kind": "editor", "api": 3, "permissions": [)" + std::string(permissions) + "] }";
}

std::vector<std::uint8_t> compile(const WatPlugin& plugin) {
    std::string error;
    const auto bytes = wasm::Runtime::wat2wasm(plugin.module(), error);
    REQUIRE_MESSAGE(bytes.has_value(), error);
    return *bytes;
}

// Включить плагины в списке проекта (в памяти, как правка в панели «Плагины»).
void listPlugins(EditorProject& project, std::initializer_list<std::pair<const char*, bool>> plugins) {
    JsonDocument* document = project.edit(project.projectFileName());
    REQUIRE(document != nullptr);
    std::vector<PluginEntry> entries = pluginEntries(*document);
    for (const auto& [id, enabled] : plugins) {
        PluginEntry entry;
        entry.id = id;
        entry.enabled = enabled;
        entries.push_back(entry);
    }
    writePluginEntries(*document, entries);
}

std::string itemsWithPrice(EditorProject& project, int price) {
    JsonDocument items = *project.document("data/database/items.json");
    items["items"][0]["price"] = price;
    return items.dump();
}

int firstPrice(EditorProject& project) {
    return project.document("data/database/items.json")->at("items").at(0).at("price").get<int>();
}

std::string messages(EditorPluginHost& host) {
    std::string text;
    for (const EditorPluginNotice& notice : host.takeMessages()) {
        text += notice.text + "\n";
    }
    return text;
}

} // namespace

TEST_CASE("Плагин редактора: правка одним шагом, откат при новой ошибке, запрещённый путь, правка в проверке") {
    const std::filesystem::path dir = copyDemo("rccfrg-editor-plugin-host");
    auto opened = EditorProject::open((dir / "game.rccfrg").string());
    REQUIRE_MESSAGE(opened.ok(), opened.error);
    EditorProject& project = **opened.value;
    History history;

    WatPlugin wat;
    const auto edit = [&](const std::string& path, const std::string& json) {
        return "(drop (call $edit_begin " + wat.str("цена") + ")) (global.set $r (call $edit_write " + wat.str(path) + " " +
               wat.str(json) + ")) (if (i32.eqz (global.get $r)) (then (global.set $r (call $edit_end (i32.const 1)))) (else" +
               " (drop (call $edit_end (i32.const 0))) (call $say_reply)))" +
               " (if (i32.eqz (global.get $r)) (then (call $ui_message " + wat.str("ok") + ")) (else (call $ui_message " +
               wat.str("fail") + ") (call $say_reply)))";
    };
    wat.start = "(call $menu_add " + wat.str("good") + " " + wat.str("Хорошо") + " (i32.const 0))" + //
                "(call $menu_add " + wat.str("bad") + " " + wat.str("Плохо") + " (i32.const 1))" +     //
                "(call $menu_add " + wat.str("outside") + " " + wat.str("Чужой файл") + " (i32.const 2))" +
                "(call $check_add " + wat.str("price") + " " + wat.str("Цены") + " (i32.const 3))";
    wat.handlers.push_back(edit("data/database/items.json", itemsWithPrice(project, 11)));
    wat.handlers.push_back(edit("data/database/items.json", itemsWithPrice(project, -5)));
    wat.handlers.push_back(edit("plugins/chatter/plugin.json", "{}"));
    // Проверка: попытка правки (отказ), затем предупреждение.
    wat.handlers.push_back("(if (i32.eq (call $edit_begin " + wat.str("x") + ") (i32.const -2)) (then (call $result_set " +
                           wat.str(R"([{"file":"data/database/items.json","field":"items[0].price","message":"дорого"}])") +
                           ")))");
    writeFile(dir / "plugins/tools/plugin.json", manifest("tools", R"("project.read", "project.write", "ui")"));
    writeFile(dir / "plugins/tools/tools.wasm", compile(wat));
    listPlugins(project, {{"tools", true}});

    EditorPluginHost host(project, history);
    host.start();
    REQUIRE(host.plugins().size() == 2); // и «Помощник автора» демо
    REQUIRE(host.plugin("tools") != nullptr);
    const EditorPluginInfo& info = *host.plugin("tools");
    REQUIRE_MESSAGE(info.state == EditorPluginState::Running, info.error);
    CHECK(info.name == "Инструменты");
    CHECK(info.menu.size() == 3);
    CHECK(info.checks.size() == 1);

    // Правка — один шаг истории, Ctrl+Z возвращает.
    const int before = firstPrice(project);
    std::string error;
    REQUIRE_MESSAGE(host.runMenuItem("tools", "good", &error), error);
    CHECK(messages(host) == "ok\n");
    CHECK(firstPrice(project) == 11);
    REQUIRE(history.size() == 1);
    CHECK(history.undoLabel() == "Инструменты: цена");
    history.undo(project);
    CHECK(firstPrice(project) == before);

    // Цена меньше 0 — ошибка движка, которой не было: правка отменена целиком, в истории ничего.
    REQUIRE(host.runMenuItem("tools", "bad", &error));
    const std::string bad = messages(host);
    CHECK_MESSAGE(bad.starts_with("fail\n"), bad);
    CHECK_MESSAGE(bad.find("items[0].price") != std::string::npos, bad);
    CHECK(firstPrice(project) == before);
    CHECK(history.size() == 0);

    // Чужой файл (код плагина) — отказ.
    REQUIRE(host.runMenuItem("tools", "outside", &error));
    const std::string outside = messages(host);
    CHECK_MESSAGE(outside.find("только файлы данных") != std::string::npos, outside);
    CHECK(history.size() == 0);
    CHECK_FALSE(host.runMenuItem("tools", "nothing", &error));
    CHECK(error.find("нет пункта") != std::string::npos);

    // Проверка: правка в ней — отказ; предупреждение — в проверке проекта, ошибок нет.
    project.setWarningSource([&] { return host.runChecks(); });
    project.refresh();
    CHECK(project.errorCount() == 0);
    REQUIRE(project.warningCount() == 2); // и «длинное сообщение» «Помощника автора»
    const gameplay::ProjectIssue& warning = project.issues().back();
    CHECK(warning.severity == gameplay::IssueSeverity::Warning);
    CHECK(warning.file == "data/database/items.json");
    CHECK(warning.field == "items[0].price");
    CHECK(warning.message == "data/database/items.json: поле «items[0].price»: Инструменты: дорого");
    CHECK(history.size() == 0);
    project.setWarningSource({});
    std::filesystem::remove_all(dir);
}

TEST_CASE("Плагин редактора: разрешения, не собран, выключен, ловушка и перезапуск, форма") {
    const std::filesystem::path dir = copyDemo("rccfrg-editor-plugin-host2");
    auto opened = EditorProject::open((dir / "game.rccfrg").string());
    REQUIRE_MESSAGE(opened.ok(), opened.error);
    EditorProject& project = **opened.value;
    History history;

    WatPlugin wat;
    wat.start = "(call $menu_add " + wat.str("crash") + " " + wat.str("Сбой") + " (i32.const 0))" + //
                "(call $menu_add " + wat.str("form") + " " + wat.str("Форма") + " (i32.const 1))";
    wat.handlers.push_back("(unreachable)");
    wat.handlers.push_back(
        "(drop (call $ui_form " + wat.str("Цены") + " " +
        wat.str(R"([{"id":"percent","type":"int","default":10,"min":-100,"max":1000,"label":"Изменение, %"}])") + " " +
        wat.str("{}") + " (i32.const 2)))");
    wat.handlers.push_back("(call $say_reply)"); // ответ формы
    const std::vector<std::uint8_t> module = compile(wat);
    writeFile(dir / "plugins/tools/plugin.json", manifest("tools", R"("project.read", "project.write", "ui")"));
    writeFile(dir / "plugins/tools/tools.wasm", module);
    // Без разрешения project.write, но с импортом правки — не загружается.
    writeFile(dir / "plugins/noperm/plugin.json", manifest("noperm", R"("ui", "project.read")"));
    writeFile(dir / "plugins/noperm/noperm.wasm", module);
    writeFile(dir / "plugins/unbuilt/plugin.json", manifest("unbuilt", R"("ui")"));
    writeFile(dir / "plugins/off/plugin.json", manifest("off", R"("ui")"));
    listPlugins(project, {{"tools", true}, {"noperm", true}, {"unbuilt", true}, {"off", false}});

    EditorPluginHost host(project, history);
    host.start();
    REQUIRE(host.plugins().size() == 5); // «Помощник автора» демо и четыре этих; плагины игры — не здесь
    CHECK(host.plugin("tools")->state == EditorPluginState::Running);
    CHECK(host.plugin("noperm")->state == EditorPluginState::Error);
    CHECK_MESSAGE(host.plugin("noperm")->error.find("требует разрешения \"project.write\"") != std::string::npos,
                  host.plugin("noperm")->error);
    CHECK(host.plugin("unbuilt")->state == EditorPluginState::NotBuilt);
    CHECK(host.plugin("off")->state == EditorPluginState::Disabled);

    // Форма: значения по умолчанию, ответ — обработчику.
    REQUIRE(host.runMenuItem("tools", "form"));
    std::vector<EditorPluginForm> forms = host.takeForms();
    REQUIRE(forms.size() == 1);
    CHECK(forms[0].title == "Цены");
    CHECK(forms[0].pluginName == "Инструменты");
    REQUIRE(forms[0].fields.size() == 1);
    CHECK(forms[0].fields[0].type == data::PluginValueType::Int);
    CHECK(forms[0].values == JsonDocument::parse(R"({"percent":10})"));
    host.answerForm(forms[0].id, JsonDocument::parse(R"({"percent":25})"));
    CHECK(messages(host) == "{\"percent\":25}\n");
    REQUIRE(host.runMenuItem("tools", "form"));
    forms = host.takeForms();
    host.answerForm(forms.at(0).id, std::nullopt);
    CHECK(messages(host) == "null\n");

    // Ловушка — плагин остановлен, пункты меню остаются, «Перезапустить» возвращает его.
    std::string error;
    CHECK_FALSE(host.runMenuItem("tools", "crash", &error));
    CHECK(host.plugin("tools")->state == EditorPluginState::Error);
    CHECK_MESSAGE(error.find("unreachable") != std::string::npos, error);
    CHECK(host.plugin("tools")->menu.size() == 2);
    CHECK_FALSE(host.runMenuItem("tools", "form", &error));
    host.restart("tools");
    CHECK(host.plugin("tools")->state == EditorPluginState::Running);

    // Изменились параметры в списке проекта — poll перезапускает.
    {
        JsonDocument* document = project.edit(project.projectFileName());
        std::vector<PluginEntry> entries = pluginEntries(*document);
        entries.back().enabled = true; // off
        writePluginEntries(*document, entries);
    }
    CHECK(host.poll(std::chrono::milliseconds(0)));
    CHECK(host.plugin("off")->state == EditorPluginState::NotBuilt);
    CHECK_FALSE(host.poll(std::chrono::milliseconds(0)));

    host.stop();
    CHECK(host.plugins().empty());
    std::filesystem::remove_all(dir);
}

TEST_CASE("Плагин редактора: пути для записи и команда сборки") {
    CHECK(editorPluginWritablePath("game.rccfrg", "game.rccfrg"));
    CHECK(editorPluginWritablePath("data/database/items.json", "game.rccfrg"));
    CHECK(editorPluginWritablePath("data/maps/meadow.json", "game.rccfrg"));
    CHECK(editorPluginWritablePath("assets/characters/hero.meta.json", "game.rccfrg"));
    CHECK_FALSE(editorPluginWritablePath("assets/characters/sub/hero.meta.json", "game.rccfrg"));
    CHECK_FALSE(editorPluginWritablePath("assets/characters/hero.png", "game.rccfrg"));
    CHECK_FALSE(editorPluginWritablePath("plugins/chatter/plugin.json", "game.rccfrg"));
    CHECK_FALSE(editorPluginWritablePath("data/../plugins/x.json", "game.rccfrg"));
    CHECK_FALSE(editorPluginWritablePath("/etc/passwd.json", "game.rccfrg"));
    CHECK_FALSE(editorPluginWritablePath("data\\x.json", "game.rccfrg"));
    CHECK_FALSE(editorPluginWritablePath("data/x.png", "game.rccfrg"));

    // Команда сборки: исходники по порядку, SDK, модуль — main манифеста.
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "rccfrg-editor-plugin-build";
    std::filesystem::remove_all(dir);
    writeFile(dir / "src/b.cpp", "");
    writeFile(dir / "src/a.cpp", "");
    WasiSdk sdk;
    sdk.root = "/opt/wasi-sdk";
    sdk.compiler = "/opt/wasi-sdk/bin/clang++";
    sdk.sysroot = "/opt/wasi-sdk/share/wasi-sysroot";
    data::PluginDef def;
    def.id = "tools";
    def.main = "tools.wasm";
    const PluginBuildCommand command = pluginBuildCommand(sdk, RCCFRG_PLUGIN_SDK_DIR, dir, def);
    CHECK(command.error.empty());
    CHECK(command.sources == std::vector<std::string>{"src/a.cpp", "src/b.cpp"});
    CHECK(command.args.front() == "/opt/wasi-sdk/bin/clang++");
    CHECK(command.args.back() == (dir / "tools.wasm").generic_string());
    CHECK(std::find(command.args.begin(), command.args.end(), "-fno-exceptions") != command.args.end());
    CHECK(command.compileFlags.find("--target=wasm32-wasip1") != std::string::npos);
    std::filesystem::remove_all(dir / "src");
    CHECK_FALSE(pluginBuildCommand(sdk, RCCFRG_PLUGIN_SDK_DIR, dir, def).error.empty());
    std::filesystem::remove_all(dir);
    CHECK_FALSE(wasiSdkAt(dir).has_value());
}

TEST_CASE("Демо: «Помощник автора» — цены одним шагом, откат при цене меньше 0, длинные сообщения") {
    const std::filesystem::path dir = copyDemo("rccfrg-editor-plugin-demo");
    auto opened = EditorProject::open((dir / "game.rccfrg").string());
    REQUIRE_MESSAGE(opened.ok(), opened.error);
    EditorProject& project = **opened.value;
    History history;
    EditorPluginHost host(project, history);
    host.start();
    REQUIRE(host.plugins().size() == 1);
    const EditorPluginInfo* tools = host.plugin("author-tools");
    REQUIRE(tools != nullptr);
    REQUIRE_MESSAGE(tools->state == EditorPluginState::Running, tools->error);
    CHECK(tools->name == "Помощник автора");
    REQUIRE(tools->menu.size() == 1);
    CHECK(tools->menu[0].label == "Цены…");
    REQUIRE(tools->checks.size() == 1);

    // «Цены…» — форма: раздел, проценты, округление.
    const auto ask = [&](int percent) {
        REQUIRE(host.runMenuItem("author-tools", "prices"));
        std::vector<EditorPluginForm> forms = host.takeForms();
        REQUIRE(forms.size() == 1);
        CHECK(forms[0].title == "Цены");
        REQUIRE(forms[0].fields.size() == 3);
        JsonDocument values = forms[0].values;
        CHECK(values["section"] == "items");
        values["percent"] = percent;
        host.answerForm(forms[0].id, values);
    };
    const JsonDocument before = *project.document("data/database/items.json");
    ask(10);
    REQUIRE(history.size() == 1);
    CHECK(history.undoLabel() == "Помощник автора: Цены: Предметы +10 %");
    const JsonDocument& after = *project.document("data/database/items.json");
    CHECK(after["items"][0]["price"] == 11); // морковка: 10 → 11
    CHECK(after["items"][1]["price"] == 33); // пирог: 30 → 33
    REQUIRE(host.status().has_value());
    CHECK(host.status()->text.starts_with("Предметы +10 %"));
    history.undo(project);
    CHECK(*project.document("data/database/items.json") == before);

    // −200 % — цены меньше 0: движок отклоняет правку целиком, в истории ничего нового.
    project.markClean("data/database/items.json"); // как после сохранения
    ask(-200);
    CHECK(history.size() == 0);
    CHECK(*project.document("data/database/items.json") == before);
    CHECK_FALSE(project.fileDirty("data/database/items.json")); // отменённая правка не оставляет «изменений»
    const std::string message = messages(host);
    CHECK_MESSAGE(message.starts_with("Цены не изменены"), message);
    CHECK_MESSAGE(message.find("price") != std::string::npos, message);

    // «Длинные сообщения»: в демо одно — у указателя на поляне; 50 символов в строке — ни одного.
    std::vector<gameplay::ProjectIssue> warnings = host.runChecks();
    REQUIRE(warnings.size() == 1);
    CHECK(warnings[0].file == "data/maps/meadow.json");
    CHECK(warnings[0].field == "events[10].pages[0].commands[0]");
    CHECK(warnings[0].message.find("Помощник автора: длинное сообщение: 4 строки по 40 символов") != std::string::npos);
    {
        JsonDocument* document = project.edit(project.projectFileName());
        std::vector<PluginEntry> entries = pluginEntries(*document);
        entries.back().params = JsonDocument::parse(R"({"lineChars":50})");
        writePluginEntries(*document, entries);
    }
    REQUIRE(host.poll(std::chrono::milliseconds(0)));
    CHECK(host.runChecks().empty());
    std::filesystem::remove_all(dir);
}
