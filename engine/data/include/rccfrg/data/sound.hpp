#pragma once

// Звук с громкостью, высотой и панорамой (шаг M15a, решение 5 плана M15): фон карты по умолчанию и команды звука.
//
//   { "file": "assets/audio/ambience/birds.ogg", "volume": 80, "pitch": 100, "pan": -30 }
//
// Громкость — проценты 0–100, высота — 50–150 % (у музыки и фона меняет и скорость, как в MZ), панорама — −100
// (слева) … 100 (справа). Поля, кроме "file", необязательные.

#include <rccfrg/core/reflect.hpp>

#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace rccfrg::data {

inline constexpr int kMinSoundPitch = 50;
inline constexpr int kMaxSoundPitch = 150;
inline constexpr int kMinSoundPan = -100;
inline constexpr int kMaxSoundPan = 100;
// Дорожек фона сразу (решение 3 плана M15) — как audio::kAmbienceTracks.
inline constexpr int kAmbienceTracks = 4;

struct SoundSetting {
    std::string file; // путь от корня проекта; пусто — тишина
    int volume = 100;
    int pitch = 100;
    int pan = 0;

    friend bool operator==(const SoundSetting&, const SoundSetting&) = default;
};
RCCFRG_REFLECT(SoundSetting, RCCFRG_FIELD(file), RCCFRG_FIELD(volume, core::range(0, 100)),
               RCCFRG_FIELD(pitch, core::range(kMinSoundPitch, kMaxSoundPitch), core::absent(100)),
               RCCFRG_FIELD(pan, core::range(kMinSoundPan, kMaxSoundPan), core::absent(0)))

// Эффекты звука (шаг M15c, решение 9 плана M15). Пресет — набор узлов цепочки шины (audio/effects.hpp) с параметрами:
//
//   { "id": "cave", "name": "Пещера", "filter": { "lowpass": 9000 }, "eq": { "frequency": 400, "gain": 3, "q": 1 },
//     "echo": { "delay": 320, "feedback": 35, "level": 40 }, "reverb": { "size": 88, "damping": 45, "level": 55 },
//     "dry": 85 }
//
// Частоты — Гц (срез 0 — фильтра нет), усиление полосы — дБ (0 — полосы нет), задержка эха — мс (до 1000), остальное —
// проценты: обратная связь эха (до 90), громкости эха и реверберации (0 — узла нет), размер, глушение и ширина
// реверберации, прямой звук после фильтров. Поля по умолчанию не пишутся.
//
// Стандартные пресеты (defaultEffectPresets): "room" «Комната», "hall" «Зал», "cave" «Пещера», "underwater" «Под
// водой», "radio" «Радио», "distance" «Даль». Пресеты в "audio.effects" файла system.json с тем же ID их меняют, с
// другими — добавляются (свои пресеты автора). "name" — подпись в редакторе; у стандартного без "name" — его название.
inline constexpr int kMaxEffectPresets = 32;
inline constexpr int kMaxEffectFrequency = 20000;
inline constexpr int kMaxEchoDelayMs = 1000;
inline constexpr int kMaxEchoFeedback = 90;
inline constexpr double kMaxEqGain = 24.0;

struct EffectPresetDef {
    std::string id; // латинские буквы, цифры, «-» и «_»
    std::string name;
    int highpass = 0;
    int lowpass = 0;
    int eqFrequency = 1000;
    double eqGain = 0.0;
    double eqQ = 1.0;
    int echoDelay = 0;
    int echoFeedback = 0;
    int echoLevel = 0;
    int reverbSize = 50;
    int reverbDamping = 50;
    int reverbWidth = 100;
    int reverbLevel = 0;
    int dry = 100;

    friend bool operator==(const EffectPresetDef&, const EffectPresetDef&) = default;
};
RCCFRG_REFLECT(
    EffectPresetDef, RCCFRG_FIELD(id, core::hidden()), RCCFRG_FIELD(name, core::hidden(), core::omitDefault()),
    RCCFRG_FIELD(highpass, core::key("filter.highpass"), core::label("fx.highpass"), core::hint("fx.highpassHint"),
                 core::range(0, kMaxEffectFrequency), core::step(50), core::absent(0)),
    RCCFRG_FIELD(lowpass, core::key("filter.lowpass"), core::label("fx.lowpass"), core::hint("fx.lowpassHint"),
                 core::range(0, kMaxEffectFrequency), core::step(50), core::absent(0)),
    RCCFRG_FIELD(eqFrequency, core::key("eq.frequency"), core::label("fx.eqFrequency"),
                 core::hint("fx.eqFrequencyHint"), core::range(20, kMaxEffectFrequency), core::step(10),
                 core::absent(1000)),
    RCCFRG_FIELD(eqGain, core::key("eq.gain"), core::label("fx.eqGain"), core::hint("fx.eqGainHint"),
                 core::range(-kMaxEqGain, kMaxEqGain), core::step(0.5), core::absent(0.0)),
    RCCFRG_FIELD(eqQ, core::key("eq.q"), core::label("fx.eqQ"), core::hint("fx.eqQHint"), core::range(0.1, 10.0),
                 core::step(0.1), core::absent(1.0)),
    RCCFRG_FIELD(echoDelay, core::key("echo.delay"), core::label("fx.echoDelay"), core::hint("fx.echoDelayHint"),
                 core::range(0, kMaxEchoDelayMs), core::step(10), core::absent(0)),
    RCCFRG_FIELD(echoFeedback, core::key("echo.feedback"), core::label("fx.echoFeedback"),
                 core::hint("fx.echoFeedbackHint"), core::range(0, kMaxEchoFeedback), core::absent(0)),
    RCCFRG_FIELD(echoLevel, core::key("echo.level"), core::label("fx.echoLevel"), core::hint("fx.echoLevelHint"),
                 core::range(0, 100), core::absent(0)),
    RCCFRG_FIELD(reverbSize, core::key("reverb.size"), core::label("fx.reverbSize"), core::hint("fx.reverbSizeHint"),
                 core::range(0, 100), core::absent(50)),
    RCCFRG_FIELD(reverbDamping, core::key("reverb.damping"), core::label("fx.reverbDamping"),
                 core::hint("fx.reverbDampingHint"), core::range(0, 100), core::absent(50)),
    RCCFRG_FIELD(reverbWidth, core::key("reverb.width"), core::label("fx.reverbWidth"),
                 core::hint("fx.reverbWidthHint"), core::range(0, 100), core::absent(100)),
    RCCFRG_FIELD(reverbLevel, core::key("reverb.level"), core::label("fx.reverbLevel"),
                 core::hint("fx.reverbLevelHint"), core::range(0, 100), core::absent(0)),
    RCCFRG_FIELD(dry, core::label("fx.dry"), core::hint("fx.dryHint"), core::range(0, 100), core::absent(100)))

