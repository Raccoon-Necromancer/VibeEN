#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace rccfrg::data {
struct EventCommand;
struct LightSource;
struct MaterialSetting;
} // namespace rccfrg::data

namespace rccfrg::gameplay {

// Эффекты экрана и частицы для плагинов (API уровня 4, шаг M13a): их даёт сцена карты, пока она текущая.
class PluginScreen {
public:
    virtual ~PluginScreen() = default;
    // Команда «Тон экрана», «Вспышка экрана», «Эффект экрана», «Частицы» (цель «это событие» — герой), «Погода», камеры
    // или «Фильтр экрана» (M13e); не ждёт.
    // false — частиц нет: нет эффекта или цели.
    virtual bool pluginCommand(const data::EventCommand& command) = 0;
    // Погода сейчас (weather.current, M13b): к которой идёт переход.
    [[nodiscard]] virtual data::WeatherSetting currentWeather() const = 0;
    // Свет плагина (lights.add, M13d): в клетке x, y карты (дробные — между клетками; сдвиг источника — от середины
    // клетки). ID (больше 0) или 0 — источников плагинов уже предел. Свет живёт до ухода с карты.
    virtual int addLight(float /*cellX*/, float /*cellY*/, const data::LightSource& /*light*/) { return 0; }
    // Снять свет плагина; false — такого нет.
    virtual bool removeLight(int /*id*/) { return false; }
    // Материал персонажа (shaders.material, M13e): у героя (kRoutePlayer) или события по ID; nullopt — снять (у события
    // снова материал страницы). false — цели нет.
    virtual bool setMaterial(int /*target*/, const std::optional<data::MaterialSetting>& /*material*/) { return false; }
};

// Где вызвана команда плагина или код JS: карта и событие (0 — общее событие).
struct PluginCallContext {
    std::string mapId;
    int eventId = 0;
};

// Логический шаг для обработчиков events.on("frame") — событие шины (gameplay/events.hpp).
struct FrameInfo {
    std::uint64_t frame = 0; // номер шага с начала игры
    std::string mapId;
    int playerX = 0;
    int playerY = 0;
};

// Хуки боя (API плагинов уровня 2, решение 6 плана M6c): events.on("battleStart" | "battleEnd" | "damage").
struct BattleStartInfo {
    int troopId = 0;
    bool canEscape = true;
    bool canLose = false;
};

struct BattleEndInfo {
    int troopId = 0;
    std::string outcome; // "win", "escape", "lose"
    int turns = 0; // раундов
    int partyKnockouts = 0; // сколько раз персонажи партии выбывали
    int exp = 0; // награды победы
    int gold = 0;
};

struct DamageBattler {
    bool enemy = false;
    int index = 0; // номер в партии или в группе
    int id = 0; // персонаж или враг БД
    std::string name;
};

// Урон или лечение навыка (предмета) по одной цели — после формулы, стихий, крита, разброса и защиты.
struct DamageInfo {
    DamageBattler user;
    DamageBattler target;
    int skill = 0; // навык (у предмета — 0)
    int item = 0; // предмет (у навыка — 0)
    std::string type; // "hp-damage", "hp-recover", "mp-damage", "mp-recover"
    bool critical = false;
    int value = 0;
};

// Хост плагинов (docs/architecture/04-gameplay-scripting.md, 4.3). Логика объявляет, что ей нужно
// от плагинов, а модуль script (JavaScript) это реализует — зависимости идут только вниз;
// плеер связывает их через MapContext. Ошибки в плагинах пишутся в лог и не роняют игру.
class PluginHost {
public:
    virtual ~PluginHost() = default;

    // Команда, которую зарегистрировал плагин. argsJson — аргументы (JSON). Если обработчик вернул
    // строку, её нужно показать сообщением; nullopt — ничего не показывать (или ошибка, она в логе).
    virtual std::optional<std::string> runCommand(const std::string& id, const std::string& argsJson,
                                                  const PluginCallContext& context) = 0;
    // Код JavaScript из команды "script".
    virtual void runScript(const std::string& code, const PluginCallContext& context) = 0;

    // Данные плагинов для сохранения: JSON-объект «ID плагина → его объект» (rccfrg.storage).
    [[nodiscard]] virtual std::string saveData() const { return "{}"; }
    // Загрузка сохранения или новая игра ("{}"): заменить данные плагинов.
    virtual void loadData(const std::string& /*json*/) {}

    // --- уровень API 2 (M6c) ---
    // События frame, mapEnter, battleStart, battleEnd (и остальные события движка) плагины получают с шины событий
    // (gameplay/events.hpp, шаг M12e), а не через хост. Урон — фильтр: значение возвращается логике боя.
    // Обработчики «damage» по порядку загрузки, каждый получает значение предыдущего; результат —
    // новое значение (не меньше 0).
    [[nodiscard]] virtual int modifyDamage(const DamageInfo& info) { return info.value; }
    // Тег разметки текста {p:name} или {p:name:arg} (markup.register); nullopt — такого тега нет.
    [[nodiscard]] virtual std::optional<std::string> markupTag(std::string_view /*name*/, std::string_view /*arg*/) {
        return std::nullopt;
    }

    // --- уровень API 4 (M13a) ---
    // Экран для screen.* и particles.*: сцена карты ставит себя при входе (start) и снимает при удалении;
    // nullptr — карты нет (титул, бой из редактора): вызовы ничего не делают.
    virtual void setScreen(PluginScreen* /*screen*/) {}
    [[nodiscard]] virtual PluginScreen* screen() const { return nullptr; }
};

} // namespace rccfrg::gameplay
