#include <rccfrg/script/script_engine.hpp>

#include <rccfrg/core/file.hpp>
#include <rccfrg/core/log.hpp>
#include <rccfrg/core/profiler.hpp>
#include <rccfrg/core/version.hpp>
#include <rccfrg/data/plugin.hpp>
#include <rccfrg/gameplay/party.hpp>
#include <rccfrg/script/plugin_api.hpp>

#include <nlohmann/json.hpp>
#include <quickjs.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <limits>
#include <map>
#include <unordered_map>
#include <utility>

namespace rccfrg::script {

namespace {

using Clock = std::chrono::steady_clock;

constexpr int kMaxId = 9999; // переключатели и переменные — как в данных
constexpr int kMaxJobsPerCall = 10000; // обещания (Promise), выполняемые после одного вызова
// Проверок прерывания QuickJS в шаге цикла функции spin (expire): «while (f);» — чтение аргумента и условный
// переход, без вызовов. Цикл на шаге — ещё две.
constexpr int kSpinPolls = 100;
// Запас стека для spin сверх лимита плагинов: expire зовёт его и из кода плагина, который упёрся в лимит.
constexpr std::size_t kExpireStackBytes = std::size_t{16} * 1024;
// Сколько отклонённых обещаний без обработчика пишется в лог после вызова по отдельности (у каждого —
// toString и стек); остальные — одной строкой на плагин.
constexpr std::size_t kMaxRejectionReports = 10;
// Вложенность значения rccfrg.storage (объекты и массивы). Тело сохранения глубже 256 уровней загрузка
// не принимает (kMaxJsonDepth в engine/data/src/json_reader.hpp), а значение лежит в нём под body →
// plugins → <id>: ещё три уровня; остальное — запас.
constexpr std::size_t kMaxStorageDepth = 248;
constexpr std::string_view kApiModulePrefix = "rccfrg@"; // модуль API плагина: "rccfrg@<id>"
constexpr std::string_view kDeniedModulePrefix = "#denied:"; // импорт, который плагину не положен

// События events.on по порядку (имена — строки Event таблицы API).
enum class Hook : std::uint8_t { Frame, MapEnter, BattleStart, BattleEnd, Damage, Count };
constexpr std::string_view kHookNames[] = {"frame", "mapEnter", "battleStart", "battleEnd", "damage"};

struct Handler {
    JSValue function = JS_UNDEFINED;
    int slot = 0; // чей обработчик
};

// Обещание, отклонённое, пока у него нет обработчика: вердикт — после задач (Impl::promiseRejected).
struct Rejection {
    JSValue promise = JS_UNDEFINED; // своя ссылка: адрес не достанется другому объекту
    JSValue reason = JS_UNDEFINED;
    int slot = 0; // чей код выполнялся, когда обещание отклонили
    std::uint64_t order = 0; // порядок отклонения: в лог — по нему
};

// Плагин (или код команды "script" — место 0).
struct Slot {
    std::string id;
    std::shared_ptr<const data::PluginDef> manifest; // nullptr — без манифеста
    int level = data::kPluginApiLevel;
    std::string paramsJson = "{}";
    JSValue api = JS_UNDEFINED; // объект модуля "rccfrg" этого плагина
    // Папка плагина ("…/plugins/<id>/" — как её написал вызывающий loadModule, с "." и ".." тоже): его
    // модули импортируют файлы только оттуда. Пусто — модуль без манифеста (тесты): файлы без ограничения.
    std::string root;

    // Без манифеста (код "script", модуль из строки) — всё разрешено.
    [[nodiscard]] bool allows(std::string_view permission) const {
        return manifest == nullptr || manifest->allows(permission);
    }
};

// Своё свойство объекта, который строит движок: JS_SetPropertyStr вызвал бы сеттер, если плагин определил
// его в Object.prototype, — и его код шёл бы вне лимита времени вызова. Значение забирается.
void setField(JSContext* ctx, JSValueConst object, const char* name, JSValue value) {
    JS_DefinePropertyValueStr(ctx, object, name, value, JS_PROP_C_W_E);
}

// То же для числового ключа (ID в { ID: количество }, место в массиве): JS_SetPropertyUint32 вызвал бы
// сеттер "3" из Object.prototype или "0" из Array.prototype — значение пропадало бы.
void setIndex(JSContext* ctx, JSValueConst object, std::uint32_t index, JSValue value) {
    JS_DefinePropertyValueUint32(ctx, object, index, value, JS_PROP_C_W_E);
}

// UTF-8 без одиночных суррогатов: JS_ToCString отдаёт одиночный суррогат строки JS тремя байтами
// ED A0..BF xx (WTF-8) — в JSON сохранения такое не записать.
bool validUtf8(std::string_view text) {
    std::size_t i = 0;
    while (i < text.size()) {
        const auto c = static_cast<unsigned char>(text[i]);
        std::size_t length = c < 0x80 ? 1 : (c >> 5) == 0x6 ? 2 : (c >> 4) == 0xE ? 3 : (c >> 3) == 0x1E ? 4 : 0;
        if (length == 0 || i + length > text.size()) {
            return false;
        }
        for (std::size_t k = 1; k < length; ++k) {
            if ((static_cast<unsigned char>(text[i + k]) & 0xC0) != 0x80) {
                return false;
            }
        }
        if (length == 3 && c == 0xED && static_cast<unsigned char>(text[i + 1]) >= 0xA0) {
            return false; // U+D800…U+DFFF
        }
        i += length;
    }
    return true;
}

// Вложенность текста JSON: сколько объектов и массивов вложено друг в друга (у числа и строки — 0). Текст
// верный (из JSON.stringify): скобки внутри строк пропускаются, обхода дерева и рекурсии нет.
std::size_t jsonDepth(std::string_view json) {
    std::size_t depth = 0;
    std::size_t deepest = 0;
    bool inString = false;
    for (std::size_t i = 0; i < json.size(); ++i) {
        const char c = json[i];
        if (inString) {
            if (c == '\\') {
                ++i; // экранированный символ: \" не закрывает строку
            } else if (c == '"') {
                inString = false;
            }
        } else if (c == '"') {
            inString = true;
        } else if (c == '{' || c == '[') {
            deepest = std::max(deepest, ++depth);
        } else if (c == '}' || c == ']') {
            --depth;
        }
    }
    return deepest;
}

// Число из строки одних цифр ("6", "06"); пустая строка, пробел, знак, точка, буква — -1. Больше kMaxId —
// дальше не читается (строка может быть длинной).
double digitsValue(std::string_view text) {
    if (text.empty()) {
        return -1.0;
    }
    double number = 0.0;
    for (const char c : text) {
        if (c < '0' || c > '9') {
            return -1.0;
        }
        number = number * 10 + (c - '0');
        if (number > kMaxId) {
            break;
        }
    }
    return number;
}

// Путь без "." и "папка/.." ("a/./b/../c.js" → "a/c.js"; ".." в начале остаются), разделитель — "/"
// (на Windows и "\"). Так у файла одно имя модуля.
std::string normalPath(std::string_view path) {
    return core::utf8Path(core::fsPath(path).lexically_normal());
}

// Путь файла внутри папки плагина — normalPath ("src/./a/../b.js" → "src/b.js"). Пусто — это не файл
// папки: путь выходит из неё ("../x.js", "a/../../x.js"), ведёт к ней самой ("a/..") или не относительный
// ("/x.js"; на Windows и "C:x.js", "\x.js").
std::string innerPath(std::string_view path) {
    const std::filesystem::path normal = core::fsPath(path).lexically_normal();
    if (normal.empty() || normal.has_root_name() || normal.has_root_directory() || *normal.begin() == ".." ||
        *normal.begin() == ".") {
        return {};
    }
    return core::utf8Path(normal);
}

// Файл в папке folder (по тексту пути это уже проверено) — и на диске: символьная ссылка в папке плагина
// на чужую папку и правила путей Windows (".. " там — "..") не выводят из неё. Саму папку плагина можно
// подключить ссылкой (плагин в разработке). Файла на диске нет (ресурсы APK, архив игры) — нет ни ссылок,
// ни правил Windows: хватает проверки по тексту пути.
bool insideOnDisk(const std::string& file, const std::string& folder) {
    std::error_code ec;
    const std::filesystem::path path = core::fsPath(file);
    if (!std::filesystem::exists(path, ec)) {
        return true;
    }
    const std::filesystem::path realFile = std::filesystem::canonical(path, ec);
    if (ec) {
        return false;
    }
    const std::filesystem::path realFolder = std::filesystem::canonical(core::fsPath(folder), ec);
    if (ec) {
        return false;
    }
    std::string prefix = core::utf8Path(realFolder);
    if (!prefix.ends_with('/')) {
        prefix += '/';
    }
    return core::utf8Path(realFile).starts_with(prefix);
}

} // namespace

struct ScriptEngine::Impl {
    using ApiFunction = JSValue (*)(Impl& self, JSContext* ctx, int argc, JSValueConst* argv);

    gameplay::GameState& state;
    ScriptLimits limits;
    const data::Database* database = nullptr;
    JSRuntime* runtime = nullptr;
    JSContext* context = nullptr;

    std::vector<Slot> slots;
    std::vector<ApiFunction> functions; // по строкам таблицы API (nullptr — не функция)
    std::map<std::string, Handler, std::less<>> commands;
    std::array<std::vector<Handler>, static_cast<std::size_t>(Hook::Count)> hooks;
    std::map<std::string, Handler, std::less<>> markupTags;
    std::vector<PluginInfo> plugins;
    int currentSlot = -1; // чей код сейчас выполняется (для сообщений об ошибках)
    int callerSlot = 0; // чья функция API вызвана (для регистрации, storage, log)
    std::map<std::string, int, std::less<>> looseModules; // модули плагинов без манифеста (папки нет) → место
    // Прототип функций API (buildApi): без прототипа, замороженный, с call, apply, bind и toString.
    JSValue functionPrototype = JS_UNDEFINED;
    // Error.captureStackTrace: встроенный и замена, которая не принимает прокси (prepareGlobals).
    JSValue builtinCapture = JS_UNDEFINED;
    JSValue safeCapture = JS_UNDEFINED;
    // Пустая функция: её вызов — одна проверка прерывания QuickJS (relax, остаток expire).
    JSValue tick = JS_UNDEFINED;
    // Функция движка spin(n, false): spinBase + spinStep * n проверок прерывания (measureInterrupts). Проверка в
    // её цикле втрое дешевле вызова tick из C: expire доводит счётчик ей. spinStep 0 — только вызовами tick.
    JSValue spin = JS_UNDEFINED;
    int spinBase = 0;
    int spinStep = 0;
    // Проверок прерывания между вызовами обработчика (JS_INTERRUPT_COUNTER_INIT в quickjs.c, наружу его нет) —
    // измеряет init. 0 — не измерить: после лимита обработчик зовётся, как в QuickJS, раз в столько проверок.
    int interruptPeriod = 0;
    // expire (и замер) доводит счётчик вызовами tick и spin: обработчик только отмечает, что счётчик дошёл до
    // нуля и начат заново, и прерывает вызов — spin кончается сразу, счётчик — в начале.
    bool ticking = false;
    bool counterReset = false;
    int lateInterrupts = 0; // прерываний после лимита с входа в JS (arm, relax)
    // rccfrg.storage: плагин → ключ → значение (JSON-текст). Код команды "script" — плагин "script".
    std::map<std::string, std::map<std::string, std::string>> storage;
    // Отклонены без обработчика, вердикта ещё не было: по адресу обещания. Обработчик снимает обещание отсюда
    // за O(1) — и десятки тысяч обработчиков в одном встроенном вызове (Promise.allSettled), где QuickJS не
    // проверяет время, не уходят за лимит вызова.
    std::unordered_map<const void*, Rejection> rejections;
    std::uint64_t rejectionCount = 0;
    Clock::time_point deadline = Clock::time_point::max();

    Impl(gameplay::GameState& gameState, ScriptLimits scriptLimits, const data::Database* db)
        : state(gameState), limits(scriptLimits), database(db) {}

