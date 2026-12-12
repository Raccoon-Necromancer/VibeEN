#pragma once

#include <rccfrg/core/random.hpp>
#include <rccfrg/core/reflect.hpp>
#include <rccfrg/data/database.hpp>
#include <rccfrg/data/project.hpp>
#include <rccfrg/gameplay/controls.hpp>
#include <rccfrg/gameplay/game_state.hpp>
#include <rccfrg/gameplay/plugin_host.hpp>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace rccfrg::core {
class Resources;
}

namespace rccfrg::data {
struct PluginDef;
struct Settings;
} // namespace rccfrg::data

namespace rccfrg::gameplay {
class GameAudio;
}

namespace rccfrg::input {
class Input;
}

namespace rccfrg::script {

struct ScriptLimits {
    std::size_t memoryBytes = std::size_t{32} * 1024 * 1024; // память всех плагинов вместе
    std::size_t stackBytes = std::size_t{256} * 1024; // глубина вызовов JS
    int callMilliseconds = 100; // один вызов обработчика, загрузка модуля или код "script"
};

struct PluginInfo {
    std::string id;
    std::string name;
    std::string version; // "pluginVersion" манифеста
    int api = 1; // уровень API плагина
    bool loaded = false;
    std::string error; // почему не загрузился
};

// Плагины на JavaScript (QuickJS-ng), docs/architecture/04-gameplay-scripting.md, 4.3.
//
// Плагин — папка plugins/<id>/ с plugin.json (data/plugin.hpp) и ES-модулем (main.js):
//
//   import { commands, events, state, params, inventory, party, markup, storage, log } from "rccfrg";
//   commands.register("chatter.phrase", (args, context) => "str:chatter.hello");
//   events.on("frame", (frame) => { … frame.mapId, frame.playerX, frame.playerY … });
//   events.on("enemyKilled", (e) => { … e.enemyId … });  // любое событие движка на шине (уровень 3)
//   events.emit("my-plugin.done", { n: 3 });          // своё событие; другие — events.on("my-plugin.done", …)
//   settings.musicVolume                               // настройки игрока, только чтение (уровень 3)
//   events.on("mapEnter", (mapId) => log("карта", mapId));
//   events.on("battleEnd", (battle) => { if (battle.outcome === "win") inventory.changeGold(params.bonus); });
//   events.on("damage", (info) => info.value * 2); // разрешение battle
//   markup.register("weather", () => "ясно");      // {p:weather} в сообщениях
//   state.setVariable(5, state.getVariable(5) + 1); // разрешение state
//   storage.set("talks", 3); storage.get("talks");  // данные плагина в сохранении (разрешение storage)
//
// Всё API — таблица plugin_api.hpp с уровнями (решение 9 плана M6c): у каждого плагина свой модуль
// "rccfrg" — API его уровня ("api" манифеста), его params и storage; функции без разрешения
// манифеста пишут ошибку в лог и возвращают undefined. Код команды "script" — автора игры: тот же API
// параметром rccfrg, всё разрешено. Все плагины живут в одном контексте JS с общими встроенными объектами:
// от плагина, который их подменил, разрешения других не защищают (rccfrg.d.ts). Исключение
// пишется в лог со стеком и не роняет игру; у памяти и у каждого вызова есть предел (ScriptLimits):
// бесконечный цикл прерывается. Вызывать — только из главного потока.
// События плагинам — с шины (core::events(), шаг M12e): обработчики events.on подписываются на событие шины по
// описанию типа (gameplay/events.hpp), объект для обработчика строится по описанию. Свои события плагинов
// (events.emit) идут по шине как PluginEvent — через очередь кадра (core::EventBus::dispatchQueued).
//
// Исходник модуля плагина в реестре ресурсов (тип "script", шаг M12c).
struct ScriptSource {
    std::string text;
};

// Своё событие плагина (events.emit) на шине: имя "<ID плагина>.<имя>" и значение JSON.
struct PluginEvent {
    std::string name;
    std::string json;
};
RCCFRG_REFLECT(PluginEvent, core::hint("своё событие плагина"), RCCFRG_FIELD(name), RCCFRG_FIELD(json, core::hidden()))

// Зарегистрировать тип "script" в реестре.
void registerScriptResource(core::Resources& resources);

class ScriptEngine final : public gameplay::PluginHost {
public:
    // database — для party.* и inventory.* (без неё они ничего не делают, ошибка в логе).
    explicit ScriptEngine(gameplay::GameState& state, ScriptLimits limits = {},
                          const data::Database* database = nullptr);
    ~ScriptEngine() override;

    ScriptEngine(const ScriptEngine&) = delete;
    ScriptEngine& operator=(const ScriptEngine&) = delete;

