#include <rccfrg/script/script_engine.hpp>

#include <rccfrg/core/event_bus.hpp>
#include <rccfrg/core/file.hpp>
#include <rccfrg/core/frame_arena.hpp>
#include <rccfrg/core/jobs.hpp>
#include <rccfrg/core/log.hpp>
#include <rccfrg/core/profiler.hpp>
#include <rccfrg/core/random.hpp>
#include <rccfrg/core/resources.hpp>
#include <rccfrg/core/version.hpp>
#include <rccfrg/data/event.hpp>
#include <rccfrg/data/features.hpp>
#include <rccfrg/data/plugin.hpp>
#include <rccfrg/data/reflect_json.hpp>
#include <rccfrg/data/save_file.hpp>
#include <rccfrg/data/window_skin.hpp>
#include <rccfrg/gameplay/asset_refs.hpp>
#include <rccfrg/gameplay/controls.hpp>
#include <rccfrg/gameplay/day_time.hpp>
#include <rccfrg/gameplay/events.hpp>
#include <rccfrg/gameplay/game_audio.hpp>
#include <rccfrg/gameplay/party.hpp>
#include <rccfrg/input/input.hpp>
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
#include <functional>
#include <limits>
#include <map>
#include <optional>
#include <unordered_map>
#include <utility>

// Снять задачи обещаний, не выполняя их; число снятых. Правка QuickJS (cmake/PatchQuickJS.cmake, правка 4) — в
// quickjs.h её нет.
extern "C" std::size_t rccfrg_JS_DropPendingJobs(JSRuntime* runtime);

namespace rccfrg::script {

namespace {

using Clock = std::chrono::steady_clock;

constexpr int kMaxId = 9999; // переключатели и переменные — как в данных
// Сколько ошибок задач обещаний за вызов пишется в лог по отдельности (у каждой — toString и стек: код плагина);
// остальные — одной строкой с числом.
constexpr std::size_t kMaxJobReports = 10;
// Сколько отклонённых обещаний без обработчика пишется в лог после вызова по отдельности (у каждого —
// toString и стек); остальные — одной строкой на плагин.
constexpr std::size_t kMaxRejectionReports = 10;
// Вложенность значения rccfrg.storage (объекты и массивы). Тело сохранения глубже 256 уровней загрузка
// не принимает (kMaxJsonDepth в engine/data/src/json_reader.hpp), а значение лежит в нём под body →
// plugins → <id>: ещё три уровня; остальное — запас.
constexpr std::size_t kMaxStorageDepth = 248;
constexpr std::string_view kApiModulePrefix = "rccfrg@"; // модуль API плагина: "rccfrg@<id>"
constexpr std::string_view kDeniedModulePrefix = "#denied:"; // импорт, который плагину не положен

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

// Прерывание по лимиту времени из кода движка — как у обработчика прерывания QuickJS: InternalError
// «interrupted», который не ловится try/catch.
JSValue throwInterrupted(JSContext* ctx) {
    JS_ThrowInternalError(ctx, "interrupted");
    JSValue error = JS_GetException(ctx);
    JS_SetUncatchableError(ctx, error);
    return JS_Throw(ctx, error);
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

// Исходник модуля плагина: из реестра (прочитанный не читается снова) или с диска. nullopt — не прочитан.
static std::optional<std::string> readSource(core::Resources* resources, const std::string& path) {
    if (resources != nullptr) {
        const core::Handle<ScriptSource> source = resources->loadNow<ScriptSource>(path);
        return source.ready() ? std::optional<std::string>(source->text) : std::nullopt;
    }
    const auto bytes = core::readFile(path);
    return bytes ? std::optional<std::string>(std::string(bytes->begin(), bytes->end())) : std::nullopt;
}

struct ScriptEngine::Impl {
    using ApiFunction = JSValue (*)(Impl& self, JSContext* ctx, int argc, JSValueConst* argv);

    gameplay::GameState& state;
    ScriptLimits limits;
    const data::Database* database = nullptr;
    core::Resources* resources = nullptr; // исходники плагинов (тип "script"); nullptr — с диска
    JSRuntime* runtime = nullptr;
    JSContext* context = nullptr;

    std::vector<Slot> slots;
    std::vector<ApiFunction> functions; // по строкам таблицы API (nullptr — не функция)
    std::map<std::string, Handler, std::less<>> commands;
    std::vector<Handler> damageHandlers; // фильтр «damage» (не событие шины)
    // События шины (шаг M12e): тип → обработчики плагинов и подписка на шине — одна на тип, пока есть обработчики.
    struct BusEvent {
        std::vector<Handler> handlers;
        core::Subscription subscription;
        std::string where; // "событие <имя>" — для сообщений и профайлера
    };
    std::map<const core::TypeInfo*, BusEvent> busEvents;
    // Свои события плагинов (events.emit): имя → обработчики; на шине — PluginEvent.
    std::map<std::string, std::vector<Handler>, std::less<>> pluginEvents;
    core::Subscription pluginEventSubscription;
    const data::Settings* settings = nullptr; // rccfrg.settings (nullptr — по умолчанию)
    // Выключатели возможностей проекта (M14b; nullptr — всё включено) и строки таблицы API, о выключенной возможности
    // которых уже предупредили (по одному разу на функцию).
    const data::Features* features = nullptr;
    std::vector<bool> warnedFeature;
    gameplay::PluginScreen* screen = nullptr; // screen.* и particles.* (API 4): сцена карты; nullptr — карты нет
    gameplay::GameAudio* audio = nullptr; // audio.* (API 6, M15a); nullptr — звука нет
    // input.* (API 7, M16d): ввод шага и действия раскладки (номер — по порядку); nullptr — ничего не нажато.
    const input::Input* input = nullptr;
    std::vector<gameplay::GameAction> actions;
    std::function<void()> screenshot; // screen.screenshot (API 7); пусто — ничего не делает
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
    bool grace = false; // следующий вызов обработчика прерывания — без прерывания (relax)
    bool lateGrace = true; // передышка после лимита в этом вызове ещё не дана (relax, arm)
    std::size_t jobReports = 0; // ошибок задач обещаний в логе с начала вызова (runJobs)
    // rccfrg.storage: плагин → ключ → значение (JSON-текст). Код команды "script" — плагин "script".
    std::map<std::string, std::map<std::string, std::string>> storage;
    // Отклонены без обработчика, вердикта ещё не было: по адресу обещания. Обработчик снимает обещание отсюда
    // за O(1) — и десятки тысяч обработчиков в одном встроенном вызове (Promise.allSettled), где QuickJS не
    // проверяет время, не уходят за лимит вызова.
    std::unordered_map<const void*, Rejection> rejections;
    std::uint64_t rejectionCount = 0;
    Clock::time_point deadline = Clock::time_point::max();
    bool limitNoted = false; // предел времени этого вызова уже посчитан (limitHits)
    std::uint64_t limitHits = 0; // вызовов, прерванных пределом времени, с запуска (M16c: отметки в записи ввода)
    // Повторяемость (M16c, решение 2 плана M16): Math.random всех плагинов — общий генератор с состоянием в снимке
    // сохранения, Date и performance.now — время игры: epochMs — начало часов (Date.now() на шаге 0), steps — шагов
    // логики с него.
    core::Random random{static_cast<std::uint32_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch())
            .count())};
    std::int64_t epochMs =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch())
            .count();
    std::uint64_t steps = 0;

    Impl(gameplay::GameState& gameState, ScriptLimits scriptLimits, const data::Database* db)
        : state(gameState), limits(scriptLimits), database(db) {}

