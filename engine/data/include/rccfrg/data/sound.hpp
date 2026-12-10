#pragma once

// Звук с громкостью, высотой и панорамой (шаг M15a, решение 5 плана M15): фон карты по умолчанию и команды звука.
//
//   { "file": "assets/audio/ambience/birds.ogg", "volume": 80, "pitch": 100, "pan": -30 }
//
// Громкость — проценты 0–100, высота — 50–150 % (у музыки и фона меняет и скорость, как в MZ), панорама — −100
// (слева) … 100 (справа). Поля, кроме "file", необязательные.

#include <rccfrg/core/reflect.hpp>

#include <string>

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

} // namespace rccfrg::data
