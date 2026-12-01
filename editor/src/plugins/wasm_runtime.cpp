#include <rccfrg/editor/wasm_runtime.hpp>

#include <wasmtime.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <condition_variable>
#include <cstring>
#include <mutex>
#include <random>
#include <thread>

namespace rccfrg::editor::wasm {

namespace {

using Clock = std::chrono::steady_clock;

// Период потока эпох: прерывание долгого вызова проверяется с этим шагом.
constexpr auto kEpochTick = std::chrono::milliseconds(10);
// Вызов вместе со временем в функциях хоста — не дольше стольких сроков вызова (плагин не повесит
// редактор и бесконечным циклом из вызовов хоста).
constexpr int kWallFactor = 5;

// Коды ошибок WASI preview1.
constexpr std::int32_t kWasiSuccess = 0;
constexpr std::int32_t kWasiBadf = 8;
constexpr std::int32_t kWasiNosys = 52;
constexpr std::int32_t kWasiSpipe = 70;

std::string nameText(const wasm_name_t* name) {
    if (name == nullptr || name->data == nullptr) {
        return {};
    }
    std::string text(name->data, name->size);
    while (!text.empty() && text.back() == '\0') {
        text.pop_back();
    }
    return text;
}

ValType valType(const wasm_valtype_t* type) {
    switch (wasm_valtype_kind(type)) {
    case WASM_I64:
        return ValType::I64;
    case WASM_F32:
        return ValType::F32;
    case WASM_F64:
        return ValType::F64;
    default:
        return ValType::I32;
    }
}

bool numeric(const wasm_valtype_t* type) {
    const wasm_valkind_t kind = wasm_valtype_kind(type);
    return kind == WASM_I32 || kind == WASM_I64 || kind == WASM_F32 || kind == WASM_F64;
}

// Трасса вызовов: «в функциях: f ← g ← h».
std::string traceText(wasm_frame_vec_t& frames) {
    std::string text;
    const std::size_t count = std::min<std::size_t>(frames.size, 8);
    for (std::size_t i = 0; i < count; ++i) {
        const wasm_frame_t* frame = frames.data[i];
        std::string name = nameText(wasmtime_frame_func_name(frame));
        if (name.empty()) {
            name = "#" + std::to_string(wasm_frame_func_index(frame));
        }
        text += (text.empty() ? "" : " ← ") + name;
    }
    if (frames.size > count) {
        text += " ← …";
    }
    return text.empty() ? text : " (в функциях: " + text + ")";
}

} // namespace

std::string funcTypeText(const FuncType& type) {
    const auto list = [](const std::vector<ValType>& types) {
        std::string text;
        for (ValType item : types) {
            static constexpr std::array<const char*, 4> kNames = {"i32", "i64", "f32", "f64"};
            text += (text.empty() ? "" : ",") + std::string(kNames[static_cast<std::size_t>(item)]);
        }
        return text;
    };
    return "(" + list(type.params) + ")->" + (type.results.empty() ? "()" : list(type.results));
}

std::optional<std::string> HostCall::string(std::size_t ptrIndex) const {
    const auto data = bytes(static_cast<std::uint32_t>(i32(ptrIndex)), static_cast<std::uint32_t>(i32(ptrIndex + 1)));
    if (!data) {
        return std::nullopt;
    }
    return std::string(reinterpret_cast<const char*>(data->data()), data->size());
}

// ---------------------------------------------------------------------------------------------
// Среда

struct Runtime::Impl {
    wasm_engine_t* engine = nullptr;
    std::thread epochThread;
    std::mutex mutex;
    std::condition_variable wake;
    bool stop = false;

