#include <rccfrg/render/shader.hpp>

#include <algorithm>
#include <cstring>

namespace rccfrg::render {

namespace {

// Общее начало: привязки и блок кадра. Раскладка блока — ShaderBlock (std140).
constexpr std::string_view kCommonPrologue = R"(#version 450
// Raccoon RPG Forge: начало шейдера плагина (обёртка движка, версия 1). Пишите только vec4 effect(vec2 uv).
layout(set = 0, binding = 0) uniform sampler2D rccfrg_source;
layout(set = 1, binding = 0, std140) uniform RccfrgFrame {
    float time;
    float hour;
    float fade;
    float sunHeight;
    vec4 ambient;
    vec2 sunDirection;
    vec2 targetSize;
    vec2 texelSize;
    vec2 reserved;
    vec4 params[8];
} rccfrg;
layout(set = 2, binding = 0) uniform sampler2D rccfrg_texture0;
layout(set = 3, binding = 0) uniform sampler2D rccfrg_texture1;
layout(location = 0) in vec2 rccfrg_uv;
layout(location = 0) out vec4 rccfrg_outColor;
)";

// Входы вершинного шейдера движка: фильтр — fullscreen.vert, материал — sprite.vert.
constexpr std::string_view kFilterInputs = "layout(location = 1) in vec2 rccfrg_screenUv;\n#line 1 1\n";
constexpr std::string_view kMaterialInputs = "layout(location = 1) in vec4 rccfrg_color;\n#line 1 1\n";

constexpr std::string_view kFilterEpilogue = R"(
#line 1 2
void main() {
    vec4 rccfrg_base = texture(rccfrg_source, rccfrg_uv);
    rccfrg_outColor = mix(rccfrg_base, effect(rccfrg_uv), clamp(rccfrg.fade, 0.0, 1.0));
}
)";

constexpr std::string_view kMaterialEpilogue = R"(
#line 1 2
void main() {
    vec4 rccfrg_base = texture(rccfrg_source, rccfrg_uv);
    rccfrg_outColor = mix(rccfrg_base, effect(rccfrg_uv), clamp(rccfrg.fade, 0.0, 1.0)) * rccfrg_color;
}
)";

// Начала целиком (общая часть и входы вида) — один раз.
const std::string& prologue(ShaderKind kind) {
    static const std::string kFilter = std::string(kCommonPrologue) + std::string(kFilterInputs);
    static const std::string kMaterial = std::string(kCommonPrologue) + std::string(kMaterialInputs);
    return kind == ShaderKind::Material ? kMaterial : kFilter;
}

constexpr char kMagic[4] = {'R', 'C', 'S', 'H'};
constexpr std::uint32_t kFileVersion = 1;

void putU32(std::vector<std::uint8_t>& out, std::uint32_t value) {
    for (int i = 0; i < 4; ++i) {
        out.push_back(static_cast<std::uint8_t>(value >> (8 * i)));
    }
}

std::uint32_t getU32(std::span<const std::uint8_t> bytes, std::size_t at) noexcept {
    std::uint32_t value = 0;
    for (std::size_t i = 0; i < 4; ++i) {
        value |= static_cast<std::uint32_t>(bytes[at + i]) << (8 * i);
    }
    return value;
}

} // namespace

std::string_view shaderPrologue(ShaderKind kind) noexcept {
    return prologue(kind);
}

std::string_view shaderEpilogue(ShaderKind kind) noexcept {
    return kind == ShaderKind::Material ? kMaterialEpilogue : kFilterEpilogue;
}

std::string wrapShaderSource(ShaderKind kind, std::string_view source) {
    std::string text;
    const std::string_view begin = shaderPrologue(kind);
    const std::string_view end = shaderEpilogue(kind);
    text.reserve(begin.size() + source.size() + end.size() + 1);
    text.append(begin);
    text.append(source);
    if (!source.empty() && source.back() != '\n') {
        text.push_back('\n');
    }
    text.append(end);
    return text;
}

std::uint64_t shaderSourceHash(std::string_view source) noexcept {
    std::uint64_t hash = 0xcbf29ce484222325ull;
    for (const char c : source) {
        hash ^= static_cast<std::uint8_t>(c);
        hash *= 0x100000001b3ull;
    }
    return hash;
}

