#include <rccfrg/script/script_engine.hpp>

#include <rccfrg/data/plugin.hpp>

#include <rccfrg/core/file.hpp>
#include <rccfrg/core/log.hpp>

#include <nlohmann/json.hpp>
#include <quickjs.h>

#include <chrono>
#include <cstdint>
#include <cstring>
#include <limits>
#include <map>

namespace rccfrg::script {

namespace {

using Clock = std::chrono::steady_clock;

constexpr int kMaxId = 9999;           // переключатели и переменные — как в данных
constexpr int kMaxJobsPerCall = 10000; // обещания (Promise), выполняемые после одного вызова

struct Handler {
    JSValue function = JS_UNDEFINED;
    std::string plugin;
};

} // namespace

struct ScriptEngine::Impl {
    gameplay::GameState& state;
    ScriptLimits limits;
    JSRuntime* runtime = nullptr;
    JSContext* context = nullptr;
    JSValue api = JS_UNDEFINED; // объект rccfrg: commands, events, state, log

    std::map<std::string, Handler, std::less<>> commands;
    std::vector<Handler> frameHandlers;
    std::vector<Handler> mapEnterHandlers;
    std::vector<PluginInfo> plugins;
    std::string currentPlugin; // чей код сейчас выполняется (для log и регистрации)
    // rccfrg.storage: плагин → ключ → значение (JSON-текст). Код команды "script" — плагин "script".
    std::map<std::string, std::map<std::string, std::string>> storage;
    Clock::time_point deadline = Clock::time_point::max();

    Impl(gameplay::GameState& gameState, ScriptLimits scriptLimits) : state(gameState), limits(scriptLimits) {}

    ~Impl() {
        if (context != nullptr) {
            for (auto& [id, handler] : commands) {
                JS_FreeValue(context, handler.function);
            }
            for (Handler& handler : frameHandlers) {
                JS_FreeValue(context, handler.function);
            }
            for (Handler& handler : mapEnterHandlers) {
                JS_FreeValue(context, handler.function);
            }
            JS_FreeValue(context, api);
            JS_FreeContext(context);
        }
        if (runtime != nullptr) {
            JS_FreeRuntime(runtime);
        }
    }

    static Impl& from(JSContext* ctx) { return *static_cast<Impl*>(JS_GetContextOpaque(ctx)); }

    // --- выполнение ---------------------------------------------------------------------

    // Перед каждым входом в JS: отсчёт времени и вершина стека (вызовы идут с разной глубины).
    void arm() {
        deadline = Clock::now() + std::chrono::milliseconds(limits.callMilliseconds);
        JS_UpdateStackTop(runtime);
    }

    void disarm() { deadline = Clock::time_point::max(); }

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

    // Исключение — в лог: сообщение и стек JS. Игра продолжается.
    void report(const std::string& where, JSValue exception) {
        std::string message = toString(exception);
        if (JS_IsError(exception)) {
            JSValue stack = JS_GetPropertyStr(context, exception, "stack");
            if (JS_IsString(stack)) {
                message += "\n" + toString(stack);
            }
            JS_FreeValue(context, stack);
        }
        JS_FreeValue(context, exception);
        RCCFRG_LOG_ERROR("plugin", "[%s] %s: %s", currentPlugin.empty() ? "script" : currentPlugin.c_str(),
                         where.c_str(), message.c_str());
    }

    void reportPending(const std::string& where) {
        report(where, JS_GetException(context));
        JS_ResetUncatchableError(context);
    }

    // Выполнить отложенные задачи (then у обещаний). false — была ошибка (уже в логе).
    bool runJobs(const std::string& where) {
        bool ok = true;
        for (int i = 0; i < kMaxJobsPerCall && JS_IsJobPending(runtime); ++i) {
            JSContext* jobContext = nullptr;
            if (JS_ExecutePendingJob(runtime, &jobContext) < 0) {
                reportPending(where);
                ok = false;
            }
        }
        return ok;
    }

    // Результат вызова: исключение — в лог и undefined.
    JSValue finish(JSValue result, const std::string& where) {
        if (JS_IsException(result)) {
            reportPending(where);
            result = JS_UNDEFINED;
        }
        runJobs(where);
        disarm();
        return result;
    }

    JSValue call(const Handler& handler, int argc, JSValueConst* argv, const std::string& where) {
        currentPlugin = handler.plugin;
        arm();
        JSValue result = finish(JS_Call(context, handler.function, JS_UNDEFINED, argc, argv), where);
        currentPlugin.clear();
        return result;
    }

    // --- API rccfrg ----------------------------------------------------------------------