    ~Impl() {
        if (context != nullptr) {
            // Обещания без вердикта (их отклонил toString причины при выводе в лог) — до JS_FreeRuntime: он
            // требует, чтобы объектов не осталось. Перезапуск плагинов (restart) идёт тоже через здесь.
            for (const auto& [promise, rejection] : rejections) {
                freeRejection(rejection);
            }
            for (auto& [id, handler] : commands) {
                JS_FreeValue(context, handler.function);
            }
            for (auto& list : hooks) {
                for (Handler& handler : list) {
                    JS_FreeValue(context, handler.function);
                }
            }
            for (auto& [name, handler] : markupTags) {
                JS_FreeValue(context, handler.function);
            }
            for (Slot& slot : slots) {
                JS_FreeValue(context, slot.api);
            }
            for (const JSValue value : {functionPrototype, builtinCapture, safeCapture, tick, spin}) {
                JS_FreeValue(context, value);
            }
            JS_FreeContext(context);
        }
        if (runtime != nullptr) {
            JS_FreeRuntime(runtime);
        }
    }

    static Impl& from(JSContext* ctx) { return *static_cast<Impl*>(JS_GetContextOpaque(ctx)); }

    [[nodiscard]] const std::string& slotName(int slot) const {
        static const std::string kScript = "script";
        return slot >= 0 && static_cast<std::size_t>(slot) < slots.size() ? slots[static_cast<std::size_t>(slot)].id
                                                                          : kScript;
    }

    // Плагин, которому принадлежит модуль: по папке плагина (имя модуля — папка, как она написана, и путь
    // внутри неё без "." и "..": так его строят loadModule и normalizeModule), модуль без манифеста — по
    // looseModules. -1 — не модуль плагина: код eval и new Function (QuickJS компилирует его под именем
    // "<input>"), код команды script.
    [[nodiscard]] int slotOfModule(std::string_view moduleName) const {
        int best = -1;
        std::size_t bestLength = 0;
        for (std::size_t i = 1; i < slots.size(); ++i) {
            const std::string& root = slots[i].root;
            if (!root.empty() && root.size() > bestLength && moduleName.size() > root.size() &&
                moduleName.starts_with(root)) {
                best = static_cast<int>(i);
                bestLength = root.size();
            }
        }
        if (best < 0) {
            // Место, загруженное заново уже с манифестом, — только по папке.
            if (const auto it = looseModules.find(moduleName);
                it != looseModules.end() && slots[static_cast<std::size_t>(it->second)].root.empty()) {
                best = it->second;
            }
        }
        return best;
    }

    // Файл (имя модуля, как его строит normalizeModule), который могут импортировать модули плагина slot:
    // путь с "/" (не имя модуля API "rccfrg@<id>") в папке плагина, и модуль этого файла — его же (не
    // плагина, чья папка вложена в его папку); у плагина без манифеста папки нет — откуда угодно.
    [[nodiscard]] bool mayImport(int slot, const std::string& file) const {
        if (file.find('/') == std::string::npos || file.starts_with(kApiModulePrefix) ||
            file.starts_with(kDeniedModulePrefix)) {
            return false;
        }
        const std::string& root = slots[static_cast<std::size_t>(slot)].root;
        return root.empty() || (file.starts_with(root) && slotOfModule(file) == slot);
    }

    [[nodiscard]] int slotOf(std::string_view id) const {
        for (std::size_t i = 0; i < slots.size(); ++i) {
            if (slots[i].id == id) {
                return static_cast<int>(i);
            }
        }
        return -1;
    }

    // --- выполнение ---------------------------------------------------------------------

    // Перед каждым входом в JS: отсчёт времени и вершина стека (вызовы идут с разной глубины).
    void arm() {
        deadline = Clock::now() + std::chrono::milliseconds(limits.callMilliseconds);
        lateInterrupts = 0;
        JS_UpdateStackTop(runtime);
    }

    void disarm() { deadline = Clock::time_point::max(); }

    // Одна проверка прерывания QuickJS: вызов пустой функции. Прерывание (в expire — счётчик начат заново)
    // забирается.
    void tickOnce(JSContext* ctx) const {
        if (JS_IsException(JS_Call(ctx, tick, JS_UNDEFINED, 0, nullptr))) {
            JS_FreeValue(ctx, JS_GetException(ctx));
        }
    }

    enum class Burn : std::uint8_t {
        Done, // ровно столько проверок, счётчик не доходил до нуля
        Reset, // счётчик дошёл до нуля и начат заново: он в начале, вызов прерван тут же
        Unknown, // spin не выполнился: сколько проверок прошло — неизвестно
    };

    // polls проверок прерывания: шагами spin, остаток — вызовами tick (ticking).
    Burn burn(JSContext* ctx, int polls, bool useSpin) {
        if (useSpin && spinStep > 0 && polls >= spinBase + spinStep) {
            const int steps = (polls - spinBase) / spinStep;
            JSValueConst args[] = {JS_NewInt32(ctx, steps), JS_FALSE};
            if (JS_IsException(JS_Call(ctx, spin, JS_UNDEFINED, 2, args))) {
                JS_FreeValue(ctx, JS_GetException(ctx));
                return counterReset ? Burn::Reset : Burn::Unknown;
            }
            polls -= spinBase + steps * spinStep;
        }
        for (; polls > 0; --polls) {
            tickOnce(ctx);
            if (counterReset) {
                return Burn::Reset;
            }
        }
        return Burn::Done;
    }

    // Обработчик прерывания — на каждой следующей проверке (вход в любую функцию, переход цикла), а не через
    // interruptPeriod: счётчик QuickJS доводится до 1 (interruptPeriod - 1 проверок от начала) циклом spin —
    // втрое дешевле прежних 9999 вызовов tick: столько стоит каждое прерывание после лимита, которое QuickJS
    // забирает раз за разом (список using). Зовут со второго прерывания после лимита interrupt и dispatch (см.
    // interrupt). Исключение в среде (обычно его нет) остаётся.
    void expire(JSContext* ctx) {
        if (interruptPeriod == 0) {
            return;
        }
        JSValue pending = JS_GetException(ctx);
        ticking = true;
        if (limits.stackBytes != 0) {
            JS_SetMaxStackSize(runtime, limits.stackBytes + kExpireStackBytes);
        }
        // Счётчик был не в начале (обработчик позван из regexp — у того свой счётчик; из функции API): дошёл до
        // нуля и начат заново — от начала ещё раз. spin не выполнился — дальше только tick, тоже с начала. Проходов
        // не больше четырёх: Reset, Unknown, Reset, Done.
        bool useSpin = true;
        for (int pass = 0; pass < 4; ++pass) {
            counterReset = false;
            const Burn result = burn(ctx, interruptPeriod - 1, useSpin);
            if (result == Burn::Done) {
                break;
            }
            useSpin = useSpin && result != Burn::Unknown;
        }
        if (limits.stackBytes != 0) {
            JS_SetMaxStackSize(runtime, limits.stackBytes);
        }
        ticking = false;
        if (!JS_IsUninitialized(pending)) {
            JS_Throw(ctx, pending);
        }
    }

    // Код движка после кода плагина (вывод ошибки в лог: toString и стек; следующая задача обещаний): после
    // expire первая же проверка прервала бы и встроенный toString ошибки. Обработчик зовётся здесь без лимита —
    // счётчик начат заново, и прерывание после лимита снова первое: код плагина (toString брошенного объекта,
    // задача) идёт до следующего вызова обработчика, и тот прервёт его.
    void relax() {
        if (interruptPeriod == 0) {
            return; // expire не работает — счётчик и не бывает у 1
        }
        const Clock::time_point saved = deadline;
        deadline = Clock::time_point::max();
        tickOnce(context);
        deadline = saved;
        lateInterrupts = 0;
    }

    // Текст значения для лога и для движка вне функций API (report, результат команды и тега). Исключение
    // преобразования — и прерывание по времени в toString объекта — забирается: вернуть его здесь некому,
    // а оставшееся в среде исключение получил бы следующий вызов API любого плагина или загрузка
    // следующего плагина. Аргументы функций API — argString.
    std::string toString(JSValueConst value) {
        const char* text = JS_ToCString(context, value);
        if (text == nullptr) {
            JS_FreeValue(context, JS_GetException(context));
            return "?";
        }
        std::string result = text;
        JS_FreeCString(context, text);
        return result;
    }

    // Строковый аргумент функции API. Исключение в toString объекта — текст "?", как раньше; прерывание по
    // времени (бесконечный цикл в toString) — false: функция возвращает JS_EXCEPTION, ничего не сделав, и
    // прерывание доходит до кода плагина — иначе лимит времени обходился бы.
    bool argString(JSValueConst value, std::string& text) {
        const char* chars = JS_ToCString(context, value);
        if (chars == nullptr) {
            JSValue exception = JS_GetException(context);
            if (JS_IsUncatchableError(exception)) {
                JS_Throw(context, exception);
                return false;
            }
            JS_FreeValue(context, exception);
            text = "?";
            return true;
        }
        text = chars;
        JS_FreeCString(context, chars);
        return true;
    }

    // Исключение — в лог: сообщение и стек JS. Игра продолжается. В среде ничего не остаётся: ни
    // исключение из toString, ни из геттера stack (их код — плагина).
    void report(const std::string& where, JSValue exception) {
        relax();
        std::string message = toString(exception);
        if (JS_IsError(exception)) {
            relax();
            JSValue stack = JS_GetPropertyStr(context, exception, "stack");
            if (JS_IsException(stack)) {
                JS_FreeValue(context, JS_GetException(context));
            } else if (JS_IsString(stack)) {
                message += "\n" + toString(stack);
            }
            JS_FreeValue(context, stack);
        }
        JS_FreeValue(context, exception);
        RCCFRG_LOG_ERROR("plugin", "[%s] %s: %s", slotName(currentSlot).c_str(), where.c_str(), message.c_str());
    }

    void reportPending(const std::string& where) {
        report(where, JS_GetException(context));
        JS_ResetUncatchableError(context);
    }

    // Выполнить отложенные задачи (then у обещаний). false — была ошибка (уже в логе). Задач — не больше
    // kMaxJobsPerCall и не дольше ещё одного лимита после лимита вызова: остальные — в следующем вызове. После
    // лимита каждая задача прерывается, но поток задач (каждая ставит следующую) шёл до kMaxJobsPerCall, а задача
    // с циклом, где QuickJS забирает прерывание, — больше половины миллисекунды: вызов шёл секунды, и каждый
    // следующий — столько же.
    bool runJobs(const std::string& where) {
        const Clock::time_point stop = deadline == Clock::time_point::max()
                                           ? deadline
                                           : deadline + std::chrono::milliseconds(limits.callMilliseconds);
        bool ok = true;
        for (int i = 0; i < kMaxJobsPerCall && JS_IsJobPending(runtime) && Clock::now() <= stop; ++i) {
            relax(); // задача — свой вход в код плагина: прерывание после лимита в ней снова первое
            JSContext* jobContext = nullptr;
            if (JS_ExecutePendingJob(runtime, &jobContext) < 0) {
                reportPending(where);
                ok = false;
            }
        }
        return ok;
    }

    void freeRejection(const Rejection& rejection) {
        JS_FreeValue(context, rejection.promise);
        JS_FreeValue(context, rejection.reason);
    }

    // Обещание больше не ждёт вердикта: ему поставили обработчик или его отклонение пишет сам движок
    // (загрузка модуля).
    void forgetRejection(JSValueConst promise) {
        if (const auto it = rejections.find(JS_VALUE_GET_PTR(promise)); it != rejections.end()) {
            freeRejection(it->second);
            rejections.erase(it);
        }
    }

