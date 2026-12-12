#pragma once

#include <rccfrg/render/renderer.hpp>

#include <cstdint>

namespace rccfrg::render {

// Левый верхний угол видимой области мира в логических пикселях.
struct Camera2D {
    float x = 0.0f;
    float y = 0.0f;
};

// Округлить логическую координату до сетки пикселей при масштабе scale (физических пикселей
// экрана или промежуточной текстуры мира), чтобы пиксель-арт не «дрожал».
[[nodiscard]] float snapToPixels(float value, double scale) noexcept;

// Положение камеры по одной оси: цель по центру, но не за краем мира.
// Мир меньше видимой области — он по центру (камера уходит в минус).
[[nodiscard]] float cameraAxis(float target, float visible, float world) noexcept;

// Камера, следующая за целью (targetX, targetY) в мире worldWidth × worldHeight,
// с привязкой к сетке пикселей при масштабе scale (см. Renderer::worldSnapScale).
[[nodiscard]] Camera2D followCamera(float targetX, float targetY, float visibleWidth, float visibleHeight,
                                    float worldWidth, float worldHeight, double scale) noexcept;

// Плотность мира в «пиксель-арте» (шаг M13c, решение 12 плана M13): целое число пикселей промежуточной текстуры на
// логический пиксель при масштабе экрана scale и масштабе камеры zoom — ceil(scale × zoom), чтобы пиксели мира были
// одинаковыми. prescale — плотность при масштабе камеры 1 (увеличение текстуры мира, оно учитывает пределы GPU): при
// zoom = 1 — она. Если ceil дал бы текстуру больше, чем при масштабе 1, — floor(scale × zoom), но не меньше 1.
[[nodiscard]] int pixelArtDensity(double scale, double zoom, int prescale) noexcept;

// Вид мира на сетке пикселей промежуточной текстуры (шаг M13c): угол вида округляется вниз до пикселя текстуры, а
// дробная часть остаётся сдвигом при сведении на экран — картинка движется плавно, а спрайты в текстуре стоят на её
// сетке. density — пикселей текстуры на логический пиксель.
struct WorldViewLayout {
    RectF view; // вид прохода мира: угол на сетке, на пиксель текстуры шире и выше видимого (запас под сдвиг)
    float shiftX = 0.0f; // дробная часть угла в пикселях текстуры, 0…1: на столько сдвигается картинка при сведении
    float shiftY = 0.0f;
    double usedWidth = 0.0; // пикселей текстуры под видимой областью (без запаса)
    double usedHeight = 0.0;
};
[[nodiscard]] WorldViewLayout worldViewLayout(const RectF& view, double density) noexcept;

// Критически демпфированная пружина (шаг M13c): value идёт к target примерно за smoothTime секунд, без колебаний и
// без перелёта за цель. velocity — скорость (лп/с), её хранит вызывающий. smoothTime <= 0 — сразу в цель.
[[nodiscard]] float smoothDamp(float value, float target, float& velocity, float smoothTime, float dt) noexcept;

// Копии мира width × height, которые задевает вид view (зацикленная карта, M13c): по зацикленной оси — номера копий
// от first до last (копия k сдвинута на k × размер мира), по незацикленной — только копия 0.
struct WorldCopies {
    int firstX = 0;
    int lastX = 0;
    int firstY = 0;
    int lastY = 0;

    [[nodiscard]] int count() const noexcept { return (lastX - firstX + 1) * (lastY - firstY + 1); }
};
[[nodiscard]] WorldCopies worldCopies(const RectF& view, float width, float height, bool loopX, bool loopY) noexcept;

// Камера мира (шаг M13c, решение 12 плана M13): плавное следование, масштаб, тряска и прокрутка. Логика зовёт update
// каждый логический шаг (1/60 с), отрисовка берёт вид с интерполяцией между шагами (view).
//
// - Следование — критически демпфированная пружина (smoothDamp) с «мёртвой зоной» у центра: цель ходит в ней, не
//   сдвигая камеру. Время сглаживания 0 — камера держит цель точно, как до M13c.
// - Прокрутка — сдвиг центра от цели с постоянной скоростью (команда «Прокрутка карты»).
// - Масштаб — от kMinZoom до kMaxZoom, плавно за заданное число шагов; вид — видимая область / масштаб.
// - Тряска — по горизонтали, как в RPG Maker: сила и скорость 1–9; на положение героя и событий она не влияет.
// - У края незацикленной оси вид не выходит за мир (мир меньше вида — по центру). По зацикленной оси края нет: центр
//   держится в пределах мира и при переходе через край переносится на его размер, а к цели камера идёт к её
//   ближайшей копии — переход не виден. Переходы считаются (wrapsX, wrapsY): параллакс и погода от них не прыгают.
class Camera {
public:
    static constexpr float kMinZoom = 0.5f;
    static constexpr float kMaxZoom = 4.0f;
    static constexpr float kStep = 1.0f / 60.0f; // логический шаг, с

