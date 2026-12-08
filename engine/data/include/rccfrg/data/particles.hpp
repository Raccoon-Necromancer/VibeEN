#pragma once

// Эффекты частиц (шаг M13a, решение 7 плана M13): раздел базы данных «Частицы» — data/database/particles.json.
//
//   { "format": "rccfrg.particles", "version": 1,
//     "particles": [ { "id": 1, "name": "Искры",
//                      "emitter": { "rate": 18, "life": { "min": 0.6, "max": 1.2 }, "angle": 270, "spread": 25,
//                                   "speed": { "min": 20, "max": 45 }, "gravityY": -10, "blend": "add",
//                                   "start": { "size": 4, "color": "#ffd070ff" },
//                                   "end": { "size": 1, "color": "#ff602000" }, "texture": "spark" } } ] }
//
// Эмиттер — описанная структура (core/reflect.hpp): JSON читает и пишет data/reflect_json.hpp, форму рисует
// инспектор редактора. Поля, которых нет, — по умолчанию. Симуляция — scene::ParticleSystem (модуль сцены: эмиттер
// лежит в данных, потому что его читает база данных, а данные не зависят от рендера).
//
// Единицы: пиксели карты и секунды; угол — градусы по часовой стрелке от направления вправо (90 — вниз, 270 —
// вверх); цвет — "#rrggbb" или "#rrggbbaa".

