#version 450

// Волна по строкам (M13a): сон, жара, вода. params[0]: x — размах сдвига строки в текстурных координатах,
// y — число волн на высоту области, z — фаза (радианы, растёт со временем).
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
    const float shift = pc.params[0].x * sin(vBase.y * pc.params[0].y * 6.2831853 + pc.params[0].z);
    // Сдвиг не выходит за использованную часть источника: на краю — край, а не соседний мусор.
    const vec2 lo = pc.view.zw;
    const vec2 hi = pc.view.zw + pc.view.xy;
    const vec2 uv = clamp(vTexCoord + vec2(shift, 0.0), min(lo, hi), max(lo, hi));
    outColor = texture(uTexture, uv) * pc.colorMul;
}
