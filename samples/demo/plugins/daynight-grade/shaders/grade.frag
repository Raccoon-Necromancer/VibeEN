// «Краски суток» — фильтр мира плагина daynight-grade (шаг M13e).
//
// Таблица цветов rccfrg_texture0 (grade_lut.png, 256×16): по горизонтали — яркость 0…255, по вертикали — 16 часов
// суток через 1,5 часа (строка 0 — полночь, 4 — 6:00, 8 — полдень). Пиксель — каким становится серый цвет этой
// яркости в этот час. Между строками час плавно смешивает соседние; цвет пикселя мира умножается на то, во сколько
// раз таблица меняет его яркость по каждому каналу, — оттенок сохраняется.
//
// params[0].x — сила: 0 — мир как есть, 1 — краски таблицы целиком.

vec3 gradeRow(float row, float luma) {
    vec2 size = vec2(textureSize(rccfrg_texture0, 0));
    vec2 at = vec2((luma * 255.0 + 0.5) / size.x, (row + 0.5) / size.y);
    return texture(rccfrg_texture0, at).rgb;
}

vec4 effect(vec2 uv) {
    vec4 color = texture(rccfrg_source, uv);
    float luma = clamp(dot(color.rgb, vec3(0.299, 0.587, 0.114)), 0.0, 1.0);
    float row = mod(rccfrg.hour, 24.0) / 1.5;
    float first = floor(row);
    vec3 graded = mix(gradeRow(first, luma), gradeRow(mod(first + 1.0, 16.0), luma), fract(row));
    vec3 tinted = clamp(color.rgb * graded / max(luma, 0.02), 0.0, 1.0);
    return vec4(mix(color.rgb, tinted, clamp(rccfrg.params[0].x, 0.0, 1.0)), color.a);
}
