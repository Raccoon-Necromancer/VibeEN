#pragma once

// Среда WebAssembly для плагинов редактора (план M6f, ADR-0005): обёртка над wasmtime (C API). Заголовок
// не подключает wasmtime.h — остальной код редактора видит только эти типы.
//
// Песочница (решение 2 плана M6f): у каждого плагина свой экземпляр с пределом памяти и времени вызова;
// плагин видит только импорты, которые ему даёт хост (ImportResolver), и свою прослойку WASI: вывод в 1 и 2
// — строками в лог, часы, случайные числа, proc_exit — остановка; файлов, переменных окружения и сокетов
// нет (прочие функции WASI отвечают «не поддерживается»). Ловушка, прерывание по времени и нехватка
// памяти — ошибка вызова с текстом и трассой (имена функций wasm); экземпляр после неё помечен сломанным.

#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace rccfrg::editor::wasm {

enum class ValType : std::uint8_t { I32, I64, F32, F64 };

// Подпись функции wasm: "(i32,i32)->i32".
struct FuncType {
    std::vector<ValType> params;
    std::vector<ValType> results;

    friend bool operator==(const FuncType&, const FuncType&) = default;
};
[[nodiscard]] std::string funcTypeText(const FuncType& type);

struct Limits {
    std::uint64_t memoryBytes = 64ull * 1024 * 1024; // линейная память плагина
    std::chrono::milliseconds callTime{2000};         // один вызов из редактора в плагин
};

class Instance;

// Вызов функции хоста из плагина: аргументы, память плагина, результат.
class HostCall {
public:
    virtual ~HostCall() = default;
    [[nodiscard]] virtual std::size_t argCount() const = 0;
    [[nodiscard]] virtual std::int32_t i32(std::size_t index) const = 0;
    [[nodiscard]] virtual std::int64_t i64(std::size_t index) const = 0;
    // Байты [ptr, ptr+len) памяти плагина; nullopt — за границей памяти.
    [[nodiscard]] virtual std::optional<std::span<const std::uint8_t>> bytes(std::uint32_t ptr, std::uint32_t len) const = 0;
    // Строка UTF-8 из памяти плагина (аргументы ptrIndex и ptrIndex+1 — адрес и длина); nullopt — за границей.
    [[nodiscard]] std::optional<std::string> string(std::size_t ptrIndex) const;
    // Записать байты в память плагина; false — за границей.
    virtual bool write(std::uint32_t ptr, std::span<const std::uint8_t> data) = 0;
    virtual void setI32(std::size_t index, std::int32_t value) = 0;
    virtual void setI64(std::size_t index, std::int64_t value) = 0;
    // Остановить плагин ловушкой с этим текстом (после возврата из функции хоста).
    virtual void trap(std::string message) = 0;
    [[nodiscard]] virtual Instance& instance() = 0;
};

using HostFunction = std::function<void(HostCall& call)>;

struct HostImport {
    FuncType type;
    HostFunction function;
};

// Импорт плагина из модуля module (кроме WASI — её даёт среда): функция хоста или текст ошибки (почему
// плагин не загружается — «нужен движок новее…», «нет разрешения…»).
struct ResolvedImport {
    const HostImport* import = nullptr;
    std::string error;
};
using ImportResolver = std::function<ResolvedImport(std::string_view module, std::string_view name, const FuncType& type)>;

// Строки, которые плагин пишет в 1 (вывод) и 2 (ошибки) через WASI.
using OutputSink = std::function<void(bool error, std::string_view line)>;

class Runtime;

class Instance {
public:
    ~Instance();
    Instance(const Instance&) = delete;
    Instance& operator=(const Instance&) = delete;

    [[nodiscard]] bool hasExport(std::string_view name) const;
    // Вызвать экспорт с аргументами i32 (до 4); результат i32 — в result, если есть. Срок — Limits::callTime.
    // false — ловушка, прерывание или ошибка (текст в error), экземпляр после этого broken().
    bool call(std::string_view name, std::span<const std::int32_t> args, std::int32_t* result, std::string& error);
    // Была ловушка: состояние памяти плагина неизвестно — его надо перезапустить.
    [[nodiscard]] bool broken() const noexcept { return m_broken; }
    // Данные хоста этого экземпляра (плагин редактора).
    [[nodiscard]] void* userData() const noexcept { return m_userData; }
    // Сколько байт линейной памяти у плагина сейчас.
    [[nodiscard]] std::uint64_t memorySize() const;

    struct Impl; // подробности wasmtime — в wasm_runtime.cpp

private:
    friend class Runtime;
    explicit Instance(std::unique_ptr<Impl> impl, void* userData);

    std::unique_ptr<Impl> m_impl;
    void* m_userData = nullptr;
    bool m_broken = false;
};

// Одна на редактор: движок wasmtime (компилятор Cranelift) и поток эпох для прерывания долгих вызовов.
class Runtime {
public:
    explicit Runtime(Limits limits = {});
    ~Runtime();
    Runtime(const Runtime&) = delete;
    Runtime& operator=(const Runtime&) = delete;

    [[nodiscard]] const Limits& limits() const noexcept { return m_limits; }

    // Скомпилировать модуль, связать импорты (resolver; WASI — прослойка среды), создать экземпляр и
    // вызвать _initialize (модуль-«реактор» wasi-sdk). nullptr — ошибка (текст в error).
    [[nodiscard]] std::unique_ptr<Instance> instantiate(std::span<const std::uint8_t> module, const ImportResolver& resolver,
                                                        OutputSink output, void* userData, std::string& error);

    // Текст WAT → двоичный модуль (для тестов). nullopt — ошибка (текст в error).
    [[nodiscard]] static std::optional<std::vector<std::uint8_t>> wat2wasm(std::string_view wat, std::string& error);

    struct Impl; // подробности wasmtime — в wasm_runtime.cpp

private:
    std::unique_ptr<Impl> m_impl;
    Limits m_limits;
};

} // namespace rccfrg::editor::wasm
