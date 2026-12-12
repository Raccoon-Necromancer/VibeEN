#version 450

layout(set = 0, binding = 0) uniform sampler2D uTexture;

// Пайплайны умножения и экрана (M13a) умножают цвет на прозрачность: смешивание тогда учитывает полупрозрачный
// край (dst · (src · a + 1 − a)).
layout(constant_id = 0) const bool kPremultiply = false;

layout(location = 0) in vec2 vTexCoord;
layout(location = 1) in vec4 vColor;

layout(location = 0) out vec4 outColor;

void main() {
    outColor = texture(uTexture, vTexCoord) * vColor;
    if (kPremultiply) {
        outColor.rgb *= outColor.a;
    }
}
