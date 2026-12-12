#pragma once

// Частицы на CPU (шаг M13a, подсистема 6 плана M13).
//
//   scene::ParticleSystem particles;                                  // массивы — сразу на 4096 частиц
//   ParticleHandle sparks = particles.play(effect.emitter, x, y, texture);
//   particles.update(dt);                                             // с шагом логики
//   particles.draw(renderer, data::ParticleSpace::World);             // в проходе мира
//   particles.stop(sparks);                                           // живые частицы долетают
//
// Частицы лежат в массивах по полям (x, y, скорость, возраст…), выделенных при создании системы: рождение, шаг и
// рисование не выделяют память. Умершая частица заменяется последней (порядок частиц не важен). Эффектов — до
// kMaxEffects, у каждого своя случайность: зерно эмиттера или (зерно 0) номер запуска — сценарии CI повторяемы.
//
// Предел — 4096 частиц на сцену, с качеством эффектов меньше (setDensity: 1, 0.6, 0.3 — частота, залп и предел
// эффекта и сцены). Сверх предела новые частицы не рождаются, предупреждение — один раз в лог.
//
// Шаг — по частицам; при большом числе — core::jobs().parallelFor (куски по 1024 частицы). Рисование — одна
// загрузка геометрии на привязку и по вызову drawGeometry на эффект (подряд идущие эффекты с той же текстурой и
// смешиванием — один вызов).

#include <rccfrg/data/particles.hpp>
#include <rccfrg/render/canvas.hpp>
#include <rccfrg/render/renderer.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace rccfrg::scene {

// Запущенный эффект. Пустой (generation 0) — не запущен.
struct ParticleHandle {
    std::uint32_t index = 0;
    std::uint32_t generation = 0;

    [[nodiscard]] bool valid() const noexcept { return generation != 0; }
    friend bool operator==(const ParticleHandle&, const ParticleHandle&) = default;
};

// Текстура по умолчанию для вида текстуры эмиттера (Image — мягкая точка: картинку грузит вызывающий).
[[nodiscard]] render::DefaultTexture defaultTextureFor(data::ParticleTexture texture) noexcept;
[[nodiscard]] render::BlendMode blendFor(data::ParticleBlend blend) noexcept;

class ParticleSystem {
public:
    static constexpr int kSceneLimit = data::kMaxParticlesPerEffect; // 4096
    static constexpr int kMaxEffects = 64;
    // С этого числа частиц шаг идёт кусками на рабочих потоках.
    static constexpr int kParallelThreshold = 2048;

    explicit ParticleSystem(int capacity = kSceneLimit);
    ParticleSystem(const ParticleSystem&) = delete;
    ParticleSystem& operator=(const ParticleSystem&) = delete;

    // Запустить эффект в точке (x, y): мир — пиксели карты, экран — логические пиксели. Залп рождается сразу. Все
    // эффекты заняты — пустой хэндл (и строка в лог).
    ParticleHandle play(const data::ParticleEmitter& emitter, float x, float y, const render::Texture& texture);
    // Перенести точку рождения (эффект на герое или событии). Уже рождённые частицы не двигаются.
    void move(ParticleHandle handle, float x, float y) noexcept;
    // Погода (M13b). Множитель частоты рождения (0 — не рождать, эффект не снят): плавная смена силы.
    void setRateScale(ParticleHandle handle, float scale) noexcept;
    // Размер прямоугольника рождения (ширина × высота; область становится прямоугольником): экран сменил размер.
    void setArea(ParticleHandle handle, float width, float height) noexcept;
    // Ширина частицы к высоте (капля дождя — узкая; 1 — квадрат).
    void setAspect(ParticleHandle handle, float aspect) noexcept;
    // Сдвинуть все частицы на (dx, dy); wrap с площадью — вернуть вышедшие за него с другой стороны (частицы
    // экрана при движении камеры).
    void scroll(float dx, float dy, const render::RectF& wrap) noexcept;
    // Перестать рождать частицы: живые долетают. immediately — убрать и их.
    void stop(ParticleHandle handle, bool immediately = false) noexcept;
    // Убрать всё (уход со сцены).
    void clear() noexcept;
    // Эффект ещё есть: рождает частицы или его частицы живы.
    [[nodiscard]] bool active(ParticleHandle handle) const noexcept;
    // Эффект ещё рождает частицы.
    [[nodiscard]] bool emitting(ParticleHandle handle) const noexcept;

