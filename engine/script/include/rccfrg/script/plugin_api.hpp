#pragma once

// Таблица API плагинов (решение 9 плана M6c): всё, что плагин видит в модуле "rccfrg", — одной таблицей.
// По ней ScriptEngine строит модуль каждого плагина (плагин видит API своего уровня, data::PluginDef::api),
// проверяет разрешения (вызов без разрешения — ошибка в логе и undefined), редактор показывает уровень
// и разрешения, а тест сверяет таблицу с описанием API для автодополнения (engine/script/rccfrg.d.ts).
//
// Как меняется API вместе с движком: новая функция или событие — строка с since = новый уровень
// (data::kPluginApiLevel растёт на 1); другое поведение — новая строка с since, а у старой — until
// (старые плагины видят прежнее); раздел «Уровни API плагинов» в docs/architecture/04-gameplay-scripting.md
// перечисляет изменения по уровням.

#include <rccfrg/data/plugin.hpp>

#include <span>
#include <string_view>

namespace rccfrg::script {

enum class PluginApiKind : std::uint8_t {
    Function, // функция: "state.getSwitch", "log"
    Value,    // значение: "params"
    Event,    // событие events.on(name, …): "frame", "battleEnd"
};

struct PluginApiEntry {
    std::string_view name; // путь в модуле ("inventory.changeGold") или имя события
    PluginApiKind kind = PluginApiKind::Function;
    std::string_view permission; // пусто — без разрешения (чтение состояния, лог, регистрация)
    int since = 1;               // уровень API, с которого есть
    int until = 0;               // уровень, с которого нет (0 — есть и сейчас)
    int arity = 0;               // число аргументов (length функции)
    std::string_view summary;    // одна строка: что делает (панель «Плагины»)

    [[nodiscard]] bool availableAt(int level) const noexcept {
        return level >= since && (until == 0 || level < until);
    }
};

[[nodiscard]] std::span<const PluginApiEntry> pluginApi();
[[nodiscard]] const PluginApiEntry* findPluginApi(std::string_view name, PluginApiKind kind);
// Имена, которые модуль "rccfrg" экспортирует на уровне level: "commands", "events", "state", …
[[nodiscard]] std::vector<std::string_view> pluginApiExports(int level);

} // namespace rccfrg::script
