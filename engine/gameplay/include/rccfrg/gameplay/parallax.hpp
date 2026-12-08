#pragma once

// Слои параллакса на экране карты (шаг M13c, решение 11 плана M13): нынешние слои — из карты при входе, после
// команды «Параллакс» — изменённые (они же — в снимке сохранения), их текстуры с повтором за краями и отрисовка.
//
// Слой по оси: экранный сдвиг картинки — factor · (край вида) − автопрокрутка · время. Край вида берётся без переходов
// камеры через край зацикленной карты (непрерывный), поэтому повторяющийся слой на ней бесшовен. Повтор по оси —
// один прямоугольник на весь вид, сдвиг — в координатах текстуры (адресация REPEAT, render::repeating); без повтора —
// картинка одна. Положение — на сетке привязки мира (как у персонажей): пиксель-арт не дрожит.

#include <rccfrg/core/resources.hpp>
#include <rccfrg/data/parallax.hpp>
#include <rccfrg/render/renderer.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace rccfrg::gameplay {

class ResourceCache;

// Слой по одной оси: где рисуется (лп мира), с какого места картинки (тексели, за краем — повтор) и какой длины.
// length 0 — слой не виден.
struct ParallaxSpan {
    float start = 0.0f;
    float source = 0.0f;
    float length = 0.0f;
};

// Положение слоя по оси. viewStart, viewLength — вид мира (как у камеры, после переходов через край), unwrapped — тот
// же край вида без переходов; factor — коэффициент прокрутки, drift — сдвиг автопрокрутки (лп); size — размер
// картинки (тексели = лп); repeat — повтор по оси; snapScale — сетка привязки (Renderer::worldSnapScale).
[[nodiscard]] ParallaxSpan parallaxSpan(float viewStart, double unwrapped, float viewLength, double factor,
                                        double drift, float size, bool repeat, double snapScale) noexcept;

// Картинка слоя: с повтором хотя бы по одной оси — текстура с адресацией REPEAT (ResourceCache::repeatingTexture),
// иначе обычная (у края картинки фильтр не берёт пиксели с другой стороны). Пустая картинка — пустой хэндл.
[[nodiscard]] core::Handle<render::Texture> parallaxTexture(ResourceCache& resources, const data::ParallaxLayer& layer);

// Кадр слоёв: вид мира, его край без переходов, время карты (логических шагов по 1/60 с, с долей кадра), сетка
// привязки.
struct ParallaxFrame {
    render::RectF view;
    double unwrappedX = 0.0;
    double unwrappedY = 0.0;
    double ticks = 0.0;
    double snapScale = 1.0;
};

class Parallax {
public:
    using Layers = std::array<data::ParallaxLayer, data::kMaxParallaxLayers>;

    // Слои карты при входе (или из снимка): до kMaxParallaxLayers по порядку, остальные пусты. Текстуры — из кэша
    // ресурсов (prepare карты их уже загрузил), неготовая рисуется, когда загрузится.
    void reset(ResourceCache& resources, std::span<const data::ParallaxLayer> layers);
    void reset(ResourceCache& resources, const Layers& layers);
    // Команда «Параллакс»: слой index (0…3) — новый; пустая картинка — слой скрыт.
    void set(ResourceCache& resources, std::size_t index, const data::ParallaxLayer& layer);
    [[nodiscard]] const Layers& layers() const noexcept { return m_layers; }
    [[nodiscard]] bool empty() const noexcept;
    // Картинка какого-то слоя ещё грузится (редактор не считает такие кадры для --frames).
    [[nodiscard]] bool loading() const noexcept;

    // Нарисовать слои place по порядку (вид мира уже задан). Картинка не загрузилась — слой не рисуется (ошибка — в
    // журнал, один раз).
    void draw(render::Renderer& renderer, data::ParallaxPlace place, const ParallaxFrame& frame);

private:
    Layers m_layers;
    std::array<core::Handle<render::Texture>, data::kMaxParallaxLayers> m_textures;
    std::array<bool, data::kMaxParallaxLayers> m_reported{}; // ошибка картинки уже в журнале
};

} // namespace rccfrg::gameplay