    ~Impl() {
        if (context != nullptr) {
            // Обещания без вердикта — до JS_FreeRuntime: он требует, чтобы объектов не осталось. После вызова их
            // не остаётся (reportRejections) — это на всякий случай. Перезапуск плагинов (restart) идёт тоже
            // через здесь.
            for (const auto& [promise, rejection] : rejections) {
                freeRejection(rejection);
            }
            for (auto& [id, handler] : commands) {
                JS_FreeValue(context, handler.function);
            }
            for (Handler& handler : damageHandlers) {
                JS_FreeValue(context, handler.function);
            }
            pluginEventSubscription.reset();
            for (auto& [type, event] : busEvents) {
                event.subscription.reset();
                for (Handler& handler : event.handlers) {
                    JS_FreeValue(context, handler.function);
                }
            }
            for (auto& [name, list] : pluginEvents) {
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
            for (const JSValue value : {functionPrototype, builtinCapture, safeCapture}) {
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
            // moduleName.size() > root.size() — на всякий случай: сама папка — не файл в ней. Импорт сюда такого
            // имени не приводит: путь внутри папки (innerPath) не бывает пустым — import("./") и import("./sub/..")
            // отсекает он, — а у главного модуля main не пустой (loadModule).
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
        jobReports = 0;
        lateGrace = true;
        limitNoted = false;
        JS_UpdateStackTop(runtime);
    }

    // Время вызова вышло: вызов считается один раз (limitHits). Срабатывание предела зависит от машины — запись ввода
    // отмечает его, воспроизведение предупреждает (M16c, решение 8 плана M16).
    void noteLimit() {
        if (!std::exchange(limitNoted, true)) {
            ++limitHits;
        }
    }

    // Время игры для Date.now (мс с 1970 года).
    [[nodiscard]] std::int64_t nowMs() const noexcept {
        return epochMs + static_cast<std::int64_t>(steps * 50u / 3u); // 1000 / 60 мс на шаг
    }

    void disarm() { deadline = Clock::time_point::max(); }

    // Код движка после кода плагина — вывод ошибки в лог (toString и стек): после лимита QuickJS зовёт
    // обработчик прерывания на каждой проверке, и первая же прервала бы и встроенный toString ошибки. Следующий
    // вызов обработчика — без прерывания: QuickJS начнёт счётчик проверок заново, и код плагина здесь (toString
    // брошенного объекта, геттер stack) идёт не больше сотни проверок (правка 3 в cmake/PatchQuickJS.cmake) —
    // потом обработчик прервёт и его. Но после лимита передышка — одна на вызов (lateGrace, interrupt): ошибок вызов
    // пишет до двух десятков (своя, задачи, отклонённые обещания), передышек было по две на каждую, и в каждой —
    // сотня проверок с дорогой встроенной операцией между ними (BigInt, replace огромной строки): вызов с лимитом
    // 100 мс шёл секунды. Первая ошибка после лимита — обычно своя ошибка вызова, прерывание: её встроенным
    // toString и геттеру stack хватает двух проверок из передышки, остаток счётчика — следующим ошибкам (и коду
    // плагина). Когда и он кончился, toString и геттер stack прерываются на первой же проверке: в лог — "?", а у
    // объекта Error со строкой message — она одна, без имени ошибки: QuickJS, когда toString не удался, берёт
    // message (js_force_tostring). Стека в логе тогда нет, если stack отдаёт геттер (как у ошибок QuickJS), а не
    // само свойство.
    void relax() { grace = true; }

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

    // Исключение в среде, хотя код плагина вернулся без ошибки. После лимита прерван и вызов, которым QuickJS
    // сам сообщает об ошибке, — reject обещания модуля (js_evaluate_module, загрузка модуля import()), а его
    // результат QuickJS не проверяет: обещание остаётся без вердикта, а прерывание — в среде. Это ошибка того
    // вызова, который упёрся в лимит: её проверяют после каждого входа в код плагина (evalModule, finish,
    // runJobs, report) — иначе её получил бы следующий вызов API любого плагина или загрузка следующего плагина.
    [[nodiscard]] bool stale() const { return JS_HasException(context); }

    // Исключение — в лог: сообщение и стек JS. Игра продолжается. В среде ничего не остаётся: ни
    // исключение из toString, ни из геттера stack (их код — плагина), ни оставленное ими (stale).
    void report(std::string_view where, JSValue exception) {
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
        if (stale()) {
            JS_FreeValue(context, JS_GetException(context));
        }
        grace = false; // не понадобилась — не достанется и коду плагина дальше
        JS_FreeValue(context, exception);
        RCCFRG_LOG_ERROR("plugin", "[%s] %s: %s", slotName(currentSlot).c_str(), std::string(where).c_str(),
                         message.c_str());
    }

    void reportPending(std::string_view where) {
        report(where, JS_GetException(context));
        JS_ResetUncatchableError(context);
    }

    // Выполнить отложенные задачи (then у обещаний) — все, до пустой очереди. false — была ошибка.
    //
    // Задачи вызова не достаются следующему: там они шли бы от имени чужого плагина, с его лимитом времени и
    // результатом — загрузка другого плагина падала бы из-за них. Задачи, оставшиеся после лимита вызова,
    // снимаются, не выполняясь (правка 4 в cmake/PatchQuickJS.cmake), — в лог одной строкой с числом. Каждая из
    // них прервалась бы на первой проверке, но и прерывание стоит создания ошибки со стеком — в разы дороже,
    // чем поставить задачу: задачи, поставленные за лимит (queueMicrotask в цикле), шли бы втрое-вчетверо
    // дольше лимита. Задача, вернувшаяся без ошибки, но с исключением в среде (stale), — ошибка. В лог —
    // первые kMaxJobReports ошибок за вызов, остальные — одной строкой с числом: задач с ошибкой до лимита
    // бывают тысячи.
    bool runJobs(std::string_view where) {
        bool ok = true;
        std::size_t hidden = 0;
        while (JS_IsJobPending(runtime)) {
            if (Clock::now() > deadline) {
                noteLimit();
                const std::size_t dropped = rccfrg_JS_DropPendingJobs(runtime);
                RCCFRG_LOG_ERROR("plugin", "[%s] %s: ещё %zu задач обещаний не выполнено — время вызова вышло",
                                 slotName(currentSlot).c_str(), std::string(where).c_str(), dropped);
                ok = false;
                break;
            }
            JSContext* jobContext = nullptr;
            if (JS_ExecutePendingJob(runtime, &jobContext) >= 0 && !stale()) {
                continue;
            }
            ok = false;
            if (jobReports < kMaxJobReports) {
                ++jobReports;
                reportPending(where);
            } else {
                ++hidden;
                JS_FreeValue(context, JS_GetException(context));
            }
        }
        if (hidden > 0) {
            RCCFRG_LOG_ERROR("plugin", "[%s] %s: ещё %zu ошибок в задачах обещаний", slotName(currentSlot).c_str(),
                             std::string(where).c_str(), hidden);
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
    // отклонил обещание. toString и геттер stack причины — код плагина: они идут здесь, до disarm, — под лимитом
    // времени вызова, и задачи, которые они поставили, — тоже здесь и от имени того же плагина. Обещания, которые
    // отклонили они (и их задачи), — тоже в этом вызове, следующим кругом: всего по отдельности в лог — не больше
    // kMaxRejectionReports за вызов, остальные — строкой с числом, без кода плагина, и круги кончаются. Раньше
    // такие обещания ждали следующего вызова, и toString их причин шёл там — под лимитом чужого вызова: причина,
    // чей toString снова отклоняет такое же обещание и крутит бесконечный цикл, отнимала весь лимит у каждого
    // следующего вызова любого плагина.
    void reportRejections() {
        const int previous = currentSlot;
        std::size_t shown = 0;
        std::map<int, std::size_t> more; // место плагина → сколько не показано
        while (!rejections.empty()) {
            std::vector<Rejection> list;
            list.reserve(rejections.size());
            for (const auto& [promise, rejection] : rejections) {
                list.push_back(rejection);
            }
            rejections.clear();
            std::sort(list.begin(), list.end(),
                      [](const Rejection& a, const Rejection& b) { return a.order < b.order; });
            for (const Rejection& rejection : list) {
                JS_FreeValue(context, rejection.promise);
                if (shown < kMaxRejectionReports) {
                    ++shown;
                    currentSlot = rejection.slot; // и обещания, отклонённые toString причины, — его
                    report("async-функция", rejection.reason);
                    runJobs("async-функция");
                } else {
                    ++more[rejection.slot];
                    JS_FreeValue(context, rejection.reason);
                }
            }
        }
        currentSlot = previous;
        for (const auto& [slot, count] : more) {
            RCCFRG_LOG_ERROR("plugin", "[%s] async-функция: ещё %zu отклонённых обещаний без обработчика",
                             slotName(slot).c_str(), count);
        }
    }

    // Результат вызова: исключение (и оставленное в среде — stale) — в лог и undefined.
    JSValue finish(JSValue result, std::string_view where) {
        if (JS_IsException(result) || stale()) {
            JS_FreeValue(context, result);
            reportPending(where);
            result = JS_UNDEFINED;
        }
        runJobs(where);
        reportRejections();
        disarm();
        return result;
    }

    JSValue call(const Handler& handler, int argc, JSValueConst* argv, std::string_view where) {
        core::assertMainThread(); // JavaScript — только в главном потоке (M12d)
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
    // Копия — в кадровой арене (M12d): событие кадра каждый кадр без выделений памяти.
    static core::FrameVector<Handler> copyHandlers(const std::vector<Handler>& list) {
        return core::FrameVector<Handler>(list.begin(), list.end(), &core::frameArena());
    }

    // --- значения по описанию (шаг M12e) ----------------------------------------------------

    JSValue valueToJs(const core::Value& value, const core::Attributes& attributes) {
        if (const auto* flag = std::get_if<bool>(&value)) {
            return JS_NewBool(context, *flag);
        }
        if (const auto* number = std::get_if<std::int64_t>(&value)) {
            return JS_NewInt64(context, *number);
        }
        if (const auto* real = std::get_if<double>(&value)) {
            if (attributes.hasSpecial && *real == attributes.specialValue) {
                return JS_NewStringLen(context, attributes.specialName.data(), attributes.specialName.size());
            }
            return JS_NewFloat64(context, *real);
        }
        if (const auto* text = std::get_if<std::string>(&value)) {
            return JS_NewStringLen(context, text->data(), text->size());
        }
        return JS_UNDEFINED;
    }

    // Поле описанного объекта: скаляр и перечисление (имя значения) — значение, структура — объект; списки — нет
    // (undefined).
    JSValue fieldToJs(const core::FieldInfo& field, const void* object, int depth) {
        if (field.get != nullptr) {
            return valueToJs(field.get(object), field.attributes);
        }
        if (field.nested != nullptr && field.type != nullptr && depth < 4) {
            return objectToJs(*field.type, field.nested(object), depth + 1);
        }
        return JS_UNDEFINED;
    }

    // Описанный объект — объект JS: поля, кроме скрытых (core::hidden).
    JSValue objectToJs(const core::TypeInfo& type, const void* object, int depth = 0) {
        JSValue result = JS_NewObject(context);
        for (const core::FieldInfo& field : type.fields) {
            if (field.attributes.hidden) {
                continue;
            }
            JSValue value = fieldToJs(field, object, depth);
            if (!JS_IsUndefined(value)) {
                setField(context, result, std::string(field.publicName()).c_str(), value);
            }
        }
        return result;
    }

    // Событие шины для обработчика: объект по описанию, у события с core::unwrap — значение первого поля
    // (прежний хук mapEnter получал ID карты).
    JSValue eventToJs(const core::TypeInfo& type, const void* event) {
        if (type.attributes.unwrap) {
            for (const core::FieldInfo& field : type.fields) {
                if (!field.attributes.hidden) {
                    return fieldToJs(field, event, 0);
                }
            }
        }
        return objectToJs(type, event);
    }

    // --- события шины ---------------------------------------------------------------------

    BusEvent& busEvent(const core::TypeInfo& type) {
        BusEvent& entry = busEvents[&type];
        if (!entry.subscription.active()) {
            entry.where = "событие " + type.eventName();
            entry.subscription =
                core::events().subscribe(type, [this, &type](const void* event) { deliver(type, event); });
        }
        return entry;
    }

    // Событие шины — обработчикам плагинов по порядку подписки. Во время вызова плагина (событие опубликовал код,
    // который вызвал плагин) обработчики не зовутся: код одного плагина не идёт внутри вызова другого. События,
    // которые меняет сам плагин (переменные, золото), ставятся в очередь кадра — их это не касается.
    void deliver(const core::TypeInfo& type, const void* event) {
        const auto found = busEvents.find(&type);
        if (context == nullptr || found == busEvents.end() || found->second.handlers.empty()) {
            return;
        }
        if (currentSlot >= 0) {
            RCCFRG_LOG_WARN("plugin", "%s пришло во время вызова плагина [%s] — обработчики плагинов не вызваны",
                            found->second.where.c_str(), slotName(currentSlot).c_str());
            return;
        }
        const std::string_view where = found->second.where; // строка живёт в busEvents: тип оттуда не удаляется
        JSValue value = eventToJs(type, event);
        for (const Handler& handler : copyHandlers(found->second.handlers)) {
            JSValueConst argv[] = {value};
            JS_FreeValue(context, call(handler, 1, argv, where));
        }
        JS_FreeValue(context, value);
    }

    void deliverPluginEvent(const PluginEvent& event) {
        const auto found = pluginEvents.find(event.name);
        if (context == nullptr || found == pluginEvents.end() || found->second.empty()) {
            return;
        }
        if (currentSlot >= 0) {
            RCCFRG_LOG_WARN("plugin", "событие %s пришло во время вызова плагина [%s] — обработчики не вызваны",
                            event.name.c_str(), slotName(currentSlot).c_str());
            return;
        }
        const std::string where = "событие " + event.name;
        for (const Handler& handler : copyHandlers(found->second)) {
            // Своё значение каждому обработчику: один не меняет то, что получит следующий.
            JSValue value = JS_ParseJSON(context, event.json.c_str(), event.json.size(), "событие");
            if (JS_IsException(value)) {
                JS_FreeValue(context, JS_GetException(context));
                value = JS_UNDEFINED;
            }
            JSValueConst argv[] = {value};
            JS_FreeValue(context, call(handler, 1, argv, where));
            JS_FreeValue(context, value);
        }
    }

    // --- API rccfrg: общий вход ----------------------------------------------------------

    // Каждая функция API — JS_NewCFunctionData: magic — строка таблицы API, data[0] — место плагина.
    // Разрешение проверяется здесь, по таблице (решение 2 плана M6c).
    static JSValue dispatch(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv, int magic, JSValueConst* data) {
        Impl& self = from(ctx);
        // Время вызова вышло — функция API не выполняется. Проверка QuickJS на входе в неё зовёт обработчик
        // прерывания не каждый раз (раз в сотню проверок, пока вызов не прерывался): цикл с дорогим вызовом API
        // (storage.set большого значения) шёл бы после лимита ещё десятки раз, а с прежним счётчиком — тысячи.
        if (Clock::now() > self.deadline) {
            self.noteLimit();
            return throwInterrupted(ctx);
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
        // Возможность функции выключена в проекте (M14b): ничего не делает, undefined, предупреждение — один раз.
        if (!entry.feature.empty() && self.features != nullptr &&
            !data::featureEnabled(*self.features, entry.feature)) {
            self.warnedFeature.resize(pluginApi().size());
            if (!self.warnedFeature[static_cast<std::size_t>(magic)]) {
                self.warnedFeature[static_cast<std::size_t>(magic)] = true;
                RCCFRG_LOG_WARN("plugin", "[%s] %.*s: возможность «%.*s» выключена — функция ничего не делает",
                                owner.id.c_str(), static_cast<int>(entry.name.size()), entry.name.data(),
                                static_cast<int>(entry.feature.size()), entry.feature.data());
            }
            return JS_UNDEFINED;
        }
        const int previous = self.callerSlot;
        self.callerSlot = slot;
        JSValue result = entry.method != nullptr
                             ? self.callMethod(entry, ctx, argc, argv)
                             : self.functions[static_cast<std::size_t>(magic)](self, ctx, argc, argv);
        self.callerSlot = previous;
        if (!JS_IsException(result) && JS_HasException(ctx)) {
            JS_FreeValue(ctx, result); // исключение при сборке результата (нехватка памяти) — дальше, в плагин
            return JS_EXCEPTION;
        }
        return result;
    }

    [[nodiscard]] Slot& caller() { return slots[static_cast<std::size_t>(callerSlot)]; }

    // Функция API — метод описания (state.getSwitch и др., шаг M12e): аргументы по видам параметров метода, первый —
    // ID, если у метода core::idArg (как у прежних функций: целое или строка из цифр, 1…9999), целое — с округлением
    // к нулю и в пределах int; результат — число, логическое, строка или undefined.
    JSValue callMethod(const PluginApiEntry& entry, JSContext* ctx, int argc, JSValueConst* argv) {
        const core::MethodInfo& method = *entry.method;
        constexpr std::size_t kMaxParams = 4;
        const std::size_t count = method.params.size();
        if (count > kMaxParams) {
            return JS_ThrowInternalError(ctx, "%.*s: слишком много параметров", static_cast<int>(entry.name.size()),
                                         entry.name.data());
        }
        if (static_cast<std::size_t>(argc) < count) {
            std::string signature;
            for (std::size_t i = 0; i < count; ++i) {
                signature += (i > 0 ? ", " : "") + std::string(i == 0 && method.attributes.idArg ? "id" : "value");
            }
            return JS_ThrowTypeError(ctx, "%.*s(%s)", static_cast<int>(entry.name.size()), entry.name.data(),
                                     signature.c_str());
        }
        std::array<core::Value, kMaxParams> args{};
        for (std::size_t i = 0; i < count; ++i) {
            const JSValueConst arg = argv[i];
            switch (method.params[i]) {
            case core::ValueKind::Int: {
                int number = 0;
                if (i == 0 && method.attributes.idArg ? !readId(ctx, arg, number) : !readInt(ctx, arg, number)) {
                    return JS_EXCEPTION;
                }
                args[i] = std::int64_t{number};
                break;
            }
            case core::ValueKind::Bool: {
                const int flag = JS_ToBool(ctx, arg);
                if (flag < 0) {
                    return JS_EXCEPTION;
                }
                args[i] = flag != 0;
                break;
            }
            case core::ValueKind::Double: {
                double number = 0.0;
                if (JS_ToFloat64(ctx, &number, arg) < 0) {
                    return JS_EXCEPTION;
                }
                args[i] = number;
                break;
            }
            case core::ValueKind::String:
            case core::ValueKind::Enum: {
                std::string text;
                if (!argString(arg, text)) {
                    return JS_EXCEPTION;
                }
                args[i] = std::move(text);
                break;
            }
            default:
                return JS_ThrowInternalError(ctx, "%.*s: вид параметра не поддерживается",
                                             static_cast<int>(entry.name.size()), entry.name.data());
            }
        }
        return valueToJs(method.call(&state, std::span<const core::Value>(args.data(), count)), {});
    }

    // rccfrg.settings: свойство — чтение поля настроек при каждом обращении (замороженный объект без прототипа).
    static JSValue settingsGetter(JSContext* ctx, JSValueConst, int, JSValueConst*, int magic, JSValueConst*) {
        Impl& self = from(ctx);
        static const data::Settings kDefaults{};
        const data::Settings& current = self.settings != nullptr ? *self.settings : kDefaults;
        const std::vector<core::FieldInfo>& fields = core::typeInfo<data::Settings>().fields;
        return self.fieldToJs(fields[static_cast<std::size_t>(magic)], &current, 0);
    }

    JSValue settingsObject() {
        JSValue object = JS_NewObjectProto(context, JS_NULL);
        const std::vector<core::FieldInfo>& fields = core::typeInfo<data::Settings>().fields;
        for (std::size_t i = 0; i < fields.size(); ++i) {
            const core::FieldInfo& field = fields[i];
            if (field.attributes.hidden || (field.get == nullptr && field.nested == nullptr)) {
                continue;
            }
            const std::string name(field.publicName());
            JSValue getter =
                JS_NewCFunctionData2(context, settingsGetter, name.c_str(), 0, static_cast<int>(i), 0, nullptr);
            JS_SetPrototype(context, getter, functionPrototype);
            const JSAtom atom = JS_NewAtom(context, name.c_str());
            JS_DefinePropertyGetSet(context, object, atom, getter, JS_UNDEFINED, JS_PROP_ENUMERABLE);
            JS_FreeAtom(context, atom);
        }
        JS_FreezeObject(context, object);
        return object;
    }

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
        std::erase_if(damageHandlers, release);
        for (auto& [type, event] : busEvents) {
            std::erase_if(event.handlers, release);
            if (event.handlers.empty()) {
                event.subscription.reset(); // событие кадра без подписчиков не собирается (hasSubscribers)
            }
        }
        for (auto& [name, list] : pluginEvents) {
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

    // events.on(name, handler): событие движка (строка Event таблицы API: событие шины или фильтр damage) или,
    // с уровня 3, своё событие плагина — имя с точкой ("battle-reward.milestone", events.emit).
    static JSValue onEvent(Impl& self, JSContext* ctx, int argc, JSValueConst* argv) {
        if (argc < 2 || !JS_IsString(argv[0]) || !JS_IsFunction(ctx, argv[1])) {
            return JS_ThrowTypeError(ctx, "events.on(name: string, handler: function)");
        }
        const Slot& owner = self.caller();
        std::string name;
        if (!self.argString(argv[0], name)) {
            return JS_EXCEPTION;
        }
        constexpr int kPluginEventsLevel = 3;
        if (name.find('.') != std::string::npos && owner.level >= kPluginEventsLevel) {
            self.pluginEvents[name].push_back({JS_DupValue(ctx, argv[1]), self.callerSlot});
            if (!self.pluginEventSubscription.active()) {
                self.pluginEventSubscription = core::events().subscribe<PluginEvent>(
                    [&self](const PluginEvent& event) { self.deliverPluginEvent(event); });
            }
            return JS_UNDEFINED;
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
        if (entry->type != nullptr) {
            self.busEvent(*entry->type).handlers.push_back({JS_DupValue(ctx, argv[1]), self.callerSlot});
        } else if (entry->name == "damage") {
            self.damageHandlers.push_back({JS_DupValue(ctx, argv[1]), self.callerSlot});
        } else {
            return JS_ThrowInternalError(ctx, "events.on: событие \"%s\" не реализовано", name.c_str());
        }
        return JS_UNDEFINED;
    }

    // events.emit(name, value?): своё событие плагина — в очередь шины до конца кадра; обработчики events.on(name)
    // других плагинов (и своих) получают копию значения (то, что переживает JSON.stringify). Имя — "<ID
    // плагина>.<имя>": чужие события и события движка плагин не подделает.
    static JSValue emitEvent(Impl& self, JSContext* ctx, int argc, JSValueConst* argv) {
        if (argc < 1 || !JS_IsString(argv[0])) {
            return JS_ThrowTypeError(ctx, "events.emit(name: string, value?)");
        }
        std::string name;
        if (!self.argString(argv[0], name)) {
            return JS_EXCEPTION;
        }
        const std::string prefix = self.caller().id + ".";
        if (!name.starts_with(prefix) || name.size() == prefix.size() || !validUtf8(name)) {
            return JS_ThrowTypeError(ctx, "events.emit: имя события — \"%s<имя>\", а не \"%s\"", prefix.c_str(),
                                     name.c_str());
        }
        std::string json = "null";
        if (argc >= 2 && !JS_IsUndefined(argv[1])) {
            JSValue text = JS_JSONStringify(ctx, argv[1], JS_UNDEFINED, JS_UNDEFINED);
            if (JS_IsException(text)) {
                return text;
            }
            if (JS_IsUndefined(text)) {
                return JS_ThrowTypeError(ctx, "events.emit: значение не переводится в JSON");
            }
            const bool read = self.argString(text, json);
            JS_FreeValue(ctx, text);
            if (!read) {
                return JS_EXCEPTION;
            }
        }
        core::events().enqueue(PluginEvent{std::move(name), std::move(json)});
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

    // --- state (getSwitch, setSwitch, getVariable, setVariable, gold — методы описания GameState: callMethod) ---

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

    // --- screen, particles (уровень 4, M13a) ---

    // Целое из необязательного аргумента argv[index] в пределах [min, max]; нет аргумента или undefined — fallback.
    static bool optionalInt(JSContext* ctx, int argc, JSValueConst* argv, int index, int min, int max, int fallback,
                            int& result) {
        if (index >= argc || JS_IsUndefined(argv[index])) {
            result = fallback;
            return true;
        }
        if (!readInt(ctx, argv[index], result)) {
            return false;
        }
        result = std::clamp(result, min, max);
        return true;
    }

    // Команду экрана — сцене карты; карты нет — ничего (не ошибка: плагин мог вызвать с титула).
    bool toScreen(const data::EventCommand& command) const {
        return screen != nullptr && screen->pluginCommand(command);
    }

    static JSValue screenTint(Impl& self, JSContext* ctx, int argc, JSValueConst* argv) {
        if (argc < 3) {
            return JS_ThrowTypeError(ctx, "screen.tint(red, green, blue, gray?, frames?)");
        }
        data::ScreenToneCommand tone;
        if (!optionalInt(ctx, argc, argv, 0, -255, 255, 0, tone.red) ||
            !optionalInt(ctx, argc, argv, 1, -255, 255, 0, tone.green) ||
            !optionalInt(ctx, argc, argv, 2, -255, 255, 0, tone.blue) ||
            !optionalInt(ctx, argc, argv, 3, 0, 255, 0, tone.gray) ||
            !optionalInt(ctx, argc, argv, 4, 0, 60 * 60, 60, tone.frames)) {
            return JS_EXCEPTION;
        }
        (void)self.toScreen({tone});
        return JS_UNDEFINED;
    }

    static JSValue screenFlash(Impl& self, JSContext* ctx, int argc, JSValueConst* argv) {
        if (argc < 1 || !JS_IsString(argv[0])) {
            return JS_ThrowTypeError(ctx, "screen.flash(color: \"#rrggbb\", strength?, frames?)");
        }
        std::string text;
        if (!self.argString(argv[0], text)) {
            return JS_EXCEPTION;
        }
        const std::optional<data::Rgba8> color = data::parseHexColor(text);
        if (!color) {
            return JS_ThrowTypeError(ctx, "screen.flash: цвет — \"#rrggbb\", а не \"%s\"", text.c_str());
        }
        data::ScreenFlashCommand flash;
        flash.red = color->r;
        flash.green = color->g;
        flash.blue = color->b;
        if (!optionalInt(ctx, argc, argv, 1, 0, 255, 170, flash.strength) ||
            !optionalInt(ctx, argc, argv, 2, 1, 60 * 60, 30, flash.frames)) {
            return JS_EXCEPTION;
        }
        (void)self.toScreen({flash});
        return JS_UNDEFINED;
    }

    static JSValue screenEffect(Impl& self, JSContext* ctx, int argc, JSValueConst* argv) {
        if (argc < 2 || !JS_IsString(argv[0])) {
            return JS_ThrowTypeError(ctx, "screen.effect(kind: \"blur\" | \"wave\", strength, frames?)");
        }
        std::string kind;
        if (!self.argString(argv[0], kind)) {
            return JS_EXCEPTION;
        }
        data::ScreenEffectCommand effect;
        if (kind == "blur") {
            effect.effect = data::ScreenEffectKind::Blur;
        } else if (kind == "wave") {
            effect.effect = data::ScreenEffectKind::Wave;
        } else {
            return JS_ThrowTypeError(ctx, "screen.effect: вид — \"blur\" или \"wave\", а не \"%s\"", kind.c_str());
        }
        if (!optionalInt(ctx, argc, argv, 1, 0, data::kMaxScreenEffectStrength, 0, effect.strength) ||
            !optionalInt(ctx, argc, argv, 2, 0, 60 * 60, 60, effect.frames)) {
            return JS_EXCEPTION;
        }
        (void)self.toScreen({effect});
        return JS_UNDEFINED;
    }

    // Где частицы: нет аргумента или "player" — герой, число — событие по ID, { x, y } — клетка.
    static bool readParticleTarget(Impl& self, JSContext* ctx, int argc, JSValueConst* argv, int index,
                                   data::ParticlesCommand& command) {
        command.target = data::kRoutePlayer;
        if (index >= argc || JS_IsUndefined(argv[index])) {
            return true;
        }
        const JSValueConst where = argv[index];
        if (JS_IsString(where)) {
            std::string name;
            if (!self.argString(where, name)) {
                return false;
            }
            if (name == "player") {
                return true;
            }
            int id = 0;
            if (!readId(ctx, where, id)) {
                return false; // "06" — ID события, другое — RangeError
            }
            command.target = id;
            return true;
        }
        if (JS_IsNumber(where)) {
            return readId(ctx, where, command.target);
        }
        if (!JS_IsObject(where)) {
            JS_ThrowTypeError(ctx, "particles: где — \"player\", ID события или { x, y }");
            return false;
        }
        int cell[2] = {0, 0};
        const char* const keys[2] = {"x", "y"};
        for (int i = 0; i < 2; ++i) {
            const JSValue value = JS_GetPropertyStr(ctx, where, keys[i]);
            const bool ok = !JS_IsException(value) && readInt(ctx, value, cell[i]);
            JS_FreeValue(ctx, value);
            if (!ok) {
                return false;
            }
        }
        command.target = data::kParticlesAtCell;
        command.x = std::clamp(cell[0], 0, 1023);
        command.y = std::clamp(cell[1], 0, 1023);
        return true;
    }

    static JSValue particlesPlay(Impl& self, JSContext* ctx, int argc, JSValueConst* argv) {
        data::ParticlesCommand command;
        if (argc < 1) {
            return JS_ThrowTypeError(ctx, "particles.play(effectId, where?, loop?)");
        }
        if (!readId(ctx, argv[0], command.effect) || !readParticleTarget(self, ctx, argc, argv, 1, command)) {
            return JS_EXCEPTION;
        }
        command.mode = argc > 2 && JS_ToBool(ctx, argv[2]) > 0 ? data::ParticlesMode::Loop : data::ParticlesMode::Once;
        return JS_NewBool(ctx, self.toScreen({command}));
    }

    static JSValue particlesStop(Impl& self, JSContext* ctx, int argc, JSValueConst* argv) {
        data::ParticlesCommand command;
        command.mode = data::ParticlesMode::Stop;
        if (argc > 0 && !JS_IsUndefined(argv[0]) && !readId(ctx, argv[0], command.effect, 0)) {
            return JS_EXCEPTION;
        }
        if (!readParticleTarget(self, ctx, argc, argv, 1, command)) {
            return JS_EXCEPTION;
        }
        return JS_NewBool(ctx, self.toScreen({command}));
    }

    // --- screen: камера (уровень 4, M13c) ---

    // screen.scroll(direction, distance?, speed?), screen.scroll({ x, y }, speed?), screen.scroll("back", speed?) —
    // прокрутка карты (команда «Прокрутка карты», не ждёт).
    static JSValue screenScroll(Impl& self, JSContext* ctx, int argc, JSValueConst* argv) {
        constexpr const char* kUsage = "screen.scroll(direction: \"left\" | \"right\" | \"up\" | \"down\", "
                                       "distance?, speed?), screen.scroll({ x, y }, speed?) или "
                                       "screen.scroll(\"back\", speed?)";
        if (argc < 1) {
            return JS_ThrowTypeError(ctx, "%s", kUsage);
        }
        data::ScrollMapCommand scroll;
        scroll.wait = false;
        int speedIndex = 1;
        if (JS_IsString(argv[0])) {
            std::string name;
            if (!self.argString(argv[0], name)) {
                return JS_EXCEPTION;
            }
            if (name == "back") {
                scroll.mode = data::ScrollMode::Back;
            } else {
                const std::optional<data::Direction> direction = core::enumFromName<data::Direction>(name);
                if (!direction) {
                    return JS_ThrowTypeError(ctx,
                                             "screen.scroll: направление — \"left\", \"right\", \"up\", \"down\" "
                                             "или \"back\", а не \"%s\"",
                                             name.c_str());
                }
                scroll.mode = data::ScrollMode::By;
                scroll.direction = *direction;
                if (!optionalInt(ctx, argc, argv, 1, 0, data::kMaxScrollDistance, 5, scroll.distance)) {
                    return JS_EXCEPTION;
                }
                speedIndex = 2;
            }
        } else if (JS_IsObject(argv[0])) {
            int cell[2] = {0, 0};
            const char* const keys[2] = {"x", "y"};
            for (int i = 0; i < 2; ++i) {
                const JSValue value = JS_GetPropertyStr(ctx, argv[0], keys[i]);
                const bool ok = !JS_IsException(value) && readInt(ctx, value, cell[i]);
                JS_FreeValue(ctx, value);
                if (!ok) {
                    return JS_EXCEPTION;
                }
            }
            scroll.mode = data::ScrollMode::To;
            scroll.x = std::clamp(cell[0], 0, 1023);
            scroll.y = std::clamp(cell[1], 0, 1023);
        } else {
            return JS_ThrowTypeError(ctx, "%s", kUsage);
        }
        if (!optionalInt(ctx, argc, argv, speedIndex, 1, 6, 4, scroll.speed)) {
            return JS_EXCEPTION;
        }
        (void)self.toScreen({scroll});
        return JS_UNDEFINED;
    }

    // screen.follow(target?) — за кем следует камера: "player" (по умолчанию), ID события или "stay" — стоит.
    static JSValue screenFollow(Impl& self, JSContext* ctx, int argc, JSValueConst* argv) {
        data::CameraCommand camera;
        if (argc > 0 && !JS_IsUndefined(argv[0])) {
            std::string name;
            if (JS_IsString(argv[0]) && !self.argString(argv[0], name)) {
                return JS_EXCEPTION;
            }
            if (name == "stay") {
                camera.target = data::kCameraStay;
            } else if (name != "player" && !readId(ctx, argv[0], camera.target)) {
                return JS_EXCEPTION;
            }
        }
        (void)self.toScreen({camera});
        return JS_UNDEFINED;
    }

    // screen.zoom(zoom, frames?) — масштаб камеры 0,5–4 плавно за шаги (команда «Масштаб камеры», не ждёт).
    static JSValue screenZoom(Impl& self, JSContext* ctx, int argc, JSValueConst* argv) {
        data::CameraZoomCommand zoom;
        double value = 1.0;
        if (argc < 1 || JS_ToFloat64(ctx, &value, argv[0]) < 0) {
            return argc < 1 ? JS_ThrowTypeError(ctx, "screen.zoom(zoom: 0.5…4, frames?)") : JS_EXCEPTION;
        }
        if (!std::isfinite(value)) {
            return JS_ThrowRangeError(ctx, "screen.zoom: масштаб — число от 0.5 до 4");
        }
        zoom.zoom = std::clamp(value, data::kMinCameraZoom, data::kMaxCameraZoom);
        zoom.wait = false;
        if (!optionalInt(ctx, argc, argv, 1, 0, 60 * 60, 60, zoom.frames)) {
            return JS_EXCEPTION;
        }
        (void)self.toScreen({zoom});
        return JS_UNDEFINED;
    }

    // screen.shake(power?, speed?, frames?) — тряска экрана: сила и скорость 1–9 (команда «Тряска экрана», не ждёт).
    static JSValue screenShake(Impl& self, JSContext* ctx, int argc, JSValueConst* argv) {
        data::ScreenShakeCommand shake;
        shake.wait = false;
        if (!optionalInt(ctx, argc, argv, 0, 1, 9, 5, shake.power) ||
            !optionalInt(ctx, argc, argv, 1, 1, 9, 5, shake.speed) ||
            !optionalInt(ctx, argc, argv, 2, 0, 60 * 60, 60, shake.frames)) {
            return JS_EXCEPTION;
        }
        (void)self.toScreen({shake});
        return JS_UNDEFINED;
    }

    // weather.set(kind, power?, frames?, effect?) — погода текущей карты (команда «Погода», не ждёт).
    static JSValue weatherSet(Impl& self, JSContext* ctx, int argc, JSValueConst* argv) {
        if (argc < 1 || !JS_IsString(argv[0])) {
            return JS_ThrowTypeError(
                ctx, "weather.set(kind: \"none\" | \"rain\" | \"storm\" | \"snow\" | \"effect\", power?, frames?, "
                     "effectId?)");
        }
        std::string kind;
        if (!self.argString(argv[0], kind)) {
            return JS_EXCEPTION;
        }
        const std::optional<data::WeatherKind> parsed = core::enumFromName<data::WeatherKind>(kind);
        if (!parsed) {
            return JS_ThrowTypeError(ctx,
                                     "weather.set: вид — \"none\", \"rain\", \"storm\", \"snow\" или "
                                     "\"effect\", а не \"%s\"",
                                     kind.c_str());
        }
        data::WeatherCommand command;
        command.weather.kind = *parsed;
        if (!optionalInt(ctx, argc, argv, 1, data::kMinWeatherPower, data::kMaxWeatherPower, data::kDefaultWeatherPower,
                         command.weather.power) ||
            !optionalInt(ctx, argc, argv, 2, 0, 60 * 60, 60, command.frames)) {
            return JS_EXCEPTION;
        }
        if (command.weather.kind == data::WeatherKind::Effect) {
            if (argc < 4 || !readId(ctx, argv[3], command.weather.effect)) {
                return argc < 4 ? JS_ThrowTypeError(ctx, "weather.set(\"effect\", power, frames, effectId)")
                                : JS_EXCEPTION;
            }
        }
        (void)self.toScreen({command});
        return JS_UNDEFINED;
    }

    // weather.current() — { kind, power, effect }; карты нет — "none".
    static JSValue weatherCurrent(Impl& self, JSContext* ctx, int /*argc*/, JSValueConst* /*argv*/) {
        const data::WeatherSetting weather =
            self.screen != nullptr ? self.screen->currentWeather() : data::WeatherSetting{};
        JSValue result = JS_NewObject(ctx);
        const std::string kind(core::enumName(weather.kind));
        JS_SetPropertyStr(ctx, result, "kind", JS_NewStringLen(ctx, kind.data(), kind.size()));
        JS_SetPropertyStr(ctx, result, "power", JS_NewInt32(ctx, weather.power));
        JS_SetPropertyStr(ctx, result, "effect", JS_NewInt32(ctx, weather.effect));
        return result;
    }

    // --- audio (уровень 6, M15a) ---

    // Файл звука из argv[index]: путь от корня проекта ("assets/…"); пусто — допустимо, если allowEmpty.
    static bool audioFile(Impl& self, JSContext* ctx, int argc, JSValueConst* argv, int index, bool allowEmpty,
                          const char* usage, std::string& file) {
        if (index >= argc || JS_IsUndefined(argv[index]) || JS_IsNull(argv[index])) {
            file.clear();
        } else if (!JS_IsString(argv[index])) {
            JS_ThrowTypeError(ctx, "%s", usage);
            return false;
        } else if (!self.argString(argv[index], file)) {
            return false;
        }
        if (file.empty() ? !allowEmpty : !gameplay::validAssetPath(file)) {
            JS_ThrowTypeError(ctx, "%s: файл — путь от корня проекта (\"assets/audio/…\"), а не \"%s\"", usage,
                              file.c_str());
            return false;
        }
        return true;
    }

    // Громкость, высота и панорама из argv[first…first+2] — проценты, как в данных (data/sound.hpp).
    static bool soundArgs(JSContext* ctx, int argc, JSValueConst* argv, int first, data::SoundSetting& sound) {
        return optionalInt(ctx, argc, argv, first, 0, 100, 100, sound.volume) &&
               optionalInt(ctx, argc, argv, first + 1, data::kMinSoundPitch, data::kMaxSoundPitch, 100, sound.pitch) &&
               optionalInt(ctx, argc, argv, first + 2, data::kMinSoundPan, data::kMaxSoundPan, 0, sound.pan);
    }

    // audio.playMusic(file, volume?, pitch?, pan?, fade?) — пустой файл — музыка затихает.
    static JSValue audioPlayMusic(Impl& self, JSContext* ctx, int argc, JSValueConst* argv) {
        constexpr const char* kUsage = "audio.playMusic(file, volume?, pitch?, pan?, fade?)";
        data::SoundSetting music;
        int fade = 60;
        if (!audioFile(self, ctx, argc, argv, 0, true, kUsage, music.file) || !soundArgs(ctx, argc, argv, 1, music) ||
            !optionalInt(ctx, argc, argv, 4, 0, 60 * 60, 60, fade)) {
            return JS_EXCEPTION;
        }
        if (self.audio != nullptr) {
            self.audio->playMusic(music, fade);
        }
        return JS_UNDEFINED;
    }

    // audio.fadeMusic(frames?)
    static JSValue audioFadeMusic(Impl& self, JSContext* ctx, int argc, JSValueConst* argv) {
        int fade = 60;
        if (!optionalInt(ctx, argc, argv, 0, 0, 60 * 60, 60, fade)) {
            return JS_EXCEPTION;
        }
        if (self.audio != nullptr) {
            self.audio->fadeMusic(fade);
        }
        return JS_UNDEFINED;
    }

    static JSValue audioSaveMusic(Impl& self, JSContext* /*ctx*/, int /*argc*/, JSValueConst* /*argv*/) {
        if (self.audio != nullptr) {
            self.audio->saveMusic();
        }
        return JS_UNDEFINED;
    }

    // audio.restoreMusic(frames?)
    static JSValue audioRestoreMusic(Impl& self, JSContext* ctx, int argc, JSValueConst* argv) {
        int fade = 30;
        if (!optionalInt(ctx, argc, argv, 0, 0, 60 * 60, 30, fade)) {
            return JS_EXCEPTION;
        }
        if (self.audio != nullptr) {
            self.audio->restoreMusic(fade);
        }
        return JS_UNDEFINED;
    }

    // audio.playAmbience(track, file, volume?, pitch?, pan?, fade?) — дорожка 1–4; пустой файл — дорожка затихает.
    static JSValue audioPlayAmbience(Impl& self, JSContext* ctx, int argc, JSValueConst* argv) {
        constexpr const char* kUsage = "audio.playAmbience(track 1–4, file, volume?, pitch?, pan?, fade?)";
        int track = 0;
        if (argc < 2 || !readInt(ctx, argv[0], track)) {
            return argc < 2 ? JS_ThrowTypeError(ctx, "%s", kUsage) : JS_EXCEPTION;
        }
        if (track < 1 || track > data::kAmbienceTracks) {
            return JS_ThrowRangeError(ctx, "%s: дорожки %d нет", kUsage, track);
        }
        data::SoundSetting sound;
        int fade = 60;
        if (!audioFile(self, ctx, argc, argv, 1, true, kUsage, sound.file) || !soundArgs(ctx, argc, argv, 2, sound) ||
            !optionalInt(ctx, argc, argv, 5, 0, 60 * 60, 60, fade)) {
            return JS_EXCEPTION;
        }
        if (self.audio != nullptr) {
            self.audio->playAmbience(track - 1, sound, fade);
        }
        return JS_UNDEFINED;
    }

    // audio.stopAmbience(track?, fade?) — 0 или без дорожки — все.
    static JSValue audioStopAmbience(Impl& self, JSContext* ctx, int argc, JSValueConst* argv) {
        int track = 0;
        int fade = 60;
        if (!optionalInt(ctx, argc, argv, 0, 0, data::kAmbienceTracks, 0, track) ||
            !optionalInt(ctx, argc, argv, 1, 0, 60 * 60, 60, fade)) {
            return JS_EXCEPTION;
        }
        if (self.audio != nullptr) {
            self.audio->stopAmbience(track - 1, fade);
        }
        return JS_UNDEFINED;
    }

    // audio.playJingle(file, volume?, pitch?, pan?, duck?)
    static JSValue audioPlayJingle(Impl& self, JSContext* ctx, int argc, JSValueConst* argv) {
        constexpr const char* kUsage = "audio.playJingle(file, volume?, pitch?, pan?, duck?)";
        data::SoundSetting jingle;
        if (!audioFile(self, ctx, argc, argv, 0, false, kUsage, jingle.file) ||
            !soundArgs(ctx, argc, argv, 1, jingle)) {
            return JS_EXCEPTION;
        }
        const bool duck = argc > 4 && JS_ToBool(ctx, argv[4]) > 0;
        if (self.audio != nullptr) {
            self.audio->playJingle(jingle, duck);
        }
        return JS_UNDEFINED;
    }

    // audio.playSound(file, volume?, pitch?, pan?) — высота 50–200 %.
    static JSValue audioPlaySound(Impl& self, JSContext* ctx, int argc, JSValueConst* argv) {
        constexpr const char* kUsage = "audio.playSound(file, volume?, pitch?, pan?)";
        data::SoundSetting sound;
        if (!audioFile(self, ctx, argc, argv, 0, false, kUsage, sound.file) ||
            !optionalInt(ctx, argc, argv, 1, 0, 100, 100, sound.volume) ||
            !optionalInt(ctx, argc, argv, 2, 50, 200, 100, sound.pitch) ||
            !optionalInt(ctx, argc, argv, 3, data::kMinSoundPan, data::kMaxSoundPan, 0, sound.pan)) {
            return JS_EXCEPTION;
        }
        if (self.audio != nullptr) {
            self.audio->playSound(sound);
        }
        return JS_UNDEFINED;
    }

    // audio.playSoundAt(file, at, radius?, volume?, pitch?) — звук с позицией (M15b): at — "player", ID события или
    // { x, y } — клетка; громкость и панорама — по расстоянию от центра камеры. Не на карте — звук без позиции.
    static JSValue audioPlaySoundAt(Impl& self, JSContext* ctx, int argc, JSValueConst* argv) {
        constexpr const char* kUsage =
            "audio.playSoundAt(file, at: \"player\" | eventId | { x, y }, radius?, volume?, pitch?)";
        data::PlaySoundCommand command;
        if (!audioFile(self, ctx, argc, argv, 0, false, kUsage, command.file)) {
            return JS_EXCEPTION;
        }
        if (argc < 2) {
            return JS_ThrowTypeError(ctx, "%s", kUsage);
        }
        if (JS_IsObject(argv[1])) {
            int cell[2] = {0, 0};
            const char* const keys[2] = {"x", "y"};
            for (int i = 0; i < 2; ++i) {
                const JSValue value = JS_GetPropertyStr(ctx, argv[1], keys[i]);
                const bool ok = !JS_IsException(value) && readId(ctx, value, cell[i], 0);
                JS_FreeValue(ctx, value);
                if (!ok) {
                    return JS_ThrowRangeError(ctx, "%s", kUsage);
                }
            }
            command.target = data::kSoundAtCell;
            command.x = std::min(cell[0], 1023);
            command.y = std::min(cell[1], 1023);
        } else if (JS_IsString(argv[1])) {
            std::string name;
            if (!self.argString(argv[1], name)) {
                return JS_EXCEPTION;
            }
            if (name == "player") {
                command.target = data::kRoutePlayer;
            } else if (!readId(ctx, argv[1], command.target)) {
                return JS_EXCEPTION;
            }
        } else if (!readId(ctx, argv[1], command.target)) {
            return JS_EXCEPTION;
        }
        if (!optionalInt(ctx, argc, argv, 2, data::kMinSoundRadius, data::kMaxSoundRadius, 8, command.radius) ||
            !optionalInt(ctx, argc, argv, 3, 0, 100, 100, command.volume) ||
            !optionalInt(ctx, argc, argv, 4, 50, 200, 100, command.pitch)) {
            return JS_EXCEPTION;
        }
        if (self.screen != nullptr) {
            (void)self.screen->pluginCommand({command});
        } else if (self.audio != nullptr) {
            self.audio->playSound({command.file, command.volume, command.pitch, 0});
        }
        return JS_UNDEFINED;
    }

    static JSValue audioStopSounds(Impl& self, JSContext* /*ctx*/, int /*argc*/, JSValueConst* /*argv*/) {
        if (self.audio != nullptr) {
            self.audio->stopSounds();
        }
        return JS_UNDEFINED;
    }

    // audio.setEffect(bus, preset, share?, frames?) — эффект звука (M15c): bus — "all", "music", "ambience", "world";
    // preset — ID пресета ("" — снять), share — доля 0–100, frames — время смены в шагах.
    static JSValue audioSetEffect(Impl& self, JSContext* ctx, int argc, JSValueConst* argv) {
        constexpr const char* kUsage =
            "audio.setEffect(bus: \"all\" | \"music\" | \"ambience\" | \"world\", preset, share?, frames?)";
        if (argc < 2 || !JS_IsString(argv[0]) || !JS_IsString(argv[1])) {
            return JS_ThrowTypeError(ctx, "%s", kUsage);
        }
        std::string bus;
        data::AudioEffectCommand command;
        if (!self.argString(argv[0], bus) || !self.argString(argv[1], command.effect.preset)) {
            return JS_EXCEPTION;
        }
        const std::optional<data::EffectTarget> target = core::enumFromName<data::EffectTarget>(bus);
        if (!target) {
            return JS_ThrowRangeError(ctx, "%s", kUsage);
        }
        command.bus = *target;
        if (!command.effect.preset.empty() &&
            (self.audio != nullptr && !self.audio->knowsEffect(command.effect.preset))) {
            return JS_ThrowRangeError(ctx, "audio.setEffect: пресета эффектов \"%s\" нет",
                                      command.effect.preset.c_str());
        }
        if (!optionalInt(ctx, argc, argv, 2, 0, 100, 100, command.effect.share) ||
            !optionalInt(ctx, argc, argv, 3, 0, 60 * 60, 60, command.frames)) {
            return JS_EXCEPTION;
        }
        if (self.audio != nullptr) {
            self.audio->setEffect(command.bus, command.effect, command.frames);
        }
        return JS_UNDEFINED;
    }

    static JSValue soundObject(JSContext* ctx, const data::SoundSetting& sound) {
        JSValue result = JS_NewObject(ctx);
        JS_SetPropertyStr(ctx, result, "file", JS_NewStringLen(ctx, sound.file.data(), sound.file.size()));
        JS_SetPropertyStr(ctx, result, "volume", JS_NewInt32(ctx, sound.volume));
        JS_SetPropertyStr(ctx, result, "pitch", JS_NewInt32(ctx, sound.pitch));
        JS_SetPropertyStr(ctx, result, "pan", JS_NewInt32(ctx, sound.pan));
        return result;
    }

    // audio.current() — { music: { file, volume, pitch, pan }, ambience: [ 4 дорожки ], jingle: bool }.
    static JSValue audioCurrent(Impl& self, JSContext* ctx, int /*argc*/, JSValueConst* /*argv*/) {
        const gameplay::AudioSnapshot state =
            self.audio != nullptr ? self.audio->snapshot() : gameplay::AudioSnapshot{};
        JSValue result = JS_NewObject(ctx);
        JS_SetPropertyStr(ctx, result, "music", soundObject(ctx, state.music));
        JSValue ambience = JS_NewArray(ctx);
        for (std::size_t i = 0; i < state.ambience.size(); ++i) {
            JS_SetPropertyUint32(ctx, ambience, static_cast<std::uint32_t>(i), soundObject(ctx, state.ambience[i]));
        }
        JS_SetPropertyStr(ctx, result, "ambience", ambience);
        JS_SetPropertyStr(ctx, result, "jingle",
                          JS_NewBool(ctx, self.audio != nullptr && self.audio->jinglePlaying() ? 1 : 0));
        // Эффекты шин (M15c): { music: { preset, share }, ambience: …, world: … }.
        JSValue effects = JS_NewObject(ctx);
        const gameplay::EffectSettings settings =
            self.audio != nullptr ? self.audio->effects() : gameplay::EffectSettings{};
        constexpr std::array<const char*, audio::kEffectBusCount> kBuses = {"music", "ambience", "world"};
        static_assert(kBuses.size() == std::tuple_size_v<gameplay::EffectSettings>);
        for (std::size_t i = 0; i < kBuses.size(); ++i) {
            const data::AcousticsSetting& setting = settings[i];
            const bool active = setting.active();
            JSValue effect = JS_NewObject(ctx);
            JS_SetPropertyStr(ctx, effect, "preset",
                              active ? JS_NewStringLen(ctx, setting.preset.data(), setting.preset.size())
                                     : JS_NewString(ctx, ""));
            JS_SetPropertyStr(ctx, effect, "share", JS_NewInt32(ctx, active ? setting.share : 0));
            JS_SetPropertyStr(ctx, effects, kBuses[i], effect);
        }
        JS_SetPropertyStr(ctx, result, "effects", effects);
        return result;
    }

    // --- input (уровень 7, M16d) ---

    // Действие из argv[0]: ID встроенного ("ok", "pageUp") или действия плагина ("camera.snap"); без точки — сначала
    // своё действие плагина ("snap" у плагина camera — "camera.snap"), потом встроенное. Нет такого — RangeError.
    static bool actionArg(Impl& self, JSContext* ctx, int argc, JSValueConst* argv, const char* usage,
                          input::ActionId& action) {
        if (argc < 1 || !JS_IsString(argv[0])) {
            JS_ThrowTypeError(ctx, "%s", usage);
            return false;
        }
        std::string id;
        if (!self.argString(argv[0], id)) {
            return false;
        }
        std::optional<input::ActionId> found;
        if (id.find('.') == std::string::npos && self.callerSlot >= 0) {
            found = gameplay::findAction(self.actions, self.caller().id + "." + id);
        }
        if (!found) {
            found = gameplay::findAction(self.actions, id);
        }
        if (!found || *found == input::actionId(input::Action::Debug)) {
            JS_ThrowRangeError(ctx,
                               "%s: действия \"%s\" нет (встроенные — ok, cancel, menu, dash, up, down, left, "
                               "right, pageUp, pageDown; свои — из \"actions\" манифеста)",
                               usage, id.c_str());
            return false;
        }
        action = *found;
        return true;
    }

    // input.pressed(action) — действие нажато (держат) в этом шаге.
    static JSValue inputPressed(Impl& self, JSContext* ctx, int argc, JSValueConst* argv) {
        input::ActionId action = 0;
        if (!actionArg(self, ctx, argc, argv, "input.pressed(action)", action)) {
            return JS_EXCEPTION;
        }
        return JS_NewBool(ctx, self.input != nullptr && self.input->isPressed(action) ? 1 : 0);
    }

    // input.triggered(action) — нажато в этом шаге (один шаг на нажатие).
    static JSValue inputTriggered(Impl& self, JSContext* ctx, int argc, JSValueConst* argv) {
        input::ActionId action = 0;
        if (!actionArg(self, ctx, argc, argv, "input.triggered(action)", action)) {
            return JS_EXCEPTION;
        }
        return JS_NewBool(ctx, self.input != nullptr && self.input->isTriggered(action) ? 1 : 0);
    }

    // input.longPressed(action) — в этом шаге удержание дошло до порога долгого нажатия (один шаг на нажатие).
    static JSValue inputLongPressed(Impl& self, JSContext* ctx, int argc, JSValueConst* argv) {
        input::ActionId action = 0;
        if (!actionArg(self, ctx, argc, argv, "input.longPressed(action)", action)) {
            return JS_EXCEPTION;
        }
        return JS_NewBool(ctx, self.input != nullptr && self.input->isLongPressed(action) ? 1 : 0);
    }

    // input.lastDevice() — "keyboard", "gamepad" или "touch" (экранный геймпад).
    static JSValue inputLastDevice(Impl& self, JSContext* ctx, int /*argc*/, JSValueConst* /*argv*/) {
        const std::string_view name =
            gameplay::deviceName(self.input != nullptr ? self.input->lastDevice() : input::Device::Keyboard);
        return JS_NewStringLen(ctx, name.data(), name.size());
    }

    // input.rumble(power?, frames?) — вибрация (M16e), как команда «Вибрация»: сила 1–100 %, время в шагах. Трясётся
    // геймпад, а с экранным геймпадом — телефон; выключенная игроком вибрация — ничего.
    static JSValue inputRumble(Impl& /*self*/, JSContext* ctx, int argc, JSValueConst* argv) {
        data::RumbleCommand rumble;
        if (!optionalInt(ctx, argc, argv, 0, 1, 100, rumble.power, rumble.power) ||
            !optionalInt(ctx, argc, argv, 1, 1, data::kMaxRumbleFrames, rumble.frames, rumble.frames)) {
            return JS_EXCEPTION;
        }
        core::events().publish(gameplay::RumbleRequested{rumble.power, rumble.frames});
        return JS_UNDEFINED;
    }

    // screen.screenshot() — снимок кадра в user://screenshots/ (после отрисовки кадра; имя — в логе).
    static JSValue screenScreenshot(Impl& self, JSContext* /*ctx*/, int /*argc*/, JSValueConst* /*argv*/) {
        if (self.screenshot) {
            self.screenshot();
        }
        return JS_UNDEFINED;
    }

    // --- features (уровень 5, M14b) ---

    // features.enabled(id) — возможность работает (с учётом той, без которой не работает); неизвестный ID — false.
    static JSValue featuresEnabled(Impl& self, JSContext* ctx, int argc, JSValueConst* argv) {
        if (argc < 1 || !JS_IsString(argv[0])) {
            return JS_ThrowTypeError(ctx, "features.enabled(id): id — строка, например \"weather\"");
        }
        std::size_t length = 0;
        const char* text = JS_ToCStringLen(ctx, &length, argv[0]);
        if (text == nullptr) {
            return JS_EXCEPTION;
        }
        const std::string id(text, length);
        JS_FreeCString(ctx, text);
        const data::Features all;
        return JS_NewBool(ctx, data::featureEnabled(self.features != nullptr ? *self.features : all, id));
    }

    // features.list() — [{ id, area, enabled }] по таблице возможностей.
    static JSValue featuresList(Impl& self, JSContext* ctx, int /*argc*/, JSValueConst* /*argv*/) {
        const data::Features all;
        const data::Features& features = self.features != nullptr ? *self.features : all;
        JSValue list = JS_NewArray(ctx);
        std::uint32_t index = 0;
        for (const data::FeatureInfo& info : data::featureTable()) {
            JSValue item = JS_NewObject(ctx);
            const std::string_view area = data::featureAreaId(info.area);
            JS_SetPropertyStr(ctx, item, "id", JS_NewStringLen(ctx, info.id.data(), info.id.size()));
            JS_SetPropertyStr(ctx, item, "area", JS_NewStringLen(ctx, area.data(), area.size()));
            JS_SetPropertyStr(ctx, item, "enabled", JS_NewBool(ctx, data::featureEnabled(features, info)));
            JS_SetPropertyUint32(ctx, list, index++, item);
        }
        return list;
    }

    // --- time, lights (уровень 4, M13d) ---

    [[nodiscard]] data::DayTimeDef dayTime() const {
        return database != nullptr ? database->system.time : data::DayTimeDef{};
    }

    static JSValue timeHour(Impl& self, JSContext* ctx, int /*argc*/, JSValueConst* /*argv*/) {
        return JS_NewInt32(ctx, self.state.clock().hour());
    }

    static JSValue timeMinute(Impl& self, JSContext* ctx, int /*argc*/, JSValueConst* /*argv*/) {
        return JS_NewInt32(ctx, self.state.clock().minute % 60);
    }

    static JSValue timeDay(Impl& self, JSContext* ctx, int /*argc*/, JSValueConst* /*argv*/) {
        return JS_NewInt32(ctx, self.state.clock().day);
    }

    // time.set(hour, minute?) — часы на hour:minute (как команда «Время суток»): раньше нынешнего — следующий день.
    static JSValue timeSet(Impl& self, JSContext* ctx, int argc, JSValueConst* argv) {
        if (argc < 1 || JS_IsUndefined(argv[0])) {
            return JS_ThrowTypeError(ctx, "time.set(hour: 0…23, minute?: 0…59)");
        }
        int hour = 0;
        int minute = 0;
        if (!optionalInt(ctx, argc, argv, 0, 0, 23, 0, hour) || !optionalInt(ctx, argc, argv, 1, 0, 59, 0, minute)) {
            return JS_EXCEPTION;
        }
        gameplay::setClockTime(self.state, self.dayTime(), hour, minute);
        return JS_UNDEFINED;
    }

    // time.run(on?) — пустить (по умолчанию) или остановить часы.
    static JSValue timeRun(Impl& self, JSContext* ctx, int argc, JSValueConst* argv) {
        data::TimeCommand command;
        const bool on = argc < 1 || JS_IsUndefined(argv[0]) || JS_ToBool(ctx, argv[0]) > 0;
        command.mode = on ? data::TimeMode::Run : data::TimeMode::Stop;
        gameplay::applyTimeCommand(self.state, self.dayTime(), command);
        return JS_UNDEFINED;
    }

    // lights.add({ x, y }, light?) — свет в клетке карты (дробные — между клетками): поля — как у света страницы
    // события. ID или 0 — карты нет или источников плагинов уже предел.
    static JSValue lightsAdd(Impl& self, JSContext* ctx, int argc, JSValueConst* argv) {
        constexpr const char* kUsage =
            "lights.add({ x, y }, { radius?, color?, intensity?, flicker?, offsetX?, offsetY? }?)";
        if (argc < 1 || !JS_IsObject(argv[0])) {
            return JS_ThrowTypeError(ctx, "%s", kUsage);
        }
        double cell[2] = {0.0, 0.0};
        const char* const keys[2] = {"x", "y"};
        for (int i = 0; i < 2; ++i) {
            const JSValue value = JS_GetPropertyStr(ctx, argv[0], keys[i]);
            const bool ok = !JS_IsException(value) && JS_ToFloat64(ctx, &cell[i], value) == 0;
            JS_FreeValue(ctx, value);
            if (!ok) {
                return JS_EXCEPTION;
            }
            if (!std::isfinite(cell[i])) {
                return JS_ThrowRangeError(ctx, "lights.add: клетка — числа x и y");
            }
            cell[i] = std::clamp(cell[i], -1.0, 1024.0);
        }
        data::LightSource light;
        if (argc > 1 && !JS_IsUndefined(argv[1])) {
            JSValue json = JS_JSONStringify(ctx, argv[1], JS_UNDEFINED, JS_UNDEFINED);
            if (JS_IsException(json)) {
                return json;
            }
            if (JS_IsUndefined(json)) {
                return JS_ThrowTypeError(ctx, "%s", kUsage);
            }
            std::string text;
            const bool read = self.argString(json, text);
            JS_FreeValue(ctx, json);
            if (!read) {
                return JS_EXCEPTION;
            }
            const nlohmann::json parsed = nlohmann::json::parse(text, nullptr, false);
            if (parsed.is_discarded() || !parsed.is_object()) {
                return JS_ThrowTypeError(ctx, "%s", kUsage);
            }
            auto result = data::fromJson<data::LightSource>(parsed, "lights.add");
            if (!result) {
                return JS_ThrowRangeError(ctx, "%s", result.error.c_str());
            }
            light = std::move(*result.value);
        }
        if (self.screen == nullptr) {
            return JS_NewInt32(ctx, 0);
        }
        return JS_NewInt32(ctx, self.screen->addLight(static_cast<float>(cell[0]), static_cast<float>(cell[1]), light));
    }

    // lights.remove(id) — снять свет плагина; false — такого нет.
    static JSValue lightsRemove(Impl& self, JSContext* ctx, int argc, JSValueConst* argv) {
        int id = 0;
        if (argc < 1 || !readId(ctx, argv[0], id)) {
            return argc < 1 ? JS_ThrowTypeError(ctx, "lights.remove(id)") : JS_EXCEPTION;
        }
        return JS_NewBool(ctx, self.screen != nullptr && self.screen->removeLight(id));
    }

    // --- shaders (уровень 4, M13e) ---

    // Параметры шейдера из объекта JS: значения — числа или цвета "#rrggbb[aa]"; нет аргумента — "{}". false —
    // исключение уже брошено.
    static bool shaderParamsArg(Impl& self, JSContext* ctx, int argc, JSValueConst* argv, int index, const char* usage,
                                std::string& json) {
        json = "{}";
        if (index >= argc || JS_IsUndefined(argv[index]) || JS_IsNull(argv[index])) {
            return true;
        }
        if (!JS_IsObject(argv[index])) {
            JS_ThrowTypeError(ctx, "%s", usage);
            return false;
        }
        JSValue text = JS_JSONStringify(ctx, argv[index], JS_UNDEFINED, JS_UNDEFINED);
        if (JS_IsException(text)) {
            return false;
        }
        std::string serialized;
        const bool read = !JS_IsUndefined(text) && self.argString(text, serialized);
        JS_FreeValue(ctx, text);
        if (!read) {
            if (!JS_HasException(ctx)) {
                JS_ThrowTypeError(ctx, "%s", usage);
            }
            return false;
        }
        const nlohmann::json parsed = nlohmann::json::parse(serialized, nullptr, false);
        if (parsed.is_discarded() || !parsed.is_object()) {
            JS_ThrowTypeError(ctx, "%s", usage);
            return false;
        }
        for (const auto& [key, value] : parsed.items()) {
            const bool color = value.is_string() && data::parseHexColor(value.get<std::string>()).has_value();
            if (!value.is_number() && !color) {
                JS_ThrowRangeError(ctx, "shaders: параметр «%s» — число или цвет \"#rrggbb\"", key.c_str());
                return false;
            }
        }
        json = parsed.dump();
        return true;
    }

    // ID шейдера — строка "<плагин>.<имя>".
    static bool shaderIdArg(Impl& self, JSContext* ctx, JSValueConst value, const char* usage, std::string& id) {
        if (!JS_IsString(value)) {
            JS_ThrowTypeError(ctx, "%s", usage);
            return false;
        }
        if (!self.argString(value, id)) {
            return false;
        }
        if (id.empty()) {
            JS_ThrowRangeError(ctx, "%s", usage);
            return false;
        }
        return true;
    }

    // shaders.enable(id, params?, frames?) — включить фильтр плагина (команда «Фильтр экрана»); false — карты нет или
    // такого фильтра нет.
    static JSValue shadersEnable(Impl& self, JSContext* ctx, int argc, JSValueConst* argv) {
        constexpr const char* kUsage =
            "shaders.enable(id: string, params?: { [param]: number | \"#rrggbb\" }, frames?)";
        data::ScreenFilterCommand command;
        command.mode = data::ScreenFilterMode::On;
        if (argc < 1 || !shaderIdArg(self, ctx, argv[0], kUsage, command.shader) ||
            !shaderParamsArg(self, ctx, argc, argv, 1, kUsage, command.paramsJson) ||
            !optionalInt(ctx, argc, argv, 2, 0, 60 * 60, 30, command.frames)) {
            return argc < 1 ? JS_ThrowTypeError(ctx, "%s", kUsage) : JS_EXCEPTION;
        }
        return JS_NewBool(ctx, self.toScreen({std::move(command)}));
    }

    // shaders.disable(id, frames?) — выключить фильтр (гаснет за frames шагов); false — не включён.
    static JSValue shadersDisable(Impl& self, JSContext* ctx, int argc, JSValueConst* argv) {
        constexpr const char* kUsage = "shaders.disable(id: string, frames?)";
        data::ScreenFilterCommand command;
        command.mode = data::ScreenFilterMode::Off;
        if (argc < 1 || !shaderIdArg(self, ctx, argv[0], kUsage, command.shader) ||
            !optionalInt(ctx, argc, argv, 1, 0, 60 * 60, 30, command.frames)) {
            return argc < 1 ? JS_ThrowTypeError(ctx, "%s", kUsage) : JS_EXCEPTION;
        }
        return JS_NewBool(ctx, self.toScreen({std::move(command)}));
    }

    // shaders.set(id, param, value, frames?) — параметр включённого фильтра плавно за frames шагов (0 — сразу).
    static JSValue shadersSet(Impl& self, JSContext* ctx, int argc, JSValueConst* argv) {
        constexpr const char* kUsage = "shaders.set(id: string, param: string, value: number | \"#rrggbb\", frames?)";
        if (argc < 3) {
            return JS_ThrowTypeError(ctx, "%s", kUsage);
        }
        data::ScreenFilterCommand command;
        command.mode = data::ScreenFilterMode::Set;
        std::string param;
        if (!shaderIdArg(self, ctx, argv[0], kUsage, command.shader) ||
            !shaderIdArg(self, ctx, argv[1], kUsage, param) ||
            !optionalInt(ctx, argc, argv, 3, 0, 60 * 60, 0, command.frames)) {
            return JS_EXCEPTION;
        }
        nlohmann::json params = nlohmann::json::object();
        if (JS_IsNumber(argv[2])) {
            double value = 0.0;
            if (JS_ToFloat64(ctx, &value, argv[2]) != 0) {
                return JS_EXCEPTION;
            }
            if (!std::isfinite(value)) {
                return JS_ThrowRangeError(ctx, "%s", kUsage);
            }
            params[param] = value;
        } else if (JS_IsString(argv[2])) {
            std::string color;
            if (!self.argString(argv[2], color)) {
                return JS_EXCEPTION;
            }
            if (!data::parseHexColor(color)) {
                return JS_ThrowRangeError(ctx, "%s", kUsage);
            }
            params[param] = color;
        } else {
            return JS_ThrowTypeError(ctx, "%s", kUsage);
        }
        command.paramsJson = params.dump();
        return JS_NewBool(ctx, self.toScreen({std::move(command)}));
    }

    // shaders.material(target, id, params?) — материал героя ("player") или события по ID; id null — снять.
    static JSValue shadersMaterial(Impl& self, JSContext* ctx, int argc, JSValueConst* argv) {
        constexpr const char* kUsage =
            "shaders.material(target: \"player\" | eventId, id: string | null, params?: { [param]: number | "
            "\"#rrggbb\" })";
        if (argc < 2) {
            return JS_ThrowTypeError(ctx, "%s", kUsage);
        }
        int target = data::kRoutePlayer;
        if (JS_IsString(argv[0])) {
            std::string name;
            if (!self.argString(argv[0], name)) {
                return JS_EXCEPTION;
            }
            if (name != "player" && !readId(ctx, argv[0], target)) {
                return JS_EXCEPTION;
            }
        } else if (!readId(ctx, argv[0], target)) {
            return JS_EXCEPTION;
        }
        std::optional<data::MaterialSetting> material;
        if (!JS_IsNull(argv[1]) && !JS_IsUndefined(argv[1])) {
            data::MaterialSetting setting;
            if (!shaderIdArg(self, ctx, argv[1], kUsage, setting.shader) ||
                !shaderParamsArg(self, ctx, argc, argv, 2, kUsage, setting.paramsJson)) {
                return JS_EXCEPTION;
            }
            material = std::move(setting);
        }
        return JS_NewBool(ctx, self.screen != nullptr && self.screen->setMaterial(target, material));
    }

    // Реализации строк таблицы API по имени.
    static ApiFunction implementation(std::string_view name) {
        static const std::map<std::string_view, ApiFunction> kFunctions = {
            {"commands.register", registerCommand},
            {"events.on", onEvent},
            {"events.emit", emitEvent},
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
            {"screen.tint", screenTint},
            {"screen.flash", screenFlash},
            {"screen.effect", screenEffect},
            {"particles.play", particlesPlay},
            {"particles.stop", particlesStop},
            {"weather.set", weatherSet},
            {"weather.current", weatherCurrent},
            {"screen.scroll", screenScroll},
            {"screen.follow", screenFollow},
            {"screen.zoom", screenZoom},
            {"screen.shake", screenShake},
            {"time.hour", timeHour},
            {"time.minute", timeMinute},
            {"time.day", timeDay},
            {"time.set", timeSet},
            {"time.run", timeRun},
            {"lights.add", lightsAdd},
            {"lights.remove", lightsRemove},
            {"shaders.enable", shadersEnable},
            {"shaders.disable", shadersDisable},
            {"shaders.set", shadersSet},
            {"shaders.material", shadersMaterial},
            {"features.enabled", featuresEnabled},
            {"features.list", featuresList},
            {"audio.playMusic", audioPlayMusic},
            {"audio.fadeMusic", audioFadeMusic},
            {"audio.saveMusic", audioSaveMusic},
            {"audio.restoreMusic", audioRestoreMusic},
            {"audio.playAmbience", audioPlayAmbience},
            {"audio.stopAmbience", audioStopAmbience},
            {"audio.playJingle", audioPlayJingle},
            {"audio.playSound", audioPlaySound},
            {"audio.playSoundAt", audioPlaySoundAt},
            {"audio.stopSounds", audioStopSounds},
            {"audio.setEffect", audioSetEffect},
            {"audio.current", audioCurrent},
            {"input.pressed", inputPressed},
            {"input.triggered", inputTriggered},
            {"input.longPressed", inputLongPressed},
            {"input.lastDevice", inputLastDevice},
            {"input.rumble", inputRumble},
            {"screen.screenshot", screenScreenshot},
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
                } else if (entry.name == "settings") {
                    setField(context, api, "settings", settingsObject());
                }
                continue;
            }
            if (functions[i] == nullptr && entry.method == nullptr) {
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
        const std::optional<std::string> source = readSource(self.resources, path);
        if (!source) {
            JS_ThrowReferenceError(ctx, "не удалось прочитать модуль \"%s\"", name);
            return nullptr;
        }
        JSValue compiled =
            JS_Eval(ctx, source->c_str(), source->size(), name, JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY);
        if (JS_IsException(compiled)) {
            return nullptr;
        }
        auto* module = static_cast<JSModuleDef*>(JS_VALUE_GET_PTR(compiled));
        JS_FreeValue(ctx, compiled);
        return module;
    }

    // Обработчик прерывания. QuickJS зовёт его раз в 100 проверок (вход в функцию, переход цикла; правка 3 в
    // cmake/PatchQuickJS.cmake), а после прерывания — на каждой проверке, пока он не ответит 0 (правка 1). Время
    // вызова вышло — прерывание: InternalError, который не ловится try/catch; 0 после лимита — только раз за вызов,
    // передышка для вывода ошибки в лог (relax). Встроенная операция, которая сама время не проверяет (BigInt,
    // replace огромной строки), не прерывается — прерывается цикл после неё.
    //
    // QuickJS забирает исключение — и прерывание — из кода плагина, который вызывает сам: исполнитель new
    // Promise, resolve в Promise.all/race/any, задача thenable (прерывание становится отклонённым обещанием),
    // return() итератора при выходе из for…of по исключению (JS_IteratorClose). Из async-функции прерывание уходит
    // дальше (js_async_function_resume): его QuickJS обещанию не отдаёт. Цикл с try/catch вокруг такого кода звал
    // его снова и снова — но после лимита прерван каждый вход в код плагина и каждый переход цикла: забранное
    // прерывание сменяется новым на ближайшей проверке, и вызов кончается. Функция API после лимита не выполняется
    // (dispatch). dispose переменных using (правка 2 там же) прерывание не забирает.
    static int interrupt(JSContext*, void* opaque) {
        Impl& self = *static_cast<Impl*>(opaque);
        const bool grace = std::exchange(self.grace, false);
        if (Clock::now() <= self.deadline) {
            return 0;
        }
        self.noteLimit();
        // Передышка после лимита — одна на вызов (relax).
        return grace && std::exchange(self.lateGrace, false) ? 0 : 1;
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
        // Место 0 — код команды "script" (автор игры): весь API. Не глобальный объект — его видели бы и
        // модули плагинов в обход своих разрешений; код script получает rccfrg параметром (runScript).
        addSlot("script", nullptr, "{}");
        return true;
    }

    // Error.captureStackTrace(цель, функция?) без прокси: встроенный записывает стек в цель определением
    // свойства, а у прокси это ловушка defineProperty — код плагина. Исключение из неё — и прерывание по
    // времени — QuickJS оставлял в среде, а captureStackTrace возвращал undefined: цикл с ним шёл вечно и без
    // try/catch, а исключение получал следующий вызов API. Без функции-фильтра стек начинается за этой
    // обёрткой — с того, кто вызвал captureStackTrace, как у встроенного; с фильтром на стеке — с того, кто
    // вызвал фильтр. Фильтра на стеке нет — встроенный начинает стек с вызывающего, а здесь первая строка —
    // сама обёртка, «at captureStackTrace (native)»: где кончается обёртка, не зная фильтра, не узнать.
    static JSValue captureStackTrace(JSContext* ctx, JSValueConst thisValue, int argc, JSValueConst* argv) {
        Impl& self = from(ctx);
        if (argc > 0 && JS_IsProxy(argv[0])) {
            return JS_ThrowTypeError(ctx, "Error.captureStackTrace: цель — прокси");
        }
        JSValueConst args[] = {argc > 0 ? argv[0] : JS_UNDEFINED,
                               argc > 1 && JS_IsFunction(ctx, argv[1]) ? argv[1] : self.safeCapture};
        return JS_Call(ctx, self.builtinCapture, thisValue, 2, args);
    }

    // Math.random плагинов (M16c): общий генератор движка — 53 бита из двух чисел PCG32, как у double.
    static JSValue mathRandom(JSContext* ctx, JSValueConst, int, JSValueConst*) {
        core::Random& random = from(ctx).random;
        const std::uint64_t high = random.next() >> 5u;
        const std::uint64_t low = random.next() >> 6u;
        return JS_NewFloat64(ctx, static_cast<double>((high << 26u) | low) / 9007199254740992.0);
    }

    // Date.now и время новой даты без аргументов (M16c): время игры.
    static JSValue dateNow(JSContext* ctx, JSValueConst, int, JSValueConst*) {
        return JS_NewInt64(ctx, from(ctx).nowMs());
    }

    // performance.now (M16c): мс с начала часов игры, по шагам логики.
    static JSValue performanceNow(JSContext* ctx, JSValueConst, int, JSValueConst*) {
        return JS_NewFloat64(ctx, static_cast<double>(from(ctx).steps) * 1000.0 / 60.0);
    }

    // Часы и случайность плагинов — у движка (M16c, решение 2 плана M16): Math.random — общий генератор с состоянием в
    // снимке, Date (new Date(), Date(), Date.now()) и performance.now — время игры по шагам логики, а не часы системы:
    // запись ввода воспроизводится шаг в шаг на любой машине. Date — обёртка над встроенным: с аргументами — как он,
    // без аргументов — время игры; встроенный конструктор плагинам больше не виден (prototype.constructor — обёртка,
    // у обёртки нет прототипа-конструктора), наследование (class … extends Date) работает. performance — свой объект.
    bool installClock(JSValueConst global) {
        bool ok = true;
        JSValue math = JS_GetPropertyStr(context, global, "Math");
        ok = ok && JS_DefinePropertyValueStr(context, math, "random", JS_NewCFunction(context, mathRandom, "random", 0),
                                             JS_PROP_CONFIGURABLE | JS_PROP_WRITABLE) >= 0;
        JS_FreeValue(context, math);
        JSValue performance = JS_NewObject(context);
        ok = ok &&
             JS_DefinePropertyValueStr(context, performance, "now", JS_NewCFunction(context, performanceNow, "now", 0),
                                       JS_PROP_ENUMERABLE) >= 0 &&
             JS_DefinePropertyValueStr(context, performance, "timeOrigin",
                                       JS_NewFloat64(context, static_cast<double>(epochMs)), JS_PROP_ENUMERABLE) >= 0 &&
             JS_FreezeObject(context, performance) >= 0;
        ok = ok && JS_DefinePropertyValueStr(context, global, "performance", performance,
                                             JS_PROP_WRITABLE | JS_PROP_ENUMERABLE | JS_PROP_CONFIGURABLE) >= 0;
        static constexpr std::string_view kDate = R"((function (now) {
    "use strict";
    const NativeDate = Date;
    const construct = Reflect.construct;
    const define = Object.defineProperty;
    const GameDate = function Date(...args) {
        if (new.target === undefined) {
            return construct(NativeDate, [now()], NativeDate).toString();
        }
        return construct(NativeDate, args.length === 0 ? [now()] : args, new.target);
    };
    define(GameDate, "prototype", { value: NativeDate.prototype, writable: false });
    define(GameDate, "length", { value: 7 });
    for (const key of ["parse", "UTC"]) {
        define(GameDate, key, { value: NativeDate[key], writable: true, enumerable: false, configurable: true });
    }
    define(GameDate, "now", { value: now, writable: true, enumerable: false, configurable: true });
    define(NativeDate.prototype, "constructor", { value: GameDate, writable: true, enumerable: false, configurable: true });
    define(globalThis, "Date", { value: GameDate, writable: true, enumerable: false, configurable: true });
}))";
        JSValue factory = JS_Eval(context, kDate.data(), kDate.size(), "<rccfrg-date>", JS_EVAL_TYPE_GLOBAL);
        JSValue now = JS_NewCFunction(context, dateNow, "now", 0);
        JSValue result = JS_IsException(factory) ? JS_EXCEPTION : JS_Call(context, factory, JS_UNDEFINED, 1, &now);
        if (JS_IsException(result)) {
            JS_FreeValue(context, JS_GetException(context));
            ok = false;
        }
        JS_FreeValue(context, result);
        JS_FreeValue(context, now);
        JS_FreeValue(context, factory);
        return ok;
    }

    // До кода плагинов. Error.prepareStackTrace и Error.stackTraceLimit — постоянные (undefined и 10): QuickJS
    // зовёт первый и valueOf второго при создании каждой ошибки, а исключение из них — и прерывание по
    // времени — забирает. Бесконечный цикл в них прерывался там, ошибка создавалась как обычно, и try/catch
    // в цикле снаружи шёл вечно: лимит времени обходился. Присвоить их в модуле — TypeError.
    // Error.captureStackTrace — без прокси (captureStackTrace).
    // DisposableStack и AsyncDisposableStack убраны: dispose зовёт код плагина по каждому элементу стека и
    // забирает исключение каждого — и прерывание по времени тоже. После лимита каждый элемент прерывается на
    // входе, но dispose идёт по всем (их — сколько хватит памяти) и кончается SuppressedError, который ловит
    // try/catch. using и await using остаются: прерывание из их dispose QuickJS не забирает (правка 2 в
    // cmake/PatchQuickJS.cmake). FinalizationRegistry убран: уборку QuickJS ставит задачей, когда освобождает
    // объект, — и после вызова плагина (движок освобождает аргументы и результат команды), и во время вызова
    // другого. Задача шла бы в следующем вызове любого плагина, от его имени, с его лимитом и результатом.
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
        for (const char* name : {"DisposableStack", "AsyncDisposableStack", "FinalizationRegistry"}) {
            const JSAtom atom = JS_NewAtom(context, name);
            ok = ok && JS_DeleteProperty(context, global, atom, 0) > 0;
            JS_FreeAtom(context, atom);
        }
        ok = ok && installClock(global);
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
        // Модуль выполняется асинхронно: результат — обещание, его состояние проверяется после задач. Прерванный
        // модуль, чьё обещание QuickJS не смог отклонить (stale), — ошибка, хотя обещание и ждёт вердикта.
        const std::string where = "загрузка " + name;
        JSValue result = JS_Eval(context, source.c_str(), source.size(), name.c_str(), JS_EVAL_TYPE_MODULE);
        bool ok = true;
        if (JS_IsException(result) || stale()) {
            reportPending(where);
            ok = false;
        }
        ok = runJobs(where) && ok; // задачи модуля — в этом вызове, и после ошибки
        if (!JS_IsException(result)) {
            // Отклонённая загрузка пишется здесь — не ещё раз как потерянное обещание. Другие обещания,
            // потерянные кодом модуля, — в лог, как после вызова.
            forgetRejection(result);
            if (JS_PromiseState(context, result) == JS_PROMISE_REJECTED) {
                report(where, JS_PromiseResult(context, result));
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
        const bool event = entry.kind == PluginApiKind::Event && entry.type == nullptr && entry.name != "damage";
        const bool function = entry.kind == PluginApiKind::Function && entry.method == nullptr &&
                              Impl::implementation(entry.name) == nullptr;
        const bool value = entry.kind == PluginApiKind::Value && entry.name != "params" && entry.name != "settings";
        if (event || function || value) {
            missing.emplace_back(entry.name);
        }
    }
    return missing;
}

bool ScriptEngine::loadModule(const std::string& pluginId, const std::string& moduleName, const std::string& source,
                              const data::PluginDef* manifest, const std::string& paramsJson) {
    core::assertMainThread();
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

void ScriptEngine::setResources(core::Resources* resources) {
    m_impl->resources = resources;
}

void ScriptEngine::setInput(const input::Input* input, std::vector<gameplay::GameAction> actions) {
    m_impl->input = input;
    m_impl->actions = std::move(actions);
}

void ScriptEngine::setScreenshot(std::function<void()> screenshot) {
    m_impl->screenshot = std::move(screenshot);
}

void ScriptEngine::setSettings(const data::Settings* settings) {
    m_impl->settings = settings;
}

void ScriptEngine::setFeatures(const data::Features* features) {
    m_impl->features = features;
}

void ScriptEngine::setAudio(gameplay::GameAudio* audio) {
    m_impl->audio = audio;
}

core::RandomState ScriptEngine::randomState() const noexcept {
    return m_impl->random.state();
}

void ScriptEngine::setRandomState(const core::RandomState& state) noexcept {
    m_impl->random.setState(state);
}

void ScriptEngine::setClock(std::int64_t epochMs, std::uint64_t steps) noexcept {
    m_impl->epochMs = epochMs;
    m_impl->steps = steps;
}

std::int64_t ScriptEngine::clockEpoch() const noexcept {
    return m_impl->epochMs;
}

std::uint64_t ScriptEngine::clockSteps() const noexcept {
    return m_impl->steps;
}

void ScriptEngine::tick() noexcept {
    ++m_impl->steps;
}

std::uint64_t ScriptEngine::limitHits() const noexcept {
    return m_impl->limitHits;
}

void registerScriptResource(core::Resources& resources) {
    resources.registerType(core::ResourceLoader<ScriptSource>{
        .name = "script",
        .decode = [](core::Bytes&& bytes,
                     const core::ResourceKey&) { return ScriptSource{std::string(bytes.begin(), bytes.end())}; },
        .create = {},
        .destroy = {},
        .memory = [](const ScriptSource& source) { return source.text.size(); },
        .replace = {},
        // Плагины перезапускаются целиком по списку файлов от редактора (restart): исходники перечитывает
        // Resources::reloadChanged.
        .watch = false});
}

void ScriptEngine::restart(const data::ProjectPaths& paths, const std::vector<data::ProjectPlugin>& plugins) {
    const std::string storage = saveData();
    auto fresh = std::make_unique<Impl>(m_impl->state, m_impl->limits, m_impl->database);
    fresh->settings = m_impl->settings;
    fresh->screen = m_impl->screen;
    fresh->features = m_impl->features;
    fresh->audio = m_impl->audio;
    fresh->input = m_impl->input;
    fresh->actions = m_impl->actions;
    fresh->screenshot = m_impl->screenshot;
    // Часы и генератор плагинов (M16c) идут дальше: горячая перезагрузка их не сбрасывает.
    fresh->random = m_impl->random;
    fresh->epochMs = m_impl->epochMs;
    fresh->steps = m_impl->steps;
    fresh->limitHits = m_impl->limitHits;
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
            } else if (const std::optional<std::string> source = readSource(m_impl->resources, mainPath); !source) {
                info.error = mainPath + ": не удалось прочитать файл";
            } else if (!loadModule(entry.id, mainPath, *source, def, entry.paramsJson)) {
                info.error = mainPath + ": ошибка при загрузке (подробности — выше в логе)";
            } else {
                info.loaded = true;
            }
        }
        if (info.loaded) {
            RCCFRG_LOG_INFO("plugin", "Плагин %s («%s»%s%s, API %d) загружен", entry.id.c_str(), info.name.c_str(),
                            info.version.empty() ? "" : " ", info.version.c_str(), info.api);
            // Нужная плагину возможность выключена в проекте (M14b): плагин работает, но без неё.
            if (m_impl->features != nullptr) {
                for (const std::string& feature : data::disabledPluginFeatures(*def, *m_impl->features)) {
                    RCCFRG_LOG_WARN("plugin", "Плагину %s нужна возможность «%s», а она выключена в проекте",
                                    entry.id.c_str(), feature.c_str());
                }
            }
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
    core::assertMainThread();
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

int ScriptEngine::modifyDamage(const gameplay::DamageInfo& damage) {
    Impl& impl = *m_impl;
    JSContext* ctx = impl.context;
    int value = damage.value;
    for (const Handler& handler : Impl::copyHandlers(impl.damageHandlers)) {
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

void ScriptEngine::setScreen(gameplay::PluginScreen* screen) {
    m_impl->screen = screen;
}

gameplay::PluginScreen* ScriptEngine::screen() const {
    return m_impl->screen;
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