    struct Bounds {
        float width = 0.0f; // размер мира в логических пикселях
        float height = 0.0f;
        bool loopX = false;
        bool loopY = false;
    };

    void setBounds(const Bounds& bounds) noexcept { m_bounds = bounds; }
    [[nodiscard]] const Bounds& bounds() const noexcept { return m_bounds; }
    // Время сглаживания следования (с; 0 — без сглаживания) и мёртвая зона (лп от центра).
    void setSmoothing(float smoothTime, float deadZone) noexcept;
    [[nodiscard]] float smoothTime() const noexcept { return m_smoothTime; }

    // Сразу в точку (вход на карту, перенос, загрузка): без пружины и интерполяции; прокрутка — offset.
    void jumpTo(float x, float y) noexcept;
    // Шаг логики: центр идёт к цели (x, y) плюс сдвиг прокрутки; масштаб, тряска и прокрутка — на шаг.
    void update(float targetX, float targetY) noexcept;

    // Масштаб zoom (kMinZoom…kMaxZoom) за frames шагов (0 — сразу).
    void zoomTo(float zoom, int frames) noexcept;
    [[nodiscard]] float zoom(double alpha = 1.0) const noexcept;
    // Масштаб, к которому идёт камера (снимок сохранения).
    [[nodiscard]] float targetZoom() const noexcept { return m_zoomTo; }
    [[nodiscard]] bool zooming() const noexcept { return m_zoomLeft > 0; }

    // Прокрутка: сдвиг центра от цели к (x, y) лп со скоростью speed лп за шаг (<= 0 — сразу).
    void scrollTo(float x, float y, float speed) noexcept;
    [[nodiscard]] float scrollX() const noexcept { return m_scrollX; }
    [[nodiscard]] float scrollY() const noexcept { return m_scrollY; }
    // Сдвиг, к которому идёт прокрутка (снимок сохранения).
    [[nodiscard]] float scrollTargetX() const noexcept { return m_scrollToX; }
    [[nodiscard]] float scrollTargetY() const noexcept { return m_scrollToY; }
    [[nodiscard]] bool scrolling() const noexcept { return m_scrollX != m_scrollToX || m_scrollY != m_scrollToY; }

    // Тряска: сила и скорость 1–9, frames шагов. Сила 0 или frames 0 — снять.
    void shake(int power, int speed, int frames) noexcept;
    [[nodiscard]] bool shaking() const noexcept { return m_shakeLeft > 0 || m_shake != 0.0f; }
    [[nodiscard]] float shakeOffset(double alpha = 1.0) const noexcept;

    // Центр камеры (с интерполяцией), до тряски.
    [[nodiscard]] float centerX(double alpha = 1.0) const noexcept;
    [[nodiscard]] float centerY(double alpha = 1.0) const noexcept;
    // Вид кадра: visibleWidth × visibleHeight — видимая область при масштабе 1; с масштабом, тряской и краем мира.
    [[nodiscard]] RectF view(double alpha, float visibleWidth, float visibleHeight) const noexcept;
    // Камера стоит: центр в цели, нет масштабирования, тряски и прокрутки — вид можно привязать к пикселям.
    [[nodiscard]] bool settled() const noexcept;

    // Переходы центра через край зацикленной оси с начала (+1 — вправо или вниз).
    [[nodiscard]] std::int64_t wrapsX() const noexcept { return m_wrapsX; }
    [[nodiscard]] std::int64_t wrapsY() const noexcept { return m_wrapsY; }

private:
    // Ось следования: центр к цели с мёртвой зоной; size > 0 — зацикленная ось этой длины.
    struct Axis {
        float value = 0.0f;
        float previous = 0.0f;
        float velocity = 0.0f;
    };
    void follow(Axis& axis, float target, float size) const noexcept;
    // Перенести центр в пределы зацикленной оси; переходы — в wraps.
    static void wrap(Axis& axis, float size, std::int64_t& wraps) noexcept;

    Bounds m_bounds;
    float m_smoothTime = 0.0f;
    float m_deadZone = 0.0f;
    Axis m_x;
    Axis m_y;
    bool m_settled = true;
    std::int64_t m_wrapsX = 0;
    std::int64_t m_wrapsY = 0;

    float m_zoom = 1.0f;
    float m_zoomPrevious = 1.0f;
    float m_zoomFrom = 1.0f;
    float m_zoomTo = 1.0f;
    int m_zoomFrames = 0;
    int m_zoomLeft = 0;

    float m_scrollX = 0.0f;
    float m_scrollY = 0.0f;
    float m_scrollToX = 0.0f;
    float m_scrollToY = 0.0f;
    float m_scrollSpeed = 0.0f;

    float m_shake = 0.0f;
    float m_shakePrevious = 0.0f;
    float m_shakePower = 0.0f;
    float m_shakeSpeed = 0.0f;
    float m_shakeDirection = 1.0f;
    int m_shakeLeft = 0;
};

} // namespace rccfrg::render
