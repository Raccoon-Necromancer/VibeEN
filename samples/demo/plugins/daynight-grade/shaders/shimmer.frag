// «Мерцание» — материал плагина daynight-grade (шаг M13e): блик наискосок бежит по кадру персонажа, свет слегка
// пульсирует. uv — точка листа персонажа; texelSize — размер текселя листа: по нему — пиксели листа, чтобы ширина
// блика не зависела от размера листа.
//
// params[0].x — скорость (0 — блик стоит), params[1] — цвет блика.

vec4 effect(vec2 uv) {
    vec4 color = texture(rccfrg_source, uv);
    vec2 pixel = uv / rccfrg.texelSize;
    float speed = rccfrg.params[0].x;
    // Полоса наискосок раз в 3 секунды (при скорости 1) проходит по кадру.
    float phase = (pixel.x + pixel.y) * 0.08 - rccfrg.time * speed * 2.1;
    float band = pow(max(sin(phase), 0.0), 24.0);
    float pulse = 1.0 + 0.08 * sin(rccfrg.time * speed * 3.0);
    vec3 shine = color.rgb * pulse + rccfrg.params[1].rgb * band * 0.85;
    return vec4(min(shine, vec3(1.0)), color.a);
}
