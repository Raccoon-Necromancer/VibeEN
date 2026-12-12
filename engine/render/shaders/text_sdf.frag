#version 450

// SDF-текст (M13e): страница атласа хранит поле расстояний глифа (0,5 — контур, больше — внутри, Font::rasterizeSdf).
// Край — порог params[0].x (меньше 0,5 — шире: обводка), сглаживание — по производной экрана (fwidth): край чёткий при
// любом увеличении; params[0].y — ещё мягкость (свечение), доля поля.
layout(set = 0, binding = 0) uniform sampler2D uTexture;

layout(push_constant) uniform Constants {
    vec4 view;
    vec4 colorMul;
    vec2 offset;
    vec2 reserved;
    vec4 params[5];
} pc;

layout(location = 0) in vec2 vTexCoord;
layout(location = 1) in vec4 vColor;

layout(location = 0) out vec4 outColor;

void main() {
    const float distance = texture(uTexture, vTexCoord).a;
    const float smoothing = max(fwidth(distance) * 0.7, 1.0 / 255.0) + pc.params[0].y;
    const float alpha = smoothstep(pc.params[0].x - smoothing, pc.params[0].x + smoothing, distance);
    outColor = vec4(vColor.rgb, vColor.a * alpha);
}