    ~Impl() {
        {
            std::lock_guard lock(mutex);
            stop = true;
        }
        wake.notify_all();
        if (epochThread.joinable()) {
            epochThread.join();
        }
        if (engine != nullptr) {
            wasm_engine_delete(engine);
        }
    }
};

// Функция, которую видит плагин: хоста, WASI или заглушка WASI.
struct Binding;
using WasiFunction = std::int32_t (*)(Binding& binding, HostCall& call);

struct Binding {
    std::string module;
    std::string name;
    FuncType type;
    const HostImport* host = nullptr;
    WasiFunction wasi = nullptr; // nullptr у WASI — «не поддерживается»
    Instance::Impl* owner = nullptr;
};

struct Instance::Impl {
    Runtime::Impl* runtime = nullptr;
    Limits limits;
    Instance* self = nullptr;
    wasmtime_store_t* store = nullptr;
    wasmtime_context_t* context = nullptr;
    wasmtime_module_t* module = nullptr;
    wasmtime_linker_t* linker = nullptr;
    wasmtime_instance_t instance{};
    std::vector<std::unique_ptr<Binding>> bindings;
    OutputSink output;
    std::array<std::string, 2> lines; // незаконченные строки вывода 1 и 2

    // Учёт времени вызова (решение 2: время в функциях хоста в предел вызова не входит).
    Clock::time_point callStart{};
    Clock::duration hostTime{};
    std::string interruptReason;
    std::mt19937 random{std::random_device{}()};

    ~Impl() {
        if (linker != nullptr) {
            wasmtime_linker_delete(linker);
        }
        if (store != nullptr) {
            wasmtime_store_delete(store);
        }
        if (module != nullptr) {
            wasmtime_module_delete(module);
        }
    }

    void beginCall() {
        callStart = Clock::now();
        hostTime = {};
        interruptReason.clear();
        wasmtime_context_set_epoch_deadline(context, 1);
    }

    void flushLines() {
        for (std::size_t fd = 0; fd < lines.size(); ++fd) {
            if (!lines[fd].empty() && output) {
                output(fd == 1, lines[fd]);
            }
            lines[fd].clear();
        }
    }

    // Текст ошибки wasmtime или ловушки (с трассой) и сломанный экземпляр. Имена в трассе живут, пока
    // жива ловушка или ошибка, — трасса читается до их удаления.
    std::string failure(wasmtime_error_t* error, wasm_trap_t* trap) {
        std::string text;
        std::string trace;
        wasm_frame_vec_t frames{};
        if (trap != nullptr) {
            wasmtime_trap_code_t code = 0;
            if (wasmtime_trap_code(trap, &code) && code == WASMTIME_TRAP_CODE_INTERRUPT) {
                text = interruptReason.empty() ? "вызов прерван" : interruptReason;
            } else {
                wasm_message_t message;
                wasm_trap_message(trap, &message);
                text = nameText(&message);
                wasm_byte_vec_delete(&message);
            }
            wasm_trap_trace(trap, &frames);
            trace = traceText(frames);
            wasm_frame_vec_delete(&frames);
            wasm_trap_delete(trap);
        } else if (error != nullptr) {
            wasm_name_t message;
            wasmtime_error_message(error, &message);
            text = nameText(&message);
            wasm_byte_vec_delete(&message);
            wasmtime_error_wasm_trace(error, &frames);
            trace = traceText(frames);
            wasm_frame_vec_delete(&frames);
            wasmtime_error_delete(error);
        }
        if (!interruptReason.empty()) {
            text = interruptReason;
        } else if (const std::size_t cause = text.find("Caused by:"); cause != std::string::npos) {
            // Цепочка ошибок wasmtime: «error while executing…» → суть — после «Caused by:».
            text = text.substr(cause + std::string_view("Caused by:").size());
        }
        // Первая непустая строка — суть; трасса wasmtime дальше не нужна (своя — ниже).
        const std::size_t first = text.find_first_not_of(" \n");
        text = first == std::string::npos ? std::string() : text.substr(first);
        if (const std::size_t newline = text.find('\n'); newline != std::string::npos) {
            text.resize(newline);
        }
        while (!text.empty() && text.back() == ' ') {
            text.pop_back();
        }
        text += trace;
        if (self != nullptr) {
            self->m_broken = true;
        }
        return text;
    }

