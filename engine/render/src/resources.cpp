#include <rccfrg/render/resources.hpp>

#include <rccfrg/core/message.hpp>

#include <stdexcept>
#include <utility>

namespace rccfrg::render {

namespace {

Image decodeImage(core::Bytes&& bytes, const core::ResourceKey& key) {
    std::optional<Image> image = decodePng(bytes);
    if (!image) {
        throw std::runtime_error(pngDecodeError(key.path));
    }
    return std::move(*image);
}

std::size_t imageBytes(int width, int height) noexcept {
    return static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4u;
}

// Шейдер из файла: с SPIR-V — шейдер рендера, без него — текст ошибки компиляции.
ShaderProgram makeShaderProgram(Renderer& renderer, ShaderBinary&& binary, const core::ResourceKey& key) {
    ShaderProgram program;
    program.kind = binary.kind;
    if (!binary.compiled()) {
        program.error = binary.error.empty() ? std::string("шейдер не скомпилирован") : std::move(binary.error);
        return program;
    }
    program.shader = renderer.createShader(binary.code, binary.kind);
    if (!program.shader.valid()) {
        program.error = core::msg("render.shaderCreate", "{0}: не удалось создать шейдер", key.path);
    }
    return program;
}

} // namespace

std::string pngDecodeError(const std::string& path) {
    return core::msg("render.pngDecode", "{0}: не удалось декодировать PNG", path);
}

std::string textureCreateError(const std::string& path) {
    return core::msg("render.textureCreate", "{0}: не удалось создать текстуру", path);
}

void registerResourceTypes(core::Resources& resources, Renderer& renderer) {
    Renderer* gpu = &renderer;
    resources.registerType(core::ResourceLoader<Texture, Image>{
        .name = "texture",
        .decode = decodeImage,
        .create =
            [gpu](Image&& image, const core::ResourceKey& key) {
                const Texture texture = gpu->createTexture(image, static_cast<TextureFilter>(key.variant));
                if (!texture.valid()) {
                    throw std::runtime_error(textureCreateError(key.path));
                }
                return texture;
            },
        .destroy = [gpu](Texture& texture) { gpu->destroyTexture(texture); },
        .memory = [](const Texture& texture) { return imageBytes(texture.width, texture.height); },
        .replace =
            [gpu](Texture& texture, Image&& image, const core::ResourceKey& key) {
                if (!gpu->replaceTexture(texture, image, static_cast<TextureFilter>(key.variant))) {
                    throw std::runtime_error(textureCreateError(key.path));
                }
            },
        .watch = true});
    resources.registerType(core::ResourceLoader<ImageData>{
        .name = "image",
        .decode =
            [](core::Bytes&& bytes, const core::ResourceKey& key) {
                return ImageData{std::make_shared<const Image>(decodeImage(std::move(bytes), key))};
            },
        .create = {},
        .destroy = {},
        .memory = [](const ImageData& data) { return data.image ? data.image->pixels.size() : std::size_t{0}; },
        .replace = {},
        .watch = true});
    resources.registerType(core::ResourceLoader<ShaderProgram, ShaderBinary>{
        .name = "shader",
        .decode =
            [](core::Bytes&& bytes, const core::ResourceKey& key) {
                std::string reason;
                std::optional<ShaderBinary> binary = unpackShaderBinary(bytes, &reason);
                if (!binary) {
                    throw std::runtime_error(key.path + ": " + reason);
                }
                return std::move(*binary);
            },
        .create = [gpu](ShaderBinary&& binary,
                        const core::ResourceKey& key) { return makeShaderProgram(*gpu, std::move(binary), key); },
        .destroy = [gpu](ShaderProgram& program) { gpu->destroyShader(program.shader); },
        .memory = {},
        .replace =
            [gpu](ShaderProgram& program, ShaderBinary&& binary, const core::ResourceKey& key) {
                const std::uint32_t version = program.version + 1;
                gpu->destroyShader(program.shader);
                program = makeShaderProgram(*gpu, std::move(binary), key);
                program.version = version;
            },
        .watch = true});
}

} // namespace rccfrg::render
