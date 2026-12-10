#include <rccfrg/editor/map_documents.hpp>

#include <rccfrg/core/reflect.hpp>
#include <rccfrg/data/map.hpp>
#include <rccfrg/editor/json_utils.hpp>
#include <rccfrg/editor/tile_ops.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string_view>
#include <utility>

namespace rccfrg::editor {

namespace {

JsonDocument numbers(const std::vector<int>& values) {
    JsonDocument array = JsonDocument::array();
    for (const int value : values) {
        array.push_back(value);
    }
    return array;
}

JsonDocument* findEntry(JsonDocument& index, const std::string& id) {
    if (!index.contains("maps")) {
        return nullptr;
    }
    for (JsonDocument& entry : index["maps"]) {
        if (stringOr(entry, "id") == id) {
            return &entry;
        }
    }
    return nullptr;
}

// Первый ID карты map001, map002…, которого нет в дереве (ни ID записи, ни файла) и файл которого свободен
// (taken(имя файла) — false).
template <typename Taken> std::string freeMapId(const JsonDocument& index, const Taken& taken) {
    for (int n = 1;; ++n) {
        char id[32];
        std::snprintf(id, sizeof(id), "map%03d", n);
        const std::string file = std::string(id) + ".json";
        bool used = false;
        if (index.contains("maps")) {
            for (const JsonDocument& entry : index["maps"]) {
                used = used || stringOr(entry, "id") == id || stringOr(entry, "file") == file;
            }
        }
        if (!used && !taken(file)) {
            return id;
        }
    }
}

} // namespace

JsonDocument newMapDocument(const std::string& id, const std::string& name, int width, int height,
                            const std::vector<std::string>& tilemaps, const SlotLists& slots, int fillTile) {
    const auto cells = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
    JsonDocument map = JsonDocument::object();
    map["format"] = "rccfrg.map";
    map["version"] = data::kMapFormatVersion;
    map["id"] = id;
    map["name"] = name;
    map["width"] = width;
    map["height"] = height;
    JsonDocument tilemapList = JsonDocument::array();
    for (const std::string& tilemap : tilemaps) {
        tilemapList.push_back(tilemap);
    }
    map["tilemaps"] = std::move(tilemapList);
    JsonDocument ground = JsonDocument::object();
    ground["name"] = "ground";
    ground["tiles"] = numbers(std::vector<int>(cells, fillTile));
    JsonDocument decor = JsonDocument::object();
    decor["name"] = "decor";
    decor["tiles"] = numbers(std::vector<int>(cells, data::kNoTile));
    map["layers"] = JsonDocument::array({ground, decor});
    setLayerSlots(map, 0, slots);
    setLayerSlots(map, 1, slots);
    map["events"] = JsonDocument::array();
    return map;
}

data::WeatherSetting mapWeather(const JsonDocument& map) {
    data::WeatherSetting weather;
    const auto object = map.find("weather");
    if (object == map.end() || !object->is_object()) {
        return weather;
    }
    const std::optional<data::WeatherKind> kind = core::enumFromName<data::WeatherKind>(stringOr(*object, "kind"));
    if (!kind) {
        return weather;
    }
    weather.kind = *kind;
    weather.power = data::clampWeatherPower(intOr(*object, "power", data::kDefaultWeatherPower));
    weather.effect = weather.kind == data::WeatherKind::Effect ? intOr(*object, "effect", 0) : 0;
    return weather;
}

namespace {

// Поля вида карты в порядке окна «Свойства карты»: новый ключ встаёт после последнего из предшествующих ему, что есть
// в файле (иначе — в конец).
constexpr const char* kLookKeys[] = {"tilemaps", "music", "ambience", "acoustics", "battleBackground",
                                     "weather",  "loop",  "parallax", "lighting"};

// Записать поле вида key (null — убрать поле); версия карты — не ниже 4. false — значение то же.
bool setLookField(JsonDocument& map, const char* key, JsonDocument value) {
    const bool had = map.contains(key);
    if (value.is_null()) {
        if (!had) {
            return false;
        }
        map.erase(key);
        return true;
    }
    if (had && map[key] == value) {
        return false;
    }
    if (intOr(map, "version", 0) < data::kMapFormatVersion) {
        map["version"] = data::kMapFormatVersion;
    }
    if (had) {
        map[key] = std::move(value);
        return true;
    }
    std::string after;
    for (const char* look : kLookKeys) {
        if (std::string_view(look) == key) {
            break;
        }
        if (map.contains(look)) {
            after = look;
        }
    }
    if (after.empty()) {
        map[key] = std::move(value);
        return true;
    }
    JsonDocument ordered = JsonDocument::object();
    for (auto it = map.begin(); it != map.end(); ++it) {
        ordered[it.key()] = std::move(it.value());
        if (it.key() == after) {
            ordered[key] = value;
        }
    }
    map = std::move(ordered);
    return true;
}

} // namespace

bool setMapWeather(JsonDocument& map, const data::WeatherSetting& weather) {
    if (weather.none()) {
        return setLookField(map, "weather", nullptr);
    }
    JsonDocument object = JsonDocument::object();
    object["kind"] = std::string(core::enumName(weather.kind));
    object["power"] = data::clampWeatherPower(weather.power);
    if (weather.kind == data::WeatherKind::Effect) {
        object["effect"] = weather.effect;
    }
    return setLookField(map, "weather", std::move(object));
}

std::optional<std::vector<data::SoundSetting>> mapAmbience(const JsonDocument& map) {
    const JsonDocument* list = fieldOf(map, "ambience");
    if (list == nullptr || !list->is_array()) {
        return std::nullopt;
    }
    std::vector<data::SoundSetting> tracks;
    for (const JsonDocument& track : *list) {
        if (!track.is_object() || stringOr(track, "file").empty()) {
            continue;
        }
        tracks.push_back({stringOr(track, "file"), std::clamp(intOr(track, "volume", 100), 0, 100),
                          std::clamp(intOr(track, "pitch", 100), data::kMinSoundPitch, data::kMaxSoundPitch),
                          std::clamp(intOr(track, "pan", 0), data::kMinSoundPan, data::kMaxSoundPan)});
    }
    return tracks;
}

bool setMapAmbience(JsonDocument& map, const std::optional<std::vector<data::SoundSetting>>& tracks) {
    if (!tracks) {
        return setLookField(map, "ambience", nullptr);
    }
    JsonDocument list = JsonDocument::array();
    for (const data::SoundSetting& track : *tracks) {
        JsonDocument object = JsonDocument::object();
        object["file"] = track.file;
        object["volume"] = track.volume;
        if (track.pitch != 100) {
            object["pitch"] = track.pitch;
        }
        if (track.pan != 0) {
            object["pan"] = track.pan;
        }
        list.push_back(std::move(object));
    }
    return setLookField(map, "ambience", std::move(list));
}

data::AcousticsDef acousticsFromJson(const JsonDocument& object) {
    data::AcousticsDef acoustics;
    acoustics.preset = stringOr(object, "preset");
    acoustics.share = std::clamp(intOr(object, "share", 100), 0, 100);
    acoustics.music = boolOr(object, "music", true);
    acoustics.ambience = boolOr(object, "ambience", true);
    acoustics.world = boolOr(object, "world", true);
    return acoustics;
}

JsonDocument acousticsToJson(const data::AcousticsDef& acoustics) {
    JsonDocument object = JsonDocument::object();
    object["preset"] = acoustics.preset;
    if (acoustics.share != 100) {
        object["share"] = std::clamp(acoustics.share, 0, 100);
    }
    const std::pair<const char*, bool> buses[] = {
        {"music", acoustics.music}, {"ambience", acoustics.ambience}, {"world", acoustics.world}};
    for (const auto& [key, on] : buses) {
        if (!on) {
            object[key] = false;
        }
    }
    return object;
}

std::optional<data::AcousticsDef> mapAcoustics(const JsonDocument& map) {
    const JsonDocument* object = fieldOf(map, "acoustics");
    if (object == nullptr || !object->is_object()) {
        return std::nullopt;
    }
    return acousticsFromJson(*object);
}

bool setMapAcoustics(JsonDocument& map, const std::optional<data::AcousticsDef>& acoustics) {
    if (!acoustics) {
        return setLookField(map, "acoustics", nullptr);
    }
    return setLookField(map, "acoustics", acousticsToJson(*acoustics));
}

data::MapLoop mapLoop(const JsonDocument& map) {
    return core::enumFromName<data::MapLoop>(stringOr(map, "loop", "none")).value_or(data::MapLoop::None);
}

bool setMapLoop(JsonDocument& map, data::MapLoop loop) {
    return setLookField(map, "loop",
                        loop == data::MapLoop::None ? JsonDocument() : JsonDocument(std::string(core::enumName(loop))));
}

bool setMapParallax(JsonDocument& map, JsonDocument layers) {
    if (!layers.is_array() || layers.empty()) {
        return setLookField(map, "parallax", nullptr);
    }
    return setLookField(map, "parallax", std::move(layers));
}

data::MapLightingDef mapLighting(const JsonDocument& map) {
    data::MapLightingDef lighting;
    const auto object = map.find("lighting");
    if (object == map.end() || !object->is_object()) {
        return lighting;
    }
    lighting.mode =
        core::enumFromName<data::LightingMode>(stringOr(*object, "mode", "none")).value_or(data::LightingMode::None);
    lighting.ambient = stringOr(*object, "ambient", lighting.ambient);
    if (const auto shadow = object->find("shadow"); shadow != object->end() && shadow->is_number()) {
        lighting.shadow = std::clamp(shadow->get<double>(), 0.0, 1.0);
    }
    return lighting;
}

bool setMapLighting(JsonDocument& map, const data::MapLightingDef& lighting) {
    if (lighting.mode == data::LightingMode::None) {
        return setLookField(map, "lighting", nullptr);
    }
    JsonDocument object = JsonDocument::object();
    object["mode"] = std::string(core::enumName(lighting.mode));
    if (lighting.mode == data::LightingMode::Indoor) {
        object["ambient"] = lighting.ambient;
        // Сила — с шагом поля (0.01), как пишет её инспектор.
        object["shadow"] = std::round(std::clamp(lighting.shadow, 0.0, 1.0) * 100.0) / 100.0;
    }
    return setLookField(map, "lighting", std::move(object));
}

bool upgradeMapDocument(JsonDocument& map) {
    const int version = intOr(map, "version", 0);
    if (!map.is_object() || version < data::kMapTilemapsVersion || version >= data::kMapFormatVersion) {
        return false;
    }
    const auto layers = map.find("layers");
    if (layers != map.end() && layers->is_array()) {
        for (JsonDocument& layer : *layers) {
            if (!layer.is_object()) {
                continue;
            }
            layer.erase("shadow"); // тень слоя версии 4 — теперь тенетайлы
            const auto tiles = layer.find("tiles");
            if (tiles == layer.end() || !tiles->is_array()) {
                continue;
            }
            for (JsonDocument& value : *tiles) {
                if (value.is_number_integer()) {
                    value = data::upgradeCellCode(value.get<int>(), version);
                }
            }
        }
    }
    map["version"] = data::kMapFormatVersion;
    return true;
}

int resizeMapDocument(JsonDocument& map, int width, int height) {
    const int oldWidth = intOr(map, "width", 0);
    const int oldHeight = intOr(map, "height", 0);
    if (map.contains("layers")) {
        for (std::size_t layer = 0; layer < map["layers"].size(); ++layer) {
            const std::vector<int> cells = mapCells(map, static_cast<int>(layer));
            map["layers"][layer]["tiles"] =
                numbers(resizeCells(cells, oldWidth, oldHeight, width, height, data::kNoTile));
        }
    }
    if (map.contains("regions")) {
        map["regions"] = numbers(resizeCells(mapCells(map, kRegionsLayer), oldWidth, oldHeight, width, height, 0));
    }
    map["width"] = width;
    map["height"] = height;
    int moved = 0;
    if (map.contains("events")) {
        for (JsonDocument& event : map["events"]) {
            const int x = intOr(event, "x", 0);
            const int y = intOr(event, "y", 0);
            const int nx = std::clamp(x, 0, width - 1);
            const int ny = std::clamp(y, 0, height - 1);
            if (nx != x || ny != y) {
                event["x"] = nx;
                event["y"] = ny;
                ++moved;
            }
        }
    }
    return moved;
}

std::vector<int> mapCells(const JsonDocument& map, int layer) {
    const auto count = static_cast<std::size_t>(std::max(0, intOr(map, "width", 0))) *
                       static_cast<std::size_t>(std::max(0, intOr(map, "height", 0)));
    const JsonDocument* source = nullptr;
    if (layer == kRegionsLayer) {
        if (map.contains("regions")) {
            source = &map["regions"];
        }
    } else if (map.contains("layers") && static_cast<std::size_t>(layer) < map["layers"].size()) {
        const JsonDocument& entry = map["layers"][static_cast<std::size_t>(layer)];
        if (entry.contains("tiles")) {
            source = &entry["tiles"];
        }
    }
    std::vector<int> cells(count, layer == kRegionsLayer ? 0 : data::kNoTile);
    if (source != nullptr && source->is_array()) {
        for (std::size_t i = 0; i < std::min(count, source->size()); ++i) {
            if ((*source)[i].is_number_integer()) {
                cells[i] = (*source)[i].get<int>();
            }
        }
    }
    return cells;
}

void writeMapCells(JsonDocument& map, int layer, const std::vector<int>& cells, int x, int y, int w, int h) {
    const int width = intOr(map, "width", 0);
    const int height = intOr(map, "height", 0);
    if (width <= 0 || height <= 0 ||
        cells.size() != static_cast<std::size_t>(width) * static_cast<std::size_t>(height)) {
        return; // клетки — от карты другого размера: записать их значило бы испортить слой
    }
    JsonDocument* target = nullptr;
    if (layer == kRegionsLayer) {
        if (!map.contains("regions") || map["regions"].size() != cells.size()) {
            // Место поля в файле задаёт запись карты (JsonStyle::Map) — после слоёв.
            map["regions"] = numbers(std::vector<int>(cells.size(), 0));
        }
        target = &map["regions"];
    } else {
        target = &map["layers"][static_cast<std::size_t>(layer)]["tiles"];
    }
    if (target->size() != cells.size()) {
        *target = numbers(cells);
        return;
    }
    for (int cy = std::max(0, y); cy < std::min(height, y + h); ++cy) {
        for (int cx = std::max(0, x); cx < std::min(width, x + w); ++cx) {
            const std::size_t i =
                static_cast<std::size_t>(cy) * static_cast<std::size_t>(width) + static_cast<std::size_t>(cx);
            (*target)[i] = cells[i];
        }
    }
}

std::string uniqueLayerName(const JsonDocument& map, const std::string& base) {
    const auto exists = [&map](const std::string& name) {
        if (!map.contains("layers")) {
            return false;
        }
        for (const JsonDocument& layer : map["layers"]) {
            if (stringOr(layer, "name") == name) {
                return true;
            }
        }
        return false;
    };
    if (!exists(base)) {
        return base;
    }
    for (int n = 2;; ++n) {
        const std::string name = base + " " + std::to_string(n);
        if (!exists(name)) {
            return name;
        }
    }
}

void addMapLayer(JsonDocument& map, const std::string& name, const SlotLists& slots) {
    const auto count = static_cast<std::size_t>(std::max(0, intOr(map, "width", 0))) *
                       static_cast<std::size_t>(std::max(0, intOr(map, "height", 0)));
    JsonDocument layer = JsonDocument::object();
    layer["name"] = name;
    layer["tiles"] = numbers(std::vector<int>(count, data::kNoTile));
    map["layers"].push_back(std::move(layer));
    setLayerSlots(map, static_cast<int>(map["layers"].size()) - 1, slots);
}

void removeMapLayer(JsonDocument& map, int layer) {
    if (map.contains("layers") && layer >= 0 && static_cast<std::size_t>(layer) < map["layers"].size() &&
        map["layers"].size() > 1) {
        map["layers"].erase(static_cast<std::size_t>(layer));
    }
}

void moveMapLayer(JsonDocument& map, int layer, int delta) {
    if (!map.contains("layers")) {
        return;
    }
    JsonDocument& layers = map["layers"];
    const int target = layer + delta;
    if (layer < 0 || target < 0 || static_cast<std::size_t>(layer) >= layers.size() ||
        static_cast<std::size_t>(target) >= layers.size()) {
        return;
    }
    std::swap(layers[static_cast<std::size_t>(layer)], layers[static_cast<std::size_t>(target)]);
}

std::string uniqueMapId(const JsonDocument& index) {
    return freeMapId(index, [](const std::string&) { return false; });
}

std::string uniqueMapId(const JsonDocument& index, EditorProject& project) {
    return freeMapId(index, [&](const std::string& file) { return project.exists(std::string(kMapsDir) + file); });
}

void addMapEntry(JsonDocument& index, const std::string& id, const std::string& file, const std::string& parent) {
    JsonDocument entry = JsonDocument::object();
    entry["id"] = id;
    entry["file"] = file;
    if (!parent.empty()) {
        entry["parent"] = parent;
    }
    index["maps"].push_back(std::move(entry));
}

std::string removeMapEntry(JsonDocument& index, const std::string& id) {
    if (!index.contains("maps")) {
        return {};
    }
    JsonDocument& maps = index["maps"];
    const std::string parent = mapParent(index, id);
    std::string file;
    for (std::size_t i = 0; i < maps.size(); ++i) {
        if (stringOr(maps[i], "id") == id) {
            file = stringOr(maps[i], "file");
            maps.erase(i);
            break;
        }
    }
    for (JsonDocument& entry : maps) {
        if (stringOr(entry, "parent") == id) {
            if (parent.empty()) {
                entry.erase("parent");
            } else {
                entry["parent"] = parent;
            }
        }
    }
    return file;
}

std::string mapParent(const JsonDocument& index, const std::string& id) {
    if (!index.contains("maps")) {
        return {};
    }
    for (const JsonDocument& entry : index["maps"]) {
        if (stringOr(entry, "id") == id) {
            return stringOr(entry, "parent");
        }
    }
    return {};
}

bool setMapParent(JsonDocument& index, const std::string& id, const std::string& parent) {
    // Новый родитель не должен быть самой картой или её потомком (счётчик — защита от цикла в файле).
    std::size_t guard = index.contains("maps") ? index["maps"].size() + 1 : 1;
    for (std::string current = parent; !current.empty() && guard > 0; current = mapParent(index, current), --guard) {
        if (current == id) {
            return false;
        }
    }
    JsonDocument* entry = findEntry(index, id);
    if (entry == nullptr) {
        return false;
    }
    if (parent.empty()) {
        entry->erase("parent");
    } else {
        (*entry)["parent"] = parent;
    }
    return true;
}

} // namespace rccfrg::editor
