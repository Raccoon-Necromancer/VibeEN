#version 450

// Разделимое гауссово размытие (M13a), один проход — по одной оси. params[0].xy — шаг между выборками
// в текстурных координатах (направление × размер текселя × радиус / 4). Девять выборок с весами гаусса
// (σ ≈ 2 шага); линейный фильтр источника сглаживает промежутки между ними.
layout(set = 0, binding = 0) uniform sampler2D uTexture;

layout(push_constant) uniform Constants {
    vec4 view;
    vec4 colorMul;
    vec2 offset;
    vec2 reserved;
    vec4 params[5];
} pc;

layout(location = 0) in vec2 vTexCoord;
layout(location = 1) in vec2 vBase;

layout(location = 0) out vec4 outColor;

void main() {
    const float weights[5] = float[](0.2270270, 0.1945946, 0.1216216, 0.0540540, 0.0162162);
    const vec2 stepUv = pc.params[0].xy;
    vec4 sum = texture(uTexture, vTexCoord) * weights[0];
    for (int i = 1; i < 5; ++i) {
        const vec2 shift = stepUv * float(i);
        sum += texture(uTexture, vTexCoord + shift) * weights[i];
        sum += texture(uTexture, vTexCoord - shift) * weights[i];
    }
    outColor = sum * pc.colorMul;
}