// Проверка после чтения: ID задан и из допустимых знаков.
[[nodiscard]] std::string rccfrgValidate(const EffectPresetDef& preset);

// Стандартные пресеты по порядку: room, hall, cave, underwater, radio, distance.
[[nodiscard]] std::span<const EffectPresetDef> defaultEffectPresets() noexcept;
[[nodiscard]] const EffectPresetDef* defaultEffectPreset(std::string_view id) noexcept;
// ID — латинские буквы, цифры, «-» и «_».
[[nodiscard]] bool validEffectPresetId(std::string_view id) noexcept;

// Акустика — пресет эффектов и доля (0–100 %): у команды «Эффект звука», в снимке сохранения (по шине) и в основе
// акустики карты и проекта (AcousticsDef — ещё и шины, ниже):
//
//   "acoustics": { "preset": "cave", "share": 100 }
//
// Пустой "preset" — без эффектов. Доля 100 — пресет целиком, 30 — треть пресета поверх исходного звука.
struct AcousticsSetting {
    std::string preset;
    int share = 100;

    [[nodiscard]] bool active() const noexcept { return !preset.empty() && share > 0; }
    friend bool operator==(const AcousticsSetting&, const AcousticsSetting&) = default;
};
RCCFRG_REFLECT(AcousticsSetting, RCCFRG_FIELD(preset), RCCFRG_FIELD(share, core::range(0, 100), core::absent(100)))

// Шины, на которые ставит эффект команда «Эффект звука» и audio.setEffect: все шины мира (музыка, фон и звуки мира)
// или одна. Звуки интерфейса и джинглы эффектов не слышат.
enum class EffectTarget : std::uint8_t { All, Music, Ambience, World };
RCCFRG_ENUM(EffectTarget, {EffectTarget::All, "all"}, {EffectTarget::Music, "music"},
            {EffectTarget::Ambience, "ambience"}, {EffectTarget::World, "world"})

// Акустика карты ("acoustics", map.hpp) и проекта по умолчанию ("audio.acoustics" в system.json): пресет и доля, как
// AcousticsSetting, и шины мира, на которые она ложится (M15d, пункт 0 — замечание пользователя 10.12.2026):
//
//   "acoustics": { "preset": "cave", "share": 100, "music": false }
//
// "music", "ambience", "world" — эффект на музыке, фоне и звуках мира. По умолчанию — на всех трёх: в JSON пишутся
// только снятые (false). Шина без отметки остаётся без эффекта. Звуки интерфейса и джинглы эффектов не слышат.
struct AcousticsDef {
    std::string preset;
    int share = 100;
    bool music = true;
    bool ambience = true;
    bool world = true;

    [[nodiscard]] AcousticsSetting setting() const { return {preset, share}; }
    // Эффект на шине bus (Music, Ambience или World; All — на всех трёх).
    [[nodiscard]] bool covers(EffectTarget bus) const noexcept {
        switch (bus) {
        case EffectTarget::Music:
            return music;
        case EffectTarget::Ambience:
            return ambience;
        case EffectTarget::World:
            return world;
        case EffectTarget::All:
            break;
        }
        return music && ambience && world;
    }
    // Эффект хоть на одной шине.
    [[nodiscard]] bool active() const noexcept { return setting().active() && (music || ambience || world); }
    friend bool operator==(const AcousticsDef&, const AcousticsDef&) = default;
};
RCCFRG_REFLECT(AcousticsDef, RCCFRG_FIELD(preset), RCCFRG_FIELD(share, core::range(0, 100), core::absent(100)),
               RCCFRG_FIELD(music, core::omitDefault()), RCCFRG_FIELD(ambience, core::omitDefault()),
               RCCFRG_FIELD(world, core::omitDefault()))

} // namespace rccfrg::data
