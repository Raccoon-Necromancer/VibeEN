#pragma once

// Освещение и тени карты (шаг M13d, решения 13 и 14 плана M13) — общие для игры (MapScene) и предпросмотра
// «Вид → Освещение и тени» в окне карты редактора.
//
// Кадр:
//  1. beginFrame — как светит в этом кадре (LightingSetup: режим карты, окружение, солнце, сила теней) и вид мира;
//  2. источники — addLight (события, герой, плагины) и addTileLights (тайлы со светом, собранные по чанкам при build:
//     в кадре перебираются только чанки у вида), не больше kMaxVisibleLights — сверх предела самые слабые не рисуются;
//  3. отбрасывающие тень — addCharacterShadow (силуэт кадра, наклонённый от ног; без солнца — круглое пятно под
//     ногами), addTileShadow (тайловое событие с флажком «тень») и addShadowtileShadow (часть тенетайла, доработка
//     M13d: наклон от линии ног мультитайла);
//  4. render — маска теней (тени от солнца и пятна), атлас теней от источников (у сильнейших источников с
//     отбрасывающими тень рядом — тень гасит их свет) и карта освещения в своих целях, до мира (render/lighting.hpp);
//  5. на мир — applyShadows (после нижних слоёв, перед персонажами и тенетайлами) и applyLight (после персонажей и
//     верхних слоёв, до погоды).
//
// Режим карты «нет» — ни целей, ни проходов: enabled() == false, render и apply ничего не делают.

#include <rccfrg/data/lighting.hpp>
#include <rccfrg/data/map.hpp>
#include <rccfrg/data/save_file.hpp>
#include <rccfrg/data/tile_table.hpp>
#include <rccfrg/gameplay/shadowtiles.hpp>
#include <rccfrg/render/camera.hpp>
#include <rccfrg/render/lighting.hpp>
#include <rccfrg/render/renderer.hpp>
#include <rccfrg/render/tilemap.hpp>

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

namespace rccfrg::gameplay {

// Видимых источников за кадр не больше: сверх — самые слабые (радиус × яркость) не рисуются.
inline constexpr std::size_t kMaxVisibleLights = 256;
// Источников с тенями за кадр (доработка M13d) — на высоком качестве; на среднем — вдвое, на низком — вчетверо
// меньше (делитель целей). Сильнейшие из тех, у кого в радиусе есть отбрасывающий тень; остальные светят без теней.
inline constexpr int kMaxShadowedLights = 16;
// Ячейка атласа теней от источников, пикселей, — на высоком качестве; на среднем и низком — меньше по делителю.
inline constexpr int kLightShadowCell = 256;
// Высота источника над землёй, в клетках: от неё — длина тени от источника (render::lightShadow).
inline constexpr float kLightHeight = 1.5f;

// Как светит в кадре.
struct LightingSetup {
    data::LightingMode mode = data::LightingMode::None;
    render::Color ambient{1.0f, 1.0f, 1.0f, 1.0f}; // цвет окружения 0…1 по каналам
    float shadowStrength = 0.0f; // 0…1
    render::SunShadow sun; // направление и длина теней от солнца; none — солнца нет
    // Доля теней от солнца: 1 — силуэты, 0 — круглые пятна; между — солнце у горизонта (одни гаснут, другие
    // проявляются, тени не прыгают).
    float sunWeight = 0.0f;
    // Доля яркости источников света: в помещении — 1; на улице днём — 0 (фонари не видны при солнце), к вечеру
    // разгорается по темноте окружения, ночью — 1.
    float lightScale = 1.0f;

    [[nodiscard]] bool enabled() const noexcept { return mode != data::LightingMode::None; }
};

// Освещение карты в час hour (0–24, дробный): улица — по кривой суток, помещение — окружение и сила теней карты без
// солнца, «нет» — выключено.
[[nodiscard]] LightingSetup lightingSetup(const data::MapLightingDef& map, const data::DayTimeDef& time,
                                          double hour) noexcept;
// Делитель разрешения целей по качеству эффектов: высокое — 1, среднее — 2, низкое — 4.
[[nodiscard]] int lightingDivisor(data::EffectsQuality quality) noexcept;
// Цвет "#rrggbb" в 0…1; ошибка — белый.
[[nodiscard]] render::Color hexColor(std::string_view hex) noexcept;
// Зерно мерцания клетки (тайл со светом): одно и то же на всех платформах.
[[nodiscard]] std::uint32_t cellSeed(int x, int y) noexcept;

class MapLighting {
public:
    // Источники света тайлов карты — по чанкам (таблица — та, из которой построена графика карты). Правка карты в
    // редакторе — build заново.
    void build(const data::MapDef& map, const data::MapTileTable& table, float tileSize);
    void clear();
    [[nodiscard]] std::size_t tileLightCount() const noexcept { return m_tileLightCount; }

    // Начать кадр: view — вид мира (лп), seconds — время для мерцания, time — время карты в шагах (кадр анитайлов).
    // Списки прошлого кадра очищаются (память остаётся: без выделений за кадр).
    void beginFrame(const LightingSetup& setup, const render::RectF& view, double seconds, std::uint64_t time);
    [[nodiscard]] const LightingSetup& setup() const noexcept { return m_setup; }
    [[nodiscard]] bool enabled() const noexcept { return m_setup.enabled(); }

