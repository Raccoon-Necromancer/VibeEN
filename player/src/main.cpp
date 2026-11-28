// Плеер Raccoon RPG Forge: окно, Vulkan, ввод и игровой цикл. Пока показывает демо-сцену этапа M0.
//
// Параметры командной строки (десктоп):
//   --size WxH          размер окна (по умолчанию 1280x720)
//   --frames N          закрыться после N отрисованных кадров (для автоматических проверок)
//   --seconds S         закрыться через S секунд
//   --screenshot PATH   сохранить последний кадр в PNG (вместе с --frames или --seconds)
//   --validation        включить слой проверки Vulkan (по умолчанию включён в отладочной сборке)
//   --no-validation     выключить слой проверки Vulkan
//   --no-vsync          без вертикальной синхронизации
//   --simulate-background  через 1 с «уйти в фон», через 1,5 с вернуться — проверка пути Android на десктопе

#include "demo_scene.hpp"

#include <rccfrg/core/file.hpp>
#include <rccfrg/core/fixed_step_clock.hpp>
#include <rccfrg/core/log.hpp>
#include <rccfrg/core/platform.hpp>
#include <rccfrg/core/version.hpp>
#include <rccfrg/input/input.hpp>
#include <rccfrg/render/renderer.hpp>
#include <rccfrg/scene/scene_manager.hpp>

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>

using namespace rccfrg;

namespace {

struct Options {
    int width = 1280;
    int height = 720;
    long frames = 0;
    double seconds = 0.0;
    std::string screenshot;
    bool validation =
#ifdef NDEBUG
        false;
#else
        true;
#endif
    bool vsync = true;
    bool simulateBackground = false;
};

Options parseOptions(int argc, char** argv) {
    Options options;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        const bool hasValue = i + 1 < argc;
        if (arg == "--size" && hasValue) {
            std::sscanf(argv[++i], "%dx%d", &options.width, &options.height);
        } else if (arg == "--frames" && hasValue) {
            options.frames = std::strtol(argv[++i], nullptr, 10);
        } else if (arg == "--seconds" && hasValue) {
            options.seconds = std::strtod(argv[++i], nullptr);
        } else if (arg == "--screenshot" && hasValue) {
            options.screenshot = argv[++i];
        } else if (arg == "--validation") {
            options.validation = true;
        } else if (arg == "--no-validation") {
            options.validation = false;
        } else if (arg == "--no-vsync") {
            options.vsync = false;
        } else if (arg == "--simulate-background") {
            options.simulateBackground = true;
        }
    }
    if (const char* env = SDL_getenv("RCCFRG_VALIDATION")) {
        options.validation = std::string_view(env) != "0";
    }
    return options;
}

const char* deviceName(input::Device device) {
    switch (device) {
    case input::Device::Keyboard:
        return "клавиатура";
    case input::Device::Mouse:
        return "мышь";
    case input::Device::Touch:
        return "касание";
    case input::Device::Gamepad:
        return "геймпад";
    }
    return "?";
}

} // namespace

