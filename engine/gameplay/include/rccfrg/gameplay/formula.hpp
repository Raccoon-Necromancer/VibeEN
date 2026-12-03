#pragma once

#include <rccfrg/data/database.hpp>
#include <rccfrg/gameplay/game_state.hpp>

#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace rccfrg::gameplay {

// Выражения в данных (docs/architecture/04-gameplay-scripting.md, 4.4): формулы урона навыков —
// короткие выражения JavaScript, например "user.atk * 4 - target.def * 2".
//
// Логика знает только этот интерфейс; исполняет выражения модуль script (ExpressionEngine —
// отдельный ограниченный контекст QuickJS без API плагинов). В тестах боя — простая подмена.

// Характеристики бойца для формулы — по порядку таблицы "battle.params" из system.json: имя
// value[i] в формуле — params[i].key (user.atk, target.def…).
using FormulaValues = std::vector<double>;

struct FormulaScope {
    const FormulaValues* user = nullptr; // кто применяет навык
    const FormulaValues* target = nullptr; // на кого (nullptr — нет цели: target — пустой объект)
    const GameState* state = nullptr; // vars[N] — переменные игры (nullptr — все 0)
    std::function<double()> random; // Math.random (зерно боя); пусто — 0.5
};

class FormulaEngine {
public:
    virtual ~FormulaEngine() = default;

    // Скомпилировать выражение (один раз: повторная компиляция того же текста ничего не делает).
    // Пустая строка — всё в порядке, иначе — что не так.
    [[nodiscard]] virtual std::string compile(const std::string& source) = 0;
    // Вычислить выражение (ещё не скомпилированное компилируется). Ошибка, предел времени или
    // результат — не конечное число: nullopt, причина — в логе.
    [[nodiscard]] virtual std::optional<double> evaluate(const std::string& source, const FormulaScope& scope) = 0;
};

// Значения характеристик для формулы по таблице params. stat(FormulaStat) даёт значение.
[[nodiscard]] FormulaValues formulaValues(const std::vector<data::FormulaParam>& params,
                                          const std::function<double(data::FormulaStat)>& stat);

// Скомпилировать все формулы базы данных при загрузке. Пусто — всё в порядке, иначе первая ошибка:
// «<skillsSource>: поле «skills[2].damage.formula»: <ошибка>» и путь до поля.
[[nodiscard]] data::DataIssue compileDatabaseFormulas(FormulaEngine& engine, const data::Database& database,
                                                      std::string_view skillsSource = "skills.json");

} // namespace rccfrg::gameplay