    static bool readId(JSContext* ctx, JSValueConst value, int& id) {
        if (JS_ToInt32(ctx, &id, value) < 0) {
            return false;
        }
        if (id < 1 || id > kMaxId) {
            JS_ThrowRangeError(ctx, "ID должен быть от 1 до %d, а не %d", kMaxId, id);
            return false;
        }
        return true;
    }

    static JSValue registerCommand(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
        Impl& self = from(ctx);
        if (argc < 2 || !JS_IsString(argv[0]) || !JS_IsFunction(ctx, argv[1])) {
            return JS_ThrowTypeError(ctx, "commands.register(id: string, handler: function)");
        }
        const std::string id = self.toString(argv[0]);
        if (id.empty()) {
            return JS_ThrowTypeError(ctx, "commands.register: пустой ID команды");
        }
        auto [it, inserted] = self.commands.try_emplace(id);
        if (!inserted) {
            RCCFRG_LOG_WARN("plugin", "[%s] команда \"%s\" уже была (из плагина %s) и заменена",
                            self.currentPlugin.c_str(), id.c_str(), it->second.plugin.c_str());
            JS_FreeValue(ctx, it->second.function);
        }
        it->second = {JS_DupValue(ctx, argv[1]), self.currentPlugin};
        return JS_UNDEFINED;
    }

    static JSValue onEvent(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
        Impl& self = from(ctx);
        if (argc < 2 || !JS_IsString(argv[0]) || !JS_IsFunction(ctx, argv[1])) {
            return JS_ThrowTypeError(ctx, "events.on(name: string, handler: function)");
        }
        const std::string name = self.toString(argv[0]);
        std::vector<Handler>* list = nullptr;
        if (name == "frame") {
            list = &self.frameHandlers;
        } else if (name == "mapEnter") {
            list = &self.mapEnterHandlers;
        } else {
            return JS_ThrowTypeError(ctx, "events.on: неизвестное событие \"%s\" (есть frame, mapEnter)",
                                     name.c_str());
        }
        list->push_back({JS_DupValue(ctx, argv[1]), self.currentPlugin});
        return JS_UNDEFINED;
    }

    static JSValue getSwitch(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
        int id = 0;
        if (argc < 1 || !readId(ctx, argv[0], id)) {
            return JS_EXCEPTION;
        }
        return JS_NewBool(ctx, from(ctx).state.switchValue(id));
    }

    static JSValue setSwitch(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
        int id = 0;
        if (argc < 2 || !readId(ctx, argv[0], id)) {
            return argc < 2 ? JS_ThrowTypeError(ctx, "state.setSwitch(id, value)") : JS_EXCEPTION;
        }
        const int value = JS_ToBool(ctx, argv[1]);
        if (value < 0) {
            return JS_EXCEPTION;
        }
        from(ctx).state.setSwitch(id, value != 0);
        return JS_UNDEFINED;
    }

    static JSValue getVariable(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
        int id = 0;
        if (argc < 1 || !readId(ctx, argv[0], id)) {
            return JS_EXCEPTION;
        }
        return JS_NewInt32(ctx, from(ctx).state.variable(id));
    }

    static JSValue setVariable(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
        int id = 0;
        if (argc < 2 || !readId(ctx, argv[0], id)) {
            return argc < 2 ? JS_ThrowTypeError(ctx, "state.setVariable(id, value)") : JS_EXCEPTION;
        }
        // Переменные целые: дробное округляется к нулю, слишком большое — ограничивается.
        double number = 0.0;
        if (JS_ToFloat64(ctx, &number, argv[1]) < 0) {
            return JS_EXCEPTION;
        }
        constexpr double kMin = std::numeric_limits<int>::min();
        constexpr double kMax = std::numeric_limits<int>::max();
        const double clamped = number != number ? 0.0 : number < kMin ? kMin : number > kMax ? kMax : number;
        from(ctx).state.setVariable(id, static_cast<int>(clamped));
        return JS_UNDEFINED;
    }

    // Партия, инвентарь и золото — только чтение (полный API — в M6).
    static JSValue gold(JSContext* ctx, JSValueConst, int, JSValueConst*) {
        return JS_NewInt32(ctx, from(ctx).state.gold());
    }

    // { "1": 2, "3": 1 } — ID → количество.
    static JSValue countsObject(JSContext* ctx, const std::map<int, int>& counts) {
        JSValue object = JS_NewObject(ctx);
        for (const auto& [id, count] : counts) {
            JS_SetPropertyUint32(ctx, object, static_cast<std::uint32_t>(id), JS_NewInt32(ctx, count));
        }
        return object;
    }

