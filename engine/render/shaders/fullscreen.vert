#version 450

// Треугольник на всю область вывода (без буфера вершин, M13a). Текстурные координаты идут от 0 до 1
// по области вывода и переводятся в часть текстуры-источника: uv = base * view.xy + view.zw.
layout(push_constant) uniform Constants {
    vec4 view;
    vec4 colorMul;
    vec2 offset;
    vec2 reserved;
    vec4 params[5];
} pc;

layout(location = 0) out vec2 vTexCoord;
layout(location = 1) out vec2 vBase;

void main() {
    const vec2 base = vec2(float((gl_VertexIndex << 1) & 2), float(gl_VertexIndex & 2));
    gl_Position = vec4(base * 2.0 - 1.0, 0.0, 1.0);
    vTexCoord = base * pc.view.xy + pc.view.zw;
    vBase = base;
}