    bool memory(wasmtime_memory_t& out) {
        wasmtime_extern_t item;
        if (!wasmtime_instance_export_get(context, &instance, "memory", 6, &item)) {
            return false;
        }
        if (item.kind != WASMTIME_EXTERN_MEMORY) {
            wasmtime_extern_delete(&item);
            return false;
        }
        out = item.of.memory;
        return true;
    }
};

namespace {

// Вызов функции хоста или WASI из плагина.
class CallImpl final : public HostCall {
public:
    CallImpl(Instance::Impl& owner, wasmtime_caller_t* caller, const wasmtime_val_t* args, std::size_t nargs,
             wasmtime_val_t* results, std::size_t nresults)
        : m_owner(owner), m_caller(caller), m_args(args), m_nargs(nargs), m_results(results), m_nresults(nresults) {}

    [[nodiscard]] std::size_t argCount() const override { return m_nargs; }
    [[nodiscard]] std::int32_t i32(std::size_t index) const override {
        return index < m_nargs && m_args[index].kind == WASMTIME_I32 ? m_args[index].of.i32 : 0;
    }
    [[nodiscard]] std::int64_t i64(std::size_t index) const override {
        if (index >= m_nargs) {
            return 0;
        }
        return m_args[index].kind == WASMTIME_I64 ? m_args[index].of.i64 : m_args[index].of.i32;
    }
    [[nodiscard]] std::optional<std::span<const std::uint8_t>> bytes(std::uint32_t ptr, std::uint32_t len) const override {
        const std::span<std::uint8_t> memory = view();
        if (static_cast<std::uint64_t>(ptr) + len > memory.size()) {
            return std::nullopt;
        }
        return std::span<const std::uint8_t>(memory.data() + ptr, len);
    }
    bool write(std::uint32_t ptr, std::span<const std::uint8_t> data) override {
        const std::span<std::uint8_t> memory = view();
        if (static_cast<std::uint64_t>(ptr) + data.size() > memory.size()) {
            return false;
        }
        if (!data.empty()) {
            std::memcpy(memory.data() + ptr, data.data(), data.size());
        }
        return true;
    }
    void setI32(std::size_t index, std::int32_t value) override {
        if (index < m_nresults) {
            m_results[index].kind = WASMTIME_I32;
            m_results[index].of.i32 = value;
        }
    }
    void setI64(std::size_t index, std::int64_t value) override {
        if (index < m_nresults) {
            m_results[index].kind = WASMTIME_I64;
            m_results[index].of.i64 = value;
        }
    }
    void trap(std::string message) override {
        if (!m_trap) {
            m_trap = std::move(message);
        }
    }
    [[nodiscard]] Instance& instance() override { return *m_owner.self; }

    [[nodiscard]] const std::optional<std::string>& trapMessage() const noexcept { return m_trap; }
    bool writeU32(std::uint32_t ptr, std::uint32_t value) {
        std::array<std::uint8_t, 4> data{};
        std::memcpy(data.data(), &value, data.size());
        return write(ptr, data);
    }
    bool writeU64(std::uint32_t ptr, std::uint64_t value) {
        std::array<std::uint8_t, 8> data{};
        std::memcpy(data.data(), &value, data.size());
        return write(ptr, data);
    }
    Instance::Impl& owner() { return m_owner; }

private:
    [[nodiscard]] std::span<std::uint8_t> view() const {
        wasmtime_extern_t item;
        if (!wasmtime_caller_export_get(m_caller, "memory", 6, &item)) {
            return {};
        }
        if (item.kind != WASMTIME_EXTERN_MEMORY) {
            wasmtime_extern_delete(&item);
            return {};
        }
        wasmtime_context_t* context = wasmtime_caller_context(m_caller);
        return {wasmtime_memory_data(context, &item.of.memory), wasmtime_memory_data_size(context, &item.of.memory)};
    }

