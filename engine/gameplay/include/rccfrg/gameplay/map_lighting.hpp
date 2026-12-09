#pragma once

// Освещение и тени карты (шаг M13d, решения 13 и 14 плана M13) — общие для игры (MapScene) и предпросмотра
// «Вид → Освещение и тени» в окне карты редактора.
//
// Кадр:
//  1. beginFrame — как светит в этом кадре (LightingSetup: режим карты, окружение, солнце, сила теней) и вид мира;
//  2. источники — addLight (события, герой, плагины) и addTileLights (тайлы со светом, собранные по чанкам при build:
//     в кадре перебираются только чанки у вида), не больше kMaxVisibleLights — сверх предела самые слабые не рисуются;
//  3. тени — addCharacterShadow (силуэт кадра, наклонённый от ног по солнцу; без солнца — круглое пятно под ногами),
//     addTileShadow (тайловое событие с флажком «тень»), тени слоёв тайлов с флажком «отбрасывает тень» рисует сцена
//     функцией drawShadowLayers в render — силуэтом со сдвигом по солнцу (множитель и сдвиг меша);
//  4. render — маска теней и карта освещения в своих целях, до мира (render/lighting.hpp);
//  5. на мир — applyShadows (после нижних слоёв, перед первым слоем с флажком и перед персонажами) и applyLight
//     (после персонажей и верхних слоёв, до погоды).
//
// Режим карты «нет» — ни целей, ни проходов: enabled() == false, render и apply ничего не делают.

#include <rccfrg/data/lighting.hpp>
#include <rccfrg/data/map.hpp>
#include <rccfrg/data/save_file.hpp>
#include <rccfrg/data/tile_table.hpp>
#include <rccfrg/render/camera.hpp>
#include <rccfrg/render/lighting.hpp>
#include <rccfrg/render/renderer.hpp>
#include <rccfrg/render/tilemap.hpp>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string_view>
#include <vector>

namespace rccfrg::gameplay {

// Видимых источников за кадр не больше: сверх — самые слабые (радиус × яркость) не рисуются.
inline constexpr std::size_t kMaxVisibleLights = 256;
// Высота тайла, отбрасывающего тень, в клетках: сдвиг силуэта — не дальше её (render::tileShadowShift). Полклетки —
// тень низкого предмета (камень, пень) не отрывается от него, у высокого (дерево, дом) — видна из-за него.
inline constexpr float kTileShadowHeight = 0.5f;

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

    // Источник света с центром в x, y (лп; сдвиг источника прибавляется), seed — зерно мерцания. Вне вида — пропуск.
    void addLight(const data::LightSource& light, float x, float y, std::uint32_t seed);
    // Источники тайлов у вида — в каждой копии зацикленной карты (copies — как у тайлов).
    void addTileLights(const render::WorldCopies& copies, float mapWidth, float mapHeight);
    // Тень персонажа: кадр target (лп) с текстурными координатами uv (доли текстуры), ноги — footX, footY.
    void addCharacterShadow(const render::Texture& texture, const render::RectF& target, const render::RectF& uv,
                            float footX, float footY);
    // Тень тайлового события: клетка target с uv — сдвигом по солнцу, как у слоёв; без солнца — пятно.
    void addTileShadow(const render::Texture& texture, const render::RectF& target, const render::RectF& uv);

    // Маска теней и карта освещения — в свои цели, до мира. blob — текстура пятна тени (SoftDot), spot — пятна света
    // (Light). drawShadowLayers(params) рисует слои с флажком «отбрасывает тень» в маску с этими множителем, сдвигом и
    // смешиванием (вызывается, только если солнце есть) и возвращает, сколько слоёв нарисовала; пустая — без слоёв.
    // soft — размыть маску (высокое качество).
    void render(render::Renderer& renderer, const render::Texture& spot, const render::Texture& blob, int divisor,
                bool soft, const std::function<int(const render::MeshDrawParams&)>& drawShadowLayers);
    void applyShadows(render::Renderer& renderer) const;
    void applyLight(render::Renderer& renderer) const;
    // Цели — освободить (уход со сцены, смена проекта). Ждёт GPU.
    void release(render::Renderer& renderer);

    // Отрисовано в последнем кадре: источников и теней (персонажи, тайловые события, слои с флажком).
    [[nodiscard]] int lightsDrawn() const noexcept { return m_lightsDrawn; }
    [[nodiscard]] int shadowsDrawn() const noexcept { return m_shadowsDrawn; }
    // Вид целей кадра (вид мира с запасом): по нему и накладываются.
    [[nodiscard]] const render::RectF& targetView() const noexcept { return m_targetView; }

private:
    struct TileLight {
        float x = 0.0f; // середина клетки, лп
        float y = 0.0f;
        int tile = 0; // тайл таблицы
        std::uint32_t seed = 0;
    };
    struct Lit {
        render::PointLight light;
        float weight = 0.0f; // радиус × яркость: кто слабее, тот не рисуется сверх предела
    };
    struct Blob {
        render::RectF rect;
        float alpha = 1.0f;
    };

    void push(const render::PointLight& light);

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
    render::SilhouetteBatch m_silhouettes;
    int m_shadowCasters = 0;

    render::LightMap m_lightMap;
    render::ShadowMask m_shadowMask;
    bool m_lightReady = false;
    bool m_shadowsReady = false;
    int m_lightsDrawn = 0;
    int m_shadowsDrawn = 0;
};

} // namespace rccfrg::gameplay
