#pragma once

// 2D-освещение и тени (шаг M13d, решения 13 и 14 плана M13).
//
// Карта освещения (LightMap) — цель рендера в разрешении области вывода (с делителем по качеству эффектов): она
// заливается цветом окружения, источники света ложатся на неё сложением мягкими пятнами (текстура «пятно света»
// Canvas), затем она умножается на мир режимом BlendMode::Light. Цель хранит половину света: 0,5 — мир как есть,
// 1 — вдвое ярче. Так свет бывает ярче окружения и в цели RGBA8 (там, где RGBA16F нет).
//
// Маска теней (ShadowMask) — цель RGBA8 в разрешении области вывода: силуэты рисуются в неё режимом «максимум»
// (BlendMode::Max), поэтому две тени на одном месте не темнее одной. На мир маска ложится один раз чёрным цветом с
// силой теней: после нижних слоёв карты, перед персонажами и тенетайлами.
//
// Атлас теней от источников (LightShadowAtlas, доработка M13d): у сильнейших источников кадра — своя ячейка атласа.
// В неё рисуется пятно света, силуэты стирают свет чёрным, и ячейка ложится на карту освещения сложением вместо пятна:
// тень гасит только свет своего источника и не бывает темнее окружения.
//
// Обе цели рисуются до мира (проход в цель внутри прохода мира дороже), с тем же видом, что и мир. Что светит и что
// отбрасывает тень, решает сцена (gameplay/map_lighting.hpp); здесь — цели, геометрия силуэтов и мерцание.

#include <rccfrg/render/renderer.hpp>

#include <array>
#include <cstdint>
#include <span>
#include <utility>
#include <vector>

namespace rccfrg::render {

// Источник света: центр и радиус — в координатах мира (лп), цвет 0…1, яркость 0–2 (1 — в центре пятна свет
// прибавляет свой цвет целиком).
struct PointLight {
    float x = 0.0f;
    float y = 0.0f;
    float radius = 144.0f;
    Color color{1.0f, 0.85f, 0.6f, 1.0f};
    float intensity = 1.0f;
};

inline constexpr float kMaxLightIntensity = 2.0f;
// Самая длинная тень — в стольких высотах предмета (солнце у горизонта).
inline constexpr float kMaxShadowLength = 2.5f;
// Силуэт персонажа по вертикали экрана — не короче этой доли высоты (shadowSilhouette).
inline constexpr float kMinShadowRise = 0.35f;

// Тень от солнца: направление тени на земле (единичный вектор в координатах экрана: x вправо, y вниз) и длина тени
// в долях высоты предмета. length 0 — солнца нет (или оно в зените).
struct SunShadow {
    float dirX = 0.0f;
    float dirY = -1.0f;
    float length = 0.0f;

    [[nodiscard]] bool none() const noexcept { return length <= 0.0f; }
};

// Солнце по азимуту и высоте в градусах. Азимут — откуда светит солнце по карте: 0 — с верхнего края экрана (север),
// 90 — справа (восток), 180 — снизу (юг), 270 — слева (запад); тень ложится в обратную сторону. Длина тени —
// 1 / tg(высоты), не больше kMaxShadowLength; высота ≤ 0 — солнца нет.
[[nodiscard]] SunShadow sunShadow(float azimuthDegrees, float elevationDegrees) noexcept;

// Силуэт персонажа (решение 13): прямоугольник кадра target (лп) с текстурными координатами uv (доли текстуры)
// наклонён от линии ног footY — точка на высоте h над ногами уходит на h · length по направлению тени, ноги остаются
// на месте; назад (вверх) — не меньше чем на h · kMinShadowRise (солнце сбоку — тень чуть назад, а не черта). Вершины —
// по часовой стрелке от левой верхней, цвет color (RGBA8, R — младший байт).
[[nodiscard]] std::array<Vertex2D, 4> shadowSilhouette(const RectF& target, const RectF& uv, float footY,
                                                       const SunShadow& sun, std::uint32_t color) noexcept;

// Тень от точечного источника в x, y на высоте height (лп) у предмета с линией ног в footX, footY (доработка M13d) —
// как от солнца в той же стороне: направление — от источника к ногам, длина — расстояние / height (источник выше и
// дальше — тень длиннее), не меньше kMinLightShadowLength и не больше kMaxShadowLength. Источник у самых ног — тени
// нет.
inline constexpr float kMinLightShadowLength = 0.25f;
[[nodiscard]] SunShadow lightShadow(float lightX, float lightY, float height, float footX, float footY) noexcept;

// Мерцание источника: множитель яркости от 1 − amount до 1 — плавный шум по времени (секунды), свой у каждого зерна;
// одинаков на всех платформах. amount 0 — всегда 1.
[[nodiscard]] float flicker(std::uint32_t seed, double seconds, float amount) noexcept;
// Яркость анитайла со светом по его кадру: от 0,85 до 1 — свой множитель у каждого кадра.
[[nodiscard]] float frameFlicker(std::uint32_t seed, int frame) noexcept;

// Цвет вершины RGBA8 из цвета 0…1 (каналы зажимаются).
[[nodiscard]] std::uint32_t packColor(Color color) noexcept;

// Цель освещения или теней размером «область вывода / divisor»: пересоздаётся при смене размера или формата (это
// ждёт GPU — редко: смена окна или качества).
class LightingTarget {
public:
    // true — цель готова (создана или уже нужного размера).
    bool ensure(Renderer& renderer, int width, int height, TargetFormat format);
    void release(Renderer& renderer);
    [[nodiscard]] const RenderTarget& target() const noexcept { return m_target; }
    [[nodiscard]] bool valid() const noexcept { return m_target.valid(); }

private:
    RenderTarget m_target;
    TargetFormat m_format = TargetFormat::Rgba8;
};

// Карта освещения кадра.
class LightMap {
public:
    // Начать карту кадра: цель «область вывода / divisor» (RGBA16F, где есть), заливка цветом окружения ambient
    // (0–2 по каналам), вид — view (лп мира, тот же, что у мира). false — цели нет (ошибка) или кадр не начат.
    bool begin(Renderer& renderer, const RectF& view, Color ambient, int divisor);
    // Источник: пятно spot (DefaultTexture::Light) радиусом light.radius сложением.
    void add(Renderer& renderer, const Texture& spot, const PointLight& light) const;
    void end(Renderer& renderer);
    // Умножить мир на карту (BlendMode::Light) — на прямоугольник view, тот же, что у begin.
    void apply(Renderer& renderer, const RectF& view) const;
    void release(Renderer& renderer) { m_target.release(renderer); }

