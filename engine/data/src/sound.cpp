#include <rccfrg/data/sound.hpp>

#include <rccfrg/core/message.hpp>

#include <algorithm>
#include <array>

namespace rccfrg::data {

namespace {

EffectPresetDef preset(std::string id) {
    EffectPresetDef def;
    def.id = std::move(id);
    return def;
}

// Стандартные пресеты (шаг M15c): подобраны на слух на музыке и шагах демо.
std::array<EffectPresetDef, 6> makeDefaults() {
    EffectPresetDef room = preset("room"); // небольшая комната: короткий хвост
    room.reverbSize = 35;
    room.reverbDamping = 60;
    room.reverbWidth = 80;
    room.reverbLevel = 35;

    EffectPresetDef hall = preset("hall"); // зал: раннее отражение и длинный хвост
    hall.echoDelay = 70;
    hall.echoFeedback = 15;
    hall.echoLevel = 15;
    hall.reverbSize = 80;
    hall.reverbDamping = 35;
    hall.reverbLevel = 50;
    hall.dry = 90;

    EffectPresetDef cave = preset("cave"); // пещера: эхо от стен и большой гулкий хвост
    cave.lowpass = 9000;
    cave.echoDelay = 320;
    cave.echoFeedback = 35;
    cave.echoLevel = 40;
    cave.reverbSize = 88;
    cave.reverbDamping = 45;
    cave.reverbLevel = 55;
    cave.dry = 85;

    EffectPresetDef underwater = preset("underwater"); // под водой: глухо, низы чуть громче
    underwater.lowpass = 600;
    underwater.eqFrequency = 300;
    underwater.eqGain = 4.0;
    underwater.eqQ = 0.7;
    underwater.reverbSize = 50;
    underwater.reverbDamping = 90;
    underwater.reverbLevel = 25;

    EffectPresetDef radio = preset("radio"); // радио: узкая полоса и выпяченная середина
    radio.highpass = 500;
    radio.lowpass = 3500;
    radio.eqFrequency = 1800;
    radio.eqGain = 6.0;
    radio.eqQ = 1.2;

    EffectPresetDef distance = preset("distance"); // даль: тише, глуше и больше отражений
    distance.lowpass = 2500;
    distance.reverbSize = 60;
    distance.reverbDamping = 60;
    distance.reverbLevel = 30;
    distance.dry = 50;

    return {room, hall, cave, underwater, radio, distance};
}

} // namespace

std::span<const EffectPresetDef> defaultEffectPresets() noexcept {
    static const std::array<EffectPresetDef, 6> defaults = makeDefaults();
    return defaults;
}

const EffectPresetDef* defaultEffectPreset(std::string_view id) noexcept {
    const std::span<const EffectPresetDef> defaults = defaultEffectPresets();
    const auto it =
        std::find_if(defaults.begin(), defaults.end(), [&](const EffectPresetDef& def) { return def.id == id; });
    return it != defaults.end() ? &*it : nullptr;
}

bool validEffectPresetId(std::string_view id) noexcept {
    return !id.empty() && std::all_of(id.begin(), id.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_';
    });
}

std::string rccfrgValidate(const EffectPresetDef& preset) {
    if (!validEffectPresetId(preset.id)) {
        return core::msg("system.effectId", "ID пресета эффектов — латинские буквы, цифры, «-» и «_»");
    }
    return {};
}

} // namespace rccfrg::data
