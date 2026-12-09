// Пример шейдера плагина «{{name}}»: фильтр кадра {{id}}.tint — тон и виньетка.
//
// Шейдер плагина — одна функция vec4 effect(vec2 uv); начало и конец дописывает движок (обёртка; описание — в
// rccfrg.d.ts, раздел shaders). В шейдере есть:
//   texture(rccfrg_source, uv) — цвет исходника (у фильтра — мира или кадра, у материала — кадра персонажа);
//   rccfrg.time — секунды игры, rccfrg.hour — час суток 0–24, rccfrg.ambient — окружение освещения карты,
//   rccfrg.sunDirection и rccfrg.sunHeight — солнце на экране и его высота 0–1,
//   rccfrg.targetSize и rccfrg.texelSize — размер цели и текселя исходника,
//   rccfrg.params[0…7] — параметры из plugin.json ("shaders" → "params"): число — .x, цвет — .rgba;
//   rccfrg_texture0 и rccfrg_texture1 — картинки из "textures";
//   rccfrg_screenUv — точка экрана 0–1 (у фильтра), rccfrg_color — цвет спрайта (у материала).
// Редактор компилирует файл при сохранении: ошибки с номером строки — в «Консоли» и «Проверке».
// Включить фильтр — команда события «Фильтр экрана» или shaders.enable("{{id}}.tint", { strength: 0.5 }).

vec4 effect(vec2 uv) {
    vec4 color = texture(rccfrg_source, uv);
    float strength = rccfrg.params[0].x;
    vec3 tone = rccfrg.params[1].rgb;
    // Тон — по силе; виньетка — края экрана темнее.
    vec3 tinted = mix(color.rgb, color.rgb * tone, strength);
    vec2 centered = rccfrg_screenUv - 0.5;
    float vignette = 1.0 - strength * 1.2 * dot(centered, centered);
    return vec4(tinted * vignette, color.a);
}