    Instance::Impl& m_owner;
    wasmtime_caller_t* m_caller;
    const wasmtime_val_t* m_args;
    std::size_t m_nargs;
    wasmtime_val_t* m_results;
    std::size_t m_nresults;
    std::optional<std::string> m_trap;
};

std::uint32_t u32(HostCall& call, std::size_t index) {
    return static_cast<std::uint32_t>(call.i32(index));
}

// --- прослойка WASI (решение 2): вывод, часы, случайные числа; остального нет ------------------

std::int32_t wasiFdWrite(Binding& binding, HostCall& base) {
    auto& call = static_cast<CallImpl&>(base);
    const std::int32_t fd = call.i32(0);
    if (fd != 1 && fd != 2) {
        return kWasiBadf;
    }
    const std::uint32_t iovs = u32(call, 1);
    const std::uint32_t count = u32(call, 2);
    std::uint32_t written = 0;
    std::string& line = binding.owner->lines[static_cast<std::size_t>(fd - 1)];
    for (std::uint32_t i = 0; i < count; ++i) {
        const auto entry = call.bytes(iovs + i * 8, 8);
        if (!entry) {
            return kWasiBadf;
        }
        std::uint32_t ptr = 0;
        std::uint32_t len = 0;
        std::memcpy(&ptr, entry->data(), 4);
        std::memcpy(&len, entry->data() + 4, 4);
        const auto data = call.bytes(ptr, len);
        if (!data) {
            return kWasiBadf;
        }
        for (std::uint8_t byte : *data) {
            if (byte == '\n') {
                if (binding.owner->output) {
                    binding.owner->output(fd == 2, line);
                }
                line.clear();
            } else if (line.size() < 4096) {
                line.push_back(static_cast<char>(byte));
            }
        }
        written += len;
    }
    call.writeU32(u32(call, 3), written);
    return kWasiSuccess;
}

std::int32_t wasiFdFdstatGet(Binding&, HostCall& base) {
    auto& call = static_cast<CallImpl&>(base);
    const std::int32_t fd = call.i32(0);
    if (fd < 0 || fd > 2) {
        return kWasiBadf;
    }
    // fdstat: тип файла (символьное устройство — построчный вывод), флаги, права.
    std::array<std::uint8_t, 24> stat{};
    stat[0] = 2;
    const std::uint64_t rights = fd == 0 ? 0x2 : 0x40; // fd_read / fd_write
    std::memcpy(stat.data() + 8, &rights, 8);
    return call.write(u32(call, 1), stat) ? kWasiSuccess : kWasiBadf;
}

std::int32_t wasiBadf(Binding&, HostCall&) {
    return kWasiBadf; // fd_prestat_get: папок, открытых плагину, нет
}

std::int32_t wasiFdSeek(Binding&, HostCall& call) {
    const std::int32_t fd = call.i32(0);
    return fd >= 0 && fd <= 2 ? kWasiSpipe : kWasiBadf;
}

std::int32_t wasiFdClose(Binding&, HostCall& call) {
    const std::int32_t fd = call.i32(0);
    return fd >= 0 && fd <= 2 ? kWasiSuccess : kWasiBadf;
}

std::int32_t wasiSizesGet(Binding&, HostCall& base) {
    auto& call = static_cast<CallImpl&>(base);
    // Аргументов и переменных окружения у плагина нет.
    call.writeU32(u32(call, 0), 0);
    call.writeU32(u32(call, 1), 0);
    return kWasiSuccess;
}

std::int32_t wasiEmptyGet(Binding&, HostCall&) {
    return kWasiSuccess;
}

std::int32_t wasiClockTimeGet(Binding&, HostCall& base) {
    auto& call = static_cast<CallImpl&>(base);
    const std::int32_t id = call.i32(0);
    std::uint64_t nanoseconds = 0;
    if (id == 0) {
        nanoseconds = static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                                     std::chrono::system_clock::now().time_since_epoch())
                                                     .count());
    } else {
        nanoseconds = static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now().time_since_epoch()).count());
    }
    return call.writeU64(u32(call, 2), nanoseconds) ? kWasiSuccess : kWasiBadf;
}

std::int32_t wasiClockResGet(Binding&, HostCall& base) {
    auto& call = static_cast<CallImpl&>(base);
    return call.writeU64(u32(call, 1), 1000) ? kWasiSuccess : kWasiBadf;
}

std::int32_t wasiRandomGet(Binding& binding, HostCall& base) {
    auto& call = static_cast<CallImpl&>(base);
    const std::uint32_t len = u32(call, 1);
    if (len > (1u << 20)) {
        return kWasiNosys;
    }
    std::vector<std::uint8_t> data(len);
    for (std::uint8_t& byte : data) {
        byte = static_cast<std::uint8_t>(binding.owner->random() & 0xFF);
    }
    return call.write(u32(call, 0), data) ? kWasiSuccess : kWasiBadf;
}