    [[nodiscard]] const RenderTarget& target() const noexcept { return m_target.target(); }

private:
    LightingTarget m_target;
};

// Силуэты персонажей для маски: прямоугольники с наклоном (shadowSilhouette) копятся за кадр и рисуются в маску
// по текстурам — одним вызовом рисования на текстуру («максимум» не зависит от порядка). Память копится и не
// освобождается между кадрами: без выделений за кадр.
class SilhouetteBatch {
public:
    void clear() noexcept;
    void add(const Texture& texture, const std::array<Vertex2D, 4>& quad);
    [[nodiscard]] std::size_t size() const noexcept { return m_quads.size(); }
    // Нарисовать всё режимом blend в текущий проход и очистить: «максимум» — в маску теней, обычный — стирание света в
    // ячейке атласа теней.
    void flush(Renderer& renderer, BlendMode blend = BlendMode::Max);

private:
    struct Quad {
        Texture texture;
        std::array<Vertex2D, 4> vertices;
    };
    std::vector<Quad> m_quads;
    std::vector<Vertex2D> m_vertices;
    std::vector<std::uint32_t> m_indices;
};

// Маска теней кадра.
class ShadowMask {
public:
    // Начать маску: цель «область вывода / divisor» RGBA8, прозрачная, вид — view. Силуэты рисуются в неё
    // с BlendMode::Max и чёрным множителем цвета (прозрачность — сила силуэта).
    bool begin(Renderer& renderer, const RectF& view, int divisor);
    void end(Renderer& renderer);
    // Размыть маску (мягкие края, высокое качество): blurTexture во вторую цель вдвое меньшего размера (radius — в
    // пикселях маски); apply берёт её. Вне прохода.
    void soften(Renderer& renderer, float radius);
    // Положить тени на мир: чёрный с прозрачностью маски × strength (0…1) на прямоугольник view.
    void apply(Renderer& renderer, const RectF& view, float strength) const;
    void release(Renderer& renderer);

    [[nodiscard]] const RenderTarget& target() const noexcept { return m_target.target(); }

private:
    LightingTarget m_target;
    LightingTarget m_soft;
    bool m_softened = false;
};

// Атлас теней от источников кадра: ячейки по cellSize пикселей, kAtlasColumns в ряд, цель RGBA16F (где есть).
// Пересоздаётся при смене числа рядов или размера ячейки (смена качества) — это ждёт GPU.
class LightShadowAtlas {
public:
    static constexpr int kAtlasColumns = 4;

    // Начать атлас на count ячеек: цель, проход с заливкой чёрным. false — цели нет или count == 0.
    bool begin(Renderer& renderer, int count, int cellSize);
    // Ячейка index для источника light: обрезка — по ячейке, вид — квадрат источника (2 радиуса), пятно spot
    // рисуется сразу. Дальше в ячейку рисуются силуэты (в координатах мира) — чёрным, обычным смешиванием.
    void beginCell(Renderer& renderer, int index, const Texture& spot, const PointLight& light) const;
    void end(Renderer& renderer);
    // Положить ячейку index на карту освещения (её проход открыт) — на квадрат источника, сложением.
    void add(Renderer& renderer, int index, const PointLight& light) const;
    void release(Renderer& renderer) { m_target.release(renderer); }

    [[nodiscard]] const RenderTarget& target() const noexcept { return m_target.target(); }
    // Ячейка index в пикселях атласа.
    [[nodiscard]] PixelRect cell(int index) const noexcept;

private:
    LightingTarget m_target;
    int m_cellSize = 0;
};

} // namespace rccfrg::render