    static JSValue items(JSContext* ctx, JSValueConst, int, JSValueConst*) {
        return countsObject(ctx, from(ctx).state.items());
    }

    // Снаряжение в инвентаре по видам (решение 2 плана M5d): { ID: количество }.
    static JSValue weapons(JSContext* ctx, JSValueConst, int, JSValueConst*) {
        return countsObject(ctx, from(ctx).state.items(data::ItemKind::Weapon));
    }

    static JSValue armors(JSContext* ctx, JSValueConst, int, JSValueConst*) {
        return countsObject(ctx, from(ctx).state.items(data::ItemKind::Armor));
    }

    static JSValue accessories(JSContext* ctx, JSValueConst, int, JSValueConst*) {
        return countsObject(ctx, from(ctx).state.items(data::ItemKind::Accessory));
    }

    // [ { id, level, exp, hp, mp, equipment: { слот: ID } } ] по порядку партии.
    static JSValue party(JSContext* ctx, JSValueConst, int, JSValueConst*) {
        const gameplay::GameState& state = from(ctx).state;
        JSValue list = JS_NewArray(ctx);
        std::uint32_t index = 0;
        for (const int id : state.party()) {
            const gameplay::ActorState* actor = state.actor(id);
            JSValue member = JS_NewObject(ctx);
            JS_SetPropertyStr(ctx, member, "id", JS_NewInt32(ctx, id));
            if (actor != nullptr) {
                JS_SetPropertyStr(ctx, member, "level", JS_NewInt32(ctx, actor->level));
                JS_SetPropertyStr(ctx, member, "exp", JS_NewInt32(ctx, actor->exp));
                JS_SetPropertyStr(ctx, member, "hp", JS_NewInt32(ctx, actor->hp));
                JS_SetPropertyStr(ctx, member, "mp", JS_NewInt32(ctx, actor->mp));
                JSValue slots = JS_NewObject(ctx);
                for (const auto& [slot, equipmentId] : actor->equipment) {
                    JS_SetPropertyStr(ctx, slots, slot.c_str(), JS_NewInt32(ctx, equipmentId.id));
                }
                JS_SetPropertyStr(ctx, member, "equipment", slots);
            }
            JS_SetPropertyUint32(ctx, list, index++, member);
        }
        return list;
    }

    static JSValue log(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
        Impl& self = from(ctx);
        std::string text;
        for (int i = 0; i < argc; ++i) {
            if (i > 0) {
                text += ' ';
            }
            text += self.toString(argv[i]);
        }
        RCCFRG_LOG_INFO("plugin", "[%s] %s", self.currentPlugin.empty() ? "script" : self.currentPlugin.c_str(),
                        text.c_str());
        return JS_UNDEFINED;
    }

    // storage.get(key) — значение или undefined; storage.set(key, value) — запомнить (undefined —
    // забыть). Значение — то, что переживает JSON.stringify.
    static JSValue storageGet(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
        Impl& self = from(ctx);
        if (argc < 1) {
            return JS_ThrowTypeError(ctx, "storage.get(key)");
        }
        const std::string plugin = self.currentPlugin.empty() ? "script" : self.currentPlugin;
        const std::string key = self.toString(argv[0]);
        const auto owner = self.storage.find(plugin);
        if (owner == self.storage.end()) {
            return JS_UNDEFINED;
        }
        const auto it = owner->second.find(key);
        if (it == owner->second.end()) {
            return JS_UNDEFINED;
        }
        return JS_ParseJSON(ctx, it->second.c_str(), it->second.size(), "storage");
    }

    static JSValue storageSet(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
        Impl& self = from(ctx);
        if (argc < 2) {
            return JS_ThrowTypeError(ctx, "storage.set(key, value)");
        }
        const std::string plugin = self.currentPlugin.empty() ? "script" : self.currentPlugin;
        const std::string key = self.toString(argv[0]);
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
        self.storage[plugin][key] = self.toString(json);
        JS_FreeValue(ctx, json);
        return JS_UNDEFINED;
    }

    void addFunction(JSValueConst object, const char* name, JSCFunction* function, int length) {
        JS_SetPropertyStr(context, object, name, JS_NewCFunction(context, function, name, length));
    }

