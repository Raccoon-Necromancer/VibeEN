#include <rccfrg/script/plugin_api.hpp>

#include <rccfrg/data/save_file.hpp>
#include <rccfrg/gameplay/events.hpp>
#include <rccfrg/gameplay/game_state.hpp>

#include <algorithm>
#include <deque>
#include <string>
#include <string_view>
#include <utility>

namespace rccfrg::script {

namespace {

using K = PluginApiKind;

// Строки, написанные руками (у них нет описания). Порядок таблицы — как в rccfrg.d.ts; разрешения —
// data::pluginPermissions().
constexpr PluginApiEntry kCommands[] = {
    {"commands.register", K::Function, "", 1, 0, 2, "зарегистрировать команду события «Команда плагина»"},
    {"events.on", K::Function, "", 1, 0, 2, "подписаться на событие игры"},
};
constexpr PluginApiEntry kLevel1[] = {
    {"state.items", K::Function, "", 1, 0, 0, "предметы в инвентаре"},
    {"state.weapons", K::Function, "", 1, 0, 0, "оружие в инвентаре"},
    {"state.armors", K::Function, "", 1, 0, 0, "экипировка в инвентаре"},
    {"state.accessories", K::Function, "", 1, 0, 0, "аксессуары в инвентаре"},
    {"state.party", K::Function, "", 1, 0, 0, "партия: уровень, опыт, HP, MP, снаряжение"},
    {"storage.get", K::Function, "", 1, 0, 1, "свои данные из сохранения"},
    {"storage.set", K::Function, "storage", 1, 0, 2, "запомнить свои данные в сохранении"},
    {"log", K::Function, "", 1, 0, 1, "строка в лог (консоль плейтеста)"},
};
constexpr PluginApiEntry kLevel2[] = {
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
};
constexpr PluginApiEntry kLevel2Tail[] = {
    // Фильтр, а не событие шины: обработчик возвращает новое значение (gameplay::PluginHost::modifyDamage).
    {"damage", K::Event, "battle", 2, 0, 0, "урон и лечение: обработчик возвращает новое значение"},
    {"markup.register", K::Function, "", 2, 0, 2, "тег разметки текста {p:имя}"},
};
constexpr PluginApiEntry kLevel3[] = {
    {"events.emit", K::Function, "", 3, 0, 2, "своё событие для других плагинов: имя «<ID плагина>.<имя>»"},
};
constexpr PluginApiEntry kLevel4[] = {
    {"screen.tint", K::Function, "screen", 4, 0, 5, "тон мира: каналы −255…255 и серость, плавно за шаги"},
    {"screen.flash", K::Function, "screen", 4, 0, 3, "вспышка цвета поверх мира"},
    {"screen.effect", K::Function, "screen", 4, 0, 3, "эффект мира: размытие или волна (сила 0 — снять)"},
    {"particles.play", K::Function, "screen", 4, 0, 3, "эффект частиц на герое, событии или в клетке"},
    {"particles.stop", K::Function, "screen", 4, 0, 2, "снять эффект частиц цели"},
    {"weather.set", K::Function, "screen", 4, 0, 4, "погода: вид, сила 1–9, плавно за шаги, эффект частиц"},
    {"weather.current", K::Function, "", 4, 0, 0, "погода сейчас: вид и сила"},
    {"screen.scroll", K::Function, "screen", 4, 0, 3, "прокрутка карты: на клетки, к клетке или обратно"},
    {"screen.follow", K::Function, "screen", 4, 0, 1, "за кем следует камера: герой, событие или стоит"},
    {"screen.zoom", K::Function, "screen", 4, 0, 2, "масштаб камеры 0,5–4 плавно за шаги"},
    {"screen.shake", K::Function, "screen", 4, 0, 3, "тряска экрана: сила и скорость 1–9, длительность"},
    {"time.hour", K::Function, "", 4, 0, 0, "час на часах игры (0–23)"},
    {"time.minute", K::Function, "", 4, 0, 0, "минута часа на часах игры (0–59)"},
    {"time.day", K::Function, "", 4, 0, 0, "день игры (с 1)"},
    {"time.set", K::Function, "state", 4, 0, 2, "поставить часы игры: раньше нынешнего — следующий день"},
    {"time.run", K::Function, "state", 4, 0, 1, "пустить или остановить часы игры"},
    {"lights.add", K::Function, "screen", 4, 0, 2, "свет в клетке карты: радиус, цвет, яркость, мерцание"},
    {"lights.remove", K::Function, "screen", 4, 0, 1, "снять свет плагина"},
    {"shaders.enable", K::Function, "shaders", 4, 0, 3, "включить фильтр плагина с параметрами, плавно за шаги"},
    {"shaders.disable", K::Function, "shaders", 4, 0, 2, "выключить фильтр плагина, плавно за шаги"},
    {"shaders.set", K::Function, "shaders", 4, 0, 4, "параметр включённого фильтра, плавно за шаги"},
    {"shaders.material", K::Function, "shaders", 4, 0, 3, "материал героя или события: шейдер плагина, параметры"},
};
constexpr PluginApiEntry kLevel5[] = {
    {"features.enabled", K::Function, "", 5, 0, 1, "включена ли возможность движка (выключатели проекта)"},
    {"features.list", K::Function, "", 5, 0, 0, "возможности движка: ID, окно и включена ли"},
};
constexpr PluginApiEntry kLevel6[] = {
    {"audio.playMusic", K::Function, "audio", 6, 0, 5, "музыка: файл, громкость, высота, панорама, переход в шагах"},
    {"audio.fadeMusic", K::Function, "audio", 6, 0, 1, "музыка затихает за шаги"},
    {"audio.saveMusic", K::Function, "audio", 6, 0, 0, "запомнить музыку и место в ней (как команда)"},
    {"audio.restoreMusic", K::Function, "audio", 6, 0, 1, "вернуть запомненную музыку с того же места"},
    {"audio.playAmbience", K::Function, "audio", 6, 0, 6, "фон на дорожке 1–4: файл, громкость, высота, панорама"},
    {"audio.stopAmbience", K::Function, "audio", 6, 0, 2, "дорожка фона затихает (0 — все)"},
    {"audio.playJingle", K::Function, "audio", 6, 0, 5, "джингл: музыка на паузе (или приглушена) до его конца"},
    {"audio.playSound", K::Function, "audio", 6, 0, 4, "звук: файл, громкость, высота, панорама"},
    {"audio.playSoundAt", K::Function, "audio", 6, 0, 5,
     "звук с позицией (M15b): файл, герой, событие или клетка, радиус, громкость, высота"},
    {"audio.stopSounds", K::Function, "audio", 6, 0, 0, "оборвать звуки (не музыку, фон и джингл)"},
    {"audio.setEffect", K::Function, "audio", 6, 0, 4,
     "эффект звука (M15c): шины мира, пресет (\"\" — снять), доля, смена в шагах"},
    {"audio.current", K::Function, "", 6, 0, 0, "что звучит: музыка, дорожки фона, джингл, эффекты шин"},
};
constexpr PluginApiEntry kLevel7[] = {
    // M16d: ввод — действия (встроенные и свои из "actions" манифеста), последнее устройство; снимок кадра.
    {"input.pressed", K::Function, "", 7, 0, 1, "действие нажато (держат): \"ok\", \"pageUp\", своё \"camera.snap\""},
    {"input.triggered", K::Function, "", 7, 0, 1, "действие нажато в этом шаге"},
    {"input.longPressed", K::Function, "", 7, 0, 1, "долгое нажатие действия дошло до порога в этом шаге"},
    {"input.lastDevice", K::Function, "", 7, 0, 0, "последнее устройство: \"keyboard\", \"gamepad\", \"touch\""},
    {"input.rumble", K::Function, "input", 7, 0, 2,
     "вибрация (M16e): сила 1–100 %, время в шагах; геймпад или телефон"},
    {"screen.screenshot", K::Function, "screen", 7, 0, 0, "снимок кадра в user://screenshots/"},
};

// Возможности групп API (M14b): имя строки или начало пути ("particles.") → ID возможности.
constexpr std::pair<std::string_view, std::string_view> kApiFeatures[] = {
    {"screen.tint", "screenEffects"},
    {"screen.flash", "screenEffects"},
    {"screen.effect", "screenEffects"},
    {"particles.", "particles"},
    {"weather.", "weather"},
    {"time.", "dayTime"},
    {"lights.", "lighting"},
    {"shaders.", "pluginShaders"},
    {"damage", "battle"},
    {"audio.setEffect", "soundEffects"},
};

std::string_view apiFeature(std::string_view name) {
    for (const auto& [prefix, feature] : kApiFeatures) {
        if (prefix.ends_with('.') ? name.starts_with(prefix) : name == prefix) {
            return feature;
        }
    }
    return {};
}

struct Table {
    std::deque<std::string> names; // имена строк из описаний (адреса не меняются)
    std::vector<PluginApiEntry> entries;

