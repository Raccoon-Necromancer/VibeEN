#include <rccfrg/script/expression_engine.hpp>

#include <rccfrg/core/message.hpp>

#include <rccfrg/core/log.hpp>

#include <quickjs.h>

#include <charconv>
#include <chrono>
#include <cmath>
#include <map>
#include <string_view>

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

// Место синтаксической ошибки из стека исключения («at <formula>:строка:столбец», столбец — байт с 1)
// → смещение в формуле. Строка 1 обёртки — заголовок функции, формула начинается со строки 2.
std::optional<std::size_t> formulaOffset(std::string_view stack, const std::string& source) {
    constexpr std::string_view kTag = "<formula>:";
    const std::size_t at = stack.find(kTag);
    if (at == std::string_view::npos) {
        return std::nullopt;
    }
    const char* first = stack.data() + at + kTag.size();
    const char* last = stack.data() + stack.size();
    int line = 0;
    int column = 0;
    auto parsed = std::from_chars(first, last, line);
    if (parsed.ec != std::errc() || parsed.ptr == last || *parsed.ptr != ':') {
        return std::nullopt;
    }
    parsed = std::from_chars(parsed.ptr + 1, last, column);
    if (parsed.ec != std::errc() || line < 2 || column < 1) {
        return std::nullopt;
    }
    std::size_t start = 0;
    for (int i = 2; i < line; ++i) {
        const std::size_t newline = source.find('\n', start);
        if (newline == std::string::npos) {
            return source.size(); // строка после формулы — выражение оборвано
        }
        start = newline + 1;
    }
    return std::min(source.size(), start + static_cast<std::size_t>(column - 1));
}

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

    // Текст ожидающего исключения (и сброс его). source — формула: место синтаксической ошибки в ней
    // пишется в offset.
    std::string takeException(const std::string* source = nullptr, std::optional<std::size_t>* offset = nullptr) {
        JSValue exception = JS_GetException(context);
        std::string message = toString(exception);
        if (source != nullptr && offset != nullptr && message.starts_with("SyntaxError") && JS_IsObject(exception)) {
            JSValue stack = JS_GetPropertyStr(context, exception, "stack");
            if (JS_IsString(stack)) {
                *offset = formulaOffset(toString(stack), *source);
            }
            JS_FreeValue(context, stack);
        }
        JS_FreeValue(context, exception);
        JS_ResetUncatchableError(context);
        if (message == "InternalError: interrupted") {
            message = core::msg("formula.timeout", "выражение выполнялось дольше {0} мс", limits.callMilliseconds);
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
        // Подготовка — код движка, а не формула: без лимита времени (deadline — max). Счётчик проверок QuickJS
        // начинается с нуля, и часы смотрятся на первой же проверке: пауза процесса дольше лимита (нагрузка,
        // свёрнутое приложение) оставляла движок без vars на весь сеанс.
        JS_UpdateStackTop(runtime);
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
        if (JS_IsException(vars)) {
            RCCFRG_LOG_ERROR("formula", "Не удалось подготовить vars: %s", takeException().c_str());
            vars = JS_UNDEFINED;
            return false;
        }
        return true;
    }

    // Функция выражения или текст ошибки (место синтаксической ошибки — в offset).
    std::string compile(const std::string& source, JSValue* function, std::optional<std::size_t>* offset = nullptr) {
        if (const auto it = compiled.find(source); it != compiled.end()) {
            *function = it->second;
            return {};
        }
        if (context == nullptr) {
            return core::msg("formula.noEngine", "движок выражений не запустился");
        }
        // Перевод строки перед «)» — чтобы комментарий «//» в конце выражения не съел скобку.
        const std::string code = "(function (user, target, vars) { \"use strict\"; return (\n" + source + "\n); })";
        arm();
        JSValue result = JS_Eval(context, code.c_str(), code.size(), "<formula>", JS_EVAL_TYPE_GLOBAL);
        deadline = Clock::time_point::max();
        if (JS_IsException(result)) {
            return takeException(&source, offset);
        }
        if (!JS_IsFunction(context, result)) {
            JS_FreeValue(context, result);
            return core::msg("formula.notExpression", "это не выражение");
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
    ExpressionError error;
    std::optional<double> value = evaluateChecked(source, scope, error);
    if (!value) {
        RCCFRG_LOG_ERROR("formula", "«%s»: %s", source.c_str(), error.message.c_str());
    }
    return value;
}

std::optional<double> ExpressionEngine::evaluateChecked(const std::string& source, const gameplay::FormulaScope& scope,
                                                        ExpressionError& error) {
    Impl& impl = *m_impl;
    error = {};
    JSValue function = JS_UNDEFINED;
    if (std::string message = impl.compile(source, &function, &error.offset); !message.empty()) {
        error.message = std::move(message);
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
        error.message = impl.takeException();
        return std::nullopt;
    }
    double value = 0.0;
    const bool converted = JS_IsNumber(result) || JS_IsBool(result);
    if (converted) {
        (void)JS_ToFloat64(impl.context, &value, result);
    }
    JS_FreeValue(impl.context, result);
    if (!converted || !std::isfinite(value)) {
        error.message = core::msg("formula.notFinite", "результат — не конечное число");
        return std::nullopt;
    }
    return value;
}

} // namespace rccfrg::script
