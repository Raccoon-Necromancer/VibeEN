#pragma once

// Освещение, тени и время суток (шаг M13d, решения 13 и 14 плана M13).
//
// Источник света (LightSource) — у страницы события ("light", event.hpp), у свойств тайла ("light", tilemap.hpp —
// тайлмап версии 2), у команды «Свет» и у API плагинов:
//
//   "light": { "radius": 160, "color": "#ffd890", "intensity": 1.2, "flicker": 0.3, "offsetY": -24 }
//
// Радиус — лп, яркость 0–2 (1 — в центре свет прибавляет свой цвет целиком), мерцание 0–1 (насколько яркость
// падает в провалах), сдвиг — от середины клетки, лп. Поля, которых нет, — по умолчанию.
//
// Освещение карты ("lighting", map.hpp, карта версии 4):
//
//   "lighting": { "mode": "outdoor" }                                  — улица: окружение и солнце по часам игры;
//   "lighting": { "mode": "indoor", "ambient": "#b09070", "shadow": 0.4 } — помещение: своё окружение, без солнца;
//
// без поля (или "none") — освещения нет: мир рисуется как до M13d, без проходов и целей.
//
// Время суток — блок "time" в «Системе» (system.json):
//
//   "time": { "dayLength": 24, "startHour": 9, "startMinute": 0, "hourVariable": 9,
//             "curve": [ { "hour": 6, "ambient": "#ffc8a0", "sunAzimuth": 100, "sunElevation": 8, "shadow": 0.25 }, … ]
//             }
//
// dayLength — минут реального времени на игровые сутки (24 — игровой час за минуту); игра начинается в startHour:
// startMinute; hourVariable — переменная, в которую движок пишет текущий час (0–23; 0 — не писать): по ней события
// ставят условия («фонари ночью»). Кривая суток — до 8 ключевых часов: цвет окружения, азимут и высота солнца (тени,
// render/lighting.hpp), сила теней; между ключами значения смешиваются, по кругу суток (23:00 → 01:00 — через
// полночь). Пустая кривая — кривая по умолчанию (defaultDayCurve).

