// Редактор Raccoon RPG Forge (rccfrg-editor): карты, события и база данных проекта; плейтест —
// плеером рядом с редактором.
//
// Параметры командной строки:
//   --project PATH      файл проекта *.rccfrg или папка с game.rccfrg (по умолчанию — последний проект)
//   --new-project PATH  создать проект из шаблона в папке PATH и открыть его
//   --map ID            открыть карту
//   --event ID          открыть событие текущей карты в панели «Событие» (снимки проверок)
//   --size WxH          размер окна (по умолчанию 1600x900)
//   --frames N          закрыться после N кадров (автоматические проверки)
//   --screenshot PATH   снимок окна последнего кадра в PNG (вместе с --frames)
//   --settings-dir PATH папка настроек и раскладки панелей (по умолчанию — папка данных пользователя)
//   --resave            открыть проект, записать все файлы JSON в стабильном виде и закрыться
//                       (проверка «загрузить → сохранить → те же файлы»)
//   --validation / --no-validation  слой проверки Vulkan (по умолчанию включён в отладочной сборке)

#include "editor_app.hpp"

#include <rccfrg/core/log.hpp>
#include <rccfrg/core/platform.hpp>
#include <rccfrg/render/renderer.hpp>

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>

using namespace rccfrg;

int main(int argc, char** argv) {
    editor::EditorOptions options;
    int width = 1600;
    int height = 900;
#ifdef NDEBUG
    bool validation = false;
#else
    bool validation = true;
#endif
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        const bool hasValue = i + 1 < argc;
        if (arg == "--project" && hasValue) {
            options.project = argv[++i];
        } else if (arg == "--new-project" && hasValue) {
            options.newProject = argv[++i];
        } else if (arg == "--map" && hasValue) {
            options.map = argv[++i];
        } else if (arg == "--event" && hasValue) {
            options.event = std::atoi(argv[++i]);
        } else if (arg == "--size" && hasValue) {
            std::sscanf(argv[++i], "%dx%d", &width, &height);
        } else if (arg == "--frames" && hasValue) {
            options.frames = std::strtol(argv[++i], nullptr, 10);
        } else if (arg == "--screenshot" && hasValue) {
            options.screenshot = argv[++i];
        } else if (arg == "--settings-dir" && hasValue) {
            options.settingsDir = argv[++i];
        } else if (arg == "--resave") {
            options.resave = true;
        } else if (arg == "--validation") {
            validation = true;
        } else if (arg == "--no-validation") {
            validation = false;
        } else {
            RCCFRG_LOG_WARN("editor", "Неизвестный параметр «%s»", argv[i]);
        }
    }
    if (const char* env = SDL_getenv("RCCFRG_VALIDATION")) {
        validation = std::string_view(env) != "0";
    }

    core::Platform platform("Raccoon RPG Forge Editor");
    if (!platform.ok()) {
        core::showFatalError("Raccoon RPG Forge", std::string("Не удалось инициализировать платформу: ") + SDL_GetError());
        return 1;
    }
    auto window = core::Window::create({.title = "Raccoon RPG Forge", .width = width, .height = height});
    if (!window) {
        core::showFatalError("Raccoon RPG Forge", std::string("Не удалось создать окно: ") + SDL_GetError());
        return 1;
    }
    SDL_SetWindowResizable(window->handle(), true);
    render::RendererConfig config;
    config.validation = validation;
    config.viewport.fillWindow = true;
    config.worldScaling = render::WorldScaling::Smooth;
    std::string error;
    auto renderer = render::Renderer::create(window->handle(), config, error);
    if (!renderer) {
        core::showFatalError("Raccoon RPG Forge", "Не удалось запустить графику Vulkan.\n\n" + error);
        return 1;
    }
    int result = 0;
    {
        editor::EditorApp app(*window, *renderer, std::move(options));
        result = app.run();
    }
    return result;
}
