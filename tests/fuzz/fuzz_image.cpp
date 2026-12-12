// Фаззинг декодера картинок (решение 2 плана M7): PNG тайлсетов, листов персонажей, скинов окна и значков
// приходят из файлов проекта. Ошибка декодирования — нормальный ответ; размер результата обязан
// сходиться с шириной и высотой.

#include <rccfrg/render/renderer.hpp>

#include <cstddef>
#include <cstdint>
#include <span>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    const auto image = rccfrg::render::decodePng(std::span<const std::uint8_t>(data, size));
    if (image && (image->width <= 0 || image->height <= 0 || image->width > rccfrg::render::kMaxImageSide ||
                  image->height > rccfrg::render::kMaxImageSide ||
                  image->pixels.size() !=
                      static_cast<std::size_t>(image->width) * static_cast<std::size_t>(image->height) * 4u)) {
        __builtin_trap();
    }
    return 0;
}
