#pragma once

#include <rccfrg/gameplay/formula.hpp>

#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace rccfrg::script {

// Ошибка выражения с местом в нём — для проверки формулы в редакторе (решение 1 плана M6a).
struct ExpressionError {
    std::string message;
    // Смещение в байтах от начала формулы, где движок нашёл ошибку (у синтаксических ошибок);
    // == длине формулы — ошибка в конце (выражение оборвано). nullopt — место неизвестно.
    std::optional<std::size_t> offset;
};

struct ExpressionLimits {
    std::size_t memoryBytes = std::size_t{4} * 1024 * 1024;
    std::size_t stackBytes = std::size_t{128} * 1024;
    int callMilliseconds = 20; // одно вычисление или компиляция
};

// Выражения в данных (4.4) на QuickJS-ng — отдельный runtime и контекст, не тот, что у плагинов:
// нет модуля rccfrg и доступа к состоянию игры, кроме чтения переменных. В выражении видны:
//
//   user, target — характеристики бойцов по таблице "battle.params" (user.atk, target.def…);
//   vars[N]      — переменная игры N (только чтение);
//   Math.*       — математика; Math.random — от генератора боя (повторяемо с зерном).
//
// Выражение компилируется один раз (кэш по тексту) в функцию (user, target, vars) => (выражение).
// У памяти и у каждого вызова есть предел: бесконечный цикл прерывается, ошибка — в лог.
// Вызывать — только из главного потока.
class ExpressionEngine final : public gameplay::FormulaEngine {
public:
    // paramKeys — имена характеристик по порядку таблицы "battle.params".
    explicit ExpressionEngine(std::vector<std::string> paramKeys, ExpressionLimits limits = {});
    ~ExpressionEngine() override;

    ExpressionEngine(const ExpressionEngine&) = delete;
    ExpressionEngine& operator=(const ExpressionEngine&) = delete;

    [[nodiscard]] std::string compile(const std::string& source) override;
    [[nodiscard]] std::optional<double> evaluate(const std::string& source,
                                                 const gameplay::FormulaScope& scope) override;
    // То же вычисление, но без записи в лог: ошибка компиляции или вычисления (и результат — не
    // конечное число) — в error, с местом в формуле, если движок его знает.
    [[nodiscard]] std::optional<double> evaluateChecked(const std::string& source, const gameplay::FormulaScope& scope,
                                                        ExpressionError& error);

    struct Impl;

private:
    std::unique_ptr<Impl> m_impl;
};

} // namespace rccfrg::script