std::int32_t wasiProcExit(Binding&, HostCall& call) {
    call.trap("плагин вызвал exit(" + std::to_string(call.i32(0)) + ")");
    return 0;
}

std::int32_t wasiSchedYield(Binding&, HostCall&) {
    return kWasiSuccess;
}

struct WasiEntry {
    std::string_view name;
    WasiFunction function;
};
constexpr WasiEntry kWasi[] = {
    {"fd_write", wasiFdWrite},
    {"fd_fdstat_get", wasiFdFdstatGet},
    {"fd_prestat_get", wasiBadf},
    {"fd_prestat_dir_name", wasiBadf},
    {"fd_seek", wasiFdSeek},
    {"fd_close", wasiFdClose},
    {"args_sizes_get", wasiSizesGet},
    {"args_get", wasiEmptyGet},
    {"environ_sizes_get", wasiSizesGet},
    {"environ_get", wasiEmptyGet},
    {"clock_time_get", wasiClockTimeGet},
    {"clock_res_get", wasiClockResGet},
    {"random_get", wasiRandomGet},
    {"proc_exit", wasiProcExit},
    {"sched_yield", wasiSchedYield},
};

wasm_trap_t* callback(void* env, wasmtime_caller_t* caller, const wasmtime_val_t* args, std::size_t nargs,
                      wasmtime_val_t* results, std::size_t nresults) {
    Binding& binding = *static_cast<Binding*>(env);
    Instance::Impl& owner = *binding.owner;
    for (std::size_t i = 0; i < nresults; ++i) {
        results[i].kind = WASMTIME_I32;
        results[i].of.i64 = 0;
        if (i < binding.type.results.size() && binding.type.results[i] == ValType::I64) {
            results[i].kind = WASMTIME_I64;
        }
    }
    CallImpl call(owner, caller, args, nargs, results, nresults);
    const Clock::time_point start = Clock::now();
    if (binding.host != nullptr) {
        binding.host->function(call);
    } else if (binding.wasi != nullptr) {
        call.setI32(0, binding.wasi(binding, call));
    } else if (nresults == 1 && binding.type.results[0] == ValType::I32) {
        call.setI32(0, kWasiNosys); // функции WASI, которых плагину не дано: файлы, сокеты, опрос
    } else {
        call.trap("WASI: " + binding.name + " плагину редактора недоступна");
    }
    owner.hostTime += Clock::now() - start;
    if (call.trapMessage()) {
        const std::string& message = *call.trapMessage();
        return wasmtime_trap_new(message.data(), message.size());
    }
    return nullptr;
}

// Срок вызова (решение 2): срабатывает на каждом шаге эпохи, считает время плагина без функций хоста.
wasmtime_error_t* epochDeadline(const wasmtime_context_t*, void* data, std::uint64_t* delta,
                                wasmtime_update_deadline_kind_t* kind) {
    auto& owner = *static_cast<Instance::Impl*>(data);
    const Clock::duration wall = Clock::now() - owner.callStart;
    const Clock::duration own = wall - owner.hostTime;
    const auto limit = std::chrono::duration_cast<Clock::duration>(owner.limits.callTime);
    if (own > limit || wall > limit * kWallFactor) {
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(owner.limits.callTime).count();
        owner.interruptReason = "вызов прерван: дольше " + std::to_string(ms) + " мс (зацикливание?)";
        return wasmtime_error_new(owner.interruptReason.c_str());
    }
    *delta = 1;
    *kind = WASMTIME_UPDATE_DEADLINE_CONTINUE;
    return nullptr;
}

} // namespace

Runtime::Runtime(Limits limits) : m_impl(std::make_unique<Impl>()), m_limits(limits) {
    wasm_config_t* config = wasm_config_new();
    wasmtime_config_epoch_interruption_set(config, true);
    wasmtime_config_wasm_threads_set(config, false);
    m_impl->engine = wasm_engine_new_with_config(config);
    Impl* impl = m_impl.get();
    m_impl->epochThread = std::thread([impl] {
        std::unique_lock lock(impl->mutex);
        while (!impl->wake.wait_for(lock, kEpochTick, [impl] { return impl->stop; })) {
            wasmtime_engine_increment_epoch(impl->engine);
        }
    });
}

