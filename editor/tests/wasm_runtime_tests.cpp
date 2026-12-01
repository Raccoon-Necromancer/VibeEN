// Среда WebAssembly плагинов редактора (план M6f, решение 2): функции хоста, память плагина, прослойка
// WASI, пределы времени и памяти, ловушки. Модули — текстом WAT (без wasi-sdk).

#include <rccfrg/editor/editor_plugin_api.hpp>
#include <rccfrg/editor/wasm_runtime.hpp>

#include <rccfrg/data/plugin.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <chrono>
#include <fstream>
#include <iterator>
#include <map>
#include <string>
#include <thread>
#include <vector>

using namespace rccfrg;
using namespace rccfrg::editor;
using namespace std::chrono_literals;

namespace {

using wasm::FuncType;
using wasm::ValType;

std::vector<std::uint8_t> compile(std::string_view wat) {
    std::string error;
    const auto bytes = wasm::Runtime::wat2wasm(wat, error);
    REQUIRE_MESSAGE(bytes.has_value(), error);
    return *bytes;
}

// Функции хоста модуля "test".
struct TestHost {
    std::map<std::string, wasm::HostImport, std::less<>> imports;
    std::vector<std::string> output;

    wasm::ImportResolver resolver() {
        return [this](std::string_view module, std::string_view name, const FuncType&) -> wasm::ResolvedImport {
            if (module != "test") {
                return {nullptr, "модуль " + std::string(module) + " не дан"};
            }
            const auto it = imports.find(name);
            if (it == imports.end()) {
                return {nullptr, "нет функции " + std::string(name)};
            }
            return {&it->second, {}};
        };
    }
    wasm::OutputSink sink() {
        return [this](bool error, std::string_view line) { output.push_back((error ? "E:" : "O:") + std::string(line)); };
    }
};

} // namespace

TEST_CASE("Среда wasm: функция хоста, строка из памяти плагина и ответ в неё") {
    wasm::Runtime runtime;
    TestHost host;
    std::string received;
    host.imports["add"] = {{{ValType::I32, ValType::I32}, {ValType::I32}},
                           [](wasm::HostCall& call) { call.setI32(0, call.i32(0) + call.i32(1)); }};
    host.imports["echo"] = {{{ValType::I32, ValType::I32}, {}}, [&](wasm::HostCall& call) {
                                received = call.string(0).value_or("<за границей>");
                                const std::string reply = "ок";
                                CHECK(call.write(64, {reinterpret_cast<const std::uint8_t*>(reply.data()), reply.size()}));
                            }};
    const auto module = compile(R"((module
        (import "test" "add" (func $add (param i32 i32) (result i32)))
        (import "test" "echo" (func $echo (param i32 i32)))
        (memory (export "memory") 1)
        (data (i32.const 0) "привет")
        (func (export "sum") (param i32 i32) (result i32) (call $add (local.get 0) (local.get 1)))
        (func (export "say") (call $echo (i32.const 0) (i32.const 12)))
        (func (export "reply") (result i32) (i32.load16_u (i32.const 64)))
        (func (export "bad") (call $echo (i32.const 65530) (i32.const 100)))))");
    std::string error;
    int marker = 0;
    const auto instance = runtime.instantiate(module, host.resolver(), host.sink(), &marker, error);
    REQUIRE_MESSAGE(instance, error);
    CHECK(instance->userData() == &marker);
    CHECK(instance->hasExport("sum"));
    CHECK_FALSE(instance->hasExport("nothing"));
    std::int32_t result = 0;
    const std::int32_t args[] = {40, 2};
    REQUIRE_MESSAGE(instance->call("sum", args, &result, error), error);
    CHECK(result == 42);
    REQUIRE(instance->call("say", {}, nullptr, error));
    CHECK(received == "привет");
    REQUIRE(instance->call("reply", {}, &result, error));
    CHECK(result == (0xBE << 8 | 0xD0)); // «о» в UTF-8 — D0 BE (младший байт первым)
    // Адрес за границей памяти — string() даёт nullopt, плагин работает дальше.
    REQUIRE(instance->call("bad", {}, nullptr, error));
    CHECK(received == "<за границей>");
    CHECK_FALSE(instance->broken());
}

TEST_CASE("Среда wasm: зацикливание прерывается по сроку, время в функциях хоста не считается") {
    wasm::Runtime runtime({64ull << 20, 100ms});
    TestHost host;
    host.imports["slow"] = {{{}, {}}, [](wasm::HostCall&) { std::this_thread::sleep_for(150ms); }};
    const auto module = compile(R"((module
        (import "test" "slow" (func $slow))
        (memory (export "memory") 1)
        (func $spin (loop $again (br $again)))
        (func (export "spin") (call $spin))
        (func (export "slow") (call $slow) (call $slow))))");
    std::string error;
    const auto instance = runtime.instantiate(module, host.resolver(), {}, nullptr, error);
    REQUIRE_MESSAGE(instance, error);
    // Медленный хост (300 мс) при пределе плагина 100 мс — не прерывание.
    REQUIRE_MESSAGE(instance->call("slow", {}, nullptr, error), error);
    const auto start = std::chrono::steady_clock::now();
    CHECK_FALSE(instance->call("spin", {}, nullptr, error));
    CHECK(std::chrono::steady_clock::now() - start < 2s);
    CHECK_MESSAGE(error.find("прерван") != std::string::npos, error);
    CHECK_MESSAGE(error.find("spin") != std::string::npos, error); // трасса — с именем функции
    CHECK(instance->broken());
    CHECK_FALSE(instance->call("slow", {}, nullptr, error));
    CHECK(error.find("остановлен") != std::string::npos);
}