int main(int argc, char** argv) {
    const Options options = parseOptions(argc, argv);

    core::Platform platform("Raccoon RPG Forge Player");
    if (!platform.ok()) {
        core::showFatalError("Raccoon RPG Forge", std::string("Не удалось инициализировать платформу: ") + SDL_GetError());
        return 1;
    }

    auto window = core::Window::create({.title = "Raccoon RPG Forge", .width = options.width, .height = options.height});
    if (!window) {
        core::showFatalError("Raccoon RPG Forge", std::string("Не удалось создать окно: ") + SDL_GetError());
        return 1;
    }

    std::string error;
    auto renderer = render::Renderer::create(
        window->handle(), {.validation = options.validation, .vsync = options.vsync, .viewport = {}}, error);
    if (!renderer) {
        core::showFatalError("Raccoon RPG Forge", "Не удалось запустить графику Vulkan.\n\n" + error);
        return 1;
    }

    const std::string atlasPath = core::assetPath("atlas.png");
    const auto atlasBytes = core::readFile(atlasPath);
    const auto atlasImage = atlasBytes ? render::decodePng(*atlasBytes) : std::nullopt;
    const render::Texture atlas =
        atlasImage ? renderer->createTexture(*atlasImage, render::TextureFilter::Nearest) : render::Texture{};
    if (!atlas.valid()) {
        core::showFatalError("Raccoon RPG Forge", "Не удалось загрузить ресурс " + atlasPath);
        return 1;
    }

    input::Input input;
    input::applyDefaultKeyBindings(input);

    scene::SceneManager scenes;
    scenes.goTo(std::make_unique<player::DemoScene>(input, atlas));

    core::FixedStepClock clock;
    auto lastTime = core::monotonicTime();
    auto fpsTime = lastTime;
    int fpsFrames = 0;
    long renderedFrames = 0;
    const auto startTime = lastTime;
    bool lastFrame = false; // следующий отрисованный кадр — последний (--frames / --seconds)
    bool running = true;
    bool inBackground = false;

    while (running) {
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            input.handleEvent(event);
            switch (event.type) {
            case SDL_EVENT_QUIT:
            case SDL_EVENT_TERMINATING:
                running = false;
                break;
            case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
                renderer->onWindowResized();
                break;
            case SDL_EVENT_WILL_ENTER_BACKGROUND:
                if (!inBackground) {
                    inBackground = true;
                    renderer->onSurfaceLost();
                }
                break;
            case SDL_EVENT_DID_ENTER_FOREGROUND:
                if (inBackground) {
                    inBackground = false;
                    renderer->onSurfaceRestored();
                    clock.resetAccumulator();
                    lastTime = core::monotonicTime();
                }
                break;
            default:
                break;
            }
        }
        if (!running) {
            break;
        }

        if (options.simulateBackground) {
            const double elapsed = std::chrono::duration<double>(core::monotonicTime() - startTime).count();
            SDL_Event fake{};
            if (!inBackground && elapsed >= 1.0 && elapsed < 1.5) {
                fake.type = SDL_EVENT_WILL_ENTER_BACKGROUND;
                SDL_PushEvent(&fake);
            } else if (inBackground && elapsed >= 1.5) {
                fake.type = SDL_EVENT_DID_ENTER_FOREGROUND;
                SDL_PushEvent(&fake);
            }
        }

        const core::PixelSize size = window->pixelSize();
        input.setWindowMetrics(size.width, size.height, window->pixelDensity());

        const auto now = core::monotonicTime();
        const core::FrameTick tick = clock.advance(now - lastTime);
        lastTime = now;

        if (inBackground) {
            SDL_Delay(50);
            continue;
        }

        for (int step = 0; step < tick.steps; ++step) {
            input.beginStep();
            scenes.update();
        }

        if (!lastFrame && ((options.frames > 0 && renderedFrames >= options.frames - 1) ||
                           (options.seconds > 0.0 &&
                            std::chrono::duration<double>(now - startTime).count() >= options.seconds))) {
            lastFrame = true;
            if (!options.screenshot.empty()) {
                renderer->requestScreenshot(options.screenshot);
            }
        }
        if (renderer->beginFrame({0.0f, 0.0f, 0.0f, 1.0f})) {
            scenes.draw(*renderer, tick.alpha);
            renderer->endFrame();
            ++renderedFrames;
            ++fpsFrames;
            if (lastFrame) {
                running = false;
            }
        } else {
            SDL_Delay(16); // окно свёрнуто — не крутим цикл впустую
        }

        if (now - fpsTime >= std::chrono::seconds{1}) {
            const render::Viewport& vp = renderer->viewport();
            char title[256];
            std::snprintf(title, sizeof(title), "Raccoon RPG Forge %s · M0 · %dx%d · ×%.2f · %.0fx%.0f лп · %d FPS · %s",
                          core::versionString(), vp.output.width, vp.output.height, vp.scale, vp.visibleWidth,
                          vp.visibleHeight, fpsFrames, deviceName(input.lastDevice()));
            window->setTitle(title);
            if (core::Platform::isMobile()) {
                RCCFRG_LOG_INFO("player", "%s", title);
            }
            fpsFrames = 0;
            fpsTime = now;
        }
    }

    RCCFRG_LOG_INFO("player", "Завершение, отрисовано кадров: %ld", renderedFrames);
    return 0;
}
