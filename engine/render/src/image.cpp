#include <rccfrg/core/log.hpp>
#include <rccfrg/render/renderer.hpp>

#include <stb_image.h>
#include <stb_image_write.h>

#include <climits>
#include <cstring>

namespace rccfrg::render {

std::optional<Image> decodePng(std::span<const std::uint8_t> data) {
    if (data.empty() || data.size() > static_cast<std::size_t>(INT_MAX)) {
        return std::nullopt;
    }
    int width = 0;
    int height = 0;
    int channels = 0;
    const int length = static_cast<int>(data.size());
    if (stbi_info_from_memory(data.data(), length, &width, &height, &channels) == 0) {
        RCCFRG_LOG_ERROR("render", "Не удалось декодировать PNG: %s", stbi_failure_reason());
        return std::nullopt;
    }
    if (width > kMaxImageSide || height > kMaxImageSide) {
        RCCFRG_LOG_ERROR("render", "PNG %d×%d: сторона больше %d пикселей", width, height, kMaxImageSide);
        return std::nullopt;
    }
    stbi_uc* pixels = stbi_load_from_memory(data.data(), length, &width, &height, &channels, STBI_rgb_alpha);
    if (pixels == nullptr) {
        RCCFRG_LOG_ERROR("render", "Не удалось декодировать PNG: %s", stbi_failure_reason());
        return std::nullopt;
    }
    Image image;
    image.width = width;
    image.height = height;
    const std::size_t size = static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4u;
    image.pixels.assign(pixels, pixels + size);
    stbi_image_free(pixels);
    return image;
}

std::vector<std::uint8_t> encodePng(const Image& image) {
    std::vector<std::uint8_t> result;
    if (image.width <= 0 || image.height <= 0 ||
        image.pixels.size() != static_cast<std::size_t>(image.width) * static_cast<std::size_t>(image.height) * 4u) {
        return result;
    }
    const auto append = [](void* context, void* data, int size) {
        auto* out = static_cast<std::vector<std::uint8_t>*>(context);
        const auto* bytes = static_cast<const std::uint8_t*>(data);
        out->insert(out->end(), bytes, bytes + size);
    };
    const int stride = image.width * 4;
    if (stbi_write_png_to_func(append, &result, image.width, image.height, 4, image.pixels.data(), stride) == 0) {
        result.clear();
    }
    return result;
}

} // namespace rccfrg::render
