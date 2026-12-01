#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace rccfrg::gameplay {

// Где вызвана команда плагина или код JS: карта и событие (0 — общее событие).
struct PluginCallContext {
    std::string mapId;
    int eventId = 0;
};

// Логический шаг для обработчиков events.on("frame").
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
    int turns = 0;          // раундов
    int partyKnockouts = 0; // сколько раз персонажи партии выбывали
    int exp = 0;            // награды победы
    int gold = 0;
};

struct DamageBattler {
    bool enemy = false;
    int index = 0; // номер в партии или в группе
    int id = 0;    // персонаж или враг БД
    std::string name;
};

// Урон или лечение навыка (предмета) по одной цели — после формулы, стихий, крита, разброса и защиты.
struct DamageInfo {
    DamageBattler user;
    DamageBattler target;
    int skill = 0;    // навык (у предмета — 0)
    int item = 0;     // предмет (у навыка — 0)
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

    virtual void onFrame(const FrameInfo& frame) = 0;
    virtual void onMapEnter(const std::string& mapId) = 0;
    // Данные плагинов для сохранения: JSON-объект «ID плагина → его объект» (rccfrg.storage).
    [[nodiscard]] virtual std::string saveData() const { return "{}"; }
    // Загрузка сохранения или новая игра ("{}"): заменить данные плагинов.
    virtual void loadData(const std::string& /*json*/) {}

    // --- уровень API 2 (M6c) ---
    virtual void onBattleStart(const BattleStartInfo& /*info*/) {}
    virtual void onBattleEnd(const BattleEndInfo& /*info*/) {}
    // Обработчики «damage» по порядку загрузки, каждый получает значение предыдущего; результат —
    // новое значение (не меньше 0).
    [[nodiscard]] virtual int modifyDamage(const DamageInfo& info) { return info.value; }
    // Тег разметки текста {p:name} или {p:name:arg} (markup.register); nullopt — такого тега нет.
    [[nodiscard]] virtual std::optional<std::string> markupTag(std::string_view /*name*/, std::string_view /*arg*/) {
        return std::nullopt;
    }
};

} // namespace rccfrg::gameplay
