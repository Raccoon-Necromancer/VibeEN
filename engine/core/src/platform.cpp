#include <rccfrg/core/log.hpp>
#include <rccfrg/core/platform.hpp>
#include <rccfrg/core/version.hpp>

#include <SDL3/SDL.h>

#include <atomic>
#include <cmath>
#include <string_view>

namespace rccfrg::core {

Platform::Platform(const char* appName, const char* appId) {
    SDL_SetAppMetadata(appName, versionString(), appId);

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

namespace {

// Атомарный, как журнал времени (profiler.cpp): ставится в main до окна, читается при фатальной ошибке.
std::atomic<bool> g_fatalErrorDialogs{true};

} // namespace

void setFatalErrorDialogs(bool enabled) noexcept {
    g_fatalErrorDialogs.store(enabled, std::memory_order_relaxed);
}

bool fatalErrorDialogs() noexcept {
    if (const char* env = SDL_getenv("RCCFRG_NO_DIALOGS");
        env != nullptr && *env != '\0' && std::string_view(env) != "0") {
        return false;
    }
    return g_fatalErrorDialogs.load(std::memory_order_relaxed);
}

void showFatalError(const std::string& title, const std::string& message) {
    // Текст целиком (log() обрезает его до 2 КБ): без окна лог — единственное место, где видна причина.
    logText(LogLevel::Error, "core", title + ": " + message);
    if (!fatalErrorDialogs()) {
        return;
    }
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

std::optional<PixelBounds> Window::safeArea() const {
    SDL_Rect rect{};
    if (!SDL_GetWindowSafeArea(m_window, &rect) || rect.w <= 0 || rect.h <= 0) {
        return std::nullopt;
    }
    int width = 0;
    int height = 0;
    SDL_GetWindowSize(m_window, &width, &height);
    if (rect.x == 0 && rect.y == 0 && rect.w == width && rect.h == height) {
        return std::nullopt;
    }
    // Безопасная область — в координатах окна, а рисуем в пикселях.
    const float density = pixelDensity();
    const auto pixels = [density](int value) {
        return static_cast<int>(std::lround(static_cast<double>(value) * static_cast<double>(density)));
    };
    return PixelBounds{pixels(rect.x), pixels(rect.y), pixels(rect.w), pixels(rect.h)};
}

double Window::estimatedDpi() const {
    const SDL_DisplayID display = SDL_GetDisplayForWindow(m_window);
    const float contentScale = display != 0 ? SDL_GetDisplayContentScale(display) : 0.0f;
    if (contentScale <= 0.0f) {
        return 0.0;
    }
    return static_cast<double>(contentScale) * (Platform::isMobile() ? 160.0 : 96.0);
}

void Window::setTitle(const std::string& title) {
    SDL_SetWindowTitle(m_window, title.c_str());
}

bool Window::setIcon(int width, int height, std::span<const std::uint8_t> rgba) {
    if (width <= 0 || height <= 0 ||
        rgba.size() != static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4u) {
        RCCFRG_LOG_WARN("core", "Значок окна: размер картинки не совпадает с её пикселями");
        return false;
    }
    // SDL копирует пиксели в свою поверхность значка — буфер нужен только на время вызова.
    SDL_Surface* surface =
        SDL_CreateSurfaceFrom(width, height, SDL_PIXELFORMAT_RGBA32, const_cast<std::uint8_t*>(rgba.data()), width * 4);
    if (surface == nullptr) {
        RCCFRG_LOG_WARN("core", "Значок окна: %s", SDL_GetError());
        return false;
    }
    const bool ok = SDL_SetWindowIcon(m_window, surface);
    SDL_DestroySurface(surface);
    if (!ok) {
        // Не ошибка: на Wayland без протокола значков (GNOME) значок окна берётся из установленного
        // файла .desktop (packaging/linux/install.sh).
        RCCFRG_LOG_INFO("core", "Значок окна не поставлен: %s", SDL_GetError());
    }
    return ok;
}

} // namespace rccfrg::core
