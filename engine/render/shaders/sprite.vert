#version 450

// Вершина спрайта: позиция в логических пикселях, текстурные координаты, цвет (RGBA8).
layout(location = 0) in vec2 inPosition;
layout(location = 1) in vec2 inTexCoord;
layout(location = 2) in vec4 inColor;

// Перевод логических координат вида в координаты Vulkan: ndc = position * scale + offset.
layout(push_constant) uniform ViewTransform {
    vec2 scale;
    vec2 offset;
} view;

layout(location = 0) out vec2 vTexCoord;
layout(location = 1) out vec4 vColor;

void main() {
    gl_Position = vec4(inPosition * view.scale + view.offset, 0.0, 1.0);
    vTexCoord = inTexCoord;
    vColor = inColor;
}
