// A sample shader of plugin "{{name}}": the frame filter {{id}}.tint — a tone and a vignette.
//
// A plugin shader is one function vec4 effect(vec2 uv); the engine adds the beginning and the end (the wrapper;
// see rccfrg.d.ts, the shaders section). The shader has:
//   texture(rccfrg_source, uv) — the source color (a filter: the world or the frame; a material: the character frame);
//   rccfrg.time — game seconds, rccfrg.hour — the hour of the day 0–24, rccfrg.ambient — the map lighting ambient,
//   rccfrg.sunDirection and rccfrg.sunHeight — the sun on screen and its height 0–1,
//   rccfrg.targetSize and rccfrg.texelSize — the target size and the source texel size,
//   rccfrg.params[0…7] — parameters from plugin.json ("shaders" → "params"): a number is .x, a color is .rgba;
//   rccfrg_texture0 and rccfrg_texture1 — images from "textures";
//   rccfrg_screenUv — the screen point 0–1 (a filter), rccfrg_color — the sprite color (a material).
// The editor compiles the file when it is saved: errors with line numbers go to the Console and the Check.
// Turn the filter on with the Screen Filter event command or shaders.enable("{{id}}.tint", { strength: 0.5 }).

vec4 effect(vec2 uv) {
    vec4 color = texture(rccfrg_source, uv);
    float strength = rccfrg.params[0].x;
    vec3 tone = rccfrg.params[1].rgb;
    // The tone by strength; the vignette — darker screen edges.
    vec3 tinted = mix(color.rgb, color.rgb * tone, strength);
    vec2 centered = rccfrg_screenUv - 0.5;
    float vignette = 1.0 - strength * 1.2 * dot(centered, centered);
    return vec4(tinted * vignette, color.a);
}