    void add(std::span<const PluginApiEntry> rows) { entries.insert(entries.end(), rows.begin(), rows.end()); }

    // События движка уровня level (по порядку gameplay::engineEvents).
    void addEvents(int level) {
        for (const core::TypeInfo* type : gameplay::engineEvents()) {
            if (type->attributes.since != level) {
                continue;
            }
            const std::string& name = names.emplace_back(type->eventName());
            entries.push_back(
                {name, K::Event, type->attributes.permission, level, 0, 0, type->attributes.hint, nullptr, type});
        }
    }

    // Методы описания GameState уровня level: "state.<имя>".
    void addStateMethods(int level) {
        for (const core::MethodInfo& method : core::typeInfo<gameplay::GameState>().methods) {
            if (method.attributes.since != level) {
                continue;
            }
            const std::string& name = names.emplace_back("state." + std::string(method.name));
            entries.push_back({name, K::Function, method.attributes.permission, level, 0,
                               static_cast<int>(method.params.size()), method.attributes.hint, &method, nullptr});
        }
    }
};

Table build() {
    Table table;
    // --- уровень 1 (M2c–M6b) ---
    table.add(kCommands);
    table.addEvents(1);
    table.addStateMethods(1);
    table.add(kLevel1);
    // --- уровень 2 (M6c) ---
    table.add(kLevel2);
    table.addEvents(2);
    table.add(kLevel2Tail);
    // --- уровень 3 (M12e) ---
    table.entries.push_back({"settings", K::Value, "", 3, 0, 0, "настройки игрока (только чтение)", nullptr,
                             &core::typeInfo<data::Settings>()});
    table.add(kLevel3);
    table.addStateMethods(3);
    table.addEvents(3);
    // --- уровень 4 (M13) ---
    table.add(kLevel4);
    table.addEvents(4);
    // --- уровень 5 (M14b): выключатели возможностей ---
    table.add(kLevel5);
    table.addEvents(5);
    // --- уровень 6 (M15): звук ---
    table.add(kLevel6);
    table.addEvents(6);
    // --- уровень 7 (M16): ввод — действия плагинов, последнее устройство, снимок кадра ---
    table.add(kLevel7);
    table.addEvents(7);
    for (PluginApiEntry& entry : table.entries) {
        entry.feature = apiFeature(entry.name);
    }
    return table;
}

const Table& table() {
    static const Table kTable = build();
    return kTable;
}

} // namespace

std::span<const PluginApiEntry> pluginApi() {
    return table().entries;
}

const PluginApiEntry* findPluginApi(std::string_view name, PluginApiKind kind) {
    for (const PluginApiEntry& entry : pluginApi()) {
        if (entry.name == name && entry.kind == kind) {
            return &entry;
        }
    }
    return nullptr;
}

std::vector<std::string_view> pluginApiExports(int level) {
    std::vector<std::string_view> names;
    for (const PluginApiEntry& entry : pluginApi()) {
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