    void createApi() {
        api = JS_NewObject(context);
        JSValue commandsObject = JS_NewObject(context);
        addFunction(commandsObject, "register", registerCommand, 2);
        JS_SetPropertyStr(context, api, "commands", commandsObject);

        JSValue eventsObject = JS_NewObject(context);
        addFunction(eventsObject, "on", onEvent, 2);
        JS_SetPropertyStr(context, api, "events", eventsObject);

        JSValue stateObject = JS_NewObject(context);
        addFunction(stateObject, "getSwitch", getSwitch, 1);
        addFunction(stateObject, "setSwitch", setSwitch, 2);
        addFunction(stateObject, "getVariable", getVariable, 1);
        addFunction(stateObject, "setVariable", setVariable, 2);
        addFunction(stateObject, "gold", gold, 0);
        addFunction(stateObject, "items", items, 0);
        addFunction(stateObject, "weapons", weapons, 0);
        addFunction(stateObject, "armors", armors, 0);
        addFunction(stateObject, "accessories", accessories, 0);
        addFunction(stateObject, "party", party, 0);
        JS_SetPropertyStr(context, api, "state", stateObject);

        JSValue storageObject = JS_NewObject(context);
        addFunction(storageObject, "get", storageGet, 1);
        addFunction(storageObject, "set", storageSet, 2);
        JS_SetPropertyStr(context, api, "storage", storageObject);

        addFunction(api, "log", log, 1);

        // Для команды "script": тот же API глобальным объектом.
        JSValue global = JS_GetGlobalObject(context);
        JS_SetPropertyStr(context, global, "rccfrg", JS_DupValue(context, api));
        JS_FreeValue(context, global);
    }

    // --- модули --------------------------------------------------------------------------

    static constexpr const char* kExports[] = {"commands", "events", "state", "storage", "log"};

    static int initApiModule(JSContext* ctx, JSModuleDef* module) {
        Impl& self = from(ctx);
        for (const char* name : kExports) {
            if (JS_SetModuleExport(ctx, module, name, JS_GetPropertyStr(ctx, self.api, name)) < 0) {
                return -1;
            }
        }
        return 0;
    }

    // Импорт: "rccfrg" — API движка; относительные пути ("./util.js") — файлы рядом с модулем.
    static JSModuleDef* loadModuleFile(JSContext* ctx, const char* name, void*) {
        if (std::strcmp(name, "rccfrg") == 0) {
            JSModuleDef* module = JS_NewCModule(ctx, "rccfrg", initApiModule);
            if (module == nullptr) {
                return nullptr;
            }
            for (const char* exportName : kExports) {
                JS_AddModuleExport(ctx, module, exportName);
            }
            return module;
        }
        const std::string path = name;
        if (path.find('/') == std::string::npos || !core::fileExists(path)) {
            JS_ThrowReferenceError(ctx, "модуль \"%s\" не найден (есть \"rccfrg\" и файлы плагина)", name);
            return nullptr;
        }
        const auto bytes = core::readFile(path);
        if (!bytes) {
            JS_ThrowReferenceError(ctx, "не удалось прочитать модуль \"%s\"", name);
            return nullptr;
        }
        const std::string source(bytes->begin(), bytes->end());
        JSValue compiled = JS_Eval(ctx, source.c_str(), source.size(), name,
                                   JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY);
        if (JS_IsException(compiled)) {
            return nullptr;
        }
        auto* module = static_cast<JSModuleDef*>(JS_VALUE_GET_PTR(compiled));
        JS_FreeValue(ctx, compiled);
        return module;
    }

    static int interrupt(JSContext*, void* opaque) {
        return Clock::now() > static_cast<Impl*>(opaque)->deadline ? 1 : 0;
    }

    bool init() {
        runtime = JS_NewRuntime();
        if (runtime == nullptr) {
            return false;
        }
        JS_SetMemoryLimit(runtime, limits.memoryBytes);
        JS_SetMaxStackSize(runtime, limits.stackBytes);
        JS_SetInterruptHandler(runtime, interrupt, this);
        JS_SetModuleLoaderFunc(runtime, nullptr, loadModuleFile, this);
        context = JS_NewContext(runtime);
        if (context == nullptr) {
            return false;
        }
        JS_SetContextOpaque(context, this);
        createApi();
        return true;
    }

