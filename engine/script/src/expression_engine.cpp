#include <rccfrg/script/expression_engine.hpp>

#include <rccfrg/core/log.hpp>

#include <quickjs.h>

#include <chrono>
#include <cmath>
#include <map>

namespace rccfrg::script {

namespace {

using Clock = std::chrono::steady_clock;

// Помощник для vars[N]: объект, чтение свойства-числа которого спрашивает переменную у игры.
constexpr char kVarsFactory[] = R"js((function (get) {
    return new Proxy({}, {
        get(target, key) {
            if (typeof key !== "string") return undefined;
            const id = Number(key);
            return Number.isInteger(id) ? get(id) : undefined;
        },
        set() { return false; }
    });
}))js";

} // namespace

struct ExpressionEngine::Impl {
    std::vector<std::string> keys;
    ExpressionLimits limits;
    JSRuntime* runtime = nullptr;
    JSContext* context = nullptr;
    JSValue vars = JS_UNDEFINED; // объект vars (Proxy)
    std::map<std::string, JSValue, std::less<>> compiled;
    const gameplay::FormulaScope* scope = nullptr; // во время вычисления
    Clock::time_point deadline = Clock::time_point::max();

    Impl(std::vector<std::string> paramKeys, ExpressionLimits expressionLimits)
        : keys(std::move(paramKeys)), limits(expressionLimits) {}

    ~Impl() {
        if (context != nullptr) {
            for (auto& [source, function] : compiled) {
                JS_FreeValue(context, function);
            }
            JS_FreeValue(context, vars);
            JS_FreeContext(context);
        }
        if (runtime != nullptr) {
            JS_FreeRuntime(runtime);
        }
    }

    static Impl& from(JSContext* ctx) { return *static_cast<Impl*>(JS_GetContextOpaque(ctx)); }

    static int interrupt(JSContext*, void* opaque) {
        return Clock::now() > static_cast<Impl*>(opaque)->deadline ? 1 : 0;
    }

    void arm() {
        deadline = Clock::now() + std::chrono::milliseconds(limits.callMilliseconds);
        JS_UpdateStackTop(runtime);
    }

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

    // Текст ожидающего исключения (и сброс его).
    std::string takeException() {
        JSValue exception = JS_GetException(context);
        std::string message = toString(exception);
        JS_FreeValue(context, exception);
        JS_ResetUncatchableError(context);
        if (message == "InternalError: interrupted") {
            message = "выражение выполнялось дольше " + std::to_string(limits.callMilliseconds) + " мс";
        }
        return message;
    }

    static JSValue getVariable(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
        const Impl& self = from(ctx);
        int id = 0;
        if (argc < 1 || JS_ToInt32(ctx, &id, argv[0]) < 0) {
            return JS_EXCEPTION;
        }
        const int value = self.scope != nullptr && self.scope->state != nullptr ? self.scope->state->variable(id) : 0;
        return JS_NewInt32(ctx, value);
    }

    static JSValue random(JSContext* ctx, JSValueConst, int, JSValueConst*) {
        const Impl& self = from(ctx);
        const double value = self.scope != nullptr && self.scope->random ? self.scope->random() : 0.5;
        return JS_NewFloat64(ctx, value);
    }

    bool init() {
        runtime = JS_NewRuntime();
        if (runtime == nullptr) {
            return false;
        }
        JS_SetMemoryLimit(runtime, limits.memoryBytes);
        JS_SetMaxStackSize(runtime, limits.stackBytes);
        JS_SetInterruptHandler(runtime, interrupt, this);
        context = JS_NewContext(runtime);
        if (context == nullptr) {
            return false;
        }
        JS_SetContextOpaque(context, this);
        arm();
        // Math.random — от генератора боя.
        JSValue global = JS_GetGlobalObject(context);
        JSValue math = JS_GetPropertyStr(context, global, "Math");
        JS_SetPropertyStr(context, math, "random", JS_NewCFunction(context, random, "random", 0));
        JS_FreeValue(context, math);
        JS_FreeValue(context, global);
        // vars — один объект на все вычисления.
        JSValue factory = JS_Eval(context, kVarsFactory, sizeof(kVarsFactory) - 1, "<vars>", JS_EVAL_TYPE_GLOBAL);
        if (JS_IsException(factory)) {
            RCCFRG_LOG_ERROR("formula", "Не удалось подготовить vars: %s", takeException().c_str());
            return false;
        }
        JSValue getter = JS_NewCFunction(context, getVariable, "variable", 1);
        vars = JS_Call(context, factory, JS_UNDEFINED, 1, &getter);
        JS_FreeValue(context, getter);
        JS_FreeValue(context, factory);
        deadline = Clock::time_point::max();
        if (JS_IsException(vars)) {
            RCCFRG_LOG_ERROR("formula", "Не удалось подготовить vars: %s", takeException().c_str());
            vars = JS_UNDEFINED;
            return false;
        }
        return true;
    }