Runtime::~Runtime() = default;

std::unique_ptr<Instance> Runtime::instantiate(std::span<const std::uint8_t> bytes, const ImportResolver& resolver,
                                               OutputSink output, void* userData, std::string& error) {
    error.clear();
    auto impl = std::make_unique<Instance::Impl>();
    impl->runtime = m_impl.get();
    impl->limits = m_limits;
    impl->output = std::move(output);
    if (wasmtime_error_t* failure = wasmtime_module_new(m_impl->engine, bytes.data(), bytes.size(), &impl->module)) {
        error = "модуль WebAssembly не разбирается: " + impl->failure(failure, nullptr);
        return nullptr;
    }

    // Импорты: функции хоста (resolver) и WASI; памяти, таблиц и глобальных переменных извне нет.
    impl->linker = wasmtime_linker_new(m_impl->engine);
    wasm_importtype_vec_t imports;
    wasmtime_module_imports(impl->module, &imports);
    for (std::size_t i = 0; i < imports.size && error.empty(); ++i) {
        const wasm_importtype_t* entry = imports.data[i];
        auto binding = std::make_unique<Binding>();
        binding->module = nameText(wasm_importtype_module(entry));
        binding->name = nameText(wasm_importtype_name(entry));
        binding->owner = impl.get();
        const std::string where = binding->module + "." + binding->name;
        const wasm_externtype_t* type = wasm_importtype_type(entry);
        if (wasm_externtype_kind(type) != WASM_EXTERN_FUNC) {
            error = "импорт " + where + ": плагину дают только функции (память, таблицы и переменные — его собственные)";
            break;
        }
        const wasm_functype_t* func = wasm_externtype_as_functype_const(type);
        bool supported = true;
        for (const wasm_valtype_vec_t* list : {wasm_functype_params(func), wasm_functype_results(func)}) {
            for (std::size_t k = 0; k < list->size; ++k) {
                supported = supported && numeric(list->data[k]);
                (list == wasm_functype_params(func) ? binding->type.params : binding->type.results)
                    .push_back(valType(list->data[k]));
            }
        }
        if (!supported) {
            error = "импорт " + where + ": неподдерживаемые типы аргументов";
            break;
        }
        if (binding->module == "wasi_snapshot_preview1") {
            const auto known = std::find_if(std::begin(kWasi), std::end(kWasi),
                                            [&](const WasiEntry& wasi) { return wasi.name == binding->name; });
            binding->wasi = known != std::end(kWasi) ? known->function : nullptr;
        } else {
            const ResolvedImport resolved = resolver ? resolver(binding->module, binding->name, binding->type)
                                                     : ResolvedImport{nullptr, "неизвестный импорт"};
            if (resolved.import == nullptr) {
                error = resolved.error.empty() ? "неизвестный импорт " + where : resolved.error;
                break;
            }
            if (!(resolved.import->type == binding->type)) {
                error = "импорт " + where + ": подпись " + funcTypeText(binding->type) + ", у движка — " +
                        funcTypeText(resolved.import->type) + " (заголовки SDK другой версии?)";
                break;
            }
            binding->host = resolved.import;
        }
        if (wasmtime_error_t* failure = wasmtime_linker_define_func(impl->linker, binding->module.data(), binding->module.size(),
                                                                    binding->name.data(), binding->name.size(), func, callback,
                                                                    binding.get(), nullptr)) {
            error = "импорт " + where + ": " + impl->failure(failure, nullptr);
            break;
        }
        impl->bindings.push_back(std::move(binding));
    }
    wasm_importtype_vec_delete(&imports);
    if (!error.empty()) {
        return nullptr;
    }

    impl->store = wasmtime_store_new(m_impl->engine, impl.get(), nullptr);
    impl->context = wasmtime_store_context(impl->store);
    wasmtime_store_limiter(impl->store, static_cast<std::int64_t>(m_limits.memoryBytes), 100000, 1, 1, 1);
    wasmtime_store_epoch_deadline_callback(impl->store, epochDeadline, impl.get(), nullptr);

    auto instance = std::unique_ptr<Instance>(new Instance(std::move(impl), userData));
    Instance::Impl& owner = *instance->m_impl;
    owner.self = instance.get();
    owner.beginCall();
    wasm_trap_t* trap = nullptr;
    if (wasmtime_error_t* failure = wasmtime_linker_instantiate(owner.linker, owner.context, owner.module, &owner.instance, &trap);
        failure != nullptr || trap != nullptr) {
        error = owner.failure(failure, trap);
        return nullptr;
    }
    wasmtime_memory_t memory;
    if (!owner.memory(memory)) {
        error = "модуль не экспортирует память \"memory\"";
        return nullptr;
    }
    // Модуль-«реактор» (wasi-sdk, -mexec-model=reactor): конструкторы C++ — в _initialize.
    if (instance->hasExport("_initialize") && !instance->call("_initialize", {}, nullptr, error)) {
        error = "_initialize: " + error;
        return nullptr;
    }
    return instance;
}

