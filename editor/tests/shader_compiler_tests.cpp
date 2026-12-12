// Компиляция шейдеров плагинов (M13e): пример шейдера, ошибка с номером строки, отказ при чужой привязке и
// push-константах, .spv рядом с исходником и перекомпиляция по хэшу.

#include <rccfrg/shaders/compiler.hpp>

#include <rccfrg/core/file.hpp>
#include <rccfrg/data/plugin.hpp>
#include <rccfrg/render/shader.hpp>
#include <rccfrg/test/temp_folder.hpp>

#include <doctest/doctest.h>

#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace rccfrg;

namespace {

constexpr std::string_view kTint = R"(// Тон по параметру и часу суток.
vec4 effect(vec2 uv) {
    vec4 color = texture(rccfrg_source, uv);
    vec3 tint = mix(vec3(1.0), rccfrg.params[0].rgb, rccfrg.params[1].x);
    return vec4(color.rgb * tint * (0.5 + rccfrg.hour / 48.0), color.a);
}
)";

void writeText(const std::filesystem::path& path, std::string_view text) {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary);
    out << text;
}

bool contains(const std::string& text, std::string_view part) {
    return text.find(part) != std::string::npos;
}

data::PluginDef pluginWith(std::string file, data::PluginShaderKind kind) {
    data::PluginDef plugin;
    plugin.id = "tint";
    data::PluginShaderDef shader;
    shader.id = "tint.main";
    shader.file = std::move(file);
    shader.kind = kind;
    plugin.shaders.push_back(shader);
    return plugin;
}

} // namespace

TEST_CASE("Шейдер плагина: пример компилируется в SPIR-V для фильтра и материала") {
    for (const render::ShaderKind kind : {render::ShaderKind::Filter, render::ShaderKind::Material}) {
        const shaders::CompileResult result = shaders::compileShader(kTint, kind, "plugins/tint/shaders/tint.frag");
        REQUIRE_MESSAGE(result.ok(), result.binary.error);
        CHECK(result.binary.compiled());
        CHECK(result.binary.code.front() == render::kSpirvMagic);
        CHECK(result.binary.kind == kind);
        CHECK(result.binary.sourceHash == render::shaderSourceHash(kTint));
        CHECK(result.binary.error.empty());
    }
}

TEST_CASE("Шейдеры шаблона плагина и демо компилируются, .spv демо — для своих исходников") {
    // Пример шаблона нового плагина (русский и английский) — фильтр кадра.
    for (const char* dir : {RCCFRG_PLUGIN_TEMPLATE_DIR, RCCFRG_PLUGIN_TEMPLATE_EN_DIR}) {
        const auto bytes = core::readFile(std::string(dir) + "/shaders/example.frag");
        REQUIRE(bytes);
        const std::string source(bytes->begin(), bytes->end());
        const shaders::CompileResult result =
            shaders::compileShader(source, render::ShaderKind::Filter, "plugins/new/shaders/example.frag");
        CHECK_MESSAGE(result.ok(), result.binary.error);
    }
    // Демо: «Краски суток» — .spv лежат в репозитории и собраны из нынешних исходников (иначе редактор их
    // перекомпилирует при открытии, а плеер играл бы старые).
    const std::string demo = std::string(RCCFRG_DEMO_DIR) + "/plugins/daynight-grade/shaders/";
    for (const auto& [name, kind] :
         {std::pair{"grade", render::ShaderKind::Filter}, std::pair{"shimmer", render::ShaderKind::Material}}) {
        CAPTURE(name);
        const auto source = core::readFile(demo + name + ".frag");
        const auto spv = core::readFile(demo + name + ".spv");
        REQUIRE(source);
        REQUIRE(spv);
        const std::string text(source->begin(), source->end());
        const shaders::CompileResult result = shaders::compileShader(text, kind, name);
        CHECK_MESSAGE(result.ok(), result.binary.error);
        const auto header = render::readShaderHeader(*spv);
        REQUIRE(header);
        CHECK(header->kind == kind);
        CHECK(header->sourceHash == render::shaderSourceHash(text));
        CHECK(header->wrapperVersion == render::kShaderWrapperVersion);
    }
}

TEST_CASE("Шейдер плагина: ошибка — с номером строки исходника автора") {
    const std::string source = "vec4 effect(vec2 uv) {\n    vec4 c = texture(rccfrg_source, uv);\n    return c * "
                               "missingValue;\n}\n";
    const shaders::CompileResult result =
        shaders::compileShader(source, render::ShaderKind::Filter, "plugins/tint/shaders/bad.frag");
    REQUIRE_FALSE(result.ok());
    CHECK_FALSE(result.binary.compiled());
    REQUIRE_FALSE(result.errors.empty());
    CHECK(result.errors.front().line == 3);
    CHECK(contains(result.errors.front().message, "missingValue"));
    CHECK(contains(result.binary.error, "plugins/tint/shaders/bad.frag:3: "));
    // Ошибки читаются обратно из текста файла .spv.
    const std::vector<shaders::ShaderError> parsed =
        shaders::parseShaderErrors("plugins/tint/shaders/bad.frag", result.binary.error);
    CHECK(parsed == result.errors);

    // Без effect — понятная ошибка, а не строка из конца обёртки.
    const shaders::CompileResult noEffect =
        shaders::compileShader("vec4 other(vec2 uv) { return vec4(1.0); }\n", render::ShaderKind::Material, "x.frag");
    REQUIRE_FALSE(noEffect.ok());
    CHECK(noEffect.errors.front().line == 0);
    CHECK(contains(noEffect.errors.front().message, "vec4 effect(vec2 uv)"));
}

