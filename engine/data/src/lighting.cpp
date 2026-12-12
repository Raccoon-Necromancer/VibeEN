#include <rccfrg/data/lighting.hpp>

#include <rccfrg/core/message.hpp>
#include <rccfrg/data/window_skin.hpp>

#include <algorithm>
#include <array>
#include <cmath>

namespace rccfrg::data {

namespace {

std::string colorError(const std::string& color) {
    return parseHexColor(color)
               ? std::string{}
               : core::msg("light.color", "цвет «{0}» — ожидалось \"#rrggbb\" или \"#rrggbbaa\"", color);
}

// Не constexpr: в ключе — std::string, а MSVC не держит его в константном выражении.
const std::array<DayKey, 8> kDefaultCurve{{
    {0.0, "#2a3466", 0.0, -30.0, 0.15},
    {5.0, "#3c4270", 90.0, -8.0, 0.15},
    {6.5, "#ffb48c", 95.0, 6.0, 0.25},
    {9.0, "#fff0dc", 130.0, 35.0, 0.35},
    {13.0, "#ffffff", 190.0, 55.0, 0.4},
    {17.0, "#ffe6c8", 245.0, 25.0, 0.38},
    {19.0, "#ff9c8c", 280.0, 5.0, 0.25},
    {20.5, "#4a4a84", 300.0, -8.0, 0.15},
}};

double wrapHour(double hour) noexcept {
    const double wrapped = std::fmod(hour, 24.0);
    return wrapped < 0.0 ? wrapped + 24.0 : wrapped;
}

} // namespace

std::string rccfrgValidate(const LightSource& light) {
    return colorError(light.color);
}

std::string rccfrgValidate(const MapLightingDef& lighting) {
    return colorError(lighting.ambient);
}

std::string rccfrgValidate(const DayKey& key) {
    return colorError(key.ambient);
}

std::string rccfrgValidate(const DayTimeDef& time) {
    if (time.curve.size() > kMaxDayKeys) {
        return core::msg("day.keyCount", "в кривой суток больше {0} ключей ({1})", kMaxDayKeys, time.curve.size());
    }
    return {};
}

std::span<const DayKey> defaultDayCurve() noexcept {
    return kDefaultCurve;
}

DaySample sampleDayCurve(std::span<const DayKey> curve, double hour) noexcept {
    if (curve.empty()) {
        curve = kDefaultCurve;
    }
    // Ключи по часу — без выделений памяти (не больше kMaxDayKeys).
    std::array<const DayKey*, kMaxDayKeys> keys{};
    const std::size_t count = std::min(curve.size(), kMaxDayKeys);
    for (std::size_t i = 0; i < count; ++i) {
        keys[i] = &curve[i];
    }
    std::sort(keys.begin(), keys.begin() + static_cast<std::ptrdiff_t>(count),
              [](const DayKey* a, const DayKey* b) { return wrapHour(a->hour) < wrapHour(b->hour); });
    const double now = wrapHour(hour);
    // Последний ключ не позже now (по кругу: раньше первого — последний ключ прошлых суток) и следующий за ним.
    std::size_t from = count - 1;
    for (std::size_t i = 0; i < count; ++i) {
        if (wrapHour(keys[i]->hour) <= now) {
            from = i;
        }
    }
    const std::size_t to = (from + 1) % count;
    const DayKey& a = *keys[from];
    const DayKey& b = *keys[to];
    double span = wrapHour(b.hour) - wrapHour(a.hour);
    if (span <= 0.0) {
        span += 24.0;
    }
    const double passed = wrapHour(now - wrapHour(a.hour));
    const auto t = static_cast<float>(count == 1 ? 0.0 : std::clamp(passed / span, 0.0, 1.0));
    const auto lerp = [t](double x, double y) { return static_cast<float>(x + (y - x) * t); };

    const Rgba8 colorA = parseHexColor(a.ambient).value_or(Rgba8{255, 255, 255, 255});
    const Rgba8 colorB = parseHexColor(b.ambient).value_or(Rgba8{255, 255, 255, 255});
    DaySample sample;
    sample.red = lerp(colorA.r, colorB.r) / 255.0f;
    sample.green = lerp(colorA.g, colorB.g) / 255.0f;
    sample.blue = lerp(colorA.b, colorB.b) / 255.0f;
    // Азимут — по короткой дуге (350° → 10° через 0°).
    const double turn = std::fmod(b.sunAzimuth - a.sunAzimuth + 540.0, 360.0) - 180.0;
    double azimuth = std::fmod(a.sunAzimuth + turn * t, 360.0);
    if (azimuth < 0.0) {
        azimuth += 360.0;
    }
    sample.sunAzimuth = static_cast<float>(azimuth);
    sample.sunElevation = lerp(a.sunElevation, b.sunElevation);
    sample.shadow = std::clamp(lerp(a.shadow, b.shadow), 0.0f, 1.0f);
    return sample;
}

} // namespace rccfrg::data
