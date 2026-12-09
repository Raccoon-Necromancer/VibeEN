#include <rccfrg/shaders/compiler.hpp>

#include <rccfrg/core/file.hpp>
#include <rccfrg/core/message.hpp>

#include <SPIRV/GlslangToSpv.h>
#include <glslang/Include/Types.h>
#include <glslang/Public/ResourceLimits.h>
#include <glslang/Public/ShaderLang.h>

#include <algorithm>
#include <charconv>
#include <mutex>

namespace rccfrg::shaders {

namespace {

// glslang — один раз на процесс (потокобезопасно: компилировать можно из любого потока).
void initializeGlslang() {
    static std::once_flag once;
    std::call_once(once, [] { glslang::InitializeProcess(); });
}

// Строка лога glslang: "ERROR: 1:12: 'x' : undeclared identifier". Исходник 1 — текст автора, 0 — начало обёртки,
// 2 — конец (там вызов effect).
void parseLog(std::string_view log, std::vector<ShaderError>& errors) {
    std::size_t start = 0;
    while (start < log.size()) {
        std::size_t end = log.find('\n', start);
        if (end == std::string_view::npos) {
            end = log.size();
        }
        std::string_view line = log.substr(start, end - start);
        start = end + 1;
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) {
            line.remove_suffix(1);
        }
        if (!line.starts_with("ERROR: ")) {
            continue;
        }
        line.remove_prefix(7);
        if (line.find("compilation errors.") != std::string_view::npos ||
            line.find("compilation terminated") != std::string_view::npos) {
            continue;
        }
        ShaderError error;
        int sourceString = -1;
        int lineNumber = 0;
        const char* begin = line.data();
        const char* finish = line.data() + line.size();
        auto parsed = std::from_chars(begin, finish, sourceString);
        if (parsed.ec == std::errc{} && parsed.ptr < finish && *parsed.ptr == ':') {
            auto second = std::from_chars(parsed.ptr + 1, finish, lineNumber);
            if (second.ec == std::errc{} && second.ptr < finish && *second.ptr == ':') {
                line = std::string_view(second.ptr + 1, static_cast<std::size_t>(finish - second.ptr - 1));
                while (!line.empty() && line.front() == ' ') {
                    line.remove_prefix(1);
                }
            } else {
                sourceString = -1;
            }
        } else {
            sourceString = -1;
        }
        if (sourceString == 2) {
            // Конец обёртки вызывает effect(uv): ошибка там — нет такой функции или она другого вида.
            error.message = core::msg("shader.noEffect", "нет функции vec4 effect(vec2 uv) или она другого вида");
        } else {
            error.line = sourceString == 1 ? lineNumber : 0;
            error.message = std::string(line);
        }
        if (std::find(errors.begin(), errors.end(), error) == errors.end()) {
            errors.push_back(std::move(error));
        }
    }
}

// Интерфейс шейдера: только привязки и блок обёртки, без push-констант и буферов хранения.
void checkInterface(glslang::TProgram& program, std::vector<ShaderError>& errors) {
    program.buildReflection(EShReflectionSeparateBuffers | EShReflectionAllBlockVariables);
    struct Allowed {
        const char* name;
        int set;
        int binding;
    };
    constexpr Allowed kTextures[] = {{"rccfrg_source", 0, 0}, {"rccfrg_texture0", 2, 0}, {"rccfrg_texture1", 3, 0}};
    for (int i = 0; i < program.getNumUniformVariables(); ++i) {
        const glslang::TObjectReflection& uniform = program.getUniform(i);
        const glslang::TType* type = uniform.getType();
        if (type == nullptr || uniform.index >= 0) {
            continue; // поле блока — проверяется блоком
        }
        const glslang::TQualifier& qualifier = type->getQualifier();
        const int set = qualifier.hasSet() ? static_cast<int>(qualifier.layoutSet) : 0;
        const int binding = qualifier.hasBinding() ? static_cast<int>(qualifier.layoutBinding) : 0;
        const bool allowed = std::any_of(std::begin(kTextures), std::end(kTextures), [&](const Allowed& entry) {
            return uniform.name == entry.name && set == entry.set && binding == entry.binding;
        });
        if (!allowed) {
            errors.push_back({0, core::msg("shader.extraBinding",
                                           "своя привязка «{0}» (набор {1}, привязка {2}): шейдеру плагина доступны "
                                           "только rccfrg_source, rccfrg_texture0 и rccfrg_texture1",
                                           uniform.name, set, binding)});
        }
    }
    for (int i = 0; i < program.getNumUniformBlocks(); ++i) {
        const glslang::TObjectReflection& block = program.getUniformBlock(i);
        const glslang::TType* type = block.getType();
        if (type != nullptr && type->getQualifier().isPushConstant()) {
            errors.push_back(
                {0, core::msg("shader.pushConstants", "push-константы «{0}»: параметры шейдера плагина — rccfrg.params",
                              block.name)});
            continue;
        }
        const glslang::TQualifier* qualifier = type != nullptr ? &type->getQualifier() : nullptr;
        const int set = qualifier != nullptr && qualifier->hasSet() ? static_cast<int>(qualifier->layoutSet) : 0;
        const int binding =
            qualifier != nullptr && qualifier->hasBinding() ? static_cast<int>(qualifier->layoutBinding) : 0;
        if (block.name != "RccfrgFrame" || set != 1 || binding != 0) {
            errors.push_back({0, core::msg("shader.extraBlock",
                                           "свой блок констант «{0}» (набор {1}, привязка {2}): у шейдера плагина — "
                                           "только блок кадра rccfrg",
                                           block.name, set, binding)});
        }
    }
    for (int i = 0; i < program.getNumBufferBlocks(); ++i) {
        errors.push_back({0, core::msg("shader.storageBuffer", "буфер хранения «{0}»: шейдеру плагина он недоступен",
                                       program.getBufferBlock(i).name)});
    }
}

std::string pluginPath(const data::PluginDef& plugin, const std::string& file) {
    return "plugins/" + plugin.id + "/" + file;
}

std::string joinRoot(const std::string& root, const std::string& path) {
    if (root.empty() || root == ".") {
        return path;
    }
    return root.back() == '/' ? root + path : root + "/" + path;
}

} // namespace