TEST_CASE("Шейдер плагина: своя привязка, блок, буфер или push-константы — ошибка интерфейса") {
    const auto errorOf = [](std::string_view source) {
        const shaders::CompileResult result = shaders::compileShader(source, render::ShaderKind::Filter, "x.frag");
        return result.ok() ? std::string() : result.binary.error;
    };
    CHECK(contains(errorOf(R"(layout(set = 4, binding = 0) uniform sampler2D extra;
vec4 effect(vec2 uv) { return texture(extra, uv); })"),
                   "своя привязка «extra»"));
    CHECK(contains(errorOf(R"(layout(push_constant) uniform Mine { vec4 tint; } mine;
vec4 effect(vec2 uv) { return mine.tint; })"),
                   "push-константы"));
    CHECK(contains(errorOf(R"(layout(set = 5, binding = 1) uniform Extra { vec4 tint; } extra;
vec4 effect(vec2 uv) { return extra.tint; })"),
                   "свой блок констант «Extra»"));
    CHECK(contains(errorOf(R"(layout(set = 1, binding = 3) buffer Data { vec4 values[]; } data;
vec4 effect(vec2 uv) { return data.values[0]; })"),
                   "буфер хранения"));
    // Свои текстуры движка — можно.
    CHECK(errorOf("vec4 effect(vec2 uv) { return texture(rccfrg_texture0, uv) * texture(rccfrg_texture1, uv); }")
              .empty());
}

TEST_CASE("Шейдеры плагина на диске: .spv рядом с исходником, перекомпиляция по хэшу, ошибка в файле") {
    const test::TempFolder folder("rccfrg-shaders");
    const std::filesystem::path source = folder / "plugins" / "tint" / "shaders" / "tint.frag";
    writeText(source, kTint);
    const data::PluginDef plugin = pluginWith("shaders/tint.frag", data::PluginShaderKind::Filter);
    const std::string root = folder.path().generic_string();

    std::vector<shaders::PluginShaderStatus> first =
        shaders::compilePluginShaders(root, plugin, shaders::CompileMode::IfChanged);
    REQUIRE(first.size() == 1);
    CHECK(first[0].ok());
    CHECK(first[0].compiled);
    CHECK(first[0].source == "plugins/tint/shaders/tint.frag");
    CHECK(first[0].spv == "plugins/tint/shaders/tint.spv");
    const std::filesystem::path spv = folder / "plugins" / "tint" / "shaders" / "tint.spv";
    const std::optional<std::vector<std::uint8_t>> bytes = core::readFile(spv.generic_string());
    REQUIRE(bytes);
    const std::optional<render::ShaderBinary> binary = render::unpackShaderBinary(*bytes);
    REQUIRE(binary);
    CHECK(binary->compiled());
    CHECK(binary->sourceHash == render::shaderSourceHash(kTint));

    // Тот же исходник — без компиляции; другой вид — заново; Always — всегда.
    CHECK_FALSE(shaders::compilePluginShaders(root, plugin, shaders::CompileMode::IfChanged)[0].compiled);
    CHECK(shaders::compilePluginShaders(root, pluginWith("shaders/tint.frag", data::PluginShaderKind::Material),
                                        shaders::CompileMode::IfChanged)[0]
              .compiled);
    CHECK(shaders::compilePluginShaders(root, plugin, shaders::CompileMode::Always)[0].compiled);

    // Ошибка: .spv без SPIR-V с текстом; следующий запуск берёт ошибки из файла, не компилируя.
    writeText(source, "vec4 effect(vec2 uv) {\n    return oops;\n}\n");
    const std::vector<shaders::PluginShaderStatus> broken =
        shaders::compilePluginShaders(root, plugin, shaders::CompileMode::IfChanged);
    CHECK(broken[0].compiled);
    REQUIRE_FALSE(broken[0].errors.empty());
    CHECK(broken[0].errors.front().line == 2);
    const std::optional<render::ShaderBinary> brokenBinary =
        render::unpackShaderBinary(*core::readFile(spv.generic_string()));
    REQUIRE(brokenBinary);
    CHECK_FALSE(brokenBinary->compiled());
    const std::vector<shaders::PluginShaderStatus> again =
        shaders::compilePluginShaders(root, plugin, shaders::CompileMode::IfChanged);
    CHECK_FALSE(again[0].compiled);
    CHECK(again[0].errors == broken[0].errors);

    // Сборщик: в память, ошибки — строками.
    const std::vector<shaders::BuiltShader> built = shaders::buildPluginShaders(root, plugin);
    REQUIRE(built.size() == 1);
    CHECK(built[0].bytes.empty());
    REQUIRE_FALSE(built[0].errors.empty());
    CHECK(contains(built[0].errors[0], "plugins/tint/shaders/tint.frag:2: "));

    // Исходника нет.
    std::filesystem::remove(source);
    const std::vector<shaders::PluginShaderStatus> missing =
        shaders::compilePluginShaders(root, plugin, shaders::CompileMode::IfChanged);
    CHECK(contains(missing[0].fileError, "нет исходника"));
}
