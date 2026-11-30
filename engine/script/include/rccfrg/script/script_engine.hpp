#pragma once

#include <rccfrg/data/project.hpp>
#include <rccfrg/gameplay/game_state.hpp>
#include <rccfrg/gameplay/plugin_host.hpp>

#include <cstddef>
#include <memory>
#include <string>
#include <vector>

namespace rccfrg::script {

struct ScriptLimits {
    std::size_t memoryBytes = 32u * 1024u * 1024u; // память всех плагинов вместе
    std::size_t stackBytes = 256u * 1024u;         // глубина вызовов JS
    int callMilliseconds = 100; // один вызов обработчика, загрузка модуля или код "script"
};

struct PluginInfo {
    std::string id;
    std::string name;
    bool loaded = false;
    std::string error; // почему не загрузился
};

// Плагины на JavaScript (QuickJS-ng), docs/architecture/04-gameplay-scripting.md, 4.3.
//
// Плагин — папка plugins/<id>/ с plugin.json и ES-модулем (main.js):
//
//   import { commands, events, state, log } from "rccfrg";
//   commands.register("chatter.phrase", (args, context) => "str:chatter.hello");
//   events.on("frame", (frame) => { … frame.mapId, frame.playerX, frame.playerY … });
//   events.on("mapEnter", (mapId) => log("карта", mapId));
//   state.setVariable(5, state.getVariable(5) + 1);   // и getSwitch, setSwitch
//   state.gold(); state.items();                        // золото, { ID: количество }
//   state.weapons(); state.armors(); state.accessories(); // снаряжение по видам, { ID: количество }
//   state.party();                                      // [ { id, level, exp, hp, mp, equipment: { слот: ID } } ]
//   storage.set("talks", 3); storage.get("talks");     // данные плагина, попадают в сохранение
//
// В коде команды "script" тот же API доступен как глобальный объект rccfrg.
// Все плагины живут в одном контексте JS. Исключение пишется в лог со стеком и не роняет игру;
// у памяти и у каждого вызова есть предел (ScriptLimits): бесконечный цикл прерывается.
// Вызывать — только из главного потока.
class ScriptEngine final : public gameplay::PluginHost {
public:
    explicit ScriptEngine(gameplay::GameState& state, ScriptLimits limits = {});
    ~ScriptEngine() override;

    ScriptEngine(const ScriptEngine&) = delete;
    ScriptEngine& operator=(const ScriptEngine&) = delete;

    // Загрузить плагины по списку из проекта. Плагин с ошибкой пропускается (причина — в логе
    // и в plugins()), остальные загружаются.
    void loadPlugins(const data::ProjectPaths& paths, const std::vector<std::string>& ids);
    // Загрузить модуль плагина из строки. moduleName — имя для сообщений и относительных импортов.
    // false — ошибка (в логе).
    bool loadModule(const std::string& pluginId, const std::string& moduleName, const std::string& source);

    [[nodiscard]] const std::vector<PluginInfo>& plugins() const noexcept;
    [[nodiscard]] std::vector<std::string> commandIds() const;

    // gameplay::PluginHost
    std::optional<std::string> runCommand(const std::string& id, const std::string& argsJson,
                                          const gameplay::PluginCallContext& context) override;
    void runScript(const std::string& code, const gameplay::PluginCallContext& context) override;
    void onFrame(const gameplay::FrameInfo& frame) override;
    void onMapEnter(const std::string& mapId) override;
    [[nodiscard]] std::string saveData() const override;
    void loadData(const std::string& json) override;

    struct Impl;

private:
    std::unique_ptr<Impl> m_impl;
};

} // namespace rccfrg::script
