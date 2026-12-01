// Редактор Raccoon RPG Forge (rccfrg-editor): карты, события и база данных проекта; плейтест —
// плеером рядом с редактором.
//
// Параметры командной строки:
//   --project PATH      файл проекта *.rccfrg или папка с game.rccfrg (по умолчанию — последний проект)
//   --new-project PATH  создать проект из шаблона в папке PATH и открыть его
//   --map ID            открыть карту
//   --event ID          открыть событие текущей карты в панели «Событие» (снимки проверок)
//   --database S[:ID]   открыть раздел базы данных (actors, items, system, names, tilesets…) и запись ID
//   --plugins [ID]      открыть панель «Плагины» (и выбрать плагин ID)
//   --asset PATH        открыть файл в панели «Ресурсы» (путь от корня проекта; лист персонажа — с формой метаданных)
//   --profile-log PATH  панель «Профайлер» со сводками ("##profile") из записанного лога плейтеста (снимки проверок)
//   --build-game        открыть окно «Собрать игру…» (снимки проверок; сборку не начинает)
//   --check             проверить проект (как панель «Проверка»), вывести ошибки и предупреждения (проверки
//                       плагинов редактора) и закрыться: код 0 — ошибок нет, 1 — есть (окно не создаётся)
//   --check-panel       открыть панель «Проверка» (снимки проверок)
//   --build-plugin ID   собрать плагин редактора ID (wasi-sdk: WASI_SDK_PATH или настройки) и закрыться
//   --plugin-action P.I выполнить пункт I меню плагина редактора P (снимки проверок: форма плагина)
//   --no-editor-plugins открыть проект без плагинов редактора
//   --trust-editor-plugins  запустить плагины редактора проекта без вопроса о доверии (автоматические прогоны)
//   --size WxH          размер окна (по умолчанию 1600x900)
//   --frames N          закрыться после N кадров (автоматические проверки)
//   --screenshot PATH   снимок окна последнего кадра в PNG (вместе с --frames)
//   --settings-dir PATH папка настроек и раскладки панелей (по умолчанию — папка данных пользователя)
//   --migrate           перевести проект в новый формат (снаряжение до M5d — по видам; вид слота —
//                       по ID и имени), сохранить, проверить и закрыться (окно не создаётся)
//   --resave            открыть проект, записать все файлы JSON в стабильном виде и закрыться
//                       (проверка «загрузить → сохранить → те же файлы»)
//   --validation / --no-validation  слой проверки Vulkan (по умолчанию включён в отладочной сборке)

#include "editor_app.hpp"

#include <rccfrg/core/file.hpp>
#include <rccfrg/core/log.hpp>
#include <rccfrg/core/platform.hpp>
#include <rccfrg/build/android_tools.hpp>
#include <rccfrg/editor/editor_plugin_host.hpp>
#include <rccfrg/editor/history.hpp>
#include <rccfrg/editor/migrations.hpp>
#include <rccfrg/editor/plugin_build.hpp>
#include <rccfrg/editor/project.hpp>
#include <rccfrg/render/renderer.hpp>

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>

using namespace rccfrg;

