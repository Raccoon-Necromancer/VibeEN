#pragma once

#include <rccfrg/gameplay/formula.hpp>

#include <cstddef>
#include <memory>
#include <string>
#include <vector>

namespace rccfrg::script {

struct ExpressionLimits {
    std::size_t memoryBytes = 4u * 1024u * 1024u;
    std::size_t stackBytes = 128u * 1024u;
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

    struct Impl;

private:
    std::unique_ptr<Impl> m_impl;
};

} // namespace rccfrg::script
