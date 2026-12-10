#pragma once

// Погода (шаг M13b, решение 9 плана M13): дождь, гроза, снег или эффект раздела «Частицы» с флажком «на весь
// экран» — на своей системе частиц.
//
//   Weather weather;
//   weather.bind({effectById, textureFor});           // эффекты базы данных и текстуры частиц
//   weather.set({data::WeatherKind::Rain, 5}, 120);   // дождь силой 5 — плавно за 2 секунды
//   weather.update();                                 // шаг логики карты
//   weather.draw(renderer, view);                     // проход мира, поверх частиц карты
//   renderer.setWorldFilters(screen.filters(..., weather.colorMatrix()));
//
// Частицы привязаны к экрану (вид камеры), но при движении камеры смещаются в обратную сторону и выходят с другого
// края: дождь не «едет» вместе с героем, а экран всегда заполнен.
//
// Смена вида или силы — переход: новая погода набирает частоту рождения от 0 до полной, прежняя гаснет за то же
// время, её частицы долетают. Дождь слегка темнит мир; гроза — дождь гуще и косее, темнее, с молниями через
// случайные промежутки (зерно — setSeed: сценарии CI повторяемы); на каждую молнию takeThunder один раз отвечает
// true — пора играть гром.
//
// Погода — состояние игры: живёт в MapContext, переживает переход между картами (вид при входе задаёт карта) и
// лежит в снимке сохранения. Идёт только на карте: в меню и бою шагов карты нет.

#include <rccfrg/data/particles.hpp>
#include <rccfrg/data/weather.hpp>
#include <rccfrg/render/filters.hpp>
#include <rccfrg/render/renderer.hpp>
#include <rccfrg/scene/particles.hpp>

#include <array>
#include <cstdint>
#include <functional>
#include <memory>

namespace rccfrg::gameplay {

// Зерно молний от времени игры: в игре гроза каждый раз своя, сценарий CI повторяется.
[[nodiscard]] std::uint64_t weatherSeed(std::uint64_t playFrames) noexcept;

class Weather {
public:
    // Частиц погоды не больше (на высоком качестве эффектов).
    static constexpr int kCapacity = 2048;
    // Запас вокруг вида: частицы рождаются и переносятся в нём, край экрана не пустеет.
    static constexpr float kMargin = 48.0f;
    // Частиц встроенной погоды и эффекта — столько, сколько задано, на вид 1280 × 720 (безопасная область экрана);
    // на виде больше или меньше — пропорционально площади, от четверти до 2,5 раза: дождь одинаково густой на
    // широком телефоне, на компьютере и в окне карты редактора при любом масштабе.
    static constexpr float kReferenceWidth = 1280.0f;
    static constexpr float kReferenceHeight = 720.0f;
    static constexpr float kMinAreaScale = 0.25f;
    static constexpr float kMaxAreaScale = 2.5f;

    // Эффект раздела «Частицы» по ID (nullptr — нет) и текстура частиц эмиттера.
    struct Sources {
        std::function<const data::ParticleEmitter*(int)> effect;
        std::function<render::Texture(const data::ParticleEmitter&)> texture;
    };

    Weather();
    Weather(Weather&&) noexcept = default;
    Weather& operator=(Weather&&) noexcept = default;

    void bind(Sources sources);

    // Погода к setting за frames шагов логики (0 — сразу; частицы прежней долетают).
    void set(const data::WeatherSetting& setting, int frames);
    // Сразу и без частиц прежней (вход на карту, загрузка, новая игра).
    void reset(const data::WeatherSetting& setting = {});
    // Погода, к которой идёт переход (после него — текущая).
    [[nodiscard]] const data::WeatherSetting& current() const noexcept { return m_current.setting; }
    // Идёт переход.
    [[nodiscard]] bool changing() const noexcept { return m_step < m_frames; }
    // Зерно молний: интервалы и задержка грома.
    void setSeed(std::uint64_t seed) noexcept;