namespace {

#if !defined(SDL_PLATFORM_WINDOWS)
// Значок окна (решение 2 плана M6): PNG 256 из appicons/EditorIconLinux.png (tools/make_app_icons.py).
// На Windows значок окна — из ресурса программы (res/editor.rc).
constexpr std::uint8_t kWindowIconPng[] = {
#include "editor_icon.png.inc"
};
#endif

} // namespace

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
        } else if (arg == "--database" && hasValue) {
            options.database = argv[++i];
        } else if (arg == "--plugins") {
            options.plugins = hasValue && argv[i + 1][0] != '-' ? argv[++i] : "*";
        } else if (arg == "--build-game") {
            options.buildGame = true;
        } else if (arg == "--asset" && hasValue) {
            options.asset = argv[++i];
        } else if (arg == "--profile-log" && hasValue) {
            options.profileLog = argv[++i];
        } else if (arg == "--check") {
            options.check = true;
        } else if (arg == "--check-panel") {
            options.checkPanel = true;
        } else if (arg == "--build-plugin" && hasValue) {
            options.buildPlugin = argv[++i];
        } else if (arg == "--plugin-action" && hasValue) {
            options.pluginAction = argv[++i];
        } else if (arg == "--no-editor-plugins") {
            options.noEditorPlugins = true;
        } else if (arg == "--trust-editor-plugins") {
            options.trustEditorPlugins = true;
        } else if (arg == "--migrate") {
            options.migrate = true;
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

    // Сборка плагина редактора (план M6f): wasi-sdk тем же путём, что кнопка «Собрать».
    if (!options.buildPlugin.empty()) {
        return editor::buildPluginCommandLine(options);
    }

    // Проверка и перевод проекта из командной строки (CI): без окна и графики.
    if (options.check || options.migrate) {
        std::string project = options.project;
        if (!project.ends_with(".rccfrg")) {
            project += project.ends_with('/') || project.ends_with('\\') ? "game.rccfrg" : "/game.rccfrg";
        }
        auto opened = editor::EditorProject::open(project);
        if (!opened) {
            std::fprintf(stderr, "%s\n", opened.error.c_str());
            return 1;
        }
        editor::EditorProject& editorProject = **opened.value;
        if (options.migrate) {
            if (!editor::hasLegacyEquipment(editorProject)) {
                std::printf("Перевод не нужен: снаряжение уже по видам\n");
            } else {
                const std::vector<editor::LegacySlot> slots = editor::legacySlots(editorProject);
                for (const editor::LegacySlot& slot : slots) {
                    std::printf("Слот %s (вещей %d) — %s\n", slot.id.c_str(), slot.items,
                                std::string(data::itemKindKey(slot.kind)).c_str());
                }
                editor::History history;
                editor::Transaction edit(editorProject, "Перевод снаряжения по видам", {});
                const editor::EquipmentSplit split = editor::splitLegacyEquipment(editorProject, edit, slots);
                edit.commit(history);
                std::string error;
                if (!editorProject.save(error)) {
                    std::fprintf(stderr, "%s\n", error.c_str());
                    return 1;
                }
                std::printf("Снаряжение переведено: оружие %d, экипировка %d, аксессуары %d; ссылок %d, вставок {equip:N} %d; "
                            "файлов %zu\n",
                            split.weapons, split.armors, split.accessories, split.references, split.markup, split.files.size());
                for (const std::string& plugin : split.plugins) {
                    std::printf("%s: плагин вызывает equipment() — теперь weapons(), armors(), accessories()\n", plugin.c_str());
                }
            }
        }
        // Проверки плагинов редактора — предупреждения (решение 10 плана M6f: без окна плагин только
        // проверяет — правок и интерфейса нет).
        editor::History history;
        std::unique_ptr<editor::EditorPluginHost> plugins;
        if (!options.noEditorPlugins) {
            plugins = std::make_unique<editor::EditorPluginHost>(editorProject, history);
            plugins->start();
            editorProject.setWarningSource([&plugins] { return plugins->runChecks(); });
            editorProject.refresh();
        }
        // Ошибки движка — код выхода 1; предупреждения (проверки плагинов редактора) не мешают.
        for (const auto& issue : editorProject.issues()) {
            std::printf("%s%s\n", issue.severity == gameplay::IssueSeverity::Warning ? "Предупреждение: " : "",
                        issue.message.c_str());
        }
        const std::size_t errors = editorProject.errorCount();
        const std::size_t warnings = editorProject.warningCount();
        if (warnings == 0) {
            std::printf("Проверка проекта: ошибок %zu\n", errors);
        } else {
            std::printf("Проверка проекта: ошибок %zu, предупреждений %zu\n", errors, warnings);
        }
        return errors == 0 ? 0 : 1;
    }

    core::Platform platform("Raccoon RPG Forge Editor", core::kEditorAppId);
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
#if !defined(SDL_PLATFORM_WINDOWS)
    if (const std::optional<render::Image> icon = render::decodePng(kWindowIconPng)) {
        (void)window->setIcon(icon->width, icon->height, icon->pixels);
    }
#endif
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
