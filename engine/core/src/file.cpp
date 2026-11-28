#include <vibeen/core/file.hpp>
#include <vibeen/core/log.hpp>

#include <SDL3/SDL.h>

namespace vibeen::core {

std::optional<std::vector<std::uint8_t>> readFile(const std::string& path) {
    std::size_t size = 0;
    void* data = SDL_LoadFile(path.c_str(), &size);
    if (data == nullptr) {
        VIBEEN_LOG_ERROR("core", "Не удалось прочитать '%s': %s", path.c_str(), SDL_GetError());
        return std::nullopt;
    }
    const auto* bytes = static_cast<const std::uint8_t*>(data);
    std::vector<std::uint8_t> result(bytes, bytes + size);
    SDL_free(data);
    return result;
}

bool writeFile(const std::string& path, std::span<const std::uint8_t> data) {
    if (!SDL_SaveFile(path.c_str(), data.data(), data.size())) {
        VIBEEN_LOG_ERROR("core", "Не удалось записать '%s': %s", path.c_str(), SDL_GetError());
        return false;
    }
    return true;
}

std::string assetPath(std::string_view relative) {
#if defined(SDL_PLATFORM_ANDROID)
    return std::string(relative);
#else
    const char* base = SDL_GetBasePath();
    std::string path = base != nullptr ? base : "";
    path += "assets/";
    path += relative;
    return path;
#endif
}

} // namespace vibeen::core
