#include <rccfrg/core/log.hpp>
#include <rccfrg/core/platform.hpp>
#include <rccfrg/core/version.hpp>

#include <SDL3/SDL.h>

namespace rccfrg::core {

Platform::Platform(const char* appName) {
    SDL_SetAppMetadata(appName, versionString(), "dev.raccoonforge.player");

    // Android: кнопка «Назад» приходит в игру как клавиша, а не закрывает приложение.
    SDL_SetHint(SDL_HINT_ANDROID_TRAP_BACK_BUTTON, "1");
    // Основная ориентация — альбомная (ADR-0002).
    SDL_SetHint(SDL_HINT_ORIENTATIONS, "LandscapeLeft LandscapeRight");
    // Касания и мышь обрабатываем раздельно, без синтетических событий друг из друга.
    SDL_SetHint(SDL_HINT_TOUCH_MOUSE_EVENTS, "0");
    SDL_SetHint(SDL_HINT_MOUSE_TOUCH_EVENTS, "0");

    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD | SDL_INIT_EVENTS)) {
        RCCFRG_LOG_ERROR("core", "SDL_Init не удался: %s", SDL_GetError());
        return;
    }
    m_ok = true;
    RCCFRG_LOG_INFO("core", "Raccoon RPG Forge %s, платформа %s, SDL %d.%d.%d", versionString(), name(),
                    SDL_VERSIONNUM_MAJOR(SDL_GetVersion()), SDL_VERSIONNUM_MINOR(SDL_GetVersion()),
                    SDL_VERSIONNUM_MICRO(SDL_GetVersion()));
}

Platform::~Platform() {
    if (m_ok) {
        SDL_Quit();
    }
}

bool Platform::isMobile() noexcept {
#if defined(SDL_PLATFORM_ANDROID) || defined(SDL_PLATFORM_IOS)
    return true;
#else
    return false;
#endif
}

const char* Platform::name() noexcept {
    return SDL_GetPlatform();
}

std::chrono::nanoseconds monotonicTime() noexcept {
    return std::chrono::nanoseconds{static_cast<std::chrono::nanoseconds::rep>(SDL_GetTicksNS())};
}

void showFatalError(const std::string& title, const std::string& message) {
    RCCFRG_LOG_ERROR("core", "%s: %s", title.c_str(), message.c_str());
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, title.c_str(), message.c_str(), nullptr);
}

std::unique_ptr<Window> Window::create(const WindowConfig& config) {
    SDL_WindowFlags flags = SDL_WINDOW_VULKAN | SDL_WINDOW_HIGH_PIXEL_DENSITY | SDL_WINDOW_RESIZABLE;
    if (config.fullscreen || Platform::isMobile()) {
        flags |= SDL_WINDOW_FULLSCREEN;
    }

    SDL_Window* window = SDL_CreateWindow(config.title.c_str(), config.width, config.height, flags);
    if (window == nullptr) {
        RCCFRG_LOG_ERROR("core", "Не удалось создать окно: %s", SDL_GetError());
        return nullptr;
    }
    SDL_SetWindowMinimumSize(window, 320, 180);

    auto result = std::unique_ptr<Window>(new Window(window));
    const PixelSize size = result->pixelSize();
    RCCFRG_LOG_INFO("core", "Окно %dx%d пикселей, плотность %.2f", size.width, size.height,
                    static_cast<double>(result->pixelDensity()));
    return result;
}

Window::~Window() {
    if (m_window != nullptr) {
        SDL_DestroyWindow(m_window);
    }
}

PixelSize Window::pixelSize() const {
    PixelSize size;
    if (!SDL_GetWindowSizeInPixels(m_window, &size.width, &size.height)) {
        return {};
    }
    return size;
}

float Window::pixelDensity() const {
    const float density = SDL_GetWindowPixelDensity(m_window);
    return density > 0.0f ? density : 1.0f;
}

void Window::setTitle(const std::string& title) {
    SDL_SetWindowTitle(m_window, title.c_str());
}

} // namespace rccfrg::core