#include <rccfrg/core/reflect.hpp>
#include <rccfrg/data/load_result.hpp>

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace rccfrg::data {

// Где рождаются частицы: в точке, в прямоугольнике width × height или в круге радиусом width — вокруг точки
// эмиттера со сдвигом offsetX, offsetY.
enum class ParticleShape : std::uint8_t { Point, Rect, Circle };
RCCFRG_ENUM(ParticleShape, {ParticleShape::Point, "point"}, {ParticleShape::Rect, "rect"},
            {ParticleShape::Circle, "circle"})

// Смешивание (render::BlendMode без «максимума»).
enum class ParticleBlend : std::uint8_t { Normal, Add, Multiply, Screen };
RCCFRG_ENUM(ParticleBlend, {ParticleBlend::Normal, "normal"}, {ParticleBlend::Add, "add"},
            {ParticleBlend::Multiply, "multiply"}, {ParticleBlend::Screen, "screen"})

// Текстура частицы: по умолчанию (render::DefaultTexture, те же имена) или картинка проекта (поле image).
enum class ParticleTexture : std::uint8_t { SoftDot, Drop, Snowflake, Light, Spark, Image };
RCCFRG_ENUM(ParticleTexture, {ParticleTexture::SoftDot, "softDot"}, {ParticleTexture::Drop, "drop"},
            {ParticleTexture::Snowflake, "snowflake"}, {ParticleTexture::Light, "light"},
            {ParticleTexture::Spark, "spark"}, {ParticleTexture::Image, "image"})

// Привязка: к миру (частицы остаются на месте карты, камера их обгоняет) или к экрану (координаты — логические
// пиксели экрана: погода, эффект на весь экран).
enum class ParticleSpace : std::uint8_t { World, Screen };
RCCFRG_ENUM(ParticleSpace, {ParticleSpace::World, "world"}, {ParticleSpace::Screen, "screen"})

// Разброс: значение от min до max.
struct ParticleRange {
    double min = 0.0;
    double max = 0.0;

    friend bool operator==(const ParticleRange&, const ParticleRange&) = default;
};
RCCFRG_REFLECT(ParticleRange, RCCFRG_FIELD(min, core::label("particles.min"), core::step(0.01)),
               RCCFRG_FIELD(max, core::label("particles.max"), core::step(0.01)))
[[nodiscard]] std::string rccfrgValidate(const ParticleRange& range);

// Вид частицы в начале и в конце жизни.
struct ParticleLook {
    double size = 8.0; // сторона квадрата частицы, пиксели
    std::string color = "#ffffffff";

    friend bool operator==(const ParticleLook&, const ParticleLook&) = default;
};
RCCFRG_REFLECT(ParticleLook,
               RCCFRG_FIELD(size, core::label("particles.size"), core::range(0.0, 512.0), core::step(0.1)),
               RCCFRG_FIELD(color, core::label("particles.color"), core::color()))
[[nodiscard]] std::string rccfrgValidate(const ParticleLook& look);

// Промежуточный ключ вида: в доле жизни at (0…1). Выключенный не действует и не пишется в JSON.
struct ParticleKey {
    bool enabled = false;
    double at = 0.5;
    double size = 8.0;
    std::string color = "#ffffffff";

    friend bool operator==(const ParticleKey&, const ParticleKey&) = default;
};
RCCFRG_REFLECT(ParticleKey, RCCFRG_FIELD(enabled, core::label("particles.enabled")),
               RCCFRG_FIELD(at, core::label("particles.at"), core::hint("particles.atHint"), core::range(0.0, 1.0),
                            core::step(0.01)),
               RCCFRG_FIELD(size, core::label("particles.size"), core::range(0.0, 512.0), core::step(0.1)),
               RCCFRG_FIELD(color, core::label("particles.color"), core::color()))
[[nodiscard]] std::string rccfrgValidate(const ParticleKey& key);

// Наибольшее число частиц одного эффекта и всей сцены.
inline constexpr int kMaxParticlesPerEffect = 4096;

struct ParticleEmitter {
    double rate = 20.0; // частиц в секунду (0 — только залп)
    int burst = 0; // частиц сразу при запуске
    double duration = 0.0; // секунд рождения частиц; 0 — пока эффект не снят
    int maxParticles = 256; // живых частиц этого эффекта не больше
    ParticleRange life{1.0, 1.5}; // время жизни, секунды
    ParticleShape shape = ParticleShape::Point;
    double width = 0.0; // прямоугольник — ширина, круг — радиус
    double height = 0.0;
    double offsetX = 0.0;
    double offsetY = 0.0;
    double angle = 270.0; // направление полёта
    double spread = 30.0; // разброс направления, ± градусов
    ParticleRange speed{20.0, 40.0}; // пикселей в секунду
    double gravityX = 0.0; // ускорение, пикселей в секунду за секунду
    double gravityY = 0.0;
    double drag = 0.0; // торможение: доля скорости, теряемая за секунду (0…10)
    ParticleRange rotation; // начальный поворот, градусы
    ParticleRange spin; // вращение, градусов в секунду
    ParticleLook start{8.0, "#ffffffff"};
    ParticleKey key1;
    ParticleKey key2;
    ParticleLook end{2.0, "#ffffff00"};
    ParticleBlend blend = ParticleBlend::Add;
    ParticleTexture texture = ParticleTexture::SoftDot;
    std::string image; // картинка проекта (texture = "image")
    ParticleSpace space = ParticleSpace::World;
    // На весь экран (M13b): эффект годится в погоду — там частицы рождаются по всему экрану (область, сдвиг и
    // привязка эмиттера не важны) и смещаются при движении камеры. Командой «Частицы» он играет как обычно.
    bool fullScreen = false;
    int seed = 0; // зерно случайности; 0 — своё у каждого запуска

    friend bool operator==(const ParticleEmitter&, const ParticleEmitter&) = default;
};

RCCFRG_REFLECT(ParticleEmitter,
               RCCFRG_FIELD(rate, core::label("particles.rate"), core::hint("particles.rateHint"),
                            core::range(0.0, 2000.0), core::step(0.1)),
               RCCFRG_FIELD(burst, core::label("particles.burst"), core::hint("particles.burstHint"),
                            core::range(0, kMaxParticlesPerEffect)),
               RCCFRG_FIELD(duration, core::label("particles.duration"), core::hint("particles.durationHint"),
                            core::range(0.0, 3600.0), core::step(0.01)),
               RCCFRG_FIELD(maxParticles, core::label("particles.maxParticles"),
                            core::hint("particles.maxParticlesHint"), core::range(1, kMaxParticlesPerEffect)),
               RCCFRG_FIELD(life, core::label("particles.life"), core::hint("particles.lifeHint")),
               RCCFRG_FIELD(shape, core::label("particles.shape"), core::hint("particles.shapeHint")),
               RCCFRG_FIELD(width, core::label("particles.width"), core::hint("particles.widthHint"),
                            core::range(0.0, 4096.0), core::step(0.1)),
               RCCFRG_FIELD(height, core::label("particles.height"), core::range(0.0, 4096.0), core::step(0.1)),
               RCCFRG_FIELD(offsetX, core::label("particles.offsetX"), core::range(-4096.0, 4096.0), core::step(0.1)),
               RCCFRG_FIELD(offsetY, core::label("particles.offsetY"), core::range(-4096.0, 4096.0), core::step(0.1)),
               RCCFRG_FIELD(angle, core::label("particles.angle"), core::hint("particles.angleHint"),
                            core::range(0.0, 360.0), core::step(0.1)),
               RCCFRG_FIELD(spread, core::label("particles.spread"), core::hint("particles.spreadHint"),
                            core::range(0.0, 180.0), core::step(0.1)),
               RCCFRG_FIELD(speed, core::label("particles.speed"), core::hint("particles.speedHint")),
               RCCFRG_FIELD(gravityX, core::label("particles.gravityX"), core::hint("particles.gravityHint"),
                            core::range(-4096.0, 4096.0), core::step(0.1)),
               RCCFRG_FIELD(gravityY, core::label("particles.gravityY"), core::hint("particles.gravityHint"),
                            core::range(-4096.0, 4096.0), core::step(0.1)),
               RCCFRG_FIELD(drag, core::label("particles.drag"), core::hint("particles.dragHint"),
                            core::range(0.0, 10.0), core::step(0.01)),
               RCCFRG_FIELD(rotation, core::label("particles.rotation"), core::omitDefault()),
               RCCFRG_FIELD(spin, core::label("particles.spin"), core::hint("particles.spinHint"), core::omitDefault()),
               RCCFRG_FIELD(start, core::label("particles.start")),
               RCCFRG_FIELD(key1, core::label("particles.key1"), core::hint("particles.keyHint"), core::omitDefault()),
               RCCFRG_FIELD(key2, core::label("particles.key2"), core::hint("particles.keyHint"), core::omitDefault()),
               RCCFRG_FIELD(end, core::label("particles.end")),
               RCCFRG_FIELD(blend, core::label("particles.blend"), core::hint("particles.blendHint")),
               RCCFRG_FIELD(texture, core::label("particles.texture"), core::hint("particles.textureHint")),
               RCCFRG_FIELD(image, core::label("particles.image"), core::asset("assets/particles"),
                            core::omitDefault()),
               RCCFRG_FIELD(space, core::label("particles.space"), core::hint("particles.spaceHint")),
               RCCFRG_FIELD(fullScreen, core::label("particles.fullScreen"), core::hint("particles.fullScreenHint"),
                            core::omitDefault()),
               RCCFRG_FIELD(seed, core::label("particles.seed"), core::hint("particles.seedHint"),
                            core::range(0, 2147483647)))
[[nodiscard]] std::string rccfrgValidate(const ParticleEmitter& emitter);

// Запись раздела «Частицы».
struct ParticleEffectDef {
    int id = 0;
    std::string name;
    ParticleEmitter emitter;
};

// particles.json → эффекты (ID — уникальные, больше нуля).
[[nodiscard]] LoadResult<std::vector<ParticleEffectDef>> parseParticles(std::span<const std::uint8_t> bytes,
                                                                        std::string_view sourceName);
// Эффекты → particles.json (формат выше; редактор и тесты).
[[nodiscard]] std::string serializeParticles(std::span<const ParticleEffectDef> effects);

// Описания типов эффектов частиц — в реестр (из data::registerTypes).
void registerParticleTypes();

} // namespace rccfrg::data