render::ShaderKind shaderKind(data::PluginShaderKind kind) noexcept {
    return kind == data::PluginShaderKind::Material ? render::ShaderKind::Material : render::ShaderKind::Filter;
}

std::string formatShaderError(std::string_view file, const ShaderError& error) {
    if (error.line > 0) {
        return std::string(file) + ":" + std::to_string(error.line) + ": " + error.message;
    }
    return std::string(file) + ": " + error.message;
}

std::vector<ShaderError> parseShaderErrors(std::string_view file, std::string_view text) {
    std::vector<ShaderError> errors;
    std::size_t start = 0;
    while (start < text.size()) {
        std::size_t end = text.find('\n', start);
        if (end == std::string_view::npos) {
            end = text.size();
        }
        std::string_view line = text.substr(start, end - start);
        start = end + 1;
        if (line.empty()) {
            continue;
        }
        ShaderError error;
        const std::string prefix = std::string(file) + ":";
        if (line.starts_with(prefix)) {
            line.remove_prefix(prefix.size());
            int number = 0;
            const auto parsed = std::from_chars(line.data(), line.data() + line.size(), number);
            if (parsed.ec == std::errc{} && parsed.ptr != line.data() && parsed.ptr < line.data() + line.size() &&
                *parsed.ptr == ':') {
                error.line = number;
                line.remove_prefix(static_cast<std::size_t>(parsed.ptr - line.data()) + 1);
            }
            while (!line.empty() && line.front() == ' ') {
                line.remove_prefix(1);
            }
        }
        error.message = std::string(line);
        errors.push_back(std::move(error));
    }
    return errors;
}

CompileResult compileShader(std::string_view source, render::ShaderKind kind, std::string_view file) {
    initializeGlslang();
    CompileResult result;
    result.binary.kind = kind;
    result.binary.sourceHash = render::shaderSourceHash(source);

    const std::string text = render::wrapShaderSource(kind, source);
    const char* strings[] = {text.c_str()};
    glslang::TShader shader(EShLangFragment);
    shader.setStrings(strings, 1);
    shader.setEnvInput(glslang::EShSourceGlsl, EShLangFragment, glslang::EShClientVulkan, 100);
    shader.setEnvClient(glslang::EShClientVulkan, glslang::EShTargetVulkan_1_1);
    shader.setEnvTarget(glslang::EShTargetSpv, glslang::EShTargetSpv_1_3);
    shader.setEntryPoint("main");
    // Флаги glslang складываются в тот же тип перечисления — так устроен его API.
    // NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange)
    const auto messages = static_cast<EShMessages>(EShMsgSpvRules | EShMsgVulkanRules);
    if (!shader.parse(GetDefaultResources(), 450, false, messages)) {
        parseLog(shader.getInfoLog(), result.errors);
    } else {
        glslang::TProgram program;
        program.addShader(&shader);
        if (!program.link(messages)) {
            parseLog(program.getInfoLog(), result.errors);
        } else {
            checkInterface(program, result.errors);
            if (result.errors.empty()) {
                glslang::SpvOptions options;
                options.disableOptimizer = true;
                options.generateDebugInfo = false;
                std::vector<unsigned int> spirv;
                spv::SpvBuildLogger logger;
                glslang::GlslangToSpv(*program.getIntermediate(EShLangFragment), spirv, &logger, &options);
                result.binary.code.assign(spirv.begin(), spirv.end());
                if (result.binary.code.empty()) {
                    result.errors.push_back({0, core::msg("shader.noSpirv", "glslang не выдал SPIR-V")});
                }
            }
        }
    }
    if (result.errors.empty() && !result.binary.code.empty()) {
        return result;
    }
    if (result.errors.empty()) {
        result.errors.push_back({0, core::msg("shader.failed", "шейдер не скомпилировался")});
    }
    result.binary.code.clear();
    for (const ShaderError& error : result.errors) {
        result.binary.error += formatShaderError(file, error) + "\n";
    }
    return result;
}

