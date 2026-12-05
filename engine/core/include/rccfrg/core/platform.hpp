#pragma once

#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>

struct SDL_Window;

namespace rccfrg::core {

// Инициализация платформы (SDL3): видео, события, геймпады. Один объект на всю программу,
// живёт дольше окна и рендера. Если ok() == false, причина уже записана в лог.
//
// appId — идентификатор программы для ОС: класс окна X11 и app_id Wayland. По нему меню приложений
// Linux находит файл .desktop со значком (packaging/linux, решение 2 плана M6).
inline constexpr const char* kPlayerAppId = "dev.raccoonforge.player";
inline constexpr const char* kEditorAppId = "dev.raccoonforge.editor";

class Platform {
public:
    explicit Platform(const char* appName, const char* appId = kPlayerAppId);
    ~Platform();

    Platform(const Platform&) = delete;
    Platform& operator=(const Platform&) = delete;

    [[nodiscard]] bool ok() const noexcept { return m_ok; }

    // Телефон или планшет: окно на весь экран, управление касаниями.
    [[nodiscard]] static bool isMobile() noexcept;

    // Название платформы для логов: "Windows", "Linux", "Android".
    [[nodiscard]] static const char* name() noexcept;

private:
    bool m_ok = false;
};

// Монотонное время с запуска программы.
[[nodiscard]] std::chrono::nanoseconds monotonicTime() noexcept;

// Показать сообщение о фатальной ошибке (системное окно) и записать его в лог.
// Работает и до того, как запущен рендер, например если Vulkan не поддерживается.
// Системное окно ждёт нажатия «OK». Если окна выключены (fatalErrorDialogs() == false) — только запись в лог.
void showFatalError(const std::string& title, const std::string& message);

// Окно фатальной ошибки в автоматических запусках (проверки CI, сценарии) выключается: нажать «OK» некому,
// и программа под Xvfb висела бы до тайм-аута задачи вместо выхода с ошибкой. Плеер и редактор выключают
// окна сами по параметрам запуска (--steps, --frames, --screenshot…); переменная окружения RCCFRG_NO_DIALOGS
// с любым значением, кроме пустого и "0", выключает их в любом запуске. По умолчанию окна включены.
void setFatalErrorDialogs(bool enabled) noexcept;
[[nodiscard]] bool fatalErrorDialogs() noexcept;

struct PixelSize {
    int width = 0;
    int height = 0;
};

// Прямоугольник в физических пикселях окна.
struct PixelBounds {
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
};

struct WindowConfig {
    std::string title = "Raccoon RPG Forge";
    // Размер окна в логических единицах ОС (на HiDPI-экране пикселей будет больше).
    int width = 1280;
    int height = 720;
    // На телефоне окно всегда на весь экран.
    bool fullscreen = false;
};

// Окно игры с поддержкой Vulkan.
class Window {
public:
    [[nodiscard]] static std::unique_ptr<Window> create(const WindowConfig& config);
    ~Window();

    Window(const Window&) = delete;
    Window& operator=(const Window&) = delete;

    [[nodiscard]] SDL_Window* handle() const noexcept { return m_window; }

    // Размер области рисования в физических пикселях.
    [[nodiscard]] PixelSize pixelSize() const;

    // Сколько физических пикселей приходится на единицу координат окна (2.0 на Retina-подобных экранах).
    [[nodiscard]] float pixelDensity() const;

    // Системная безопасная область (без выреза камеры и скруглённых углов) в физических пикселях;
    // nullopt — неизвестна или совпадает со всем окном.
    [[nodiscard]] std::optional<PixelBounds> safeArea() const;

    // Плотность экрана в точках на дюйм — оценка по масштабу содержимого ОС (на Android 1,0 =
    // 160 dpi, на десктопе 1,0 = 96 dpi). 0 — неизвестна.
    [[nodiscard]] double estimatedDpi() const;

    void setTitle(const std::string& title);

    // Значок окна (заголовок, панель задач, Alt+Tab): картинка width × height, по 4 байта RGBA на
    // пиксель, строки сверху вниз. На Windows значок окна SDL сам берёт из ресурса программы (.ico
    // со всеми размерами) — там вызывать не нужно. false — не получилось (причина в логе).
    bool setIcon(int width, int height, std::span<const std::uint8_t> rgba);

private:
    explicit Window(SDL_Window* window) : m_window(window) {}

    SDL_Window* m_window = nullptr;
};

} // namespace rccfrg::core
