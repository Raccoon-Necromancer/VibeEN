#include <rccfrg/gameplay/controls.hpp>

#include <rccfrg/core/log.hpp>
#include <rccfrg/core/message.hpp>
#include <rccfrg/data/plugin.hpp>
#include <rccfrg/gameplay/game_data.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>

namespace rccfrg::gameplay {

namespace {

bool equalNoCase(std::string_view a, std::string_view b) noexcept {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
               return std::tolower(static_cast<unsigned char>(x)) == std::tolower(static_cast<unsigned char>(y));
           });
}

// Клавиши по именам: неизвестные и системные — в problems.
std::vector<SDL_Scancode> keysByName(std::span<const std::string> names, std::size_t index,
                                     std::vector<LayerProblem>* problems) {
    std::vector<SDL_Scancode> keys;
    for (const std::string& name : names) {
        const SDL_Scancode key = input::keyFromName(name);
        if (key == SDL_SCANCODE_UNKNOWN) {
            if (problems != nullptr) {
                problems->push_back({index, core::msg("controls.unknownKey", "клавиши \"{0}\" нет", name)});
            }
        } else if (input::systemKey(key)) {
            if (problems != nullptr) {
                problems->push_back(
                    {index, core::msg("controls.systemKey", "клавиша \"{0}\" — системная, её не переназначить", name)});
            }
        } else {
            keys.push_back(key);
        }
    }
    return keys;
}

} // namespace

std::vector<GameAction> gameActions(const GameData& game, std::vector<std::string>* problems) {
    std::vector<GameAction> actions;
    for (std::size_t i = 0; i < input::kActionCount; ++i) {
        const auto action = static_cast<input::Action>(i);
        actions.push_back(
            {std::string(input::actionName(action)), static_cast<input::ActionId>(i), {}, {}, {}, {}, {}});
    }
    for (const std::string& pluginId : game.project.enabledPlugins()) {
        const data::PluginDef* plugin = game.plugin(pluginId);
        if (plugin == nullptr || plugin->tooNew()) {
            continue;
        }
        for (const data::PluginActionDef& def : plugin->actions) {
            if (actions.size() >= input::kMaxActions) {
                if (problems != nullptr) {
                    problems->push_back(core::msg("controls.tooManyActions",
                                                  "действие \"{0}\" пропущено: у плагинов не больше {1} действий",
                                                  def.id, input::kMaxPluginActions));
                }
                continue;
            }
            actions.push_back({def.id, static_cast<input::ActionId>(actions.size()), pluginId, def.label,
                               def.description, def.keys, def.button});
        }
    }
    return actions;
}

std::optional<input::ActionId> findAction(std::span<const GameAction> actions, std::string_view id) {
    for (const GameAction& action : actions) {
        if (action.plugin.empty() ? equalNoCase(action.id, id) : action.id == id) {
            return action.index;
        }
    }
    return std::nullopt;
}

void applyLayer(input::Bindings& bindings, std::span<const GameAction> actions,
                std::span<const data::ActionBinding> layer, std::vector<LayerProblem>* problems) {
    const auto problem = [problems](std::size_t index, std::string message) {
        if (problems != nullptr) {
            problems->push_back({index, std::move(message)});
        }
    };
    for (std::size_t i = 0; i < layer.size(); ++i) {
        const data::ActionBinding& binding = layer[i];
        const std::optional<input::ActionId> action = findAction(actions, binding.action);
        if (!action || *action >= bindings.actionCount()) {
            problem(i, core::msg("controls.unknownAction", "действия \"{0}\" нет (выключен плагин?)", binding.action));
            continue;
        }
        if (!input::remappable(*action)) {
            problem(i, core::msg("controls.fixedAction", "действие \"{0}\" не переназначается", binding.action));
            continue;
        }
        if (binding.keys) {
            const std::vector<SDL_Scancode> keys = keysByName(*binding.keys, i, problems);
            (void)bindings.assignKeys(*action, keys);
        }
        if (binding.button) {
            const input::PadButton button =
                binding.button->empty() ? input::kNoButton : input::buttonFromName(*binding.button);
            if (!binding.button->empty() && button == input::kNoButton) {
                problem(i, core::msg("controls.unknownButton", "кнопки геймпада \"{0}\" нет", *binding.button));
            } else if (button != input::kNoButton && input::systemButton(button)) {
                problem(i, core::msg("controls.systemButton", "кнопка \"{0}\" — системная, её не переназначить",
                                     *binding.button));
            } else if (button == input::kNoButton && *action < input::kActionCount &&
                       input::buttonRemappable(*action)) {
                // Как у игрока: у встроенного действия кнопку только меняют — без неё геймпад его не нажмёт.
                problem(i, core::msg("controls.keepButton",
                                     "у встроенного действия \"{0}\" кнопку геймпада не снять — только поменять",
                                     binding.action));
            } else if (!bindings.assignButton(*action, button)) {
                problem(i,
                        core::msg("controls.noButton",
                                  "у действия \"{0}\" кнопки геймпада нет (крестовина — системная)", binding.action));
            }
        }
    }
}