    // Источник света с центром в x, y (лп; сдвиг источника прибавляется), seed — зерно мерцания, owner — чей он
    // (entityOwner, shadowtileOwner; 0 — ничей): тени своего хозяина он не даёт (фонарь героя — героя). Вне вида —
    // пропуск.
    void addLight(const data::LightSource& light, float x, float y, std::uint32_t seed, std::uint64_t owner = 0);
    // Источники тайлов у вида — в каждой копии зацикленной карты (copies — как у тайлов).
    void addTileLights(const render::WorldCopies& copies, float mapWidth, float mapHeight);
    // Тень персонажа: кадр target (лп) с текстурными координатами uv (доли текстуры), ноги — footX, footY.
    void addCharacterShadow(const render::Texture& texture, const render::RectF& target, const render::RectF& uv,
                            float footX, float footY, std::uint64_t owner = 0);
    // Тень тайлового события: клетка target с uv — наклоном от нижнего края, как у персонажа; без солнца — пятно.
    void addTileShadow(const render::Texture& texture, const render::RectF& target, const render::RectF& uv,
                       std::uint64_t owner = 0);
    // Тень части тенетайла (доработка M13d): клетка target с uv — наклоном от линии ног мультитайла (части сходятся
    // без шва); без солнца — пятно под нижним рядом. Клетка автотайла с тенью — по силуэту на четвертинку, пятно (spot)
    // — у одной из них.
    void addShadowtileShadow(const render::Texture& texture, const render::RectF& target, const render::RectF& uv,
                             const ShadowtilePiece& piece, float offsetX, float offsetY, bool spot = true);

    // Маска теней, атлас теней от источников и карта освещения — в свои цели, до мира. blob — текстура пятна тени
    // (SoftDot), spot — пятна света (Light), divisor — делитель целей по качеству (от него и число источников с тенями,
    // и размер их ячеек), soft — размыть маску (высокое качество).
    void render(render::Renderer& renderer, const render::Texture& spot, const render::Texture& blob, int divisor,
                bool soft);
    void applyShadows(render::Renderer& renderer) const;
    void applyLight(render::Renderer& renderer) const;
    // Цели — освободить (уход со сцены, смена проекта). Ждёт GPU.
    void release(render::Renderer& renderer);

    // Отрисовано в последнем кадре: источников, теней (персонажи, тайловые события, части тенетайлов) и источников
    // с тенями.
    [[nodiscard]] int lightsDrawn() const noexcept { return m_lightsDrawn; }
    [[nodiscard]] int shadowsDrawn() const noexcept { return m_shadowsDrawn; }
    [[nodiscard]] int lightShadowsDrawn() const noexcept { return m_lightShadowsDrawn; }
    // Вид целей кадра (вид мира с запасом): по нему и накладываются.
    [[nodiscard]] const render::RectF& targetView() const noexcept { return m_targetView; }

private:
    struct TileLight {
        float x = 0.0f; // середина клетки, лп
        float y = 0.0f;
        int tile = 0; // тайл таблицы
        std::uint32_t seed = 0;
        std::uint64_t owner = 0; // мультитайл тенетайла со светом (фонарь) — его не затеняет
    };
    struct Lit {
        render::PointLight light;
        float weight = 0.0f; // радиус × яркость: кто слабее, тот не рисуется сверх предела
        std::uint64_t owner = 0;
        int cell = -1; // ячейка атласа теней; −1 — без теней
    };
    struct Blob {
        render::RectF rect;
        float alpha = 1.0f;
    };
    // Отбрасывающий тень — для теней от источников.
    struct Caster {
        render::Texture texture;
        render::RectF target;
        render::RectF uv;
        float footX = 0.0f;
        float footY = 0.0f;
        float reach = 0.0f; // насколько тень может достать за пределы ног: наибольшая сторона кадра
        std::uint64_t owner = 0;
    };

    void push(const render::PointLight& light, std::uint64_t owner);
    // Силуэт и пятно от солнца и запись для теней от источников.
    void addCaster(const render::Texture& texture, const render::RectF& target, const render::RectF& uv, float footX,
                   float footY, float blobWidth, std::uint64_t owner);
    [[nodiscard]] bool reaches(const Caster& caster, const Lit& lit) const noexcept;
    // Атлас теней от источников: выбрать до limit источников и нарисовать их ячейки. Возвращает, сколько выбрано.
    int renderLightShadows(render::Renderer& renderer, const render::Texture& spot, int limit, int cellSize);

    const data::MapTileTable* m_table = nullptr;
    float m_tileSize = 0.0f;
    int m_chunksX = 0;
    int m_chunksY = 0;
    float m_maxRadius = 0.0f; // самый большой радиус тайлов: на столько за вид смотрят чанки
    std::vector<std::vector<TileLight>> m_chunks; // [y * m_chunksX + x]
    std::size_t m_tileLightCount = 0;

    LightingSetup m_setup;
    render::RectF m_view;
    render::RectF m_targetView;
    double m_seconds = 0.0;
    std::uint64_t m_time = 0;
    std::vector<Lit> m_lights;
    std::vector<Blob> m_blobs;
    std::vector<Caster> m_casters;
    render::SilhouetteBatch m_silhouettes;
    render::SilhouetteBatch m_lightSilhouettes;
    int m_shadowCasters = 0;

    render::LightMap m_lightMap;
    render::ShadowMask m_shadowMask;
    render::LightShadowAtlas m_lightShadows;
    bool m_lightReady = false;
    bool m_shadowsReady = false;
    int m_lightsDrawn = 0;
    int m_shadowsDrawn = 0;
    int m_lightShadowsDrawn = 0;
};

} // namespace rccfrg::gameplay