TEST_CASE("Среда wasm: предел памяти и ловушка") {
    wasm::Runtime runtime({4ull << 20, 2000ms}); // 4 МБ = 64 страницы
    const auto grow = compile(R"((module
        (memory (export "memory") 1)
        (func (export "grow") (param i32) (result i32) (memory.grow (local.get 0)))
        (func (export "crash") (unreachable))))");
    std::string error;
    const auto instance = runtime.instantiate(grow, {}, {}, nullptr, error);
    REQUIRE_MESSAGE(instance, error);
    std::int32_t result = 0;
    std::int32_t pages = 10;
    REQUIRE(instance->call("grow", {&pages, 1}, &result, error));
    CHECK(result == 1);
    pages = 100; // сверх предела — memory.grow отвечает -1, плагин работает дальше
    REQUIRE(instance->call("grow", {&pages, 1}, &result, error));
    CHECK(result == -1);
    CHECK(instance->memorySize() == 11u * 65536u);
    CHECK_FALSE(instance->call("crash", {}, nullptr, error));
    CHECK_MESSAGE(error.find("unreachable") != std::string::npos, error);
    CHECK(instance->broken());

    // Начальная память больше предела — модуль не загружается.
    const auto big = compile(R"((module (memory (export "memory") 100)))");
    CHECK_FALSE(runtime.instantiate(big, {}, {}, nullptr, error));
    CHECK_FALSE(error.empty());
}

TEST_CASE("Среда wasm: импорты — неизвестный, другая подпись, не функция, нет памяти") {
    wasm::Runtime runtime;
    TestHost host;
    host.imports["add"] = {{{ValType::I32, ValType::I32}, {ValType::I32}}, [](wasm::HostCall&) {}};
    std::string error;
    CHECK_FALSE(runtime.instantiate(compile(R"((module (import "test" "sub" (func)) (memory (export "memory") 1)))"),
                                    host.resolver(), {}, nullptr, error));
    CHECK_MESSAGE(error.find("нет функции sub") != std::string::npos, error);
    CHECK_FALSE(runtime.instantiate(
        compile(R"((module (import "test" "add" (func (param i32) (result i32))) (memory (export "memory") 1)))"),
        host.resolver(), {}, nullptr, error));
    CHECK_MESSAGE(error.find("подпись (i32)->i32") != std::string::npos, error);
    CHECK_FALSE(runtime.instantiate(compile(R"((module (import "test" "mem" (memory 1))))"), host.resolver(), {}, nullptr, error));
    CHECK_MESSAGE(error.find("только функции") != std::string::npos, error);
    CHECK_FALSE(runtime.instantiate(compile(R"((module (func (export "f"))))"), host.resolver(), {}, nullptr, error));
    CHECK_MESSAGE(error.find("memory") != std::string::npos, error);
    CHECK_FALSE(runtime.instantiate(std::vector<std::uint8_t>{1, 2, 3}, host.resolver(), {}, nullptr, error));
    CHECK_MESSAGE(error.find("не разбирается") != std::string::npos, error);
}