    // Вердикт после задач вызова (runJobs): обработчика нет и теперь — в лог, от имени плагина, чей код
    // отклонил обещание. Задач больше kMaxJobsPerCall (бесконечная цепочка then) — вердикт всё равно здесь:
    // иначе ошибки такого плагина не доходили бы до лога никогда. toString и геттер stack причины — код
    // плагина: они идут здесь, до disarm, — под лимитом времени вызова. Обещания, которые отклонили они, ждут
    // следующего вызова (или освобождаются с контекстом): иначе такой toString не давал бы вызову кончиться.
    void reportRejections() {
        std::vector<Rejection> list;
        list.reserve(rejections.size());
        for (const auto& [promise, rejection] : rejections) {
            list.push_back(rejection);
        }
        rejections.clear();
        std::sort(list.begin(), list.end(), [](const Rejection& a, const Rejection& b) { return a.order < b.order; });
        const int previous = currentSlot;
        std::size_t shown = 0;
        std::map<int, std::size_t> more; // место плагина → сколько не показано
        for (const Rejection& rejection : list) {
            JS_FreeValue(context, rejection.promise);
            if (shown < kMaxRejectionReports) {
                ++shown;
                currentSlot = rejection.slot; // и обещания, отклонённые toString причины, — его
                report("async-функция", rejection.reason);
            } else {
                ++more[rejection.slot];
                JS_FreeValue(context, rejection.reason);
            }
        }
        currentSlot = previous;
        for (const auto& [slot, count] : more) {
            RCCFRG_LOG_ERROR("plugin", "[%s] async-функция: ещё %zu отклонённых обещаний без обработчика",
                             slotName(slot).c_str(), count);
        }
    }

    // Результат вызова: исключение — в лог и undefined.
    JSValue finish(JSValue result, const std::string& where) {
        if (JS_IsException(result)) {
            reportPending(where);
            result = JS_UNDEFINED;
        }
        runJobs(where);
        reportRejections();
        disarm();
        return result;
    }

    JSValue call(const Handler& handler, int argc, JSValueConst* argv, const std::string& where) {
        const int previous = currentSlot;
        currentSlot = handler.slot;
        const bool profiled = core::profiler().enabled();
        const auto started = profiled ? Clock::now() : Clock::time_point{};
        JSValue result = JS_UNDEFINED;
        {
            RCCFRG_PROFILE_ZONE(core::ProfilePhase::Plugins, "Плагин");
            arm();
            result = finish(JS_Call(context, handler.function, JS_UNDEFINED, argc, argv), where);
        }
        if (profiled) {
            // Время обработчика — в таблицу медленного профайлера (решение 1 плана M6e).
            core::profiler().addSlow({core::ProfileSource::Kind::Plugin, {}, 0, -1, slotName(handler.slot), where},
                                     std::chrono::duration<double, std::milli>(Clock::now() - started).count());
        }
        currentSlot = previous;
        return result;
    }

    // Обработчики события: своя копия списка (обработчик может подписать новый).
    std::vector<Handler> hookHandlers(Hook hook) const { return hooks[static_cast<std::size_t>(hook)]; }

    // --- API rccfrg: общий вход ----------------------------------------------------------

    // Каждая функция API — JS_NewCFunctionData: magic — строка таблицы API, data[0] — место плагина.
    // Разрешение проверяется здесь, по таблице (решение 2 плана M6c).
    static JSValue dispatch(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv, int magic, JSValueConst* data) {
        Impl& self = from(ctx);
        // Время вызова вышло, а код плагина идёт: прерывание забрал QuickJS (исполнитель new Promise,
        // Promise.all…) и сделал из него отклонённое обещание. Функция API не выполняется, а прерывает вызов
        // заново — как обработчик прерывания: InternalError, который не ловится try/catch.
        if (Clock::now() > self.deadline) {
            if (++self.lateInterrupts > 1) {
                self.expire(ctx);
            }
            JS_ThrowInternalError(ctx, "interrupted");
            JSValue error = JS_GetException(ctx);
            JS_SetUncatchableError(ctx, error);
            return JS_Throw(ctx, error);
        }
        int slot = 0;
        if (JS_ToInt32(ctx, &slot, data[0]) < 0 || slot < 0 || static_cast<std::size_t>(slot) >= self.slots.size()) {
            return JS_ThrowInternalError(ctx, "неизвестный плагин");
        }
        const PluginApiEntry& entry = pluginApi()[static_cast<std::size_t>(magic)];
        const Slot& owner = self.slots[static_cast<std::size_t>(slot)];
        if (!entry.permission.empty() && !owner.allows(entry.permission)) {
            RCCFRG_LOG_ERROR("plugin", "[%s] %.*s: нет разрешения «%.*s» — добавьте его в \"permissions\" plugin.json",
                             owner.id.c_str(), static_cast<int>(entry.name.size()), entry.name.data(),
                             static_cast<int>(entry.permission.size()), entry.permission.data());
            return JS_UNDEFINED;
        }
        const int previous = self.callerSlot;
        self.callerSlot = slot;
        JSValue result = self.functions[static_cast<std::size_t>(magic)](self, ctx, argc, argv);
        self.callerSlot = previous;
        if (!JS_IsException(result) && JS_HasException(ctx)) {
            JS_FreeValue(ctx, result); // исключение при сборке результата (нехватка памяти) — дальше, в плагин
            return JS_EXCEPTION;
        }
        return result;
    }

    [[nodiscard]] Slot& caller() { return slots[static_cast<std::size_t>(callerSlot)]; }

    // Снять всё, что зарегистрировал плагин: команды, хуки, теги. Плагин, упавший при загрузке, иначе
    // продолжал бы работать тем, что успел зарегистрировать, хотя в списке он «не загружен».
    void unregisterSlot(int slot) {
        const auto release = [&](Handler& handler) {
            if (handler.slot != slot) {
                return false;
            }
            JS_FreeValue(context, handler.function);
            return true;
        };
        std::erase_if(commands, [&](auto& entry) { return release(entry.second); });
        std::erase_if(markupTags, [&](auto& entry) { return release(entry.second); });
        for (std::vector<Handler>& list : hooks) {
            std::erase_if(list, release);
        }
    }

    // Отклонённое обещание, которое никто не ждёт (ошибка в async-обработчике), — в лог, как исключение:
    // иначе оно пропадало молча. QuickJS сообщает об отклонении сразу, пока обработчика ещё нет (handled —
    // false), а когда его ставят (await, .catch, then), — ещё раз, с handled. Так что здесь только список:
    // async-функция, которая бросает до первого await, под try/await или с .catch, — не ошибка. Вердикт —
    // после задач (reportRejections), как js_std_promise_rejection_check в quickjs-libc; кода плагина
    // (toString причины) здесь, внутри механизма обещаний QuickJS, нет.
    static void promiseRejected(JSContext* ctx, JSValueConst promise, JSValueConst reason, bool handled, void* opaque) {
        auto& self = *static_cast<Impl*>(opaque);
        if (handled) {
            self.forgetRejection(promise);
        } else if (const auto [it, inserted] = self.rejections.try_emplace(JS_VALUE_GET_PTR(promise)); inserted) {
            // QuickJS зовёт так раз на обещание: отклоняется оно однажды.
            it->second = {JS_DupValue(ctx, promise), JS_DupValue(ctx, reason), self.currentSlot, ++self.rejectionCount};
        }
    }

    // Значение для сообщения об ошибке — без кода плагина: toString объекта не вызывается (бесконечный цикл
    // в нём прерывался бы здесь, и прерывание сменялось бы RangeError, который ловит try/catch, — лимит
    // времени обходился бы). Строка — в кавычках и не длиннее 40 байт. nullopt — не хватило памяти
    // (исключение уже в среде).
    static std::optional<std::string> describe(JSContext* ctx, JSValueConst value) {
        if (JS_IsSymbol(value)) {
            return "символ";
        }
        if (JS_IsFunction(ctx, value)) {
            return "функция";
        }
        if (JS_IsObject(value)) {
            return "объект";
        }
        const char* chars = JS_ToCString(ctx, value); // число, строка, true, null, undefined, BigInt
        if (chars == nullptr) {
            return std::nullopt;
        }
        std::string text = chars;
        JS_FreeCString(ctx, chars);
        if (!JS_IsString(value)) {
            return JS_IsBigInt(value) ? text + "n" : text;
        }
        constexpr std::size_t kShown = 40;
        if (text.size() > kShown) {
            std::size_t cut = kShown;
            while (cut > 0 && (static_cast<unsigned char>(text[cut]) & 0xC0) == 0x80) {
                --cut; // не посреди символа UTF-8
            }
            text = text.substr(0, cut) + "…";
        }
        return "\"" + text + "\" (строка)";
    }

    // ID — целое число или строка из одних цифр ("6"): строкой ID отдаёт само API — аргумент тега
    // {p:имя:6}, ключи state.items() в for…in и Object.keys, — и в M6 (уровень API 2) JS_ToInt32 её
    // принимал. Остальное — RangeError: JS_ToInt32 превращал undefined, NaN, "abc", "" и " " в 0, а 0 в API
    // партии — «вся партия» (пропущенный необязательный аргумент накладывал состояние на всех), а
    // 2**32 + 5 — в 5.
    static bool readId(JSContext* ctx, JSValueConst value, int& id, int min = 1) {
        double number = -1.0;
        if (JS_IsNumber(value)) {
            if (JS_ToFloat64(ctx, &number, value) < 0) {
                return false;
            }
        } else if (JS_IsString(value)) {
            std::size_t length = 0;
            const char* chars = JS_ToCStringLen(ctx, &length, value); // с длиной: "6\0x" — не "6"
            if (chars == nullptr) {
                return false; // не хватило памяти — исключение уже в среде
            }
            number = digitsValue({chars, length});
            JS_FreeCString(ctx, chars);
        }
        if (number != std::trunc(number) || number < min || number > kMaxId) {
            const std::optional<std::string> shown = describe(ctx, value);
            if (shown) {
                JS_ThrowRangeError(ctx, "ID должен быть целым от %d до %d, а не %s", min, kMaxId, shown->c_str());
            }
            return false;
        }
        id = static_cast<int>(number);
        return true;
    }

    static bool readInt(JSContext* ctx, JSValueConst value, int& result) {
        double number = 0.0;
        if (JS_ToFloat64(ctx, &number, value) < 0) {
            return false;
        }
        constexpr double kMin = std::numeric_limits<int>::min();
        constexpr double kMax = std::numeric_limits<int>::max();
        result = static_cast<int>(number != number ? 0.0 : number < kMin ? kMin : number > kMax ? kMax : number);
        return true;
    }

    // --- commands, events, markup ---

    static JSValue registerCommand(Impl& self, JSContext* ctx, int argc, JSValueConst* argv) {
        if (argc < 2 || !JS_IsString(argv[0]) || !JS_IsFunction(ctx, argv[1])) {
            return JS_ThrowTypeError(ctx, "commands.register(id: string, handler: function)");
        }
        std::string id;
        if (!self.argString(argv[0], id)) {
            return JS_EXCEPTION;
        }
        if (id.empty()) {
            return JS_ThrowTypeError(ctx, "commands.register: пустой ID команды");
        }
        auto [it, inserted] = self.commands.try_emplace(id);
        if (!inserted) {
            RCCFRG_LOG_WARN("plugin", "[%s] команда \"%s\" уже была (из плагина %s) и заменена",
                            self.caller().id.c_str(), id.c_str(), self.slotName(it->second.slot).c_str());
            JS_FreeValue(ctx, it->second.function);
        }
        it->second = {JS_DupValue(ctx, argv[1]), self.callerSlot};
        return JS_UNDEFINED;
    }

    static JSValue onEvent(Impl& self, JSContext* ctx, int argc, JSValueConst* argv) {
        if (argc < 2 || !JS_IsString(argv[0]) || !JS_IsFunction(ctx, argv[1])) {
            return JS_ThrowTypeError(ctx, "events.on(name: string, handler: function)");
        }
        const Slot& owner = self.caller();
        std::string name;
        if (!self.argString(argv[0], name)) {
            return JS_EXCEPTION;
        }
        const PluginApiEntry* entry = findPluginApi(name, PluginApiKind::Event);
        if (entry == nullptr || !entry->availableAt(owner.level)) {
            std::string known;
            for (const PluginApiEntry& candidate : pluginApi()) {
                if (candidate.kind == PluginApiKind::Event && candidate.availableAt(owner.level)) {
                    known += (known.empty() ? "" : ", ") + std::string(candidate.name);
                }
            }
            return JS_ThrowTypeError(ctx, "events.on: неизвестное событие \"%s\" (на уровне API %d есть %s)",
                                     name.c_str(), owner.level, known.c_str());
        }
        if (!entry->permission.empty() && !owner.allows(entry->permission)) {
            RCCFRG_LOG_ERROR(
                "plugin", "[%s] events.on(\"%s\"): нет разрешения «%.*s» — добавьте его в \"permissions\" plugin.json",
                owner.id.c_str(), name.c_str(), static_cast<int>(entry->permission.size()), entry->permission.data());
            return JS_UNDEFINED;
        }
        const auto hook = static_cast<std::size_t>(std::find(std::begin(kHookNames), std::end(kHookNames), name) -
                                                   std::begin(kHookNames));
        if (hook >= self.hooks.size()) {
            return JS_ThrowInternalError(ctx, "events.on: событие \"%s\" не реализовано", name.c_str());
        }
        self.hooks[hook].push_back({JS_DupValue(ctx, argv[1]), self.callerSlot});
        return JS_UNDEFINED;
    }

