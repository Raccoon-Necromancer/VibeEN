#pragma once

#include <cstdint>
#include <optional>
#include <string>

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
};

} // namespace rccfrg::gameplay
