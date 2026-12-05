#include <rccfrg/script/plugin_api.hpp>

#include <algorithm>

namespace rccfrg::script {

namespace {

using K = PluginApiKind;

// Порядок — как в rccfrg.d.ts. Разрешения — data::pluginPermissions().
constexpr PluginApiEntry kApi[] = {
    // --- уровень 1 (M2c–M6b) ---
    {"commands.register", K::Function, "", 1, 0, 2, "зарегистрировать команду события «Команда плагина»"},
    {"events.on", K::Function, "", 1, 0, 2, "подписаться на событие игры"},
    {"frame", K::Event, "", 1, 0, 0, "каждый логический шаг карты (60 в секунду)"},
    {"mapEnter", K::Event, "", 1, 0, 0, "герой вошёл на карту"},
    {"state.getSwitch", K::Function, "", 1, 0, 1, "переключатель"},
    {"state.setSwitch", K::Function, "state", 1, 0, 2, "включить или выключить переключатель"},
    {"state.getVariable", K::Function, "", 1, 0, 1, "переменная"},
    {"state.setVariable", K::Function, "state", 1, 0, 2, "записать переменную"},
    {"state.gold", K::Function, "", 1, 0, 0, "золото партии"},
    {"state.items", K::Function, "", 1, 0, 0, "предметы в инвентаре"},
    {"state.weapons", K::Function, "", 1, 0, 0, "оружие в инвентаре"},
    {"state.armors", K::Function, "", 1, 0, 0, "экипировка в инвентаре"},
    {"state.accessories", K::Function, "", 1, 0, 0, "аксессуары в инвентаре"},
    {"state.party", K::Function, "", 1, 0, 0, "партия: уровень, опыт, HP, MP, снаряжение"},
    {"storage.get", K::Function, "", 1, 0, 1, "свои данные из сохранения"},
    {"storage.set", K::Function, "storage", 1, 0, 2, "запомнить свои данные в сохранении"},
    {"log", K::Function, "", 1, 0, 1, "строка в лог (консоль плейтеста)"},
    // --- уровень 2 (M6c) ---
    {"params", K::Value, "", 2, 0, 0, "параметры плагина из проекта (только чтение)"},
    {"inventory.changeGold", K::Function, "inventory", 2, 0, 1, "прибавить или убавить золото"},
    {"inventory.change", K::Function, "inventory", 2, 0, 3, "прибавить или убавить вещи вида"},
    {"party.add", K::Function, "party", 2, 0, 1, "ввести персонажа в партию"},
    {"party.remove", K::Function, "party", 2, 0, 1, "вывести персонажа из партии"},
    {"party.changeHp", K::Function, "party", 2, 0, 3, "изменить HP персонажа"},
    {"party.changeMp", K::Function, "party", 2, 0, 2, "изменить MP персонажа"},
    {"party.addState", K::Function, "party", 2, 0, 2, "наложить состояние"},
    {"party.removeState", K::Function, "party", 2, 0, 2, "снять состояние"},
    {"party.changeLevel", K::Function, "party", 2, 0, 2, "изменить уровень персонажа"},
    {"battleStart", K::Event, "battle", 2, 0, 0, "начало боя"},
    {"battleEnd", K::Event, "battle", 2, 0, 0, "конец боя: исход, награды, потери"},
    {"damage", K::Event, "battle", 2, 0, 0, "урон и лечение: обработчик возвращает новое значение"},
    {"markup.register", K::Function, "", 2, 0, 2, "тег разметки текста {p:имя}"},
};

} // namespace

std::span<const PluginApiEntry> pluginApi() {
    return kApi;
}

const PluginApiEntry* findPluginApi(std::string_view name, PluginApiKind kind) {
    for (const PluginApiEntry& entry : kApi) {
        if (entry.name == name && entry.kind == kind) {
            return &entry;
        }
    }
    return nullptr;
}

std::vector<std::string_view> pluginApiExports(int level) {
    std::vector<std::string_view> names;
    for (const PluginApiEntry& entry : kApi) {
        if (entry.kind == PluginApiKind::Event || !entry.availableAt(level)) {
            continue;
        }
        const std::string_view top = entry.name.substr(0, entry.name.find('.'));
        if (std::find(names.begin(), names.end(), top) == names.end()) {
            names.push_back(top);
        }
    }
    return names;
}

} // namespace rccfrg::script