    static JSValue registerMarkup(Impl& self, JSContext* ctx, int argc, JSValueConst* argv) {
        if (argc < 2 || !JS_IsString(argv[0]) || !JS_IsFunction(ctx, argv[1])) {
            return JS_ThrowTypeError(ctx, "markup.register(name: string, handler: (arg) => string)");
        }
        std::string name;
        if (!self.argString(argv[0], name)) {
            return JS_EXCEPTION;
        }
        const bool valid = !name.empty() && std::all_of(name.begin(), name.end(), [](char c) {
            return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-' ||
                   c == '.';
        });
        if (!valid) {
            return JS_ThrowTypeError(ctx, "markup.register: имя тега — латинские буквы, цифры, «_», «-» и «.»");
        }
        auto [it, inserted] = self.markupTags.try_emplace(name);
        if (!inserted) {
            RCCFRG_LOG_WARN("plugin", "[%s] тег {p:%s} уже был (из плагина %s) и заменён", self.caller().id.c_str(),
                            name.c_str(), self.slotName(it->second.slot).c_str());
            JS_FreeValue(ctx, it->second.function);
        }
        it->second = {JS_DupValue(ctx, argv[1]), self.callerSlot};
        return JS_UNDEFINED;
    }

    // --- state ---

    static JSValue getSwitch(Impl& self, JSContext* ctx, int argc, JSValueConst* argv) {
        int id = 0;
        if (argc < 1 || !readId(ctx, argv[0], id)) {
            return argc < 1 ? JS_ThrowTypeError(ctx, "state.getSwitch(id)") : JS_EXCEPTION;
        }
        return JS_NewBool(ctx, self.state.switchValue(id));
    }

    static JSValue setSwitch(Impl& self, JSContext* ctx, int argc, JSValueConst* argv) {
        int id = 0;
        if (argc < 2 || !readId(ctx, argv[0], id)) {
            return argc < 2 ? JS_ThrowTypeError(ctx, "state.setSwitch(id, value)") : JS_EXCEPTION;
        }
        const int value = JS_ToBool(ctx, argv[1]);
        if (value < 0) {
            return JS_EXCEPTION;
        }
        self.state.setSwitch(id, value != 0);
        return JS_UNDEFINED;
    }

    static JSValue getVariable(Impl& self, JSContext* ctx, int argc, JSValueConst* argv) {
        int id = 0;
        if (argc < 1 || !readId(ctx, argv[0], id)) {
            return argc < 1 ? JS_ThrowTypeError(ctx, "state.getVariable(id)") : JS_EXCEPTION;
        }
        return JS_NewInt32(ctx, self.state.variable(id));
    }

    static JSValue setVariable(Impl& self, JSContext* ctx, int argc, JSValueConst* argv) {
        int id = 0;
        if (argc < 2 || !readId(ctx, argv[0], id)) {
            return argc < 2 ? JS_ThrowTypeError(ctx, "state.setVariable(id, value)") : JS_EXCEPTION;
        }
        // Переменные целые: дробное округляется к нулю, слишком большое — ограничивается.
        int value = 0;
        if (!readInt(ctx, argv[1], value)) {
            return JS_EXCEPTION;
        }
        self.state.setVariable(id, value);
        return JS_UNDEFINED;
    }

    static JSValue gold(Impl& self, JSContext* ctx, int, JSValueConst*) { return JS_NewInt32(ctx, self.state.gold()); }

    // { "1": 2, "3": 1 } — ID → количество.
    static JSValue countsObject(JSContext* ctx, const std::map<int, int>& counts) {
        JSValue object = JS_NewObject(ctx);
        for (const auto& [id, count] : counts) {
            setIndex(ctx, object, static_cast<std::uint32_t>(id), JS_NewInt32(ctx, count));
        }
        return object;
    }

    static JSValue items(Impl& self, JSContext* ctx, int, JSValueConst*) {
        return countsObject(ctx, self.state.items());
    }

    // Снаряжение в инвентаре по видам (решение 2 плана M5d): { ID: количество }.
    static JSValue weapons(Impl& self, JSContext* ctx, int, JSValueConst*) {
        return countsObject(ctx, self.state.items(data::ItemKind::Weapon));
    }

    static JSValue armors(Impl& self, JSContext* ctx, int, JSValueConst*) {
        return countsObject(ctx, self.state.items(data::ItemKind::Armor));
    }

    static JSValue accessories(Impl& self, JSContext* ctx, int, JSValueConst*) {
        return countsObject(ctx, self.state.items(data::ItemKind::Accessory));
    }

    // [ { id, level, exp, hp, mp, states, equipment: { слот: ID } } ] по порядку партии.
    static JSValue party(Impl& self, JSContext* ctx, int, JSValueConst*) {
        const gameplay::GameState& state = self.state;
        JSValue list = JS_NewArray(ctx);
        std::uint32_t index = 0;
        for (const int id : state.party()) {
            const gameplay::ActorState* actor = state.actor(id);
            JSValue member = JS_NewObject(ctx);
            setField(ctx, member, "id", JS_NewInt32(ctx, id));
            if (actor != nullptr) {
                setField(ctx, member, "level", JS_NewInt32(ctx, actor->level));
                setField(ctx, member, "exp", JS_NewInt32(ctx, actor->exp));
                setField(ctx, member, "hp", JS_NewInt32(ctx, actor->hp));
                setField(ctx, member, "mp", JS_NewInt32(ctx, actor->mp));
                JSValue states = JS_NewArray(ctx);
                std::uint32_t s = 0;
                for (const gameplay::StateInstance& instance : actor->states) {
                    setIndex(ctx, states, s++, JS_NewInt32(ctx, instance.id));
                }
                setField(ctx, member, "states", states);
                JSValue slots = JS_NewObject(ctx);
                for (const auto& [slot, equipmentId] : actor->equipment) {
                    setField(ctx, slots, slot.c_str(), JS_NewInt32(ctx, equipmentId.id));
                }
                setField(ctx, member, "equipment", slots);
            }
            setIndex(ctx, list, index++, member);
        }
        return list;
    }

    // --- storage, log ---

    static JSValue log(Impl& self, JSContext*, int argc, JSValueConst* argv) {
        std::string text;
        for (int i = 0; i < argc; ++i) {
            std::string part;
            if (!self.argString(argv[i], part)) {
                return JS_EXCEPTION;
            }
            text += (i > 0 ? " " : "") + part;
        }
        RCCFRG_LOG_INFO("plugin", "[%s] %s", self.caller().id.c_str(), text.c_str());
        return JS_UNDEFINED;
    }

    // storage.get(key) — значение или undefined; storage.set(key, value) — запомнить (undefined —
    // забыть). Значение — то, что переживает JSON.stringify.
    static JSValue storageGet(Impl& self, JSContext* ctx, int argc, JSValueConst* argv) {
        if (argc < 1) {
            return JS_ThrowTypeError(ctx, "storage.get(key)");
        }
        std::string key;
        if (!self.argString(argv[0], key)) {
            return JS_EXCEPTION;
        }
        const auto owner = self.storage.find(self.caller().id);
        if (owner == self.storage.end()) {
            return JS_UNDEFINED;
        }
        const auto it = owner->second.find(key);
        if (it == owner->second.end()) {
            return JS_UNDEFINED;
        }
        return JS_ParseJSON(ctx, it->second.c_str(), it->second.size(), "storage");
    }

    static JSValue storageSet(Impl& self, JSContext* ctx, int argc, JSValueConst* argv) {
        if (argc < 2) {
            return JS_ThrowTypeError(ctx, "storage.set(key, value)");
        }
        const std::string& plugin = self.caller().id;
        std::string key;
        if (!self.argString(argv[0], key)) {
            return JS_EXCEPTION; // прерван по времени — ничего не записано (раньше — значение под ключом "?")
        }
        // Строка JS с одиночным суррогатом UTF-16 (обрезанный эмодзи) — не UTF-8 и не JSON для сохранения:
        // такой ключ ронял запись сохранения, а значение пропадало вместе с данными всех плагинов.
        if (!validUtf8(key)) {
            return JS_ThrowTypeError(ctx, "storage.set: в ключе одиночный суррогат UTF-16 — так не сохранить");
        }
        if (JS_IsUndefined(argv[1])) {
            self.storage[plugin].erase(key);
            return JS_UNDEFINED;
        }
        JSValue json = JS_JSONStringify(ctx, argv[1], JS_UNDEFINED, JS_UNDEFINED);
        if (JS_IsException(json)) {
            return json;
        }
        if (JS_IsUndefined(json)) {
            return JS_ThrowTypeError(ctx, "storage.set: значение не переводится в JSON");
        }
        std::string text;
        const bool read = self.argString(json, text);
        JS_FreeValue(ctx, json);
        if (!read) {
            return JS_EXCEPTION;
        }
        if (!nlohmann::json::accept(text)) {
            return JS_ThrowTypeError(ctx, "storage.set: в значении одиночный суррогат UTF-16 — так не сохранить");
        }
        // Глубже — сохранение записалось бы, а загрузить его (и все следующие: значение в них то же) было бы
        // нельзя.
        if (jsonDepth(text) > kMaxStorageDepth) {
            return JS_ThrowTypeError(ctx,
                                     "storage.set: вложенность значения больше %zu уровней — сохранение с ним не "
                                     "загрузится",
                                     kMaxStorageDepth);
        }
        self.storage[plugin][key] = std::move(text);
        return JS_UNDEFINED;
    }

    // --- inventory, party (уровень 2) ---

    // Правила партии: без базы данных — нельзя (ошибка в логе).
    std::optional<gameplay::Party> rules(std::string_view function) {
        if (database == nullptr) {
            RCCFRG_LOG_ERROR("plugin", "[%s] %.*s: движок запущен без базы данных", caller().id.c_str(),
                             static_cast<int>(function.size()), function.data());
            return std::nullopt;
        }
        return gameplay::Party(state, *database);
    }

    static JSValue changeGold(Impl& self, JSContext* ctx, int argc, JSValueConst* argv) {
        int delta = 0;
        if (argc < 1 || !readInt(ctx, argv[0], delta)) {
            return argc < 1 ? JS_ThrowTypeError(ctx, "inventory.changeGold(delta)") : JS_EXCEPTION;
        }
        if (auto party = self.rules("inventory.changeGold")) {
            party->changeGold(delta);
        }
        return JS_UNDEFINED;
    }

    static JSValue changeItems(Impl& self, JSContext* ctx, int argc, JSValueConst* argv) {
        if (argc < 3 || !JS_IsString(argv[0])) {
            return JS_ThrowTypeError(
                ctx, "inventory.change(kind: \"item\" | \"weapon\" | \"armor\" | \"accessory\", id, delta)");
        }
        std::string key;
        if (!self.argString(argv[0], key)) {
            return JS_EXCEPTION;
        }
        const std::optional<data::ItemKind> kind = data::itemKindByKey(key);
        if (!kind) {
            return JS_ThrowTypeError(ctx, "inventory.change: вид — \"item\", \"weapon\", \"armor\" или \"accessory\"");
        }
        int id = 0;
        int delta = 0;
        if (!readId(ctx, argv[1], id) || !readInt(ctx, argv[2], delta)) {
            return JS_EXCEPTION;
        }
        if (auto party = self.rules("inventory.change")) {
            party->changeItems(*kind, id, delta);
        }
        return JS_UNDEFINED;
    }

