#pragma once

// Компиляция шейдеров плагинов (шаг M13e, решения 5 и 15 плана M13): GLSL автора с обёрткой движка
// (render/shader.hpp) → SPIR-V. Только редактор и rccfrg-build: glslang (Khronos) в плеер не входит.
//
// Ошибки — с номером строки исходника автора: «plugins/<id>/shaders/grade.frag:12: …». Кроме ошибок glslang
// проверяется интерфейс (отражение glslang): текстуры — только rccfrg_source, rccfrg_texture0 и rccfrg_texture1, блок
// констант — только блок кадра rccfrg; свои привязки, буферы хранения и push-константы — ошибка (раскладку
// пайплайна шейдера плагина задаёт движок).
//
// Файл .spv лежит рядом с исходником (PluginShaderDef::spvFile) — его берут плейтест и сборка игры. Шейдер с ошибкой
// — тоже файл .spv: без SPIR-V, с текстом ошибки (плейтест отключает шейдер, исправленный — подхватывает).
// Компилируется заново, когда хэш исходника, вид или версия обёртки в файле не те.

#include <rccfrg/data/plugin.hpp>
#include <rccfrg/render/shader.hpp>

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace rccfrg::shaders {

// Ошибка шейдера: строка исходника автора (0 — вне его: обёртка, связывание, интерфейс) и текст.
struct ShaderError {
    int line = 0;
    std::string message;

    friend bool operator==(const ShaderError&, const ShaderError&) = default;
};

struct CompileResult {
    render::ShaderBinary binary; // без ошибок — с SPIR-V; иначе — без него, error — текст ошибок строками
    std::vector<ShaderError> errors;

    [[nodiscard]] bool ok() const noexcept { return errors.empty(); }
};

[[nodiscard]] render::ShaderKind shaderKind(data::PluginShaderKind kind) noexcept;

// Скомпилировать исходник автора (без обёртки). file — путь для текста ошибок ("plugins/x/shaders/a.frag").
[[nodiscard]] CompileResult compileShader(std::string_view source, render::ShaderKind kind, std::string_view file);

// Строка ошибки для лога и файла .spv: "файл:строка: текст" (строка 0 — "файл: текст").
[[nodiscard]] std::string formatShaderError(std::string_view file, const ShaderError& error);
// Ошибки из текста файла .spv (строки formatShaderError).
[[nodiscard]] std::vector<ShaderError> parseShaderErrors(std::string_view file, std::string_view text);

// Шейдер плагина на диске после compilePluginShaders.
struct PluginShaderStatus {
    std::string plugin; // ID плагина
    std::string shader; // ID шейдера
    std::string source; // исходник от корня проекта: "plugins/<id>/shaders/grade.frag"
    std::string spv; // "plugins/<id>/shaders/grade.spv"
    bool compiled = false; // .spv записан этим вызовом (иначе он уже был для этого исходника)
    std::vector<ShaderError> errors; // ошибки компиляции (из компилятора или из файла .spv)
    std::string fileError; // исходника нет или .spv не записался

    [[nodiscard]] bool ok() const noexcept { return errors.empty() && fileError.empty(); }
};

enum class CompileMode : std::uint8_t {
    IfChanged, // если .spv нет или он не для этого исходника (хэш, вид, версия обёртки)
    Always
};

// Шейдеры плагина plugin: исходники — в projectRoot/plugins/<id>/, .spv — рядом.
[[nodiscard]] std::vector<PluginShaderStatus> compilePluginShaders(const std::string& projectRoot,
                                                                   const data::PluginDef& plugin, CompileMode mode);

// Файл .spv шейдера в памяти (сборщик: компилирует всё заново и кладёт в игру только .spv).
struct BuiltShader {
    std::string spv; // путь от корня проекта
    std::vector<std::uint8_t> bytes; // пусто — ошибка
    std::vector<std::string> errors; // строки formatShaderError или ошибка файла
};
[[nodiscard]] std::vector<BuiltShader> buildPluginShaders(const std::string& projectRoot,
                                                          const data::PluginDef& plugin);

} // namespace rccfrg::shaders