    // Доля частиц по качеству эффектов (0.05…1).
    void setDensity(double density) noexcept;
    [[nodiscard]] double density() const noexcept { return m_density; }

    // Шаг на seconds секунд.
    void update(double seconds);
    // Нарисовать частицы привязки space; (originX, originY) прибавляется к их координатам, tint умножает цвет (погода
    // на карте с освещением, M13d).
    void draw(render::Renderer& renderer, data::ParticleSpace space, float originX = 0.0f, float originY = 0.0f,
              const render::Color& tint = {});

    [[nodiscard]] int alive() const noexcept { return m_count; }
    [[nodiscard]] int effects() const noexcept { return m_effectCount; }
    [[nodiscard]] int capacity() const noexcept { return m_capacity; }
    // Предел сцены с качеством эффектов.
    [[nodiscard]] int limit() const noexcept;
    // Частица этого эффекта (тесты): координаты i-й его частицы в порядке хранения.
    [[nodiscard]] int countOf(ParticleHandle handle) const noexcept;
    [[nodiscard]] bool particlePosition(ParticleHandle handle, int i, float& x, float& y) const noexcept;

private:
    // Ключ вида частицы: доля жизни, размер, цвет 0…1.
    struct Key {
        float at = 0.0f;
        float size = 0.0f;
        std::array<float, 4> color{};
    };
    // Эмиттер, переведённый в числа при запуске (радианы, цвета).
    struct Effect {
        std::uint32_t generation = 0;
        bool used = false;
        bool emitting = false;
        render::Texture texture;
        render::BlendMode blend = render::BlendMode::Normal;
        data::ParticleSpace space = data::ParticleSpace::World;
        data::ParticleShape shape = data::ParticleShape::Point;
        float x = 0.0f;
        float y = 0.0f;
        float rate = 0.0f;
        float rateScale = 1.0f;
        float aspect = 1.0f; // ширина частицы к высоте
        float duration = 0.0f;
        float elapsed = 0.0f;
        float debt = 0.0f; // доля частицы, накопленная частотой
        int maxParticles = 0;
        int count = 0;
        float lifeMin = 1.0f;
        float lifeMax = 1.0f;
        float width = 0.0f;
        float height = 0.0f;
        float offsetX = 0.0f;
        float offsetY = 0.0f;
        float angle = 0.0f;
        float spread = 0.0f;
        float speedMin = 0.0f;
        float speedMax = 0.0f;
        float gravityX = 0.0f;
        float gravityY = 0.0f;
        float drag = 0.0f;
        float rotationMin = 0.0f;
        float rotationMax = 0.0f;
        float spinMin = 0.0f;
        float spinMax = 0.0f;
        std::array<Key, 4> keys{};
        int keyCount = 2;
        std::uint64_t random = 0; // состояние случайности (splitmix64)
    };

    [[nodiscard]] Effect* find(ParticleHandle handle) noexcept;
    [[nodiscard]] const Effect* find(ParticleHandle handle) const noexcept;
    [[nodiscard]] static float nextUnit(Effect& effect) noexcept;
    [[nodiscard]] int effectLimit(const Effect& effect) const noexcept;
    // Родить частицу эффекта index, прожившую уже age секунд. false — предел.
    bool spawn(std::uint16_t index, Effect& effect, float age) noexcept;
    void integrate(std::size_t begin, std::size_t end, float seconds) noexcept;
    void removeAt(std::size_t i) noexcept;
    void release(std::uint16_t index) noexcept;

    int m_capacity = 0;
    int m_count = 0;
    int m_effectCount = 0;
    double m_density = 1.0;
    std::uint64_t m_launches = 0; // запусков с зерном 0 — их случайность
    bool m_limitWarned = false;
    std::array<Effect, kMaxEffects> m_effects{};

    // Частицы по полям.
    std::vector<float> m_x, m_y, m_vx, m_vy, m_age, m_life, m_rotation, m_spin;
    std::vector<std::uint16_t> m_effect;
    // Рисование: порядок по эффектам, вершины и индексы (индексы — один раз при создании).
    std::vector<std::uint32_t> m_order;
    std::vector<render::Vertex2D> m_vertices;
    std::vector<std::uint32_t> m_indices;
};

} // namespace rccfrg::scene
