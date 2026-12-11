#pragma once

// Действия игры и раскладки (M16d, решения 10 и 11 плана M16).
//
// Действия: встроенные (input::Action, по номерам) и за ними — действия включённых плагинов по порядку загрузки (поле
// манифеста "actions", API 7). Раскладка собирается слоями:
//
//   1. встроенная (input::Bindings);
//   2. клавиши и кнопки по умолчанию действий плагинов — если они свободны;
//   3. раскладка проекта ("controls.bindings" файла проекта, «Технологии → Управление» редактора);
//   4. раскладка игрока (settings.json, "controls" — экран «Управление»): только изменённые действия.
//
// Слой задаёт действию клавиши целиком (они снимаются с других действий) и кнопку (обмен с действием, у которого она
// была). Чего слой не знает — неизвестное действие (плагин выключен), клавиша, системная клавиша — пропускается: игра
// не ломается от старых настроек, а «Проверка» называет ошибки слоя проекта (checkControls).

#include <rccfrg/data/controls.hpp>
#include <rccfrg/input/bindings.hpp>

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace rccfrg::gameplay {

struct GameData;

struct GameAction {
    std::string id; // "ok", "camera.snap"
    input::ActionId index = 0;
    std::string plugin; // ID плагина; пусто — встроенное
    std::string label; // плагина: текст или ключ строки "str:…" (пусто — ID); встроенного — пусто
    std::string description;
    std::vector<std::string> keys; // клавиши по умолчанию (плагина)
    std::string button; // кнопка по умолчанию (плагина)
};

// Все действия раскладки: встроенные (и Debug — его номер занят, но переназначить его нельзя) и действия включённых
// плагинов, манифесты которых разобрались (не больше input::kMaxPluginActions; лишние — в problems).
[[nodiscard]] std::vector<GameAction> gameActions(const GameData& game, std::vector<std::string>* problems = nullptr);
// Номер действия по ID (встроенного — без учёта регистра); nullopt — нет такого.
[[nodiscard]] std::optional<input::ActionId> findAction(std::span<const GameAction> actions, std::string_view id);

// Что слой не смог: номер привязки и что не так (core::msg).
struct LayerProblem {
    std::size_t index = 0;
    std::string message;
};

// Наложить слой: что пропущено — в problems (если задан).
void applyLayer(input::Bindings& bindings, std::span<const GameAction> actions,
                std::span<const data::ActionBinding> layer, std::vector<LayerProblem>* problems = nullptr);
// Встроенная раскладка и значения по умолчанию действий плагинов (слои 1–2).
[[nodiscard]] input::Bindings builtinBindings(std::span<const GameAction> actions);
// Раскладка проекта (слои 1–3).
[[nodiscard]] input::Bindings projectBindings(std::span<const GameAction> actions,
                                              std::span<const data::ActionBinding> projectLayer,
                                              std::vector<LayerProblem>* problems = nullptr);
// Слой, который из base делает bindings: действия, у которых клавиши или кнопка другие, — по порядку действий.
[[nodiscard]] std::vector<data::ActionBinding>
bindingLayer(const input::Bindings& bindings, const input::Bindings& base, std::span<const GameAction> actions);
// Порог долгого нажатия проекта в шагах логики (60 в секунду).
[[nodiscard]] int longPressSteps(const data::ControlsDef& controls) noexcept;

// Имя устройства для плагинов и записи: "keyboard", "gamepad", "touch".
[[nodiscard]] std::string_view deviceName(input::Device device) noexcept;

// Раскладка игры целиком: проект и игрок (слои 1–4); ошибки слоя игрока — предупреждением в лог.
[[nodiscard]] input::Bindings gameBindings(const GameData& game, std::span<const GameAction> actions,
                                           std::span<const data::ActionBinding> playerLayer);

} // namespace rccfrg::gameplay