    // Загрузить включённые плагины списка проекта по порядку. Плагин с ошибкой — манифест, совместимость с
    // движком, зависимости (data::pluginListProblem), зависимость не загрузилась, ошибка JS — пропускается
    // (причина — в логе и в plugins()), остальные загружаются. Неверные значения параметров — по умолчанию,
    // с предупреждением.
    void loadPlugins(const data::ProjectPaths& paths, const std::vector<data::ProjectPlugin>& list);
    // Исходники плагинов — из реестра ресурсов (тип "script", registerScriptResource); nullptr — с диска. Реестр
    // должен жить, пока он задан.
    void setResources(core::Resources* resources);
    // Настройки игрока для rccfrg.settings (чтение при каждом обращении); nullptr — по умолчанию. Должны жить, пока
    // заданы.
    void setSettings(const data::Settings* settings);
    // Выключатели возможностей проекта (M14b): функции API выключенной возможности ничего не делают (undefined),
    // features.* читает их. nullptr — всё включено. Должны жить, пока заданы.
    void setFeatures(const data::Features* features);
    // Звук игры для audio.* (API 6, M15a); nullptr — функции ничего не делают. Должен жить, пока задан.
    void setAudio(gameplay::GameAudio* audio);
    // Ввод для input.* (API 7, M16d): действия шага (ввод должен жить, пока задан) и действия раскладки — по ним ID
    // ("ok", "camera.snap") переводится в номер действия. nullptr — ничего не нажато.
    void setInput(const input::Input* input, std::vector<gameplay::GameAction> actions);
    // Снимок кадра для screen.screenshot (API 7, M16d): пусто — функция ничего не делает.
    void setScreenshot(std::function<void()> screenshot);

    // Повторяемость (M16c, решение 2 плана M16). Math.random всех плагинов — один генератор PCG32: его состояние — в
    // снимке сохранения и в записи ввода. Date и performance.now — время игры: Date.now() = epochMs + шаги × 1000/60,
    // performance.now() = шаги × 1000/60; шаги прибавляет tick() — плеер на каждом шаге логики. По умолчанию генератор
    // и epochMs — от часов системы при создании, шагов 0. Горячая перезагрузка (restart) их не сбрасывает.
    [[nodiscard]] core::RandomState randomState() const noexcept;
    void setRandomState(const core::RandomState& state) noexcept;
    void setClock(std::int64_t epochMs, std::uint64_t steps) noexcept;
    [[nodiscard]] std::int64_t clockEpoch() const noexcept;
    [[nodiscard]] std::uint64_t clockSteps() const noexcept;
    void tick() noexcept;
    // Вызовов плагинов, прерванных пределом времени (ScriptLimits::callMilliseconds), с запуска: срабатывание предела
    // зависит от машины — запись ввода отмечает его, воспроизведение предупреждает.
    [[nodiscard]] std::uint64_t limitHits() const noexcept;
    // Горячая перезагрузка (решение 4 плана M6e): новый контекст JS и заново — плагины списка (с диска);
    // хранилище плагинов (rccfrg.storage) остаётся как было. Обработчики и команды старого контекста
    // пропадают — звать вне событий и вызовов плагинов.
    void restart(const data::ProjectPaths& paths, const std::vector<data::ProjectPlugin>& plugins);
    // Загрузить модуль плагина из строки. moduleName — имя для сообщений и относительных импортов.
    // manifest — описание плагина (уровень API, разрешения, параметры); nullptr — без манифеста: всё
    // API текущего уровня, всё разрешено (тесты, инструменты). С манифестом moduleName — путь к "main"
    // манифеста в папке плагина ("…/plugins/<id>/main.js", иначе модуль не загружается): модули плагина
    // импортируют файлы только из этой папки. paramsJson — значения параметров. false — ошибка (в логе).
    bool loadModule(const std::string& pluginId, const std::string& moduleName, const std::string& source,
                    const data::PluginDef* manifest = nullptr, const std::string& paramsJson = "{}");

    [[nodiscard]] const std::vector<PluginInfo>& plugins() const noexcept;
    [[nodiscard]] std::vector<std::string> commandIds() const;
    // Строки таблицы API без реализации в движке (тест — пусто).
    [[nodiscard]] static std::vector<std::string> unimplementedApi();

    // gameplay::PluginHost
    std::optional<std::string> runCommand(const std::string& id, const std::string& argsJson,
                                          const gameplay::PluginCallContext& context) override;
    void runScript(const std::string& code, const gameplay::PluginCallContext& context) override;
    [[nodiscard]] std::string saveData() const override;
    void loadData(const std::string& json) override;
    [[nodiscard]] int modifyDamage(const gameplay::DamageInfo& damage) override;
    [[nodiscard]] std::optional<std::string> markupTag(std::string_view name, std::string_view arg) override;
    void setScreen(gameplay::PluginScreen* screen) override;
    [[nodiscard]] gameplay::PluginScreen* screen() const override;

    struct Impl;

private:
    std::unique_ptr<Impl> m_impl;
};

} // namespace rccfrg::script