#include <rccfrg/core/reflect.hpp>

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace rccfrg::data {

inline constexpr int kMinLightRadius = 8;
inline constexpr int kMaxLightRadius = 1024;
inline constexpr double kMaxLightIntensity = 2.0;
inline constexpr int kMaxLightOffset = 480;

struct LightSource {
    int radius = 144;
    std::string color = "#ffd890";
    double intensity = 1.0;
    double flicker = 0.0;
    int offsetX = 0;
    int offsetY = 0;

    friend bool operator==(const LightSource&, const LightSource&) = default;
};
RCCFRG_REFLECT(LightSource,
               RCCFRG_FIELD(radius, core::label("light.radius"), core::hint("light.radiusHint"),
                            core::range(kMinLightRadius, kMaxLightRadius), core::absent(144)),
               RCCFRG_FIELD(color, core::label("light.color"), core::hint("light.colorHint"), core::color()),
               RCCFRG_FIELD(intensity, core::label("light.intensity"), core::hint("light.intensityHint"),
                            core::range(0.0, kMaxLightIntensity), core::step(0.05), core::absent(1.0)),
               RCCFRG_FIELD(flicker, core::label("light.flicker"), core::hint("light.flickerHint"),
                            core::range(0.0, 1.0), core::step(0.05), core::absent(0.0)),
               RCCFRG_FIELD(offsetX, core::label("light.offsetX"), core::hint("light.offsetHint"),
                            core::range(-kMaxLightOffset, kMaxLightOffset), core::absent(0)),
               RCCFRG_FIELD(offsetY, core::label("light.offsetY"), core::hint("light.offsetHint"),
                            core::range(-kMaxLightOffset, kMaxLightOffset), core::absent(0)))

// Проверка после чтения (data/reflect_json.hpp): цвет — "#rrggbb" или "#rrggbbaa".
[[nodiscard]] std::string rccfrgValidate(const LightSource& light);

// Режим освещения карты.
enum class LightingMode : std::uint8_t { None, Outdoor, Indoor };
RCCFRG_ENUM(LightingMode, {LightingMode::None, "none"}, {LightingMode::Outdoor, "outdoor"},
            {LightingMode::Indoor, "indoor"})

// Освещение карты: режим, окружение и сила теней помещения (у улицы они — по кривой суток).
struct MapLightingDef {
    LightingMode mode = LightingMode::None;
    std::string ambient = "#b4a08c";
    double shadow = 0.35;

    friend bool operator==(const MapLightingDef&, const MapLightingDef&) = default;
};
RCCFRG_REFLECT(MapLightingDef, RCCFRG_FIELD(mode, core::label("lighting.mode"), core::hint("lighting.modeHint")),
               RCCFRG_FIELD(ambient, core::label("lighting.ambient"), core::hint("lighting.ambientHint"),
                            core::color()),
               RCCFRG_FIELD(shadow, core::label("lighting.shadow"), core::hint("lighting.shadowHint"),
                            core::range(0.0, 1.0), core::step(0.01), core::absent(0.35)))
[[nodiscard]] std::string rccfrgValidate(const MapLightingDef& lighting);

inline constexpr int kMinutesPerDay = 24 * 60;
inline constexpr std::size_t kMaxDayKeys = 8;
inline constexpr int kMaxDayLength = 24 * 60; // минут реального времени на сутки — не больше суток

// Ключевой час кривой суток.
struct DayKey {
    double hour = 12.0; // 0–24
    std::string ambient = "#ffffff";
    double sunAzimuth = 180.0; // градусы, откуда светит: 0 — север (верх экрана), 90 — восток, 180 — юг
    double sunElevation = 45.0; // градусы над горизонтом; ≤ 0 — солнца нет (у персонажей — пятна под ногами)
    double shadow = 0.35; // сила теней 0–1

    friend bool operator==(const DayKey&, const DayKey&) = default;
};
RCCFRG_REFLECT(DayKey,
               RCCFRG_FIELD(hour, core::label("day.hour"), core::hint("day.hourHint"), core::range(0.0, 24.0),
                            core::step(0.25)),
               RCCFRG_FIELD(ambient, core::label("day.ambient"), core::hint("day.ambientHint"), core::color()),
               RCCFRG_FIELD(sunAzimuth, core::label("day.sunAzimuth"), core::hint("day.sunAzimuthHint"),
                            core::range(0.0, 360.0), core::step(1.0)),
               RCCFRG_FIELD(sunElevation, core::label("day.sunElevation"), core::hint("day.sunElevationHint"),
                            core::range(-90.0, 90.0), core::step(1.0)),
               RCCFRG_FIELD(shadow, core::label("day.shadow"), core::hint("day.shadowHint"), core::range(0.0, 1.0),
                            core::step(0.01)))
[[nodiscard]] std::string rccfrgValidate(const DayKey& key);

// Время суток проекта (блок "time" «Системы»).
struct DayTimeDef {
    int dayLength = 24;
    int startHour = 9;
    int startMinute = 0;
    int hourVariable = 0;
    std::vector<DayKey> curve;

    friend bool operator==(const DayTimeDef&, const DayTimeDef&) = default;
};
RCCFRG_REFLECT(DayTimeDef,
               RCCFRG_FIELD(dayLength, core::label("day.length"), core::hint("day.lengthHint"),
                            core::range(1, kMaxDayLength), core::absent(24)),
               RCCFRG_FIELD(startHour, core::label("day.startHour"), core::hint("day.startHint"), core::range(0, 23),
                            core::absent(9)),
               RCCFRG_FIELD(startMinute, core::label("day.startMinute"), core::hint("day.startHint"),
                            core::range(0, 59), core::absent(0)),
               RCCFRG_FIELD(hourVariable, core::label("day.hourVariable"), core::hint("day.hourVariableHint"),
                            core::range(0, 9999), core::absent(0)),
               RCCFRG_FIELD(curve, core::label("day.curve"), core::hint("day.curveHint")))
[[nodiscard]] std::string rccfrgValidate(const DayTimeDef& time);

// Состояние суток в момент: окружение (0–2 по каналам; 1 — мир как есть), солнце и сила теней.
struct DaySample {
    float red = 1.0f;
    float green = 1.0f;
    float blue = 1.0f;
    float sunAzimuth = 180.0f;
    float sunElevation = 45.0f;
    float shadow = 0.35f;
};

// Кривая по умолчанию: ночь синяя, рассвет тёплый, полдень нейтральный, закат розовый.
[[nodiscard]] std::span<const DayKey> defaultDayCurve() noexcept;
// Кривая curve (пустая — по умолчанию) в час hour (0–24, дробный): между ближайшими ключами по кругу суток — цвет и
// сила теней линейно, азимут — по короткой дуге, высота — линейно. Ключи могут идти в любом порядке.
[[nodiscard]] DaySample sampleDayCurve(std::span<const DayKey> curve, double hour) noexcept;

} // namespace rccfrg::data
