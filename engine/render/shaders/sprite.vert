#version 450

// Вершина спрайта: позиция в логических пикселях, текстурные координаты, цвет (RGBA8).
layout(location = 0) in vec2 inPosition;
layout(location = 1) in vec2 inTexCoord;
layout(location = 2) in vec4 inColor;

// Константы вызова — общие для всех шейдеров движка (M13a), 128 байт:
//   view     — перевод логических координат вида в координаты Vulkan: ndc = (position + offset) * view.xy + view.zw;
//   colorMul — множитель цвета вершин (силуэт меша — чёрный);
//   offset   — сдвиг меша в логических пикселях (копии чанков зацикленной карты);
//   params   — параметры полноэкранных фильтров (здесь не используются).
layout(push_constant) uniform Constants {
    vec4 view;
    vec4 colorMul;
    vec2 offset;
    vec2 reserved;
    vec4 params[5];
} pc;

layout(location = 0) out vec2 vTexCoord;
layout(location = 1) out vec4 vColor;

void main() {
    gl_Position = vec4((inPosition + pc.offset) * pc.view.xy + pc.view.zw, 0.0, 1.0);
    vTexCoord = inTexCoord;
    vColor = inColor * pc.colorMul;
}
