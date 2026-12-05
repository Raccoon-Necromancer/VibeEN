#include <rccfrg/gameplay/formula.hpp>

namespace rccfrg::gameplay {

FormulaValues formulaValues(const std::vector<data::FormulaParam>& params,
                            const std::function<double(data::FormulaStat)>& stat) {
    FormulaValues values;
    values.reserve(params.size());
    for (const data::FormulaParam& param : params) {
        values.push_back(stat(param.stat));
    }
    return values;
}

data::DataIssue compileDatabaseFormulas(FormulaEngine& engine, const data::Database& database,
                                        std::string_view skillsSource) {
    for (std::size_t i = 0; i < database.skills.size(); ++i) {
        const data::SkillDef& skill = database.skills[i];
        if (skill.damage.formula.empty()) {
            continue;
        }
        if (std::string error = engine.compile(skill.damage.formula); !error.empty()) {
            return data::fieldIssue(skillsSource, "skills[" + std::to_string(i) + "].damage.formula", error);
        }
    }
    return {};
}

} // namespace rccfrg::gameplay