std::optional<std::vector<std::uint8_t>> Runtime::wat2wasm(std::string_view wat, std::string& error) {
    wasm_byte_vec_t out;
    if (wasmtime_error_t* failure = wasmtime_wat2wasm(wat.data(), wat.size(), &out)) {
        wasm_name_t message;
        wasmtime_error_message(failure, &message);
        error = nameText(&message);
        wasm_byte_vec_delete(&message);
        wasmtime_error_delete(failure);
        return std::nullopt;
    }
    std::vector<std::uint8_t> bytes(reinterpret_cast<const std::uint8_t*>(out.data),
                                    reinterpret_cast<const std::uint8_t*>(out.data) + out.size);
    wasm_byte_vec_delete(&out);
    return bytes;
}

// ---------------------------------------------------------------------------------------------
// Экземпляр

Instance::Instance(std::unique_ptr<Impl> impl, void* userData) : m_impl(std::move(impl)), m_userData(userData) {}

Instance::~Instance() = default;

bool Instance::hasExport(std::string_view name) const {
    wasmtime_extern_t item;
    if (!wasmtime_instance_export_get(m_impl->context, &m_impl->instance, name.data(), name.size(), &item)) {
        return false;
    }
    const bool func = item.kind == WASMTIME_EXTERN_FUNC;
    wasmtime_extern_delete(&item);
    return func;
}

bool Instance::call(std::string_view name, std::span<const std::int32_t> args, std::int32_t* result, std::string& error) {
    if (m_broken) {
        error = "плагин остановлен после ошибки";
        return false;
    }
    wasmtime_extern_t item;
    if (!wasmtime_instance_export_get(m_impl->context, &m_impl->instance, name.data(), name.size(), &item) ||
        item.kind != WASMTIME_EXTERN_FUNC) {
        error = "нет функции \"" + std::string(name) + "\"";
        return false;
    }
    std::array<wasmtime_val_t, 4> values{};
    if (args.size() > values.size()) {
        error = "слишком много аргументов";
        return false;
    }
    for (std::size_t i = 0; i < args.size(); ++i) {
        values[i].kind = WASMTIME_I32;
        values[i].of.i32 = args[i];
    }
    wasmtime_val_t out{};
    m_impl->beginCall();
    wasm_trap_t* trap = nullptr;
    wasmtime_error_t* failure =
        wasmtime_func_call(m_impl->context, &item.of.func, values.data(), args.size(), &out, result != nullptr ? 1 : 0, &trap);
    m_impl->flushLines();
    if (failure != nullptr || trap != nullptr) {
        error = m_impl->failure(failure, trap);
        return false;
    }
    if (result != nullptr) {
        *result = out.kind == WASMTIME_I32 ? out.of.i32 : 0;
    }
    return true;
}

std::uint64_t Instance::memorySize() const {
    wasmtime_memory_t memory;
    return m_impl->memory(memory) ? wasmtime_memory_data_size(m_impl->context, &memory) : 0;
}

} // namespace rccfrg::editor::wasm