    static JSValue partyAdd(Impl& self, JSContext* ctx, int argc, JSValueConst* argv) {
        int id = 0;
        if (argc < 1 || !readId(ctx, argv[0], id)) {
            return argc < 1 ? JS_ThrowTypeError(ctx, "party.add(actorId)") : JS_EXCEPTION;
        }
        auto party = self.rules("party.add");
        return JS_NewBool(ctx, party && party->add(id));
    }

    static JSValue partyRemove(Impl& self, JSContext* ctx, int argc, JSValueConst* argv) {
        int id = 0;
        if (argc < 1 || !readId(ctx, argv[0], id)) {
            return argc < 1 ? JS_ThrowTypeError(ctx, "party.remove(actorId)") : JS_EXCEPTION;
        }
        auto party = self.rules("party.remove");
        return JS_NewBool(ctx, party && party->remove(id));
    }

    // ID персонажа или 0 — вся партия.
    static JSValue partyChangeHp(Impl& self, JSContext* ctx, int argc, JSValueConst* argv) {
        int id = 0;
        int delta = 0;
        if (argc < 2) {
            return JS_ThrowTypeError(ctx, "party.changeHp(actorId, delta, canKnockOut?)");
        }
        if (!readId(ctx, argv[0], id, 0) || !readInt(ctx, argv[1], delta)) {
            return JS_EXCEPTION;
        }
        const bool knockOut = argc > 2 && JS_ToBool(ctx, argv[2]) > 0;
        if (auto party = self.rules("party.changeHp")) {
            party->changeHp(id, delta, knockOut);
        }
        return JS_UNDEFINED;
    }

    static JSValue partyChangeMp(Impl& self, JSContext* ctx, int argc, JSValueConst* argv) {
        int id = 0;
        int delta = 0;
        if (argc < 2) {
            return JS_ThrowTypeError(ctx, "party.changeMp(actorId, delta)");
        }
        if (!readId(ctx, argv[0], id, 0) || !readInt(ctx, argv[1], delta)) {
            return JS_EXCEPTION;
        }
        auto party = self.rules("party.changeMp");
        if (!party) {
            return JS_UNDEFINED;
        }
        const std::vector<int> ids = id == data::kWholeParty ? self.state.party() : std::vector<int>{id};
        for (const int actorId : ids) {
            if (gameplay::ActorState* actor = self.state.actor(actorId); actor != nullptr) {
                const long long sum = static_cast<long long>(actor->mp) + delta;
                actor->mp = static_cast<int>(std::clamp<long long>(sum, 0, party->maxMp(*actor)));
            }
        }
        self.state.markChanged();
        return JS_UNDEFINED;
    }

    static JSValue partyState(Impl& self, JSContext* ctx, int argc, JSValueConst* argv, bool add) {
        int id = 0;
        int stateId = 0;
        if (argc < 2) {
            return JS_ThrowTypeError(ctx,
                                     add ? "party.addState(actorId, stateId)" : "party.removeState(actorId, stateId)");
        }
        if (!readId(ctx, argv[0], id, 0) || !readId(ctx, argv[1], stateId)) {
            return JS_EXCEPTION;
        }
        auto party = self.rules(add ? "party.addState" : "party.removeState");
        return JS_NewBool(ctx, party && (add ? party->addState(id, stateId) : party->removeState(id, stateId)));
    }

    static JSValue partyAddState(Impl& self, JSContext* ctx, int argc, JSValueConst* argv) {
        return partyState(self, ctx, argc, argv, true);
    }

    static JSValue partyRemoveState(Impl& self, JSContext* ctx, int argc, JSValueConst* argv) {
        return partyState(self, ctx, argc, argv, false);
    }

    static JSValue partyChangeLevel(Impl& self, JSContext* ctx, int argc, JSValueConst* argv) {
        int id = 0;
        int delta = 0;
        if (argc < 2) {
            return JS_ThrowTypeError(ctx, "party.changeLevel(actorId, delta)");
        }
        if (!readId(ctx, argv[0], id, 0) || !readInt(ctx, argv[1], delta)) {
            return JS_EXCEPTION;
        }
        if (auto party = self.rules("party.changeLevel")) {
            party->changeLevel(id, delta);
        }
        return JS_UNDEFINED;
    }

    // Реализации строк таблицы API по имени.
    static ApiFunction implementation(std::string_view name) {
        static const std::map<std::string_view, ApiFunction> kFunctions = {
            {"commands.register", registerCommand},
            {"events.on", onEvent},
            {"state.getSwitch", getSwitch},
            {"state.setSwitch", setSwitch},
            {"state.getVariable", getVariable},
            {"state.setVariable", setVariable},
            {"state.gold", gold},
            {"state.items", items},
            {"state.weapons", weapons},
            {"state.armors", armors},
            {"state.accessories", accessories},
            {"state.party", party},
            {"storage.get", storageGet},
            {"storage.set", storageSet},
            {"log", log},
            {"inventory.changeGold", changeGold},
            {"inventory.change", changeItems},
            {"party.add", partyAdd},
            {"party.remove", partyRemove},
            {"party.changeHp", partyChangeHp},
            {"party.changeMp", partyChangeMp},
            {"party.addState", partyAddState},
            {"party.removeState", partyRemoveState},
            {"party.changeLevel", partyChangeLevel},
            {"markup.register", registerMarkup},
        };
        const auto it = kFunctions.find(name);
        return it == kFunctions.end() ? nullptr : it->second;
    }

    // --- модуль "rccfrg" плагина ----------------------------------------------------------

    // Параметры плагина: из проекта по манифесту (неверное — по умолчанию, с предупреждением),
    // замороженный объект.
    JSValue paramsObject(const Slot& slot) {
        std::string json = slot.paramsJson;
        if (slot.manifest != nullptr) {
            std::vector<std::string> errors;
            const data::JsonDocument values = data::JsonDocument::parse(slot.paramsJson, nullptr, false);
            json = data::resolvePluginParams(*slot.manifest, values, &errors).dump();
            for (const std::string& error : errors) {
                RCCFRG_LOG_WARN("plugin", "[%s] %s — взято значение по умолчанию", slot.id.c_str(), error.c_str());
            }
        }
        JSValue params = JS_ParseJSON(context, json.c_str(), json.size(), "params");
        if (JS_IsException(params) || !JS_IsObject(params)) {
            JS_FreeValue(context, JS_GetException(context));
            JS_FreeValue(context, params);
            params = JS_NewObject(context);
        }
        JS_FreezeObject(context, params);
        return params;
    }

    // Объект API места slot: функции своего уровня (таблица API), params. Объекты групп ("state",
    // "inventory"…) — в своей таблице, а не чтением из api: JS_GetPropertyStr нового объекта доходил до
    // Object.prototype и вызывал геттер, который туда поставил загруженный раньше плагин, — вне лимита
    // времени (загрузка ещё не началась), а объект из геттера получал функции этого плагина с его
    // разрешениями. Все группы и функции — свои свойства api: их читает и initApiModule.
    //
    // У api и групп прототипа нет, у функций — свой (functionPrototype): всё, чего у них нет (then при
    // возврате группы из async-функции, toJSON в JSON.stringify, toString и Symbol.toPrimitive при переводе в
    // строку, bind и call у функции), QuickJS искал в Object.prototype и Function.prototype. Геттер, который
    // туда поставил другой плагин, получал this — группу или функцию этого плагина, а её data[0] — место
    // плагина: вызов шёл с его разрешениями.
    //
    // Это защищает только сами объекты и функции API. Встроенные объекты у плагинов общие (один контекст JS),
    // а функция API работает с разрешениями своего плагина, кто бы её ни вызвал: положенная в обычный объект
    // или массив, переданная встроенной функции (Array.prototype[Symbol.iterator] в for…of, Object.keys,
    // then обычного объекта, который вернула async-функция) она достаётся плагину, который их подменил. Так и
    // описано в rccfrg.d.ts: от плагина, подменившего встроенные объекты, разрешения не защищают.
    JSValue buildApi(int slotIndex) {
        const Slot& slot = slots[static_cast<std::size_t>(slotIndex)];
        JSValue api = JS_NewObjectProto(context, JS_NULL);
        JSValue slotValue = JS_NewInt32(context, slotIndex);
        std::map<std::string, JSValue, std::less<>> groups; // группа → её объект (своя ссылка)
        const std::span<const PluginApiEntry> table = pluginApi();
        for (std::size_t i = 0; i < table.size(); ++i) {
            const PluginApiEntry& entry = table[i];
            if (entry.kind == PluginApiKind::Event || !entry.availableAt(slot.level)) {
                continue;
            }
            if (entry.kind == PluginApiKind::Value) {
                if (entry.name == "params") {
                    setField(context, api, "params", paramsObject(slot));
                }
                continue;
            }
            if (functions[i] == nullptr) {
                continue;
            }
            const std::string name(entry.name);
            const std::size_t dot = name.find('.');
            // Имя — как у свойства ("setVariable"): в стеке ошибки — "at setVariable (native)".
            const std::string property = dot == std::string::npos ? name : name.substr(dot + 1);
            JSValue function = JS_NewCFunctionData2(context, dispatch, property.c_str(), entry.arity,
                                                    static_cast<int>(i), 1, &slotValue);
            JS_SetPrototype(context, function, functionPrototype);
            if (dot == std::string::npos) {
                setField(context, api, name.c_str(), function);
                continue;
            }
            const std::string group = name.substr(0, dot);
            auto [it, inserted] = groups.try_emplace(group, JS_UNDEFINED);
            if (inserted) {
                it->second = JS_NewObjectProto(context, JS_NULL);
                setField(context, api, group.c_str(), JS_DupValue(context, it->second));
            }
            setField(context, it->second, property.c_str(), function);
        }
        for (auto& [group, object] : groups) {
            JS_FreeValue(context, object);
        }
        JS_FreeValue(context, slotValue);
        return api;
    }

    // Место плагина: новое или то же (повторная загрузка модуля того же плагина).
    int addSlot(const std::string& id, std::shared_ptr<const data::PluginDef> manifest, const std::string& paramsJson) {
        int index = slotOf(id);
        if (index < 0) {
            slots.push_back({});
            index = static_cast<int>(slots.size()) - 1;
        }
        Slot& slot = slots[static_cast<std::size_t>(index)];
        slot.id = id;
        slot.level = data::kPluginApiLevel;
        if (const data::PluginDef* def = manifest.get()) {
            slot.level = def->api;
        }
        slot.manifest = std::move(manifest);
        slot.paramsJson = paramsJson;
        JS_FreeValue(context, slot.api);
        slot.api = JS_UNDEFINED;
        slot.api = buildApi(index);
        return index;
    }

    static int initApiModule(JSContext* ctx, JSModuleDef* module) {
        Impl& self = from(ctx);
        const JSAtom atom = JS_GetModuleName(ctx, module);
        const char* name = JS_AtomToCString(ctx, atom);
        JS_FreeAtom(ctx, atom);
        if (name == nullptr) {
            return -1;
        }
        const int slot = self.slotOf(std::string_view(name).substr(kApiModulePrefix.size()));
        JS_FreeCString(ctx, name);
        if (slot < 0) {
            return -1;
        }
        const Slot& owner = self.slots[static_cast<std::size_t>(slot)];
        for (const std::string_view exportName : pluginApiExports(owner.level)) {
            const std::string key(exportName);
            if (JS_SetModuleExport(ctx, module, key.c_str(), JS_GetPropertyStr(ctx, owner.api, key.c_str())) < 0) {
                return -1;
            }
        }
        return 0;
    }