input::Bindings builtinBindings(std::span<const GameAction> actions) {
    input::Bindings bindings(actions.size());
    for (const GameAction& action : actions) {
        if (action.plugin.empty() || action.index >= bindings.actionCount()) {
            continue;
        }
        std::vector<SDL_Scancode> keys;
        for (const std::string& name : action.keys) {
            const SDL_Scancode key = input::keyFromName(name);
            if (key != SDL_SCANCODE_UNKNOWN && !input::systemKey(key)) {
                keys.push_back(key);
            }
        }
        const input::PadButton button = action.button.empty() ? input::kNoButton : input::buttonFromName(action.button);
        bindings.assignIfFree(action.index, keys, button);
    }
    return bindings;
}

input::Bindings projectBindings(std::span<const GameAction> actions, std::span<const data::ActionBinding> projectLayer,
                                std::vector<LayerProblem>* problems) {
    input::Bindings bindings = builtinBindings(actions);
    applyLayer(bindings, actions, projectLayer, problems);
    return bindings;
}

std::vector<data::ActionBinding> bindingLayer(const input::Bindings& bindings, const input::Bindings& base,
                                              std::span<const GameAction> actions) {
    std::vector<data::ActionBinding> layer;
    for (const GameAction& action : actions) {
        const input::ActionId id = action.index;
        if (!input::remappable(id) || id >= bindings.actionCount() || id >= base.actionCount()) {
            continue;
        }
        data::ActionBinding binding;
        binding.action = action.id;
        if (bindings.keys(id) != base.keys(id)) {
            std::vector<std::string> names;
            for (const SDL_Scancode key : bindings.keys(id)) {
                if (key != SDL_SCANCODE_UNKNOWN) {
                    names.emplace_back(input::keyName(key));
                }
            }
            binding.keys = std::move(names);
        }
        if (bindings.button(id) != base.button(id)) {
            binding.button = std::string(input::buttonName(bindings.button(id)));
        }
        if (binding.keys || binding.button) {
            layer.push_back(std::move(binding));
        }
    }
    return layer;
}

int longPressSteps(const data::ControlsDef& controls) noexcept {
    const double seconds = std::clamp(controls.longPress, data::kMinLongPress, data::kMaxLongPress);
    return static_cast<int>(std::lround(seconds * 60.0));
}

std::string_view deviceName(input::Device device) noexcept {
    switch (device) {
    case input::Device::Gamepad:
        return "gamepad";
    case input::Device::Touch:
        return "touch";
    case input::Device::Keyboard:
        break;
    }
    return "keyboard";
}

input::Bindings gameBindings(const GameData& game, std::span<const GameAction> actions,
                             std::span<const data::ActionBinding> playerLayer) {
    input::Bindings bindings = projectBindings(actions, game.project.controls.bindings);
    std::vector<LayerProblem> problems;
    applyLayer(bindings, actions, playerLayer, &problems);
    for (const LayerProblem& problem : problems) {
        RCCFRG_LOG_WARN("input", "Раскладка игрока, controls[%zu]: %s — пропущено", problem.index,
                        problem.message.c_str());
    }
    return bindings;
}

} // namespace rccfrg::gameplay
