#pragma once

// Фильтры экрана (M13a): матрица цвета (тон, серость, сепия, яркость), размытие и волна. Фильтры мира задаёт сцена
// каждый кадр (Renderer::setWorldFilters), рендер применяет их по очереди в beginUi через две цели («пинг-понг»),
// последний — сразу в область вывода. Нет фильтров — нет и промежуточной цели (решение 4 плана M13). С M13e фильтр —
// и шейдер плагина (FilterKind::Shader, shader.hpp): в цепочке мира — после фильтров движка, а с целью «экран» — по
// всему кадру (Renderer::setScreenFilters).

#include <rccfrg/render/renderer.hpp>
#include <rccfrg/render/shader.hpp>

#include <array>

namespace rccfrg::render {

// Матрица цвета 4×5: out[i] = Σ m[i][j]·in[j] + m[i][4], каналы R, G, B, A от 0 до 1.
struct ColorMatrix {
    std::array<float, 20> m{1, 0, 0, 0, 0, //
                            0, 1, 0, 0, 0, //
                            0, 0, 1, 0, 0, //
                            0, 0, 0, 1, 0};

    [[nodiscard]] static ColorMatrix identity() noexcept { return {}; }
    // Сначала this, затем next: (next ∘ this).
    [[nodiscard]] ColorMatrix then(const ColorMatrix& next) const noexcept;
    [[nodiscard]] bool isIdentity() const noexcept;
    // Применить к цвету (тесты, предпросмотр на CPU).
    [[nodiscard]] Color apply(Color color) const noexcept;
};

// Тон экрана, как в редакторах RPG: red, green, blue — сдвиг каналов от −255 до 255, gray — серость от 0 до 255
// (сначала серость, затем сдвиг).
struct Tone {
    float red = 0.0f;
    float green = 0.0f;
    float blue = 0.0f;
    float gray = 0.0f;

    [[nodiscard]] bool isNeutral() const noexcept {
        return red == 0.0f && green == 0.0f && blue == 0.0f && gray == 0.0f;
    }
    // Линейный переход: t = 0 — from, 1 — to.
    [[nodiscard]] static Tone lerp(const Tone& from, const Tone& to, float t) noexcept;

    friend bool operator==(const Tone&, const Tone&) = default;
};

[[nodiscard]] ColorMatrix toneMatrix(const Tone& tone) noexcept;
// amount — от 0 (без изменений) до 1 (полностью серый или сепия).
[[nodiscard]] ColorMatrix grayscaleMatrix(float amount) noexcept;
[[nodiscard]] ColorMatrix sepiaMatrix(float amount) noexcept;
// factor — множитель яркости (1 — без изменений).
[[nodiscard]] ColorMatrix brightnessMatrix(float factor) noexcept;
// Цвет color поверх с непрозрачностью color.a (вспышка экрана): rgb' = rgb · (1 − a) + color · a.
[[nodiscard]] ColorMatrix flashMatrix(Color color) noexcept;

enum class FilterKind : std::uint8_t {
    Color,
    Blur,
    Wave,
    Shader // шейдер плагина (M13e): shader и shaderParams
};

// Фильтр экрана.
struct ScreenFilter {
    FilterKind kind = FilterKind::Color;
    ColorMatrix color; // Color
    // Blur — радиус в пикселях цели (мира — в пикселях промежуточной текстуры); Wave — размах сдвига строки в
    // пикселях цели.
    float strength = 0.0f;
    float frequency = 4.0f; // Wave: волн на высоту области
    float phase = 0.0f; // Wave: фаза, радианы
    // Blur: во сколько раз уменьшена промежуточная цель размытия (1 — полное разрешение, 2, 4 — дешевле).
    int downscale = 2;
    // Blur в Renderer::drawFilter: ось одного прохода — 0 — по горизонтали, 1 — по вертикали.
    int blurAxis = 0;
    // Shader: шейдер плагина вида Filter и его параметры.
    Shader shader;
    ShaderParams shaderParams;

    [[nodiscard]] static ScreenFilter colorMatrix(const ColorMatrix& matrix) noexcept {
        ScreenFilter filter;
        filter.color = matrix;
        return filter;
    }
    [[nodiscard]] static ScreenFilter blur(float radius, int downscale = 2) noexcept {
        ScreenFilter filter;
        filter.kind = FilterKind::Blur;
        filter.strength = radius;
        filter.downscale = downscale;
        return filter;
    }
    [[nodiscard]] static ScreenFilter custom(const Shader& shader, const ShaderParams& params) noexcept {
        ScreenFilter filter;
        filter.kind = FilterKind::Shader;
        filter.shader = shader;
        filter.shaderParams = params;
        return filter;
    }
    [[nodiscard]] static ScreenFilter wave(float amplitude, float frequency, float phase) noexcept {
        ScreenFilter filter;
        filter.kind = FilterKind::Wave;
        filter.strength = amplitude;
        filter.frequency = frequency;
        filter.phase = phase;
        return filter;
    }
};

} // namespace rccfrg::render