    // Имя модуля. Модуль плагина импортирует только свой модуль API ("rccfrg" → "rccfrg@<id>") и файлы
    // своей папки: "./util.js", "../lib/x.js" — от папки импортирующего модуля и не выше папки плагина.
    // Имя файла — папка плагина, как она написана в имени главного модуля, и путь внутри неё без "." и
    // "..": корень архива игры сравнивается с путём по тексту ("./игра.rccpak/", "C:\…\game.rccpak/" на
    // Windows), и сведённое к "/" и без "." имя целиком с ним не совпало бы — файл «не найден».
    // Остальное — "#denied:<имя>" (изоляция плагинов, 04-gameplay-scripting.md: иначе
    // плагин брал бы API с чужими разрешениями и хранилищем или модули чужой папки): "rccfrg@<id>",
    // абсолютные пути и пути не от "./" и "../", а также любой импорт из кода, который не модуль плагина, —
    // eval и new Function, код команды script. Чей такой код, не узнать: currentSlot — чей обработчик идёт,
    // а не кто написал функцию (подменённую плагином встроенную функцию зовёт и код script); у кода script
    // rccfrg — параметр.
    static char* normalizeModule(JSContext* ctx, const char* base, const char* name, void*) {
        Impl& self = from(ctx);
        const std::string_view specifier = name;
        const int owner = self.slotOfModule(base);
        std::string result = std::string(kDeniedModulePrefix) + name;
        if (owner >= 0 && specifier == "rccfrg") {
            result = std::string(kApiModulePrefix) + self.slotName(owner);
        } else if (owner >= 0 && (specifier.starts_with("./") || specifier.starts_with("../")) &&
                   validUtf8(specifier)) {
            const std::string& root = self.slots[static_cast<std::size_t>(owner)].root;
            // Папка импортирующего модуля: у плагина — от его папки (имя начинается с неё: slotOfModule).
            const std::string_view from = std::string_view(base).substr(root.size());
            const std::size_t slash = from.find_last_of('/');
            const std::string path =
                std::string(slash == std::string_view::npos ? std::string_view() : from.substr(0, slash + 1)) + name;
            std::string file;
            if (root.empty()) {
                file = normalPath(path);
            } else if (const std::string inner = innerPath(path); !inner.empty()) {
                file = root + inner;
            }
            if (!file.empty() && self.mayImport(owner, file)) {
                if (root.empty()) {
                    self.looseModules.try_emplace(file, owner);
                }
                result = std::move(file);
            }
        }
        auto* copy = static_cast<char*>(js_malloc(ctx, result.size() + 1));
        if (copy != nullptr) {
            std::memcpy(copy, result.c_str(), result.size() + 1);
        }
        return copy;
    }

    // Импорт: "rccfrg@<id>" — API плагина; остальное — файлы рядом с модулем.
    static JSModuleDef* loadModuleFile(JSContext* ctx, const char* name, void*) {
        Impl& self = from(ctx);
        const std::string_view moduleName = name;
        if (moduleName.starts_with(kDeniedModulePrefix)) {
            JS_ThrowReferenceError(ctx,
                                   "модуль \"%s\" недоступен: модуль плагина импортирует свой \"rccfrg\" и файлы "
                                   "своей папки (\"./…\", \"../…\"), код eval и new Function — ничего",
                                   name + kDeniedModulePrefix.size());
            return nullptr;
        }
        if (moduleName.starts_with(kApiModulePrefix)) {
            const int slot = self.slotOf(moduleName.substr(kApiModulePrefix.size()));
            if (slot < 0) {
                JS_ThrowReferenceError(ctx, "модуль \"rccfrg\": плагин не найден");
                return nullptr;
            }
            JSModuleDef* module = JS_NewCModule(ctx, name, initApiModule);
            if (module == nullptr) {
                return nullptr;
            }
            for (const std::string_view exportName :
                 pluginApiExports(self.slots[static_cast<std::size_t>(slot)].level)) {
                JS_AddModuleExport(ctx, module, std::string(exportName).c_str());
            }
            return module;
        }
        const std::string path = name;
        if (path.find('/') == std::string::npos || !core::fileExists(path)) {
            JS_ThrowReferenceError(ctx, "модуль \"%s\" не найден (есть \"rccfrg\" и файлы плагина)", name);
            return nullptr;
        }
        // По тексту путь в папке плагина (normalizeModule) — и на диске тоже: символьная ссылка в папке.
        const int owner = self.slotOfModule(moduleName);
        const std::string* root = owner >= 0 ? &self.slots[static_cast<std::size_t>(owner)].root : nullptr;
        if (root == nullptr || (!root->empty() && !insideOnDisk(path, *root))) {
            JS_ThrowReferenceError(ctx, "модуль \"%s\" недоступен: на диске он вне папки плагина (символьная ссылка)",
                                   name);
            return nullptr;
        }
        const auto bytes = core::readFile(path);
        if (!bytes) {
            JS_ThrowReferenceError(ctx, "не удалось прочитать модуль \"%s\"", name);
            return nullptr;
        }
        const std::string source(bytes->begin(), bytes->end());
        JSValue compiled =
            JS_Eval(ctx, source.c_str(), source.size(), name, JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY);
        if (JS_IsException(compiled)) {
            return nullptr;
        }
        auto* module = static_cast<JSModuleDef*>(JS_VALUE_GET_PTR(compiled));
        JS_FreeValue(ctx, compiled);
        return module;
    }

    // Обработчик прерывания: QuickJS зовёт его раз в interruptPeriod проверок. Время вызова вышло —
    // прерывание (InternalError, не ловится try/catch).
    //
    // QuickJS забирает исключение — и прерывание — из кода плагина, который вызывает сам: исполнитель new
    // Promise, resolve в Promise.all/race/any, задача thenable, return() итератора при выходе из for…of по
    // исключению (JS_IteratorClose), dispose при using с исключением (SuppressedError). Бесконечный цикл там
    // прерывался, цикл снаружи с try/catch звал его снова — и следующее прерывание через interruptPeriod
    // проверок снова приходилось на него: вызов шёл вечно, и без вызовов API. Код плагина идёт и после
    // прерывания — значит, его забрали: со второго прерывания оно на каждой проверке (expire). Тогда такой код
    // после лимита и не начинается (прерван вход в него), а забранное прерывание сменяется новым на ближайшей
    // проверке снаружи — вызов кончается. Пока expire доводит счётчик (ticking), обработчик только отмечает,
    // что счётчик начат заново, и прерывает свой вызов tick или spin.
    static int interrupt(JSContext* ctx, void* opaque) {
        Impl& self = *static_cast<Impl*>(opaque);
        if (self.ticking) {
            self.counterReset = true;
            return 1;
        }
        if (Clock::now() <= self.deadline) {
            return 0;
        }
        if (++self.lateInterrupts > 1) {
            self.expire(ctx);
        }
        return 1;
    }

    static JSValue nothing(JSContext*, JSValueConst, int, JSValueConst*, int, JSValueConst*) { return JS_UNDEFINED; }

    // Вызовов tick до того, как счётчик дойдёт до нуля и начнётся заново (ticking); 0 — так и не начался.
    int ticksToReset() {
        constexpr int kMaxPeriod = 1 << 20;
        counterReset = false;
        int ticks = 0;
        while (!counterReset && ticks < kMaxPeriod) {
            tickOnce(context);
            ++ticks;
        }
        return counterReset ? ticks : 0;
    }

    // Проверок прерывания в вызове spin(steps) — от начала счётчика (после ticksToReset).
    int spinPolls(int steps) {
        JSValueConst args[] = {JS_NewInt32(context, steps), JS_FALSE};
        if (JS_IsException(JS_Call(context, spin, JS_UNDEFINED, 2, args))) {
            JS_FreeValue(context, JS_GetException(context));
            return -1;
        }
        return interruptPeriod - ticksToReset();
    }

    // Период проверок прерывания: пустыми вызовами — до того, как счётчик начат заново, и потом до следующего
    // раза. tick — функция с данными (JS_NewCFunctionData) и length 0: её вызов проверяет прерывание, но не
    // стек — и не бросает. Потом — проверок в spin: на вызов и на шаг цикла. Счёт проверяется: expire из
    // начала счётчика и из середины доводит его до 1 — следующий вызов tick начинает его заново. Не сошлось —
    // expire только вызовами tick.
    void measureInterrupts() {
        tick = JS_NewCFunctionData(context, nothing, 0, 0, 0, nullptr);
        if (JS_IsException(tick)) {
            JS_FreeValue(context, JS_GetException(context));
            tick = JS_UNDEFINED;
            return;
        }
        ticking = true;
        (void)ticksToReset();
        interruptPeriod = ticksToReset();
        std::string source = "(function (n, f) { while (n-- > 0) {";
        for (int i = 0; i < kSpinPolls; ++i) {
            source += " while (f);";
        }
        source += " } })";
        spin = JS_Eval(context, source.c_str(), source.size(), "<rccfrg>", JS_EVAL_TYPE_GLOBAL);
        if (JS_IsException(spin)) {
            JS_FreeValue(context, JS_GetException(context));
            spin = JS_UNDEFINED;
        }
        if (interruptPeriod > 0 && JS_IsFunction(context, spin) && ticksToReset() > 0) {
            const int one = spinPolls(1);
            const int two = spinPolls(2);
            const int three = spinPolls(3);
            spinStep = two - one;
            spinBase = one - spinStep;
            const bool linear = one > 0 && spinStep > 0 && spinBase > 0 && three == spinBase + 3 * spinStep &&
                                spinBase + 3 * spinStep < interruptPeriod;
            if (!linear) {
                spinStep = 0;
            }
        }
        ticking = false;
        if (spinStep > 0) {
            const auto exact = [this](int ticksBefore) {
                ticking = true;
                (void)ticksToReset();
                for (int i = 0; i < ticksBefore; ++i) {
                    tickOnce(context);
                }
                expire(context);
                ticking = true;
                const bool next = ticksToReset() == 1;
                ticking = false;
                return next;
            };
            if (!exact(0) || !exact(interruptPeriod / 3)) {
                spinStep = 0;
            }
        }
        if (interruptPeriod > 0 && spinStep == 0) {
            RCCFRG_LOG_WARN("plugin", "Проверки прерывания QuickJS в цикле не сосчитать: после лимита времени "
                                      "прерывание вызова плагина дороже");
        }
    }

    bool init() {
        const std::span<const PluginApiEntry> table = pluginApi();
        functions.resize(table.size(), nullptr);
        for (std::size_t i = 0; i < table.size(); ++i) {
            if (table[i].kind == PluginApiKind::Function) {
                functions[i] = implementation(table[i].name);
            }
        }
        runtime = JS_NewRuntime();
        if (runtime == nullptr) {
            return false;
        }
        JS_SetMemoryLimit(runtime, limits.memoryBytes);
        JS_SetMaxStackSize(runtime, limits.stackBytes);
        JS_SetInterruptHandler(runtime, interrupt, this);
        JS_SetModuleLoaderFunc(runtime, normalizeModule, loadModuleFile, this);
        JS_SetHostPromiseRejectionTracker(runtime, promiseRejected, this);
        context = JS_NewContext(runtime);
        if (context == nullptr) {
            return false;
        }
        JS_SetContextOpaque(context, this);
        if (!prepareGlobals()) {
            return false;
        }
        measureInterrupts();
        if (interruptPeriod == 0) {
            RCCFRG_LOG_WARN("plugin", "Период проверок прерывания QuickJS не измерить: после лимита времени "
                                      "вызов плагина прерывается реже");
        }
        // Место 0 — код команды "script" (автор игры): весь API. Не глобальный объект — его видели бы и
        // модули плагинов в обход своих разрешений; код script получает rccfrg параметром (runScript).
        addSlot("script", nullptr, "{}");
        return true;
    }

    // Error.captureStackTrace(цель, функция?) без прокси: встроенный записывает стек в цель определением
    // свойства, а у прокси это ловушка defineProperty — код плагина. Исключение из неё — и прерывание по
    // времени — QuickJS оставлял в среде, а captureStackTrace возвращал undefined: цикл с ним шёл вечно и без
    // try/catch, а исключение получал следующий вызов API. Без функции-фильтра стек начинается за этой
    // обёрткой — с того, кто вызвал captureStackTrace, как у встроенного.
    static JSValue captureStackTrace(JSContext* ctx, JSValueConst thisValue, int argc, JSValueConst* argv) {
        Impl& self = from(ctx);
        if (argc > 0 && JS_IsProxy(argv[0])) {
            return JS_ThrowTypeError(ctx, "Error.captureStackTrace: цель — прокси");
        }
        JSValueConst args[] = {argc > 0 ? argv[0] : JS_UNDEFINED,
                               argc > 1 && JS_IsFunction(ctx, argv[1]) ? argv[1] : self.safeCapture};
        return JS_Call(ctx, self.builtinCapture, thisValue, 2, args);
    }