    // Функция выражения или текст ошибки.
    std::string compile(const std::string& source, JSValue* function) {
        if (const auto it = compiled.find(source); it != compiled.end()) {
            *function = it->second;
            return {};
        }
        if (context == nullptr) {
            return "движок выражений не запустился";
        }
        // Перевод строки перед «)» — чтобы комментарий «//» в конце выражения не съел скобку.
        const std::string code = "(function (user, target, vars) { \"use strict\"; return (\n" + source + "\n); })";
        arm();
        JSValue result = JS_Eval(context, code.c_str(), code.size(), "<formula>", JS_EVAL_TYPE_GLOBAL);
        deadline = Clock::time_point::max();
        if (JS_IsException(result)) {
            return takeException();
        }
        if (!JS_IsFunction(context, result)) {
            JS_FreeValue(context, result);
            return "это не выражение";
        }
        compiled.emplace(source, result);
        *function = result;
        return {};
    }

    JSValue subject(const gameplay::FormulaValues* values) {
        JSValue object = JS_NewObject(context);
        if (values == nullptr) {
            return object;
        }
        const std::size_t count = std::min(values->size(), keys.size());
        for (std::size_t i = 0; i < count; ++i) {
            JS_SetPropertyStr(context, object, keys[i].c_str(), JS_NewFloat64(context, (*values)[i]));
        }
        return object;
    }
};

ExpressionEngine::ExpressionEngine(std::vector<std::string> paramKeys, ExpressionLimits limits)
    : m_impl(std::make_unique<Impl>(std::move(paramKeys), limits)) {
    if (!m_impl->init()) {
        RCCFRG_LOG_ERROR("formula", "Движок выражений QuickJS не запустился: формулы не вычисляются");
    }
}

ExpressionEngine::~ExpressionEngine() = default;

std::string ExpressionEngine::compile(const std::string& source) {
    JSValue function = JS_UNDEFINED;
    return m_impl->compile(source, &function);
}

std::optional<double> ExpressionEngine::evaluate(const std::string& source, const gameplay::FormulaScope& scope) {
    Impl& impl = *m_impl;
    JSValue function = JS_UNDEFINED;
    if (std::string error = impl.compile(source, &function); !error.empty()) {
        RCCFRG_LOG_ERROR("formula", "«%s»: %s", source.c_str(), error.c_str());
        return std::nullopt;
    }
    impl.scope = &scope;
    impl.arm();
    JSValue args[3] = {impl.subject(scope.user), impl.subject(scope.target), JS_DupValue(impl.context, impl.vars)};
    JSValue result = JS_Call(impl.context, function, JS_UNDEFINED, 3, args);
    for (JSValue& arg : args) {
        JS_FreeValue(impl.context, arg);
    }
    impl.deadline = Clock::time_point::max();
    impl.scope = nullptr;
    if (JS_IsException(result)) {
        RCCFRG_LOG_ERROR("formula", "«%s»: %s", source.c_str(), impl.takeException().c_str());
        return std::nullopt;
    }
    double value = 0.0;
    const bool converted = JS_IsNumber(result) || JS_IsBool(result);
    if (converted) {
        (void)JS_ToFloat64(impl.context, &value, result);
    }
    JS_FreeValue(impl.context, result);
    if (!converted || !std::isfinite(value)) {
        RCCFRG_LOG_ERROR("formula", "«%s»: результат — не конечное число", source.c_str());
        return std::nullopt;
    }
    return value;
}

} // namespace rccfrg::script
