#include <rccfrg/gameplay/save_game.hpp>

#include <rccfrg/core/file.hpp>
#include <rccfrg/core/log.hpp>
#include <rccfrg/data/reflect_json.hpp>
#include <rccfrg/data/save_file.hpp>
#include <rccfrg/gameplay/events.hpp>

#include <SDL3/SDL_stdinc.h>
#include <SDL3/SDL_timer.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <charconv>
#include <cstdio>
#include <limits>
#include <string_view>

namespace rccfrg::gameplay {

using Json = nlohmann::json;

namespace {

// Имя персонажа в снимке (M16a): до kMaxNameLength графем — с запасом на эмодзи из многих кодовых точек.
constexpr std::size_t kMaxSavedNameBytes = 1024;

// Ошибка разбора снимка: текст для LoadResult.
struct SnapshotError {
    std::string message;
};

[[noreturn]] void broken(const std::string& what) {
    throw SnapshotError{what};
}

const Json& need(const Json& object, const char* key) {
    if (!object.is_object() || !object.contains(key)) {
        broken(std::string("нет поля «") + key + "»");
    }
    return object.at(key);
}

int intOf(const Json& value, const char* what) {
    if (!value.is_number_integer()) {
        broken(std::string("поле «") + what + "» — не целое число");
    }
    return value.get<int>();
}

bool boolOf(const Json& value, const char* what) {
    if (!value.is_boolean()) {
        broken(std::string("поле «") + what + "» — не true или false");
    }
    return value.get<bool>();
}

std::uint64_t u64Of(const Json& value, const char* what) {
    if (!value.is_number_unsigned() && !(value.is_number_integer() && value.get<std::int64_t>() >= 0)) {
        broken(std::string("поле «") + what + "» — не неотрицательное число");
    }
    return value.get<std::uint64_t>();
}

// Время записи слота («savedAt»): целые секунды с 1970 года в пределах SDL_Time (наносекунды в int64), то есть
// от -9223372036 до 9223372036 (1677–2262 годы). Движок пишет его из SDL_GetCurrentTime — всегда в этих пределах.
// Список слотов показывает его датой (formatSavedAt, engine/ui/src/save_screens.cpp): секунды × 10^9, и за
// пределами это умножение — переполнение int64, неопределённое поведение. Целое длиннее 64 бит JSON читает как
// число с точкой, и get<std::int64_t>() такого числа — тоже (нашёл фаззер rccfrg_fuzz_save под UBSan).
std::int64_t savedAtOf(const Json& value) {
    constexpr std::int64_t kMax = SDL_MAX_TIME / SDL_NS_PER_SECOND;
    constexpr std::int64_t kMin = SDL_MIN_TIME / SDL_NS_PER_SECOND;
    bool inRange = false;
    if (value.is_number_unsigned()) {
        // Неотрицательное целое из текста JSON хранится без знака: сравнение без знака, иначе 2^63 и больше стали
        // бы отрицательными.
        inRange = value.get<std::uint64_t>() <= static_cast<std::uint64_t>(kMax);
    } else if (value.is_number_integer()) {
        const auto seconds = value.get<std::int64_t>();
        inRange = seconds >= kMin && seconds <= kMax;
    }
    if (!inRange) {
        broken("поле «savedAt» — не целое число секунд от " + std::to_string(kMin) + " до " + std::to_string(kMax));
    }
    return value.get<std::int64_t>();
}

std::string stringOf(const Json& value, const char* what) {
    if (!value.is_string()) {
        broken(std::string("поле «") + what + "» — не строка");
    }
    return value.get<std::string>();
}

int keyToInt(const std::string& key) {
    int id = 0;
    const char* end = key.data() + key.size();
    if (const auto [at, error] = std::from_chars(key.data(), end, id); error != std::errc{} || at != end) {
        broken("ключ «" + key + "» — не число");
    }
    return id;
}

Direction directionOf(const Json& value) {
    const auto parsed = data::parseDirection(stringOf(value, "direction"));
    if (!parsed) {
        broken("неизвестное направление");
    }
    return *parsed;
}

Json intMap(const std::map<int, int>& values) {
    Json object = Json::object();
    for (const auto& [id, value] : values) {
        object[std::to_string(id)] = value;
    }
    return object;
}

// Часы игры (M13d).
Json clockToJson(const GameClock& clock) {
    return {{"day", clock.day},
            {"minute", clock.minute},
            {"units", clock.units},
            {"running", clock.running},
            {"speed", clock.speed}};
}

GameClock clockFromJson(const Json& object) {
    if (!object.is_object()) {
        broken("поле «state.clock» — не объект");
    }
    GameClock clock;
    clock.day = intOf(need(object, "day"), "state.clock.day");
    clock.minute = intOf(need(object, "minute"), "state.clock.minute");
    clock.units = intOf(need(object, "units"), "state.clock.units");
    clock.running = boolOf(need(object, "running"), "state.clock.running");
    clock.speed = intOf(need(object, "speed"), "state.clock.speed");
    if (clock.day < 1 || clock.minute < 0 || clock.minute >= data::kMinutesPerDay || clock.units < 0 ||
        clock.speed < 0 || clock.speed > data::kMaxClockSpeed) {
        broken("поле «state.clock» — значения вне пределов");
    }
    return clock;
}

// Звук из снимка (M15a): поля и пределы — как в данных (data/sound.hpp).
data::SoundSetting soundFromJson(const Json& object, const std::string& path) {
    auto sound = data::fromJson<data::SoundSetting>(object, path);
    if (!sound) {
        broken(sound.error);
    }
    return std::move(*sound.value);
}

// Эффекты шин в снимке (M15c): ключи — по порядку audio::EffectBus.
constexpr const char* kEffectBusKeys[] = {"music", "ambience", "world"};
static_assert(std::size(kEffectBusKeys) == audio::kEffectBusCount);

void audioToJson(const AudioSnapshot& audio, Json& body) {
    body["music"] = audio.music.file;
    if (audio.music.volume != 100 || audio.music.pitch != 100 || audio.music.pan != 0) {
        body["musicParams"] = {{"volume", audio.music.volume}, {"pitch", audio.music.pitch}, {"pan", audio.music.pan}};
    }
    const bool ambience = std::any_of(audio.ambience.begin(), audio.ambience.end(),
                                      [](const data::SoundSetting& track) { return !track.file.empty(); });
    if (ambience) {
        Json tracks = Json::array();
        for (const data::SoundSetting& track : audio.ambience) {
            tracks.push_back(track.file.empty() ? Json(nullptr) : data::toJson(track));
        }
        body["ambience"] = std::move(tracks);
    }
    if (audio.savedMusic) {
        Json saved = data::toJson(audio.savedMusic->music);
        saved["seconds"] = audio.savedMusic->seconds;
        body["savedMusic"] = std::move(saved);
    }
    // Эффекты — всегда (пустой объект — без эффектов): нет поля — сохранение до M15c, тогда — акустика карты.
    if (audio.effects) {
        Json effects = Json::object();
        for (std::size_t i = 0; i < audio.effects->size(); ++i) {
            if ((*audio.effects)[i].active()) {
                effects[kEffectBusKeys[i]] = data::toJson((*audio.effects)[i]);
            }
        }
        body["effects"] = std::move(effects);
    }
}

void audioFromJson(const Json& body, AudioSnapshot& audio) {
    audio.music.file = stringOf(need(body, "music"), "music");
    if (const auto params = body.find("musicParams"); params != body.end()) {
        if (!params->is_object()) {
            broken("поле «musicParams» — не объект");
        }
        Json sound = *params;
        sound["file"] = audio.music.file;
        audio.music = soundFromJson(sound, "musicParams");
    }
    if (const auto ambience = body.find("ambience"); ambience != body.end()) {
        if (!ambience->is_array() || ambience->size() > audio.ambience.size()) {
            broken("поле «ambience» — не список до 4 дорожек");
        }
        for (std::size_t i = 0; i < ambience->size(); ++i) {
            if (!(*ambience)[i].is_null()) {
                audio.ambience[i] = soundFromJson((*ambience)[i], "ambience[" + std::to_string(i) + "]");
            }
        }
    }
    if (const auto saved = body.find("savedMusic"); saved != body.end()) {
        if (!saved->is_object()) {
            broken("поле «savedMusic» — не объект");
        }
        Json sound = *saved;
        const double seconds = sound.value("seconds", 0.0);
        sound.erase("seconds");
        audio.savedMusic = SavedMusic{soundFromJson(sound, "savedMusic"), std::max(0.0, seconds)};
    }
    if (const auto effects = body.find("effects"); effects != body.end()) {
        if (!effects->is_object()) {
            broken("поле «effects» — не объект");
        }
        EffectSettings& settings = audio.effects.emplace();
        for (std::size_t i = 0; i < settings.size(); ++i) {
            if (const auto effect = effects->find(kEffectBusKeys[i]); effect != effects->end()) {
                const std::string path = std::string("effects.") + kEffectBusKeys[i];
                auto parsed = data::fromJson<data::AcousticsSetting>(*effect, path);
                if (!parsed) {
                    broken(parsed.error);
                }
                settings[i] = std::move(*parsed.value);
            }
        }
    }
}

// Свет из снимка (M13d): поля и пределы — как в данных.
data::LightSource lightFromJson(const Json& object, const std::string& path) {
    auto light = data::fromJson<data::LightSource>(object, path);
    if (!light) {
        broken(light.error);
    }
    return std::move(*light.value);
}

// Материал персонажа (M13e): { "shader": "daynight-grade.shimmer", "params": { … } }.
Json materialToJson(const std::string& shader, const std::string& paramsJson) {
    Json params;
    try {
        params = Json::parse(paramsJson);
    } catch (const Json::exception&) {
        params = Json::object();
    }
    if (!params.is_object()) {
        params = Json::object();
    }
    return {{"shader", shader}, {"params", std::move(params)}};
}

data::MaterialSetting materialFromJson(const Json& object, const std::string& path) {
    if (!object.is_object()) {
        broken("поле «" + path + "» — не объект");
    }
    data::MaterialSetting material;
    material.shader = stringOf(need(object, "shader"), (path + ".shader").c_str());
    if (const auto params = object.find("params"); params != object.end()) {
        if (!params->is_object()) {
            broken("поле «" + path + ".params» — не объект");
        }
        material.paramsJson = params->dump();
    }
    return material;
}

Json stateToJson(const GameState& state) {
    Json switches = Json::array();
    for (const auto& [id, on] : state.switches()) {
        if (on) {
            switches.push_back(id);
        }
    }
    Json selfSwitches = Json::array();
    for (const auto& [mapId, eventId, letter] : state.selfSwitches()) {
        selfSwitches.push_back(Json::array({mapId, eventId, std::string(1, letter)}));
    }
    Json actors = Json::array();
    for (const auto& [id, actor] : state.actors()) {
        // Надетое: { "слот": { "armor": 2 } } (с версии 2 снимка — вид и ID).
        Json equipment = Json::object();
        for (const auto& [slot, item] : actor.equipment) {
            equipment[slot] = Json::object({{std::string(data::itemKindKey(item.kind)), item.id}});
        }
        Json states = Json::array();
        for (const StateInstance& instance : actor.states) {
            states.push_back(Json::array({instance.id, instance.turns, instance.steps}));
        }
        actors.push_back({{"id", actor.id},
                          {"level", actor.level},
                          {"exp", actor.exp},
                          {"hp", actor.hp},
                          {"mp", actor.mp},
                          {"equipment", equipment},
                          {"states", states},
                          {"skills", actor.skills},
                          {"growth", actor.growth}});
    }
    Json json = {{"switches", switches},
                 {"variables", intMap(state.variables())},
                 {"selfSwitches", selfSwitches},
                 {"gold", state.gold()},
                 {"items", intMap(state.items(data::ItemKind::Item))},
                 {"weapons", intMap(state.items(data::ItemKind::Weapon))},
                 {"armors", intMap(state.items(data::ItemKind::Armor))},
                 {"accessories", intMap(state.items(data::ItemKind::Accessory))},
                 {"party", state.party()},
                 {"actors", actors},
                 {"menuEnabled", state.menuEnabled()},
                 {"saveEnabled", state.saveEnabled()},
                 {"playFrames", state.playFrames()},
                 {"steps", state.steps()},
                 {"battles", state.battleCount()},
                 {"clock", clockToJson(state.clock())}};
    // Имена персонажей, заданные игроком (M16a): { "1": "Аня" }; нет имён — поля нет.
    if (!state.actorNames().empty()) {
        Json names = Json::object();
        for (const auto& [id, name] : state.actorNames()) {
            names[std::to_string(id)] = name;
        }
        json["names"] = std::move(names);
    }
    return json;
}

// legacy — снаряжение инвентаря сохранения версии 1 (один вид, ID → количество): вид по ID узнаёт
// Party::restoreEquipmentKinds по базе данных.
GameState stateFromJson(const Json& object, std::map<int, int>& legacy) {
    GameState state;
    for (const Json& id : need(object, "switches")) {
        state.setSwitch(intOf(id, "switches"), true);
    }
    for (const auto& [key, value] : need(object, "variables").items()) {
        state.setVariable(keyToInt(key), intOf(value, "variables"));
    }
    for (const Json& entry : need(object, "selfSwitches")) {
        if (!entry.is_array() || entry.size() != 3) {
            broken("неверный локальный переключатель");
        }
        const std::string letter = stringOf(entry[2], "selfSwitches");
        if (letter.size() != 1) {
            broken("неверная буква локального переключателя");
        }
        state.setSelfSwitch(stringOf(entry[0], "selfSwitches"), intOf(entry[1], "selfSwitches"), letter[0], true);
    }
    state.setGold(intOf(need(object, "gold"), "gold"));
    for (const auto& [key, value] : need(object, "items").items()) {
        state.setItemCount(data::ItemKind::Item, keyToInt(key), intOf(value, "items"));
    }
    if (const auto old = object.find("equipment"); old != object.end()) {
        for (const auto& [key, value] : old->items()) {
            legacy[keyToInt(key)] = intOf(value, "equipment");
        }
    } else {
        constexpr std::pair<data::ItemKind, const char*> kLists[] = {{data::ItemKind::Weapon, "weapons"},
                                                                     {data::ItemKind::Armor, "armors"},
                                                                     {data::ItemKind::Accessory, "accessories"}};
        for (const auto& [kind, key] : kLists) {
            for (const auto& [id, value] : need(object, key).items()) {
                state.setItemCount(kind, keyToInt(id), intOf(value, key));
            }
        }
    }
    for (const Json& entry : need(object, "actors")) {
        ActorState actor;
        actor.id = intOf(need(entry, "id"), "actors.id");
        actor.level = intOf(need(entry, "level"), "actors.level");
        actor.exp = intOf(need(entry, "exp"), "actors.exp");
        actor.hp = intOf(need(entry, "hp"), "actors.hp");
        actor.mp = intOf(need(entry, "mp"), "actors.mp");
        for (const auto& [slot, value] : need(entry, "equipment").items()) {
            if (value.is_object() && value.size() == 1) {
                const std::optional<data::ItemKind> kind = data::itemKindByKey(value.begin().key());
                if (!kind || !data::isEquipment(*kind)) {
                    broken("неверный вид надетой вещи");
                }
                actor.equipment.emplace(slot, data::ItemRef{*kind, intOf(value.begin().value(), "actors.equipment")});
            } else {
                // Версия 1: только ID — вид уточнит Party::restoreEquipmentKinds по виду слота.
                actor.equipment.emplace(slot,
                                        data::ItemRef{data::defaultSlotKind(slot), intOf(value, "actors.equipment")});
            }
        }
        // Состояния, навыки и рост — с M4b; в старых сохранениях их нет (навыки восстановит
        // Party::restoreSkills при загрузке).
        if (const auto states = entry.find("states"); states != entry.end()) {
            for (const Json& item : *states) {
                if (!item.is_array() || item.size() != 3) {
                    broken("неверное состояние персонажа");
                }
                actor.states.push_back({intOf(item[0], "actors.states"), intOf(item[1], "actors.states"),
                                        intOf(item[2], "actors.states")});
            }
        }
        if (const auto skills = entry.find("skills"); skills != entry.end()) {
            for (const Json& id : *skills) {
                actor.skills.push_back(intOf(id, "actors.skills"));
            }
        }
        if (const auto growth = entry.find("growth"); growth != entry.end()) {
            if (!growth->is_array() || growth->size() != actor.growth.size()) {
                broken("неверный рост параметров персонажа");
            }
            for (std::size_t i = 0; i < actor.growth.size(); ++i) {
                actor.growth[i] = intOf((*growth)[i], "actors.growth");
            }
        }
        state.setActor(std::move(actor));
    }
    std::vector<int> party;
    for (const Json& id : need(object, "party")) {
        party.push_back(intOf(id, "party"));
    }
    state.setParty(std::move(party));
    state.setMenuEnabled(need(object, "menuEnabled").get<bool>());
    state.setSaveEnabled(need(object, "saveEnabled").get<bool>());
    state.setPlayFrames(u64Of(need(object, "playFrames"), "playFrames"));
    state.setSteps(u64Of(need(object, "steps"), "steps"));
    // Счётчик боёв — с M4a; в сохранениях M3 его нет.
    if (const auto battles = object.find("battles"); battles != object.end()) {
        state.setBattleCount(intOf(*battles, "battles"));
    }
    // Часы — с M13d; в старых сохранениях — 9:00 первого дня.
    if (const auto clock = object.find("clock"); clock != object.end()) {
        state.setClock(clockFromJson(*clock));
    }
    // Имена персонажей — с M16a; в старых сохранениях — из базы данных.
    if (const auto names = object.find("names"); names != object.end()) {
        if (!names->is_object()) {
            broken("поле «state.names» — не объект");
        }
        for (const auto& [key, value] : names->items()) {
            std::string name = stringOf(value, "state.names");
            if (name.size() > kMaxSavedNameBytes) {
                broken("слишком длинное имя персонажа");
            }
            state.setActorName(keyToInt(key), std::move(name));
        }
    }
    return state;
}

Json headerToJson(const SaveHeader& header) {
    Json json = {{"version", kSnapshotVersion}, {"mapName", header.mapName}, {"playFrames", header.playFrames},
                 {"party", header.party},       {"levels", header.levels},   {"savedAt", header.savedAt}};
    if (!header.thumbnail.empty()) {
        json["thumbnail"] = encodeBase64(header.thumbnail);
    }
    return json;
}

Json screenToJson(const ScreenEffects::Saved& screen) {
    const render::Tone& tone = screen.tone;
    return {{"tone", {tone.red, tone.green, tone.blue, tone.gray}}, {"blur", screen.blur}, {"wave", screen.wave}};
}

ScreenEffects::Saved screenFromJson(const Json& object) {
    ScreenEffects::Saved screen;
    const Json& tone = need(object, "tone");
    if (!tone.is_array() || tone.size() != 4) {
        broken("поле «screen.tone» — не массив из 4 чисел");
    }
    const auto number = [](const Json& value, const char* name, double min, double max) {
        if (!value.is_number()) {
            broken(std::string("поле «") + name + "» — не число");
        }
        return static_cast<float>(std::clamp(value.get<double>(), min, max));
    };
    screen.tone = {number(tone[0], "screen.tone", -255.0, 255.0), number(tone[1], "screen.tone", -255.0, 255.0),
                   number(tone[2], "screen.tone", -255.0, 255.0), number(tone[3], "screen.tone", 0.0, 255.0)};
    constexpr auto kMax = static_cast<double>(data::kMaxScreenEffectStrength);
    screen.blur = number(need(object, "blur"), "screen.blur", 0.0, kMax);
    screen.wave = number(need(object, "wave"), "screen.wave", 0.0, kMax);
    return screen;
}

Json weatherToJson(const data::WeatherSetting& weather) {
    Json json = {{"kind", std::string(core::enumName(weather.kind))}, {"power", weather.power}};
    if (weather.kind == data::WeatherKind::Effect) {
        json["effect"] = weather.effect;
    }
    return json;
}

data::WeatherSetting weatherFromJson(const Json& object) {
    data::WeatherSetting weather;
    const std::string kind = stringOf(need(object, "kind"), "weather.kind");
    const std::optional<data::WeatherKind> parsed = core::enumFromName<data::WeatherKind>(kind);
    if (!parsed) {
        broken("поле «weather.kind»: неизвестная погода \"" + kind + "\"");
    }
    weather.kind = *parsed;
    weather.power = data::clampWeatherPower(intOf(need(object, "power"), "weather.power"));
    if (const auto effect = object.find("effect"); effect != object.end()) {
        weather.effect = intOf(*effect, "weather.effect");
    }
    return weather;
}

Json cameraToJson(const SavedCamera& camera) {
    Json json = Json::object();
    if (camera.target == data::kCameraStay) {
        json["target"] = "stay";
        json["x"] = camera.pointX;
        json["y"] = camera.pointY;
    } else if (camera.target > 0) {
        json["target"] = camera.target;
    }
    json["scrollX"] = camera.scrollX;
    json["scrollY"] = camera.scrollY;
    json["zoom"] = camera.zoom;
    return json;
}

SavedCamera cameraFromJson(const Json& object) {
    SavedCamera camera;
    const auto number = [&object](const char* key, const char* name, double min, double max, float fallback) {
        const auto value = object.find(key);
        if (value == object.end()) {
            return fallback;
        }
        if (!value->is_number()) {
            broken(std::string("поле «") + name + "» — не число");
        }
        return static_cast<float>(std::clamp(value->get<double>(), min, max));
    };
    if (const auto target = object.find("target"); target != object.end()) {
        if (target->is_string() && target->get_ref<const std::string&>() == "stay") {
            camera.target = data::kCameraStay;
            camera.pointX = number("x", "camera.x", -1.0e7, 1.0e7, 0.0f);
            camera.pointY = number("y", "camera.y", -1.0e7, 1.0e7, 0.0f);
        } else {
            camera.target = intOf(*target, "camera.target");
            if (camera.target <= 0) {
                broken("поле «camera.target» — не ID события и не \"stay\"");
            }
        }
    }
    camera.scrollX = number("scrollX", "camera.scrollX", -1.0e7, 1.0e7, 0.0f);
    camera.scrollY = number("scrollY", "camera.scrollY", -1.0e7, 1.0e7, 0.0f);
    camera.zoom = number("zoom", "camera.zoom", data::kMinCameraZoom, data::kMaxCameraZoom, 1.0f);
    return camera;
}

Json parallaxToJson(const SavedParallax& layers) {
    Json json = Json::array();
    for (const data::ParallaxLayer& layer : layers) {
        json.push_back(layer.image.empty() ? Json(nullptr) : data::toJson(layer));
    }
    return json;
}

SavedParallax parallaxFromJson(const Json& array) {
    if (!array.is_array() || array.size() > data::kMaxParallaxLayers) {
        broken("поле «parallax» — не массив до " + std::to_string(data::kMaxParallaxLayers) + " слоёв");
    }
    SavedParallax layers{};
    for (std::size_t i = 0; i < array.size(); ++i) {
        if (array[i].is_null()) {
            continue;
        }
        auto layer = data::fromJson<data::ParallaxLayer>(array[i], "parallax[" + std::to_string(i) + "]");
        if (!layer) {
            broken(layer.error);
        }
        layers[i] = std::move(*layer.value);
    }
    return layers;
}

SaveHeader headerFromJson(const Json& object) {
    SaveHeader header;
    header.mapName = stringOf(need(object, "mapName"), "mapName");
    header.playFrames = u64Of(need(object, "playFrames"), "playFrames");
    for (const Json& id : need(object, "party")) {
        header.party.push_back(intOf(id, "party"));
    }
    for (const Json& level : need(object, "levels")) {
        header.levels.push_back(intOf(level, "levels"));
    }
    header.savedAt = savedAtOf(need(object, "savedAt"));
    // С версии 4 (M13a). Повреждённая миниатюра не мешает загрузке: слот показывается с рамкой без картинки.
    if (const auto thumbnail = object.find("thumbnail"); thumbnail != object.end() && thumbnail->is_string()) {
        if (auto bytes = decodeBase64(thumbnail->get<std::string>())) {
            header.thumbnail = std::move(*bytes);
        }
    }
    return header;
}

void checkVersion(const Json& object) {
    const int version = intOf(need(object, "version"), "version");
    if (version > kSnapshotVersion) {
        broken("сохранение сделано более новой версией игры (формат " + std::to_string(version) + ")");
    }
}

} // namespace

namespace {

constexpr std::string_view kBase64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

} // namespace

std::string encodeBase64(std::span<const std::uint8_t> bytes) {
    std::string text;
    text.reserve((bytes.size() + 2) / 3 * 4);
    for (std::size_t i = 0; i < bytes.size(); i += 3) {
        const std::size_t left = bytes.size() - i;
        const std::uint32_t chunk = (static_cast<std::uint32_t>(bytes[i]) << 16U) |
                                    (left > 1 ? static_cast<std::uint32_t>(bytes[i + 1]) << 8U : 0U) |
                                    (left > 2 ? static_cast<std::uint32_t>(bytes[i + 2]) : 0U);
        text += kBase64[(chunk >> 18U) & 63U];
        text += kBase64[(chunk >> 12U) & 63U];
        text += left > 1 ? kBase64[(chunk >> 6U) & 63U] : '=';
        text += left > 2 ? kBase64[chunk & 63U] : '=';
    }
    return text;
}

std::optional<std::vector<std::uint8_t>> decodeBase64(std::string_view text) {
    if (text.size() % 4 != 0) {
        return std::nullopt;
    }
    std::vector<std::uint8_t> bytes;
    bytes.reserve(text.size() / 4 * 3);
    for (std::size_t i = 0; i < text.size(); i += 4) {
        std::uint32_t chunk = 0;
        int padding = 0;
        for (std::size_t k = 0; k < 4; ++k) {
            const char c = text[i + k];
            std::uint32_t value = 0;
            if (c == '=' && i + 4 == text.size() && k >= 2) {
                ++padding;
            } else if (const std::size_t found = kBase64.find(c); found != std::string_view::npos && padding == 0) {
                value = static_cast<std::uint32_t>(found);
            } else {
                return std::nullopt;
            }
            chunk = (chunk << 6U) | value;
        }
        bytes.push_back(static_cast<std::uint8_t>(chunk >> 16U));
        if (padding < 2) {
            bytes.push_back(static_cast<std::uint8_t>((chunk >> 8U) & 0xFFU));
        }
        if (padding < 1) {
            bytes.push_back(static_cast<std::uint8_t>(chunk & 0xFFU));
        }
    }
    return bytes;
}

std::uint32_t routeFingerprint(const data::MoveRoute& route) {
    // FNV-1a по числам маршрута, каждое — 4 байта от младшего: от порядка байтов платформы не зависит.
    std::uint32_t hash = 2166136261U;
    const auto mix = [&hash](std::uint32_t value) {
        for (int byte = 0; byte < 4; ++byte) {
            hash ^= (value >> (8 * byte)) & 0xFFU;
            hash *= 16777619U;
        }
    };
    mix(route.repeat ? 1U : 0U);
    mix(static_cast<std::uint32_t>(route.steps.size()));
    for (const data::RouteStep& step : route.steps) {
        mix(static_cast<std::uint32_t>(step.kind));
        // У шага и поворота — направление, у остальных — число; второе поле шага не используется и не входит.
        const bool directed = step.kind == data::RouteStepKind::Move || step.kind == data::RouteStepKind::Turn;
        mix(directed ? static_cast<std::uint32_t>(step.direction) : static_cast<std::uint32_t>(step.value));
    }
    return hash;
}

SaveHeader makeSaveHeader(const GameSnapshot& snapshot, std::string mapName, std::int64_t savedAt) {
    SaveHeader header;
    header.mapName = std::move(mapName);
    header.playFrames = snapshot.state.playFrames();
    header.party = snapshot.state.party();
    for (const int id : header.party) {
        const ActorState* actor = snapshot.state.actor(id);
        header.levels.push_back(actor != nullptr ? actor->level : 1);
    }
    header.savedAt = savedAt;
    return header;
}

std::vector<std::uint8_t> encodeSave(const SaveHeader& header, const GameSnapshot& snapshot) {
    Json events = Json::array();
    for (const SavedEvent& event : snapshot.events) {
        Json saved = {{"id", event.id},
                      {"x", event.x},
                      {"y", event.y},
                      {"direction", data::directionName(event.direction)},
                      {"routeDone", event.routeDone},
                      {"routeStep", event.routeStep},
                      {"routeWait", event.routeWait}};
        if (event.page) {
            saved["page"] = *event.page;
        }
        if (event.routeStepTicks) {
            saved["routeStepTicks"] = *event.routeStepTicks;
        }
        if (event.through) {
            saved["through"] = *event.through;
        }
        if (event.routeHash) {
            saved["routeHash"] = *event.routeHash;
        }
        if (event.routeThrough) {
            saved["routeThrough"] = *event.routeThrough;
        }
        if (event.light) {
            saved["light"] = data::toJson(*event.light);
        }
        if (event.material) {
            saved["material"] = materialToJson(event.material->shader, event.material->paramsJson);
        }
        events.push_back(std::move(saved));
    }
    Json plugins;
    try {
        plugins = Json::parse(snapshot.pluginData);
    } catch (const Json::exception&) {
        RCCFRG_LOG_WARN("save", "Данные плагинов — не JSON, сохраняются пустыми");
        plugins = Json::object();
    }
    // Тело — сразу документом, без копий: список событий на большой карте — тысячи объектов.
    Json body = Json::object();
    body["version"] = kSnapshotVersion;
    body["state"] = stateToJson(snapshot.state);
    body["map"] = snapshot.mapId;
    body["x"] = snapshot.x;
    body["y"] = snapshot.y;
    body["direction"] = data::directionName(snapshot.direction);
    body["events"] = std::move(events);
    audioToJson(snapshot.audio, body);
    body["plugins"] = std::move(plugins);
    body["screen"] = screenToJson(snapshot.screen);
    if (!snapshot.weather.none()) {
        body["weather"] = weatherToJson(snapshot.weather);
    }
    if (snapshot.camera != SavedCamera{}) {
        body["camera"] = cameraToJson(snapshot.camera);
    }
    if (snapshot.parallax) {
        body["parallax"] = parallaxToJson(*snapshot.parallax);
    }
    if (snapshot.heroLight) {
        body["heroLight"] = data::toJson(*snapshot.heroLight);
    }
    if (!snapshot.shaders.empty()) {
        Json filters = Json::array();
        for (const PluginShaders::SavedFilter& filter : snapshot.shaders) {
            filters.push_back(materialToJson(filter.shader, filter.paramsJson));
        }
        body["shaders"] = std::move(filters);
    }
    if (snapshot.heroMaterial) {
        body["heroMaterial"] = materialToJson(snapshot.heroMaterial->shader, snapshot.heroMaterial->paramsJson);
    }
    if (snapshot.random || snapshot.pluginRandom) {
        Json random = Json::object();
        if (snapshot.random) {
            random["walk"] = core::formatRandomState(snapshot.random->walk);
            random["encounter"] = core::formatRandomState(snapshot.random->encounter);
            random["encounterSteps"] = snapshot.random->encounterSteps;
        }
        if (snapshot.pluginRandom) {
            random["plugins"] = core::formatRandomState(*snapshot.pluginRandom);
        }
        body["random"] = std::move(random);
    }
    return data::encodeSaveDocuments(headerToJson(header), body);
}

data::LoadResult<LoadedSave> decodeSave(std::span<const std::uint8_t> bytes, std::string_view sourceName) {
    using Result = data::LoadResult<LoadedSave>;
    auto container = data::decodeSaveFile(bytes, sourceName);
    if (!container) {
        return Result::failure(container.error);
    }
    try {
        const Json header = Json::parse(container.value->header);
        const Json body = Json::parse(container.value->body);
        checkVersion(header);
        checkVersion(body);
        LoadedSave loaded;
        loaded.header = headerFromJson(header);
        GameSnapshot& snapshot = loaded.snapshot;
        snapshot.state = stateFromJson(need(body, "state"), snapshot.legacyEquipment);
        snapshot.mapId = stringOf(need(body, "map"), "map");
        snapshot.x = intOf(need(body, "x"), "x");
        snapshot.y = intOf(need(body, "y"), "y");
        snapshot.direction = directionOf(need(body, "direction"));
        for (const Json& event : need(body, "events")) {
            SavedEvent& saved = snapshot.events.emplace_back();
            saved.id = intOf(need(event, "id"), "events.id");
            saved.x = intOf(need(event, "x"), "events.x");
            saved.y = intOf(need(event, "y"), "events.y");
            saved.direction = directionOf(need(event, "direction"));
            // С версии 3 (M7a); в старых сохранениях маршрут страницы не пройден и идёт с первого шага.
            if (const auto routeDone = event.find("routeDone"); routeDone != event.end()) {
                saved.routeDone = boolOf(*routeDone, "events.routeDone");
            }
            if (const auto routeStep = event.find("routeStep"); routeStep != event.end()) {
                saved.routeStep = intOf(*routeStep, "events.routeStep");
                if (saved.routeStep < 0) {
                    broken("поле «events.routeStep» — отрицательное");
                }
            }
            if (const auto routeWait = event.find("routeWait"); routeWait != event.end()) {
                saved.routeWait = intOf(*routeWait, "events.routeWait");
                if (saved.routeWait < 0) {
                    broken("поле «events.routeWait» — отрицательное");
                }
            }
            if (const auto page = event.find("page"); page != event.end()) {
                saved.page = intOf(*page, "events.page");
                if (*saved.page < -1) {
                    broken("поле «events.page» — меньше -1");
                }
            }
            if (const auto stepTicks = event.find("routeStepTicks"); stepTicks != event.end()) {
                saved.routeStepTicks = intOf(*stepTicks, "events.routeStepTicks");
                if (*saved.routeStepTicks <= 0) {
                    broken("поле «events.routeStepTicks» — не больше нуля");
                }
            }
            if (const auto through = event.find("through"); through != event.end()) {
                saved.through = boolOf(*through, "events.through");
            }
            if (const auto hash = event.find("routeHash"); hash != event.end()) {
                const std::uint64_t value = u64Of(*hash, "events.routeHash");
                if (value > std::numeric_limits<std::uint32_t>::max()) {
                    broken("поле «events.routeHash» — больше 4294967295");
                }
                saved.routeHash = static_cast<std::uint32_t>(value);
            }
            if (const auto through = event.find("routeThrough"); through != event.end()) {
                saved.routeThrough = boolOf(*through, "events.routeThrough");
            }
            // Свет из команды «Свет» (M13d).
            if (const auto light = event.find("light"); light != event.end()) {
                saved.light = lightFromJson(*light, "events.light");
            }
            // Материал плагина (M13e).
            if (const auto material = event.find("material"); material != event.end()) {
                saved.material = materialFromJson(*material, "events.material");
            }
        }
        audioFromJson(body, snapshot.audio);
        snapshot.pluginData = need(body, "plugins").dump();
        // С версии 4 (M13a); в старых сохранениях тон нейтральный, эффектов нет.
        if (const auto screen = body.find("screen"); screen != body.end()) {
            snapshot.screen = screenFromJson(*screen);
        }
        // Погода (M13b) — тоже в версии 4; нет поля — без погоды.
        if (const auto weather = body.find("weather"); weather != body.end()) {
            snapshot.weather = weatherFromJson(*weather);
        }
        // Камера и параллакс (M13c) — тоже в версии 4; нет поля — как у карты.
        if (const auto camera = body.find("camera"); camera != body.end()) {
            if (!camera->is_object()) {
                broken("поле «camera» — не объект");
            }
            snapshot.camera = cameraFromJson(*camera);
        }
        if (const auto parallax = body.find("parallax"); parallax != body.end()) {
            snapshot.parallax = parallaxFromJson(*parallax);
        }
        // Фонарь героя (M13d).
        if (const auto light = body.find("heroLight"); light != body.end()) {
            snapshot.heroLight = lightFromJson(*light, "heroLight");
        }
        // Фильтры и материал героя плагинов (M13e).
        if (const auto shaders = body.find("shaders"); shaders != body.end()) {
            if (!shaders->is_array()) {
                broken("поле «shaders» — не массив");
            }
            for (const Json& filter : *shaders) {
                data::MaterialSetting setting = materialFromJson(filter, "shaders");
                snapshot.shaders.push_back({std::move(setting.shader), std::move(setting.paramsJson)});
            }
        }
        if (const auto material = body.find("heroMaterial"); material != body.end()) {
            snapshot.heroMaterial = materialFromJson(*material, "heroMaterial");
        }
        // Генераторы случайных чисел (M16c).
        if (const auto random = body.find("random"); random != body.end()) {
            if (!random->is_object()) {
                broken("поле «random» — не объект");
            }
            const auto state = [&random](const char* key) -> std::optional<core::RandomState> {
                const auto it = random->find(key);
                if (it == random->end()) {
                    return std::nullopt;
                }
                const std::string path = std::string("random.") + key;
                std::optional<core::RandomState> parsed = core::parseRandomState(stringOf(*it, path.c_str()));
                if (!parsed) {
                    broken("поле «" + path + "» — не 32 шестнадцатеричные цифры");
                }
                return parsed;
            };
            const std::optional<core::RandomState> walk = state("walk");
            const std::optional<core::RandomState> encounter = state("encounter");
            if (walk && encounter) {
                SavedRandom saved{*walk, *encounter, -1};
                if (const auto steps = random->find("encounterSteps"); steps != random->end()) {
                    saved.encounterSteps = intOf(*steps, "random.encounterSteps");
                    if (saved.encounterSteps < -1) {
                        broken("поле «random.encounterSteps» — меньше -1");
                    }
                }
                snapshot.random = saved;
            } else if (walk || encounter) {
                broken("в поле «random» нужны и «walk», и «encounter»");
            }
            snapshot.pluginRandom = state("plugins");
        }
        return Result::success(std::move(loaded));
    } catch (const SnapshotError& error) {
        return Result::failure(std::string(sourceName) + ": снимок повреждён: " + error.message);
    } catch (const Json::exception& error) {
        return Result::failure(std::string(sourceName) + ": снимок повреждён: " + error.what());
    }
}

data::LoadResult<SaveHeader> decodeSaveHeader(std::span<const std::uint8_t> bytes, std::string_view sourceName) {
    using Result = data::LoadResult<SaveHeader>;
    auto container = data::decodeSaveFile(bytes, sourceName, false);
    if (!container) {
        return Result::failure(container.error);
    }
    try {
        const Json header = Json::parse(container.value->header);
        checkVersion(header);
        return Result::success(headerFromJson(header));
    } catch (const SnapshotError& error) {
        return Result::failure(std::string(sourceName) + ": заголовок повреждён: " + error.message);
    } catch (const Json::exception& error) {
        return Result::failure(std::string(sourceName) + ": заголовок повреждён: " + error.what());
    }
}

SaveStore::SaveStore(std::string directory, int slots) : m_directory(std::move(directory)), m_slots(slots) {
    if (!m_directory.empty() && !m_directory.ends_with('/') && !m_directory.ends_with('\\')) {
        m_directory += '/';
    }
}

std::string SaveStore::path(int slot) const {
    if (slot == kAutosave) {
        return m_directory + "auto.rccsave";
    }
    char name[32];
    std::snprintf(name, sizeof(name), "slot%02d.rccsave", slot);
    return m_directory + name;
}

bool SaveStore::exists(int slot) const {
    return core::fileModifiedTime(path(slot)).has_value() || core::fileModifiedTime(path(slot) + ".bak").has_value();
}

bool SaveStore::write(int slot, std::span<const std::uint8_t> bytes) {
    if (bytes.empty() || slot < 0 || slot > m_slots) {
        return false;
    }
    core::createDirectories(m_directory);
    if (!core::writeFileAtomic(path(slot), bytes, true)) {
        return false;
    }
    RCCFRG_LOG_INFO("save", "Сохранено: слот %d (%zu байт)", slot, bytes.size());
    // Событие GameSaved ставит ход игры в главном потоке, на шаге сохранения (M16c): автосохранение пишет фоновая
    // задача, и её запись приходится на разные шаги на разных машинах.
    return true;
}

bool SaveStore::write(int slot, const SaveHeader& header, const GameSnapshot& snapshot) {
    return write(slot, encodeSave(header, snapshot));
}

data::LoadResult<LoadedSave> SaveStore::read(int slot) const {
    using Result = data::LoadResult<LoadedSave>;
    const std::string main = path(slot);
    std::string error;
    for (const std::string& candidate : {main, main + ".bak"}) {
        if (!core::fileModifiedTime(candidate)) {
            continue;
        }
        const auto bytes = core::readFile(candidate);
        if (!bytes) {
            continue;
        }
        auto loaded = decodeSave(*bytes, candidate);
        if (loaded) {
            if (candidate != main) {
                RCCFRG_LOG_WARN("save", "Слот %d повреждён — загружена резервная копия: %s", slot, error.c_str());
            }
            return loaded;
        }
        error = loaded.error;
    }
    return Result::failure(error.empty() ? "Слот " + std::to_string(slot) + " пуст" : error);
}

std::optional<SaveHeader> SaveStore::header(int slot) const {
    const std::string main = path(slot);
    for (const std::string& candidate : {main, main + ".bak"}) {
        if (!core::fileModifiedTime(candidate)) {
            continue;
        }
        const auto bytes = core::readFile(candidate);
        if (!bytes) {
            continue;
        }
        auto header = decodeSaveHeader(*bytes, candidate);
        if (header) {
            return std::move(header.value);
        }
        RCCFRG_LOG_WARN("save", "%s", header.error.c_str());
    }
    return std::nullopt;
}

std::optional<int> SaveStore::latest() const {
    std::optional<int> best;
    std::int64_t bestTime = 0;
    for (int slot = 0; slot <= m_slots; ++slot) {
        const auto time = core::fileModifiedTime(path(slot));
        if (time && (!best || *time > bestTime)) {
            best = slot;
            bestTime = *time;
        }
    }
    return best;
}

std::string formatPlayTime(std::uint64_t frames) {
    const std::uint64_t seconds = frames / 60;
    char text[32];
    std::snprintf(text, sizeof(text), "%llu:%02llu:%02llu", static_cast<unsigned long long>(seconds / 3600),
                  static_cast<unsigned long long>(seconds / 60 % 60), static_cast<unsigned long long>(seconds % 60));
    return text;
}

} // namespace rccfrg::gameplay