TEST_CASE("Среда wasm: прослойка WASI — вывод строками, файлов нет, exit останавливает") {
    wasm::Runtime runtime;
    TestHost host;
    const auto module = compile(R"((module
        (import "wasi_snapshot_preview1" "fd_write" (func $write (param i32 i32 i32 i32) (result i32)))
        (import "wasi_snapshot_preview1" "path_open"
            (func $open (param i32 i32 i32 i32 i32 i64 i64 i32 i32) (result i32)))
        (import "wasi_snapshot_preview1" "fd_prestat_get" (func $prestat (param i32 i32) (result i32)))
        (import "wasi_snapshot_preview1" "proc_exit" (func $exit (param i32)))
        (import "wasi_snapshot_preview1" "random_get" (func $random (param i32 i32) (result i32)))
        (memory (export "memory") 1)
        (data (i32.const 0) "\10\00\00\00\11\00\00\00")
        (data (i32.const 16) "строка\nхвост")
        (func (export "print") (result i32) (call $write (i32.const 1) (i32.const 0) (i32.const 1) (i32.const 100)))
        (func (export "print2") (result i32) (call $write (i32.const 2) (i32.const 0) (i32.const 1) (i32.const 100)))
        (func (export "file") (result i32) (call $write (i32.const 5) (i32.const 0) (i32.const 1) (i32.const 100)))
        (func (export "open") (result i32)
            (call $open (i32.const 3) (i32.const 0) (i32.const 16) (i32.const 4) (i32.const 0) (i64.const 0) (i64.const 0)
                        (i32.const 0) (i32.const 200)))
        (func (export "prestat") (result i32) (call $prestat (i32.const 3) (i32.const 200)))
        (func (export "random") (result i32) (call $random (i32.const 300) (i32.const 16)))
        (func (export "quit") (call $exit (i32.const 3)))))");
    std::string error;
    const auto instance = runtime.instantiate(module, host.resolver(), host.sink(), nullptr, error);
    REQUIRE_MESSAGE(instance, error);
    std::int32_t result = -1;
    REQUIRE(instance->call("print", {}, &result, error));
    CHECK(result == 0);
    // Хвост без перевода строки выводится в конце вызова.
    CHECK(host.output == std::vector<std::string>{"O:строка", "O:хв"});
    REQUIRE(instance->call("print2", {}, &result, error));
    CHECK(host.output.back() == "E:хв");
    REQUIRE(instance->call("file", {}, &result, error));
    CHECK(result == 8); // EBADF: других дескрипторов нет
    REQUIRE(instance->call("open", {}, &result, error));
    CHECK(result == 52); // ENOSYS: файлов плагину редактора не дано
    REQUIRE(instance->call("prestat", {}, &result, error));
    CHECK(result == 8); // открытых папок нет
    REQUIRE(instance->call("random", {}, &result, error));
    CHECK(result == 0);
    CHECK_FALSE(instance->call("quit", {}, nullptr, error));
    CHECK_MESSAGE(error.find("exit(3)") != std::string::npos, error);
}

TEST_CASE("Таблица API плагинов редактора: уровень 3, разрешения, экспорты") {
    std::map<std::string, int, std::less<>> names;
    for (const EditorPluginApiEntry& entry : editorPluginApi()) {
        CHECK_MESSAGE(++names[std::string(entry.name)] == 1, entry.name);
        CHECK(entry.since >= 3);
        CHECK((entry.permission.empty() || entry.permission == "project.read" || entry.permission == "project.write" ||
               entry.permission == "ui"));
        CHECK_FALSE(entry.summary.empty());
    }
    REQUIRE(findEditorPluginApi("edit_write") != nullptr);
    CHECK(findEditorPluginApi("edit_write")->permission == "project.write");
    CHECK(wasm::funcTypeText(findEditorPluginApi("edit_write")->type()) == "(i32,i32,i32,i32)->i32");
    CHECK(wasm::funcTypeText(findEditorPluginApi("menu_add")->type()) == "(i32,i32,i32,i32,i32)->()");
    CHECK(findEditorPluginApi("nothing") == nullptr);
    CHECK(editorPluginExports().size() == 3);
}

TEST_CASE("Таблица API плагинов редактора совпадает с editor_plugin_abi.h SDK") {
    std::ifstream file(std::string(RCCFRG_PLUGIN_SDK_DIR) + "/include/rccfrg/editor_plugin_abi.h", std::ios::binary);
    const std::string header((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    REQUIRE_FALSE(header.empty());
    CHECK(header.find("#define RCCFRG_API_LEVEL " + std::to_string(data::kPluginApiLevel)) != std::string::npos);
    // Каждая функция таблицы объявлена: RCCFRG_IMPORT(name) … rccfrg_name(аргументы).
    std::size_t declared = 0;
    for (std::size_t at = header.find("RCCFRG_IMPORT("); at != std::string::npos; at = header.find("RCCFRG_IMPORT(", at + 1)) {
        const std::size_t open = at + std::string_view("RCCFRG_IMPORT(").size();
        const std::string name = header.substr(open, header.find(')', open) - open);
        if (name == "name") {
            continue; // определение макроса
        }
        ++declared;
        const EditorPluginApiEntry* entry = findEditorPluginApi(name);
        REQUIRE_MESSAGE(entry != nullptr, "в таблице нет " << name);
        // Число аргументов — запятые в скобках объявления.
        const std::size_t call = header.find("rccfrg_" + name + "(", open);
        REQUIRE_MESSAGE(call != std::string::npos, name);
        const std::size_t argsStart = call + name.size() + 8;
        const std::string args = header.substr(argsStart, header.find(')', argsStart) - argsStart);
        const std::size_t count = args == "void" ? 0 : static_cast<std::size_t>(std::count(args.begin(), args.end(), ',')) + 1;
        CHECK_MESSAGE(count == entry->params, name);
        const std::size_t lineStart = header.rfind('\n', call);
        const std::string before = header.substr(lineStart + 1, call - lineStart - 1);
        CHECK_MESSAGE((before.find("int32_t") != std::string::npos) == entry->result, name);
    }
    CHECK(declared == editorPluginApi().size());
}
