#pragma once

// Параллакс (шаг M13c, решение 11 плана M13): картинки за картой и над ней, которые прокручиваются медленнее или
// быстрее карты — дальний фон, облака, туман. До 4 слоёв в карте ("parallax", map.hpp); команда «Параллакс»
// (event.hpp) меняет картинку и скорость слоя, слои после неё — в снимке сохранения.
//
//   "parallax": [ { "image": "assets/parallax/sky.png", "place": "below", "scrollX": 0.2, "scrollY": 0.1 },
//                 { "image": "assets/parallax/clouds.png", "place": "above", "scrollX": 1.2, "scrollY": 1.2,
//                   "autoX": -12, "opacity": 170, "blend": "screen" } ]
//
// Слои рисуются по порядку: "below" — под тайлами, "above" — над всем миром (после верхних тайлов, до погоды).
// scrollX/Y — коэффициент прокрутки: 0 — слой стоит вместе с экраном, 1 — движется с картой, 0,5 — вдвое медленнее.
// autoX/Y — автопрокрутка, логических пикселей в секунду. repeatX/Y — картинка повторяется по оси; без повтора —
// одна, при коэффициенте 1 её угол — в углу карты. На зацикленной карте повторяющийся слой бесшовен.

#include <rccfrg/core/reflect.hpp>
#include <rccfrg/data/particles.hpp>

#include <cstddef>
#include <cstdint>
#include <string>

namespace rccfrg::data {

enum class ParallaxPlace : std::uint8_t { Below, Above };
RCCFRG_ENUM(ParallaxPlace, {ParallaxPlace::Below, "below"}, {ParallaxPlace::Above, "above"})

inline constexpr std::size_t kMaxParallaxLayers = 4;
inline constexpr double kMaxParallaxScroll = 4.0; // коэффициент прокрутки: −4…4
inline constexpr double kMaxParallaxAuto = 2000.0; // автопрокрутка: −2000…2000 лп/с

struct ParallaxLayer {
    std::string image; // путь от корня проекта
    ParallaxPlace place = ParallaxPlace::Below;
    double scrollX = 0.5;
    double scrollY = 0.5;
    double autoX = 0.0;
    double autoY = 0.0;
    bool repeatX = true;
    bool repeatY = true;
    int opacity = 255; // 0…255
    ParticleBlend blend = ParticleBlend::Normal; // смешивание — как у частиц

    friend bool operator==(const ParallaxLayer&, const ParallaxLayer&) = default;
};
RCCFRG_REFLECT(ParallaxLayer,
               RCCFRG_FIELD(image, core::label("parallax.image"), core::hint("parallax.imageHint"),
                            core::asset("assets/parallax")),
               RCCFRG_FIELD(place, core::label("parallax.place"), core::hint("parallax.placeHint")),
               RCCFRG_FIELD(scrollX, core::label("parallax.scrollX"), core::hint("parallax.scrollHint"),
                            core::range(-kMaxParallaxScroll, kMaxParallaxScroll), core::step(0.01), core::absent(0.5)),
               RCCFRG_FIELD(scrollY, core::label("parallax.scrollY"), core::hint("parallax.scrollHint"),
                            core::range(-kMaxParallaxScroll, kMaxParallaxScroll), core::step(0.01), core::absent(0.5)),
               RCCFRG_FIELD(autoX, core::label("parallax.autoX"), core::hint("parallax.autoHint"),
                            core::range(-kMaxParallaxAuto, kMaxParallaxAuto), core::step(0.5), core::absent(0.0)),
               RCCFRG_FIELD(autoY, core::label("parallax.autoY"), core::hint("parallax.autoHint"),
                            core::range(-kMaxParallaxAuto, kMaxParallaxAuto), core::step(0.5), core::absent(0.0)),
               RCCFRG_FIELD(repeatX, core::label("parallax.repeatX"), core::hint("parallax.repeatHint")),
               RCCFRG_FIELD(repeatY, core::label("parallax.repeatY"), core::hint("parallax.repeatHint")),
               RCCFRG_FIELD(opacity, core::label("parallax.opacity"), core::hint("parallax.opacityHint"),
                            core::range(0, 255), core::absent(255)),
               RCCFRG_FIELD(blend, core::label("parallax.blend"), core::hint("parallax.blendHint"),
                            core::omitDefault()))

// Проверка слоя после чтения (data/reflect_json.hpp): картинка обязательна.
[[nodiscard]] std::string rccfrgValidate(const ParallaxLayer& layer);

} // namespace rccfrg::data