    // До кода плагинов. Error.prepareStackTrace и Error.stackTraceLimit — постоянные (undefined и 10): QuickJS
    // зовёт первый и valueOf второго при создании каждой ошибки, а исключение из них — и прерывание по
    // времени — забирает. Бесконечный цикл в них прерывался там, ошибка создавалась как обычно, и try/catch
    // в цикле снаружи шёл вечно: лимит времени обходился. Присвоить их в модуле — TypeError.
    // Error.captureStackTrace — без прокси (captureStackTrace).
    // DisposableStack и AsyncDisposableStack убраны: dispose зовёт код плагина по каждому элементу стека и
    // забирает исключение каждого — и прерывание по времени тоже. После лимита каждый элемент стоит прерывания
    // на входе в него (expire), а элементов — сколько хватит памяти: dispose шёл минуты и без бесконечных
    // циклов в элементах. using и await using остаются: их список — в коде функции.
    // Прототип функций API — из Function.prototype, пока его не изменил ни один плагин.
    bool prepareGlobals() {
        JSValue global = JS_GetGlobalObject(context);
        JSValue error = JS_GetPropertyStr(context, global, "Error");
        bool ok = JS_DefinePropertyValueStr(context, error, "prepareStackTrace", JS_UNDEFINED, 0) >= 0 &&
                  JS_DefinePropertyValueStr(context, error, "stackTraceLimit", JS_NewInt32(context, 10), 0) >= 0;
        builtinCapture = JS_GetPropertyStr(context, error, "captureStackTrace");
        if (JS_IsFunction(context, builtinCapture)) {
            safeCapture = JS_NewCFunction2(context, captureStackTrace, "captureStackTrace", 2, JS_CFUNC_generic, 0);
            ok = ok && JS_DefinePropertyValueStr(context, error, "captureStackTrace", JS_DupValue(context, safeCapture),
                                                 JS_PROP_CONFIGURABLE | JS_PROP_WRITABLE) >= 0;
        }
        JS_FreeValue(context, error);
        for (const char* name : {"DisposableStack", "AsyncDisposableStack"}) {
            const JSAtom atom = JS_NewAtom(context, name);
            ok = ok && JS_DeleteProperty(context, global, atom, 0) > 0;
            JS_FreeAtom(context, atom);
        }
        JS_FreeValue(context, global);
        JSValue builtin = JS_GetFunctionProto(context);
        functionPrototype = JS_NewObjectProto(context, JS_NULL);
        for (const char* name : {"apply", "bind", "call", "toString"}) {
            ok = ok &&
                 JS_DefinePropertyValueStr(context, functionPrototype, name, JS_GetPropertyStr(context, builtin, name),
                                           JS_PROP_CONFIGURABLE | JS_PROP_WRITABLE) >= 0;
        }
        JS_FreeValue(context, builtin);
        return ok && JS_FreezeObject(context, functionPrototype) >= 0;
    }

    bool evalModule(int slot, const std::string& name, const std::string& source) {
        const int previous = currentSlot;
        currentSlot = slot;
        arm();
        // Модуль выполняется асинхронно: результат — обещание, его состояние проверяется после задач.
        JSValue result = JS_Eval(context, source.c_str(), source.size(), name.c_str(), JS_EVAL_TYPE_MODULE);
        bool ok = true;
        if (JS_IsException(result)) {
            reportPending("загрузка " + name);
            ok = false;
        } else {
            ok = runJobs("загрузка " + name);
            // Отклонённая загрузка пишется здесь — не ещё раз как потерянное обещание. Другие обещания,
            // потерянные кодом модуля, — в лог, как после вызова.
            forgetRejection(result);
            if (JS_PromiseState(context, result) == JS_PROMISE_REJECTED) {
                report("загрузка " + name, JS_PromiseResult(context, result));
                ok = false;
            }
        }
        reportRejections();
        JS_FreeValue(context, result);
        disarm();
        currentSlot = previous;
        if (!ok) {
            unregisterSlot(slot);
        }
        return ok;
    }

