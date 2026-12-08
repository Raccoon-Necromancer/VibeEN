#pragma once

// Погода (шаг M13b, решение 9 плана M13): вид и сила. Её задают команда «Погода» (event.hpp), погода карты по
// умолчанию (map.hpp, "weather") и API плагинов; идёт она в gameplay::Weather.
//
//   { "kind": "rain", "power": 5 }              — дождь силой 5
//   { "kind": "effect", "power": 3, "effect": 4 } — эффект частиц 4 (с флажком «на весь экран») силой 3
//
// Сила 1–9: число частиц, наклон и прозрачность. Гроза — дождь, молнии, затемнение мира и гром ("thunder" в
// звуках «Системы»).

#include <rccfrg/core/reflect.hpp>

#include <cstdint>

namespace rccfrg::data {

enum class WeatherKind : std::uint8_t { None, Rain, Storm, Snow, Effect };
RCCFRG_ENUM(WeatherKind, {WeatherKind::None, "none"}, {WeatherKind::Rain, "rain"}, {WeatherKind::Storm, "storm"},
            {WeatherKind::Snow, "snow"}, {WeatherKind::Effect, "effect"})

inline constexpr int kMinWeatherPower = 1;
inline constexpr int kMaxWeatherPower = 9;
inline constexpr int kDefaultWeatherPower = 5;

struct WeatherSetting {
    WeatherKind kind = WeatherKind::None;
    int power = kDefaultWeatherPower;
    int effect = 0; // эффект раздела «Частицы» (kind = effect)

    // Без погоды сила и эффект не важны.
    [[nodiscard]] bool none() const noexcept { return kind == WeatherKind::None; }
    friend bool operator==(const WeatherSetting& a, const WeatherSetting& b) noexcept {
        return a.kind == b.kind && (a.none() || (a.power == b.power && a.effect == b.effect));
    }
};
RCCFRG_REFLECT(WeatherSetting,
               RCCFRG_FIELD(kind, core::label("weather.kind"), core::hint("weather.kindHint")),
               RCCFRG_FIELD(power, core::label("weather.power"), core::hint("weather.powerHint"),
                            core::range(kMinWeatherPower, kMaxWeatherPower)),
               RCCFRG_FIELD(effect, core::label("weather.effect"), core::hint("weather.effectHint"),
                            core::range(0, 999999), core::absent(0)))

// Сила в пределах 1–9.
[[nodiscard]] constexpr int clampWeatherPower(int power) noexcept {
    return power < kMinWeatherPower ? kMinWeatherPower : power > kMaxWeatherPower ? kMaxWeatherPower : power;
}

} // namespace rccfrg::data