    bool evalModule(const std::string& pluginId, const std::string& name, const std::string& source) {
        currentPlugin = pluginId;
        arm();
        // Модуль выполняется асинхронно: результат — обещание, его состояние проверяется после задач.
        JSValue result = JS_Eval(context, source.c_str(), source.size(), name.c_str(), JS_EVAL_TYPE_MODULE);
        bool ok = true;
        if (JS_IsException(result)) {
            reportPending("загрузка " + name);
            ok = false;
        } else {
            ok = runJobs("загрузка " + name);
            if (JS_PromiseState(context, result) == JS_PROMISE_REJECTED) {
                report("загрузка " + name, JS_PromiseResult(context, result));
                ok = false;
            }
        }
        JS_FreeValue(context, result);
        disarm();
        currentPlugin.clear();
        return ok;
    }
};

ScriptEngine::ScriptEngine(gameplay::GameState& state, ScriptLimits limits)
    : m_impl(std::make_unique<Impl>(state, limits)) {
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

bool ScriptEngine::loadModule(const std::string& pluginId, const std::string& moduleName, const std::string& source) {
    if (m_impl->context == nullptr) {
        return false;
    }
    return m_impl->evalModule(pluginId, moduleName, source);
}

void ScriptEngine::loadPlugins(const data::ProjectPaths& paths, const std::vector<std::string>& ids) {
    for (const std::string& id : ids) {
        PluginInfo info;
        info.id = id;
        info.name = id;
        const std::string dir = paths.pluginDir(id);
        auto def = data::loadFile(dir + "plugin.json", data::parsePlugin);
        if (!def) {
            info.error = def.error;
        } else if (def.value->id != id) {
            info.error = dir + "plugin.json: поле «id»: \"" + def.value->id + "\", а в проекте — \"" + id + "\"";
        } else {
            info.name = def.value->name;
            const std::string mainPath = dir + def.value->main;
            const auto source = core::readFile(mainPath);
            if (!source) {
                info.error = mainPath + ": не удалось прочитать файл";
            } else if (!loadModule(id, mainPath, std::string(source->begin(), source->end()))) {
                info.error = mainPath + ": ошибка при загрузке (подробности — выше в логе)";
            } else {
                info.loaded = true;
            }
        }
        if (info.loaded) {
            RCCFRG_LOG_INFO("plugin", "Плагин %s («%s») загружен", id.c_str(), info.name.c_str());
        } else {
            RCCFRG_LOG_ERROR("plugin", "Плагин %s не загружен: %s", id.c_str(), info.error.c_str());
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
    JSValue info = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, info, "mapId", JS_NewString(ctx, callContext.mapId.c_str()));
    JS_SetPropertyStr(ctx, info, "eventId", JS_NewInt32(ctx, callContext.eventId));
    JSValueConst argv[] = {args, info};
    // Своя ссылка на функцию: обработчик может перерегистрировать свою же команду.
    const Handler handler{JS_DupValue(ctx, it->second.function), it->second.plugin};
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
    const std::string name = "script (карта " + callContext.mapId + ", событие " + std::to_string(callContext.eventId) + ")";
    impl.arm();
    JS_FreeValue(impl.context, impl.finish(JS_Eval(impl.context, code.c_str(), code.size(), name.c_str(),
                                                   JS_EVAL_TYPE_GLOBAL),
                                           name));
}

void ScriptEngine::onFrame(const gameplay::FrameInfo& frame) {
    Impl& impl = *m_impl;
    if (impl.frameHandlers.empty()) {
        return;
    }
    JSContext* ctx = impl.context;
    JSValue info = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, info, "frame", JS_NewFloat64(ctx, static_cast<double>(frame.frame)));
    JS_SetPropertyStr(ctx, info, "mapId", JS_NewString(ctx, frame.mapId.c_str()));
    JS_SetPropertyStr(ctx, info, "playerX", JS_NewInt32(ctx, frame.playerX));
    JS_SetPropertyStr(ctx, info, "playerY", JS_NewInt32(ctx, frame.playerY));
    const std::vector<Handler> handlers = impl.frameHandlers;
    for (const Handler& handler : handlers) {
        JSValueConst argv[] = {info};
        JS_FreeValue(ctx, impl.call(handler, 1, argv, "событие frame"));
    }
    JS_FreeValue(ctx, info);
}

void ScriptEngine::onMapEnter(const std::string& mapId) {
    Impl& impl = *m_impl;
    JSContext* ctx = impl.context;
    const std::vector<Handler> handlers = impl.mapEnterHandlers;
    for (const Handler& handler : handlers) {
        JSValue name = JS_NewString(ctx, mapId.c_str());
        JSValueConst argv[] = {name};
        JS_FreeValue(ctx, impl.call(handler, 1, argv, "событие mapEnter"));
        JS_FreeValue(ctx, name);
    }
}

std::string ScriptEngine::saveData() const {
    nlohmann::json data = nlohmann::json::object();
    for (const auto& [plugin, values] : m_impl->storage) {
        nlohmann::json object = nlohmann::json::object();
        for (const auto& [key, text] : values) {
            object[key] = nlohmann::json::parse(text, nullptr, false);
        }
        data[plugin] = std::move(object);
    }
    return data.dump();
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