    // Объект бойца для хука «damage».
    JSValue battlerObject(const gameplay::DamageBattler& battler) {
        JSValue object = JS_NewObject(context);
        setField(context, object, "side", JS_NewString(context, battler.enemy ? "enemy" : "party"));
        setField(context, object, "index", JS_NewInt32(context, battler.index));
        setField(context, object, "id", JS_NewInt32(context, battler.id));
        setField(context, object, "name", JS_NewString(context, battler.name.c_str()));
        return object;
    }
};

ScriptEngine::ScriptEngine(gameplay::GameState& state, ScriptLimits limits, const data::Database* database)
    : m_impl(std::make_unique<Impl>(state, limits, database)) {
    if (!m_impl->init()) {
        RCCFRG_LOG_ERROR("plugin", "Не удалось запустить движок JavaScript: плагины не работают");
    }
}

ScriptEngine::~ScriptEngine() = default;

const std::vector<PluginInfo>& ScriptEngine::plugins() const noexcept {
    return m_impl->plugins;
}

std::vector<std::string> ScriptEngine::commandIds() const {
    std::vector<std::string> ids;
    for (const auto& [id, handler] : m_impl->commands) {
        ids.push_back(id);
    }
    return ids;
}

std::vector<std::string> ScriptEngine::unimplementedApi() {
    std::vector<std::string> missing;
    for (const PluginApiEntry& entry : pluginApi()) {
        const bool event = entry.kind == PluginApiKind::Event &&
                           std::find(std::begin(kHookNames), std::end(kHookNames), entry.name) == std::end(kHookNames);
        const bool function = entry.kind == PluginApiKind::Function && Impl::implementation(entry.name) == nullptr;
        const bool value = entry.kind == PluginApiKind::Value && entry.name != "params";
        if (event || function || value) {
            missing.emplace_back(entry.name);
        }
    }
    return missing;
}

bool ScriptEngine::loadModule(const std::string& pluginId, const std::string& moduleName, const std::string& source,
                              const data::PluginDef* manifest, const std::string& paramsJson) {
    if (m_impl->context == nullptr) {
        return false;
    }
    // Имя модуля плагина — "<папка плагина>/<main манифеста без "." и "..">" (loadPlugins), папка — как её
    // написал вызывающий: так же строит имена файлов normalizeModule, и корень архива игры совпадает с ними
    // по тексту. Модуль без манифеста (из строки, тесты) — без ограничения папкой, имя — путь без "." и "..".
    std::string name = moduleName;
    std::string root;
    if (manifest != nullptr) {
        const std::string main = innerPath(manifest->main);
        if (main.empty() || name.size() <= main.size() || !name.ends_with(main) ||
            name[name.size() - main.size() - 1] != '/') {
            RCCFRG_LOG_ERROR("plugin", "[%s] модуль %s — не \"main\" манифеста (%s) в папке плагина", pluginId.c_str(),
                             moduleName.c_str(), manifest->main.c_str());
            return false;
        }
        root = name.substr(0, name.size() - main.size());
    } else {
        name = normalPath(moduleName);
    }
    std::shared_ptr<const data::PluginDef> def =
        manifest != nullptr ? std::make_shared<const data::PluginDef>(*manifest) : nullptr;
    const int slot = m_impl->addSlot(pluginId, std::move(def), paramsJson);
    if (root.empty()) {
        m_impl->looseModules[name] = slot;
    }
    m_impl->slots[static_cast<std::size_t>(slot)].root = std::move(root);
    return m_impl->evalModule(slot, name, source);
}

void ScriptEngine::restart(const data::ProjectPaths& paths, const std::vector<data::ProjectPlugin>& plugins) {
    const std::string storage = saveData();
    auto fresh = std::make_unique<Impl>(m_impl->state, m_impl->limits, m_impl->database);
    m_impl.reset(); // старый контекст — до нового: среда выполнения QuickJS одна на поток
    m_impl = std::move(fresh);
    if (!m_impl->init()) {
        RCCFRG_LOG_ERROR("plugin", "Не удалось запустить движок JavaScript: плагины не работают");
    }
    loadPlugins(paths, plugins);
    loadData(storage);
}

void ScriptEngine::loadPlugins(const data::ProjectPaths& paths, const std::vector<data::ProjectPlugin>& list) {
    // Манифесты всех плагинов списка — для проверки зависимостей.
    std::map<std::string, std::shared_ptr<const data::PluginDef>, std::less<>> manifests;
    std::map<std::string, std::string, std::less<>> manifestErrors;
    for (const data::ProjectPlugin& entry : list) {
        const std::string dir = paths.pluginDir(entry.id);
        auto def = data::loadFile(dir + "plugin.json", data::parsePlugin);
        if (!def) {
            manifestErrors[entry.id] = def.error;
        } else if (def.value->id != entry.id) {
            manifestErrors[entry.id] =
                dir + "plugin.json: поле «id»: \"" + def.value->id + "\", а в проекте — \"" + entry.id + "\"";
        } else {
            manifests[entry.id] = std::make_shared<const data::PluginDef>(std::move(*def.value));
        }
    }
    const data::PluginManifests lookup = [&manifests](std::string_view id) -> const data::PluginDef* {
        const auto it = manifests.find(id);
        return it == manifests.end() ? nullptr : it->second.get();
    };
    for (std::size_t i = 0; i < list.size(); ++i) {
        const data::ProjectPlugin& entry = list[i];
        if (!entry.enabled) {
            continue;
        }
        PluginInfo info;
        info.id = entry.id;
        info.name = entry.id;
        const data::PluginDef* def = lookup(entry.id);
        if (def != nullptr) {
            info.name = def->name;
            info.version = def->version;
            info.api = def->api;
        }
        if (def == nullptr) {
            info.error = manifestErrors[entry.id];
        } else if (const data::PluginListProblem problem =
                       data::pluginListProblem(list, i, lookup, core::versionString());
                   problem.kind != data::PluginProblem::None) {
            info.error = problem.message;
        } else {
            for (const data::PluginDependency& dependency : def->dependencies) {
                const auto loaded = std::find_if(m_impl->plugins.begin(), m_impl->plugins.end(),
                                                 [&](const PluginInfo& other) { return other.id == dependency.id; });
                if (loaded == m_impl->plugins.end() || !loaded->loaded) {
                    info.error = "нужен плагин «" + dependency.id + "» — он не загрузился";
                    break;
                }
            }
        }
        if (info.error.empty()) {
            // "main" без "." и "..": "./main.js" в архиве игры ищется по тексту пути, "./" внутри — не найти.
            const std::string folder = paths.pluginDir(entry.id);
            const std::string main = innerPath(def->main);
            const std::string mainPath = folder + main;
            if (main.empty()) {
                info.error = folder + def->main + ": \"main\" — не файл в папке плагина";
            } else if (!insideOnDisk(mainPath, folder)) {
                info.error = mainPath + ": на диске файл вне папки плагина (символьная ссылка)";
            } else if (const auto source = core::readFile(mainPath); !source) {
                info.error = mainPath + ": не удалось прочитать файл";
            } else if (!loadModule(entry.id, mainPath, std::string(source->begin(), source->end()), def,
                                   entry.paramsJson)) {
                info.error = mainPath + ": ошибка при загрузке (подробности — выше в логе)";
            } else {
                info.loaded = true;
            }
        }
        if (info.loaded) {
            RCCFRG_LOG_INFO("plugin", "Плагин %s («%s»%s%s, API %d) загружен", entry.id.c_str(), info.name.c_str(),
                            info.version.empty() ? "" : " ", info.version.c_str(), info.api);
        } else {
            RCCFRG_LOG_ERROR("plugin", "Плагин %s не загружен: %s", entry.id.c_str(), info.error.c_str());
        }
        m_impl->plugins.push_back(std::move(info));
    }
}

std::optional<std::string> ScriptEngine::runCommand(const std::string& id, const std::string& argsJson,
                                                    const gameplay::PluginCallContext& callContext) {
    Impl& impl = *m_impl;
    const auto it = impl.commands.find(id);
    if (it == impl.commands.end()) {
        RCCFRG_LOG_WARN("plugin", "Команды плагина \"%s\" нет", id.c_str());
        return std::nullopt;
    }
    JSContext* ctx = impl.context;
    JSValue args = JS_ParseJSON(ctx, argsJson.c_str(), argsJson.size(), "args");
    if (JS_IsException(args)) {
        impl.reportPending("аргументы команды " + id);
        return std::nullopt;
    }
    // Аргументы, которых нет в команде, — по умолчанию из манифеста (форма редактора их и не пишет).
    const Slot& owner = impl.slots[static_cast<std::size_t>(it->second.slot)];
    if (owner.manifest != nullptr) {
        if (const data::PluginCommandDef* def = owner.manifest->command(id); def != nullptr) {
            if (JS_IsNull(args) || JS_IsUndefined(args)) {
                JS_FreeValue(ctx, args);
                args = JS_NewObject(ctx);
            }
            if (JS_IsObject(args)) {
                for (const data::PluginField& field : def->args) {
                    // Своё свойство: JS_HasProperty шёл по прототипам — у массива через Array.prototype, чей
                    // прототип плагин может подменить прокси; её ловушка шла вне лимита времени, а
                    // исключение из неё оставалось в среде для следующего вызова API.
                    const JSAtom atom = JS_NewAtom(ctx, field.id.c_str());
                    const int has = JS_GetOwnProperty(ctx, nullptr, args, atom);
                    JS_FreeAtom(ctx, atom);
                    if (has < 0) {
                        JS_FreeValue(ctx, JS_GetException(ctx));
                    } else if (has == 0) {
                        const std::string value = field.defaultValue.dump();
                        setField(ctx, args, field.id.c_str(),
                                 JS_ParseJSON(ctx, value.c_str(), value.size(), "default"));
                    }
                }
            }
        }
    }
    JSValue info = JS_NewObject(ctx);
    setField(ctx, info, "mapId", JS_NewString(ctx, callContext.mapId.c_str()));
    setField(ctx, info, "eventId", JS_NewInt32(ctx, callContext.eventId));
    JSValueConst argv[] = {args, info};
    // Своя ссылка на функцию: обработчик может перерегистрировать свою же команду.
    const Handler handler{JS_DupValue(ctx, it->second.function), it->second.slot};
    JSValue result = impl.call(handler, 2, argv, "команда " + id);
    JS_FreeValue(ctx, handler.function);
    JS_FreeValue(ctx, args);
    JS_FreeValue(ctx, info);
    std::optional<std::string> text;
    if (JS_IsString(result)) {
        text = impl.toString(result);
    }
    JS_FreeValue(ctx, result);
    return text;
}

void ScriptEngine::runScript(const std::string& code, const gameplay::PluginCallContext& callContext) {
    Impl& impl = *m_impl;
    if (impl.context == nullptr) {
        return;
    }
    const std::string name =
        "script (карта " + callContext.mapId + ", событие " + std::to_string(callContext.eventId) + ")";
    const int previous = impl.currentSlot;
    impl.currentSlot = 0;
    const bool profiled = core::profiler().enabled();
    const auto started = profiled ? Clock::now() : Clock::time_point{};
    {
        RCCFRG_PROFILE_ZONE(core::ProfilePhase::Plugins, "Код script");
        // Код — тело функции с параметром rccfrg: let, const и var живут один запуск (раньше второй запуск
        // кода с let падал «redeclaration»), а API автора игры не лежит глобально на виду у плагинов.
        // Обёртка — в той же строке, что начало кода: номера строк в ошибках не сдвигаются.
        const std::string wrapped = "(function (rccfrg) {" + code + "\n})";
        impl.arm();
        JSValue function = JS_Eval(impl.context, wrapped.c_str(), wrapped.size(), name.c_str(), JS_EVAL_TYPE_GLOBAL);
        if (JS_IsException(function)) {
            JS_FreeValue(impl.context, impl.finish(function, name));
        } else {
            JSValueConst api = impl.slots.front().api;
            JSValue result = JS_Call(impl.context, function, JS_UNDEFINED, 1, &api);
            JS_FreeValue(impl.context, function);
            JS_FreeValue(impl.context, impl.finish(result, name));
        }
    }
    if (profiled) {
        core::profiler().addSlow({core::ProfileSource::Kind::Plugin, {}, 0, -1, "script", name},
                                 std::chrono::duration<double, std::milli>(Clock::now() - started).count());
    }
    impl.currentSlot = previous;
}

void ScriptEngine::onFrame(const gameplay::FrameInfo& frame) {
    Impl& impl = *m_impl;
    if (impl.hooks[static_cast<std::size_t>(Hook::Frame)].empty()) {
        return;
    }
    JSContext* ctx = impl.context;
    JSValue info = JS_NewObject(ctx);
    setField(ctx, info, "frame", JS_NewFloat64(ctx, static_cast<double>(frame.frame)));
    setField(ctx, info, "mapId", JS_NewString(ctx, frame.mapId.c_str()));
    setField(ctx, info, "playerX", JS_NewInt32(ctx, frame.playerX));
    setField(ctx, info, "playerY", JS_NewInt32(ctx, frame.playerY));
    for (const Handler& handler : impl.hookHandlers(Hook::Frame)) {
        JSValueConst argv[] = {info};
        JS_FreeValue(ctx, impl.call(handler, 1, argv, "событие frame"));
    }
    JS_FreeValue(ctx, info);
}

void ScriptEngine::onMapEnter(const std::string& mapId) {
    Impl& impl = *m_impl;
    JSContext* ctx = impl.context;
    for (const Handler& handler : impl.hookHandlers(Hook::MapEnter)) {
        JSValue name = JS_NewString(ctx, mapId.c_str());
        JSValueConst argv[] = {name};
        JS_FreeValue(ctx, impl.call(handler, 1, argv, "событие mapEnter"));
        JS_FreeValue(ctx, name);
    }
}

void ScriptEngine::onBattleStart(const gameplay::BattleStartInfo& start) {
    Impl& impl = *m_impl;
    JSContext* ctx = impl.context;
    for (const Handler& handler : impl.hookHandlers(Hook::BattleStart)) {
        JSValue info = JS_NewObject(ctx);
        setField(ctx, info, "troopId", JS_NewInt32(ctx, start.troopId));
        setField(ctx, info, "canEscape", JS_NewBool(ctx, start.canEscape));
        setField(ctx, info, "canLose", JS_NewBool(ctx, start.canLose));
        JSValueConst argv[] = {info};
        JS_FreeValue(ctx, impl.call(handler, 1, argv, "событие battleStart"));
        JS_FreeValue(ctx, info);
    }
}

void ScriptEngine::onBattleEnd(const gameplay::BattleEndInfo& end) {
    Impl& impl = *m_impl;
    JSContext* ctx = impl.context;
    for (const Handler& handler : impl.hookHandlers(Hook::BattleEnd)) {
        JSValue info = JS_NewObject(ctx);
        setField(ctx, info, "troopId", JS_NewInt32(ctx, end.troopId));
        setField(ctx, info, "outcome", JS_NewString(ctx, end.outcome.c_str()));
        setField(ctx, info, "turns", JS_NewInt32(ctx, end.turns));
        setField(ctx, info, "partyKnockouts", JS_NewInt32(ctx, end.partyKnockouts));
        setField(ctx, info, "exp", JS_NewInt32(ctx, end.exp));
        setField(ctx, info, "gold", JS_NewInt32(ctx, end.gold));
        JSValueConst argv[] = {info};
        JS_FreeValue(ctx, impl.call(handler, 1, argv, "событие battleEnd"));
        JS_FreeValue(ctx, info);
    }
}

int ScriptEngine::modifyDamage(const gameplay::DamageInfo& damage) {
    Impl& impl = *m_impl;
    JSContext* ctx = impl.context;
    int value = damage.value;
    for (const Handler& handler : impl.hookHandlers(Hook::Damage)) {
        JSValue info = JS_NewObject(ctx);
        setField(ctx, info, "user", impl.battlerObject(damage.user));
        setField(ctx, info, "target", impl.battlerObject(damage.target));
        setField(ctx, info, "skill", JS_NewInt32(ctx, damage.skill));
        setField(ctx, info, "item", JS_NewInt32(ctx, damage.item));
        setField(ctx, info, "type", JS_NewString(ctx, damage.type.c_str()));
        setField(ctx, info, "critical", JS_NewBool(ctx, damage.critical));
        setField(ctx, info, "value", JS_NewInt32(ctx, value));
        JSValueConst argv[] = {info};
        JSValue result = impl.call(handler, 1, argv, "событие damage");
        if (JS_IsNumber(result)) {
            double number = 0.0;
            if (JS_ToFloat64(ctx, &number, result) == 0 && std::isfinite(number)) {
                // Сначала ограничить, потом округлять: llround от числа ≥ 2⁶³ на x86 давал LLONG_MIN (урон 0),
                // а на ARM — максимум («убить сразу» работало только на телефоне).
                constexpr double kMax = std::numeric_limits<int>::max();
                value = static_cast<int>(std::lround(std::clamp(number, 0.0, kMax)));
            }
        } else if (!JS_IsUndefined(result)) {
            RCCFRG_LOG_WARN("plugin", "[%s] событие damage: обработчик вернул не число — урон не изменён",
                            impl.slotName(handler.slot).c_str());
        }
        JS_FreeValue(ctx, result);
        JS_FreeValue(ctx, info);
    }
    return value;
}

std::optional<std::string> ScriptEngine::markupTag(std::string_view name, std::string_view arg) {
    Impl& impl = *m_impl;
    const auto it = impl.markupTags.find(name);
    if (it == impl.markupTags.end() || impl.context == nullptr) {
        return std::nullopt;
    }
    JSContext* ctx = impl.context;
    const std::string argument(arg);
    JSValue value = JS_NewString(ctx, argument.c_str());
    JSValueConst argv[] = {value};
    const Handler handler{JS_DupValue(ctx, it->second.function), it->second.slot};
    JSValue result = impl.call(handler, 1, argv, "тег {p:" + std::string(name) + "}");
    JS_FreeValue(ctx, handler.function);
    JS_FreeValue(ctx, value);
    // Строка или число — без кода плагина; объект преобразовывался бы его toString уже без лимита
    // времени (вызов закончен) — такой результат не показывается.
    std::string text;
    if (JS_IsString(result) || JS_IsNumber(result) || JS_IsBool(result)) {
        text = impl.toString(result);
    } else if (!JS_IsUndefined(result) && !JS_IsNull(result)) {
        RCCFRG_LOG_ERROR("plugin", "[%s] тег {p:%.*s}: обработчик вернул не строку",
                         impl.slotName(handler.slot).c_str(), static_cast<int>(name.size()), name.data());
    }
    JS_FreeValue(ctx, result);
    return text;
}

std::string ScriptEngine::saveData() const {
    nlohmann::json data = nlohmann::json::object();
    for (const auto& [plugin, values] : m_impl->storage) {
        nlohmann::json object = nlohmann::json::object();
        for (const auto& [key, text] : values) {
            nlohmann::json value = nlohmann::json::parse(text, nullptr, false);
            if (value.is_discarded()) {
                // storage.set такого не пропускает; на всякий случай — без этого значения, а не без всех.
                RCCFRG_LOG_WARN("plugin", "[%s] storage: значение «%s» не JSON — не сохранено", plugin.c_str(),
                                key.c_str());
                continue;
            }
            object[key] = std::move(value);
        }
        data[plugin] = std::move(object);
    }
    // replace: неверный UTF-8 не бросает исключение посреди записи сохранения.
    return data.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
}

void ScriptEngine::loadData(const std::string& json) {
    m_impl->storage.clear();
    const nlohmann::json data = nlohmann::json::parse(json, nullptr, false);
    if (!data.is_object()) {
        RCCFRG_LOG_WARN("plugin", "Данные плагинов в сохранении — не объект, пропущены");
        return;
    }
    for (const auto& [plugin, values] : data.items()) {
        if (!values.is_object()) {
            continue;
        }
        for (const auto& [key, value] : values.items()) {
            m_impl->storage[plugin][key] = value.dump();
        }
    }
}

} // namespace rccfrg::script
