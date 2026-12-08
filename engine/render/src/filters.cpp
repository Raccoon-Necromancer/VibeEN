#include <rccfrg/render/filters.hpp>

#include <algorithm>
#include <cstddef>

namespace rccfrg::render {

ColorMatrix ColorMatrix::then(const ColorMatrix& next) const noexcept {
    // Строка i результата: next[i] · (this как аффинное преобразование).
    ColorMatrix out;
    for (std::size_t row = 0; row < 4; ++row) {
        for (std::size_t column = 0; column < 5; ++column) {
            float sum = column == 4 ? next.m[row * 5 + 4] : 0.0f;
            for (std::size_t k = 0; k < 4; ++k) {
                sum += next.m[row * 5 + k] * m[k * 5 + column];
            }
            out.m[row * 5 + column] = sum;
        }
    }
    return out;
}

bool ColorMatrix::isIdentity() const noexcept {
    return m == ColorMatrix{}.m;
}

Color ColorMatrix::apply(Color color) const noexcept {
    const std::array<float, 4> in{color.r, color.g, color.b, color.a};
    std::array<float, 4> out{};
    for (std::size_t row = 0; row < 4; ++row) {
        float sum = m[row * 5 + 4];
        for (std::size_t k = 0; k < 4; ++k) {
            sum += m[row * 5 + k] * in[k];
        }
        out[row] = std::clamp(sum, 0.0f, 1.0f);
    }
    return {out[0], out[1], out[2], out[3]};
}

Tone Tone::lerp(const Tone& from, const Tone& to, float t) noexcept {
    const auto mix = [t](float a, float b) { return a + (b - a) * t; };
    return {mix(from.red, to.red), mix(from.green, to.green), mix(from.blue, to.blue), mix(from.gray, to.gray)};
}

ColorMatrix flashMatrix(Color color) noexcept {
    const float a = std::clamp(color.a, 0.0f, 1.0f);
    const float keep = 1.0f - a;
    ColorMatrix matrix;
    matrix.m = {keep, 0,    0,    0, color.r * a, //
                0,    keep, 0,    0, color.g * a, //
                0,    0,    keep, 0, color.b * a, //
                0,    0,    0,    1, 0};
    return matrix;
}

ColorMatrix grayscaleMatrix(float amount) noexcept {
    // Яркость по Rec. 601 — как у привычной «серости» экрана.
    const float a = std::clamp(amount, 0.0f, 1.0f);
    const float lr = 0.299f * a;
    const float lg = 0.587f * a;
    const float lb = 0.114f * a;
    const float keep = 1.0f - a;
    ColorMatrix matrix;
    matrix.m = {keep + lr, lg,        lb,        0, 0, //
                lr,        keep + lg, lb,        0, 0, //
                lr,        lg,        keep + lb, 0, 0, //
                0,         0,         0,         1, 0};
    return matrix;
}

ColorMatrix sepiaMatrix(float amount) noexcept {
    const float a = std::clamp(amount, 0.0f, 1.0f);
    const float keep = 1.0f - a;
    ColorMatrix matrix;
    matrix.m = {keep + 0.393f * a,
                0.769f * a,
                0.189f * a,
                0,
                0, //
                0.349f * a,
                keep + 0.686f * a,
                0.168f * a,
                0,
                0, //
                0.272f * a,
                0.534f * a,
                keep + 0.131f * a,
                0,
                0, //
                0,
                0,
                0,
                1,
                0};
    return matrix;
}

ColorMatrix brightnessMatrix(float factor) noexcept {
    ColorMatrix matrix;
    matrix.m[0] = factor;
    matrix.m[6] = factor;
    matrix.m[12] = factor;
    return matrix;
}

ColorMatrix toneMatrix(const Tone& tone) noexcept {
    ColorMatrix matrix = grayscaleMatrix(std::clamp(tone.gray, 0.0f, 255.0f) / 255.0f);
    matrix.m[4] = std::clamp(tone.red, -255.0f, 255.0f) / 255.0f;
    matrix.m[9] = std::clamp(tone.green, -255.0f, 255.0f) / 255.0f;
    matrix.m[14] = std::clamp(tone.blue, -255.0f, 255.0f) / 255.0f;
    return matrix;
}

} // namespace rccfrg::render
