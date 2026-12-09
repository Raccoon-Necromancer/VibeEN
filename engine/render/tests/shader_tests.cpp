// Шейдеры плагинов (M13e): обёртка, файл .spv, блок кадра.

#include <rccfrg/render/shader.hpp>

#include <doctest/doctest.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

using namespace rccfrg::render;

namespace {

ShaderBinary sampleBinary() {
    ShaderBinary binary;
    binary.kind = ShaderKind::Material;
    binary.sourceHash = 0x0123456789abcdefull;
    binary.code = {kSpirvMagic, 0x00010300u, 0u, 10u, 0u, 42u};
    return binary;
}

} // namespace

TEST_CASE("Обёртка шейдера: начало, текст автора с первой строки, конец с main") {
    const std::string source = "vec4 effect(vec2 uv) { return texture(rccfrg_source, uv); }";
    const std::string filter = wrapShaderSource(ShaderKind::Filter, source);
    CHECK(filter.starts_with("#version 450\n"));
    // Номера строк ошибок glslang — от строки 1 текста автора (исходник 1), конец — исходник 2.
    const std::size_t user = filter.find("#line 1 1\n" + source);
    REQUIRE(user != std::string::npos);
    CHECK(filter.find("#line 1 2", user) != std::string::npos);
    CHECK(filter.find("void main()") > user);
    CHECK(filter.find("rccfrg_screenUv") != std::string::npos);
    CHECK(filter.find("rccfrg_color") == std::string::npos);
    const std::string material = wrapShaderSource(ShaderKind::Material, source);
    CHECK(material.find("rccfrg_color") != std::string::npos);
    CHECK(material.find("rccfrg_screenUv") == std::string::npos);
    CHECK(shaderPrologue(ShaderKind::Filter).find("vec4 params[8]") != std::string_view::npos);
}

TEST_CASE("Хэш исходника шейдера: FNV-1a, один на всех платформах") {
    CHECK(shaderSourceHash("") == 0xcbf29ce484222325ull);
    CHECK(shaderSourceHash("a") == 0xaf63dc4c8601ec8cull);
    CHECK(shaderSourceHash("vec4 effect") != shaderSourceHash("vec4 effect "));
}

TEST_CASE("Файл .spv: запись и чтение, заголовок без SPIR-V") {
    const ShaderBinary binary = sampleBinary();
    const std::vector<std::uint8_t> bytes = packShaderBinary(binary);
    CHECK(bytes.size() == kShaderBinaryHeaderSize + binary.code.size() * 4);
    std::string reason;
    const std::optional<ShaderBinary> read = unpackShaderBinary(bytes, &reason);
    REQUIRE(read);
    CHECK(read->kind == ShaderKind::Material);
    CHECK(read->sourceHash == binary.sourceHash);
    CHECK(read->wrapperVersion == kShaderWrapperVersion);
    CHECK(read->code == binary.code);
    CHECK(read->error.empty());
    const std::optional<ShaderBinary> header = readShaderHeader(bytes);
    REQUIRE(header);
    CHECK(header->sourceHash == binary.sourceHash);
    CHECK(header->code.empty());

    // Ошибка компиляции — файл без SPIR-V с текстом.
    ShaderBinary broken;
    broken.sourceHash = 7;
    broken.error = "grade.frag:3: 'x' : undeclared identifier";
    const std::optional<ShaderBinary> readBroken = unpackShaderBinary(packShaderBinary(broken));
    REQUIRE(readBroken);
    CHECK_FALSE(readBroken->compiled());
    CHECK(readBroken->error == broken.error);
}

TEST_CASE("Файл .spv: чужой, обрезанный, другая обёртка, не SPIR-V — отказ с причиной") {
    std::vector<std::uint8_t> bytes = packShaderBinary(sampleBinary());
    std::string reason;
    std::vector<std::uint8_t> foreign = bytes;
    foreign[0] = 'X';
    CHECK_FALSE(unpackShaderBinary(foreign, &reason));
    CHECK(reason.find("RCSH") != std::string::npos);

    std::vector<std::uint8_t> truncated(bytes.begin(), bytes.end() - 3);
    CHECK_FALSE(unpackShaderBinary(truncated, &reason));
    CHECK(reason.find("обрезан") != std::string::npos);

    ShaderBinary old = sampleBinary();
    old.wrapperVersion = kShaderWrapperVersion + 1;
    CHECK_FALSE(unpackShaderBinary(packShaderBinary(old), &reason));
    CHECK(reason.find("обёртка") != std::string::npos);
    CHECK(readShaderHeader(packShaderBinary(old))); // заголовок читается: редактор узнаёт старую версию

    ShaderBinary notSpirv = sampleBinary();
    notSpirv.code[0] = 0xdeadbeefu;
    CHECK_FALSE(unpackShaderBinary(packShaderBinary(notSpirv), &reason));
    CHECK(reason.find("магическое") != std::string::npos);

    ShaderBinary empty;
    CHECK_FALSE(unpackShaderBinary(packShaderBinary(empty), &reason));
}

TEST_CASE("Блок кадра шейдера: время, часы, солнце, размеры цели и текселя, параметры") {
    ShaderFrame frame;
    frame.time = 12.5f;
    frame.hour = 6.25f;
    frame.ambient = {0.5f, 0.6f, 0.7f, 1.0f};
    frame.sunX = 0.6f;
    frame.sunY = 0.8f;
    frame.sunHeight = 0.3f;
    ShaderParams params;
    params.values[0] = {0.75f, 0.0f, 0.0f, 0.0f};
    params.values[7] = {1.0f, 0.5f, 0.25f, 1.0f};
    params.fade = 1.5f;
    const ShaderBlock block = makeShaderBlock(frame, params, 640.0f, 360.0f, 256.0f, 16.0f);
    CHECK(block.time == 12.5f);
    CHECK(block.hour == 6.25f);
    CHECK(block.fade == 1.0f); // доля — не больше 1
    CHECK(block.sunHeight == 0.3f);
    CHECK(block.ambient[2] == 0.7f);
    CHECK(block.sunDirection[1] == 0.8f);
    CHECK(block.targetSize[0] == 640.0f);
    CHECK(block.texelSize[0] == doctest::Approx(1.0 / 256.0));
    CHECK(block.texelSize[1] == doctest::Approx(1.0 / 16.0));
    CHECK(block.params[0][0] == 0.75f);
    CHECK(block.params[7][1] == 0.5f);
    // Раскладка std140 из начала шейдера: params — с 64-го байта.
    CHECK(offsetof(ShaderBlock, params) == 64);
    CHECK(offsetof(ShaderBlock, ambient) == 16);
    CHECK(offsetof(ShaderBlock, targetSize) == 40);
}