std::vector<std::uint8_t> packShaderBinary(const ShaderBinary& binary) {
    std::vector<std::uint8_t> out;
    out.reserve(kShaderBinaryHeaderSize + binary.code.size() * 4 + binary.error.size());
    out.insert(out.end(), std::begin(kMagic), std::end(kMagic));
    putU32(out, kFileVersion);
    putU32(out, binary.wrapperVersion);
    putU32(out, static_cast<std::uint32_t>(binary.kind));
    putU32(out, static_cast<std::uint32_t>(binary.sourceHash));
    putU32(out, static_cast<std::uint32_t>(binary.sourceHash >> 32));
    putU32(out, static_cast<std::uint32_t>(binary.code.size() * 4));
    putU32(out, static_cast<std::uint32_t>(binary.error.size()));
    for (const std::uint32_t word : binary.code) {
        putU32(out, word);
    }
    out.insert(out.end(), binary.error.begin(), binary.error.end());
    return out;
}

std::optional<ShaderBinary> readShaderHeader(std::span<const std::uint8_t> bytes, std::string* reason) {
    const auto fail = [reason](const char* why) -> std::optional<ShaderBinary> {
        if (reason != nullptr) {
            *reason = why;
        }
        return std::nullopt;
    };
    if (bytes.size() < kShaderBinaryHeaderSize || std::memcmp(bytes.data(), kMagic, sizeof(kMagic)) != 0) {
        return fail("не файл шейдера (нет подписи RCSH)");
    }
    if (getU32(bytes, 4) != kFileVersion) {
        return fail("другая версия файла шейдера");
    }
    ShaderBinary binary;
    binary.wrapperVersion = getU32(bytes, 8);
    const std::uint32_t kind = getU32(bytes, 12);
    if (kind > static_cast<std::uint32_t>(ShaderKind::Material)) {
        return fail("неизвестный вид шейдера");
    }
    binary.kind = static_cast<ShaderKind>(kind);
    binary.sourceHash =
        static_cast<std::uint64_t>(getU32(bytes, 16)) | (static_cast<std::uint64_t>(getU32(bytes, 20)) << 32);
    return binary;
}

std::optional<ShaderBinary> unpackShaderBinary(std::span<const std::uint8_t> bytes, std::string* reason) {
    std::optional<ShaderBinary> binary = readShaderHeader(bytes, reason);
    if (!binary) {
        return std::nullopt;
    }
    const auto fail = [reason](const char* why) -> std::optional<ShaderBinary> {
        if (reason != nullptr) {
            *reason = why;
        }
        return std::nullopt;
    };
    if (binary->wrapperVersion != kShaderWrapperVersion) {
        return fail("шейдер скомпилирован для другой версии движка (обёртка) — сохраните его в редакторе заново");
    }
    const std::size_t codeBytes = getU32(bytes, 24);
    const std::size_t errorBytes = getU32(bytes, 28);
    if (codeBytes % 4 != 0 || bytes.size() != kShaderBinaryHeaderSize + codeBytes + errorBytes) {
        return fail("файл шейдера обрезан или испорчен (размер)");
    }
    if (codeBytes == 0 && errorBytes == 0) {
        return fail("в файле шейдера нет ни SPIR-V, ни текста ошибки");
    }
    binary->code.resize(codeBytes / 4);
    for (std::size_t i = 0; i < binary->code.size(); ++i) {
        binary->code[i] = getU32(bytes, kShaderBinaryHeaderSize + i * 4);
    }
    if (!binary->code.empty() && (binary->code.size() < 5 || binary->code[0] != kSpirvMagic)) {
        return fail("в файле шейдера не SPIR-V (магическое число)");
    }
    const auto* text = reinterpret_cast<const char*>(bytes.data() + kShaderBinaryHeaderSize + codeBytes);
    binary->error.assign(text, errorBytes);
    return binary;
}

ShaderBlock makeShaderBlock(const ShaderFrame& frame, const ShaderParams& params, float targetWidth, float targetHeight,
                            float sourceWidth, float sourceHeight) noexcept {
    ShaderBlock block;
    block.time = frame.time;
    block.hour = frame.hour;
    block.fade = std::clamp(params.fade, 0.0f, 1.0f);
    block.sunHeight = frame.sunHeight;
    block.ambient = {frame.ambient.r, frame.ambient.g, frame.ambient.b, frame.ambient.a};
    block.sunDirection = {frame.sunX, frame.sunY};
    block.targetSize = {targetWidth, targetHeight};
    block.texelSize = {sourceWidth > 0.0f ? 1.0f / sourceWidth : 0.0f,
                       sourceHeight > 0.0f ? 1.0f / sourceHeight : 0.0f};
    block.params = params.values;
    return block;
}

} // namespace rccfrg::render