std::vector<PluginShaderStatus> compilePluginShaders(const std::string& projectRoot, const data::PluginDef& plugin,
                                                     CompileMode mode) {
    std::vector<PluginShaderStatus> statuses;
    for (const data::PluginShaderDef& def : plugin.shaders) {
        PluginShaderStatus status;
        status.plugin = plugin.id;
        status.shader = def.id;
        status.source = pluginPath(plugin, def.file);
        status.spv = pluginPath(plugin, def.spvFile());
        const std::string sourcePath = joinRoot(projectRoot, status.source);
        const std::optional<std::vector<std::uint8_t>> bytes =
            core::fileExists(sourcePath) ? core::readFile(sourcePath) : std::nullopt;
        if (!bytes) {
            status.fileError = core::msg("shader.noSource", "{0}: нет исходника шейдера", status.source);
            statuses.push_back(std::move(status));
            continue;
        }
        const std::string_view source(reinterpret_cast<const char*>(bytes->data()), bytes->size());
        const render::ShaderKind kind = shaderKind(def.kind);
        const std::string spvPath = joinRoot(projectRoot, status.spv);
        if (mode == CompileMode::IfChanged && core::fileExists(spvPath)) {
            // .spv для этого исходника уже есть — его ошибки (если были) берутся из файла.
            if (std::optional<std::vector<std::uint8_t>> existing = core::readFile(spvPath)) {
                std::optional<render::ShaderBinary> binary = render::unpackShaderBinary(*existing);
                if (binary && binary->kind == kind && binary->sourceHash == render::shaderSourceHash(source)) {
                    status.errors = parseShaderErrors(status.source, binary->error);
                    statuses.push_back(std::move(status));
                    continue;
                }
            }
        }
        const CompileResult result = compileShader(source, kind, status.source);
        status.errors = result.errors;
        status.compiled = true;
        if (!core::writeFileAtomic(spvPath, render::packShaderBinary(result.binary))) {
            status.fileError = core::msg("shader.writeFailed", "{0}: не удалось записать файл", status.spv);
        }
        statuses.push_back(std::move(status));
    }
    return statuses;
}

std::vector<BuiltShader> buildPluginShaders(const std::string& projectRoot, const data::PluginDef& plugin) {
    std::vector<BuiltShader> built;
    for (const data::PluginShaderDef& def : plugin.shaders) {
        BuiltShader shader;
        shader.spv = pluginPath(plugin, def.spvFile());
        const std::string source = pluginPath(plugin, def.file);
        const std::string sourcePath = joinRoot(projectRoot, source);
        const std::optional<std::vector<std::uint8_t>> bytes =
            core::fileExists(sourcePath) ? core::readFile(sourcePath) : std::nullopt;
        if (!bytes) {
            shader.errors.push_back(core::msg("shader.noSource", "{0}: нет исходника шейдера", source));
            built.push_back(std::move(shader));
            continue;
        }
        const CompileResult result =
            compileShader(std::string_view(reinterpret_cast<const char*>(bytes->data()), bytes->size()),
                          shaderKind(def.kind), source);
        if (result.ok()) {
            shader.bytes = render::packShaderBinary(result.binary);
        } else {
            for (const ShaderError& error : result.errors) {
                shader.errors.push_back(formatShaderError(source, error));
            }
        }
        built.push_back(std::move(shader));
    }
    return built;
}

} // namespace rccfrg::shaders
