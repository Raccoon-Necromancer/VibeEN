#version 450

// Матрица цвета 4×5 (M13a): тон RGB, серость, сепия, яркость. Строки матрицы — params[0..3],
// сдвиг — params[4]: out[i] = dot(params[i], color) + params[4][i]. Результат умножается на colorMul.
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
    const vec4 color = texture(uTexture, vTexCoord);
    const vec4 result = vec4(dot(pc.params[0], color), dot(pc.params[1], color), dot(pc.params[2], color),
                             dot(pc.params[3], color)) + pc.params[4];
    outColor = clamp(result, 0.0, 1.0) * pc.colorMul;
}