    // Шаг логики (1/60 с).
    void update();
    // Нарисовать частицы погоды (проход мира, вид view в пикселях мира): движение вида с прошлого раза сдвигает их.
    // tint — множитель цвета частиц (M13d: окружение карты с освещением — ночью капли тёмные).
    void draw(render::Renderer& renderer, const render::RectF& view, const render::Color& tint = {});
    // Вид перенесён на (dx, dy) без движения камеры (переход через край зацикленной карты, M13c): частицы на экране
    // остаются на месте.
    void shiftView(float dx, float dy) noexcept {
        m_viewX += dx;
        m_viewY += dy;
    }
    // Затемнение дождя и грозы и вспышка молнии — матрица цвета мира (единичная без дождя и грозы).
    [[nodiscard]] render::ColorMatrix colorMatrix() const noexcept;
    // Молния ударила на этом шаге (лог, сценарии CI).
    [[nodiscard]] bool struck() const noexcept { return m_flashAge == 0; }
    // Гром пора играть (через 0,25–1 с после молнии). true — один раз на молнию.
    [[nodiscard]] bool takeThunder() noexcept;

    // Доля частиц по качеству эффектов (0.05…1).
    void setDensity(double density) noexcept;
    [[nodiscard]] int particleCount() const noexcept { return m_particles ? m_particles->alive() : 0; }
    // Сила погоды сейчас: доля полной частоты новой погоды (0…1, тесты и F3).
    [[nodiscard]] float intensity() const noexcept { return m_current.scale; }
    // Затемнение дождя или грозы сейчас (0 — нет) и яркость вспышки молнии (0…1).
    [[nodiscard]] float darkness() const noexcept;
    [[nodiscard]] float lightning() const noexcept { return m_flash; }
    // Размер вида, по которому рождаются частицы (тесты; задаёт draw).
    void setViewSize(float width, float height);

    // Эмиттеры встроенной погоды (редактор и тесты): дождь (с грозой — гуще и косее) и снег — ближний и дальний
    // слои (layer 0 и 1). Область рождения — вид width × height с запасом.
    [[nodiscard]] static data::ParticleEmitter rainEmitter(int power, bool storm, float width, float height);
    [[nodiscard]] static data::ParticleEmitter snowEmitter(int power, int layer, float width, float height);

private:
    // Погода со своими эффектами частиц: до двух (снег — два слоя).
    struct Layer {
        data::WeatherSetting setting;
        std::array<scene::ParticleHandle, 2> handles{};
        float scale = 0.0f; // доля полной частоты
        float from = 0.0f;
        float to = 0.0f;
    };

    void start(Layer& layer);
    void stop(Layer& layer) noexcept;
    void applyScale(Layer& layer) noexcept;
    // Набрать частицы, будто погода идёт уже 3 секунды.
    void prewarm();
    // Доля площади вида от 1280 × 720 в пределах kMinAreaScale…kMaxAreaScale.
    [[nodiscard]] float areaScale() const noexcept;
    [[nodiscard]] float nextUnit() noexcept;
    [[nodiscard]] int nextLightning() noexcept;
    void updateStorm();

    Sources m_sources;
    // Система частиц — в куче (MapContext переносится при создании) и только с первой погодой: без погоды (и с
    // выключенной возможностью «Погода», M14b) её нет.
    std::unique_ptr<scene::ParticleSystem> m_particles;
    double m_density = 1.0;
    // Система частиц (создаётся при первом обращении).
    scene::ParticleSystem& particles();
    Layer m_current; // новая погода (после перехода — единственная)
    Layer m_previous; // гаснущая прежняя
    int m_frames = 0;
    int m_step = 0;
    float m_width = 1280.0f;
    float m_height = 720.0f;
    bool m_hasView = false;
    bool m_prewarmed = false; // частицы набраны reset, рисования с тех пор не было
    float m_viewX = 0.0f;
    float m_viewY = 0.0f;
    // Гроза: шагов до молнии, возраст вспышки (-1 — нет), её яркость, шагов до грома (-1 — нет).
    std::uint64_t m_random = 0;
    int m_lightningIn = -1;
    int m_flashAge = -1;
    float m_flash = 0.0f;
    int m_thunderIn = -1;
    bool m_thunder = false;
};

} // namespace rccfrg::gameplay
