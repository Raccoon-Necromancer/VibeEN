// Редактор Raccoon RPG Forge (rccfrg-editor): карты, события и база данных проекта; плейтест —
// плеером рядом с редактором.
//
// Параметры командной строки:
//   --project PATH      файл проекта *.rccfrg или папка с game.rccfrg (по умолчанию — последний проект)
//   --new-project PATH  создать проект из шаблона в папке PATH и открыть его
//   --map ID            открыть карту
//   --event ID          открыть событие текущей карты в окне «Событие» (снимки проверок)
//   --new-command ID    вместе с --event: форма новой команды ID (name-input, text…) в конце страницы, как из палитры
//                       (снимки проверок, M16a)
//   --command N         вместе с --event: форма команды N страницы (с 1) — с предпросмотром сообщения (снимки
//                       проверок, M16e)
//   --map-properties    открыть окно «Свойства карты» текущей карты (снимки проверок)
//   --database S[:ID]   открыть раздел базы данных (actors, items, system, names, common-events…) и запись ID —
//                       там, где раздел теперь лежит (M14a: animations, particles — «Графика»)
//   --window W[:P[:ID]] открыть окно разделов (database, gameplay, technology, graphics), раздел и запись (M14a)
//   --tilemapper [ID[:раздел]]  открыть окно «Тайлмаппер» (и тайлмап ID; без него — первый в списке); раздел —
//                       tilesets, autotiles, anitiles или shadowtiles
//   --plugins [ID]      открыть окно «Плагины» (и выбрать плагин ID)
//   --asset PATH        открыть файл в окне «Ресурсы» (путь от корня проекта; …meta.json листа — с формой метаданных)
//   --import FILE       добавить файл в проект, как «Добавить файлы…» в «Ресурсах» (можно несколько раз); AAC
//                       (.m4a, .aac) переводится в Ogg Vorbis (M15e); кадры до конца перевода не считаются
//   --import-folder DIR папка проекта для --import (по умолчанию assets/audio/music)
//   --convert-to-ogg PATH  «Перевести в Ogg» звука проекта (путь от корня; M15e): файл .ogg вместо него, ссылки — на
//   .ogg
//   --screen-tone R,G,B,GRAY  открыть окно «Тон экрана» с этим тоном: карта — с тоном (снимки проверок)
//   --weather KIND[:POWER]   «Вид → Погода»: map (погода карты), rain, storm или snow, сила 1–9 (снимки проверок)
//   --parallax          «Вид → Параллакс»: слои параллакса карты в окне карты (снимки проверок)
//   --lighting H:MM     «Вид → Освещение и тени» в этот час: свет и тени карты в окне карты (снимки проверок)
//   --plugin-filters ID[,ID…]  «Вид → Фильтры плагинов»: эти фильтры шейдеров плагинов в окне карты (снимки проверок)
//   --profile-log PATH  окно «Профайлер» со сводками ("##profile") из записанного лога плейтеста (снимки проверок)
//   --profile           раз в секунду писать сводку времени кадра редактора ("##profile {…}", как у плеера), а
//                       время долгих операций — открытия, проверки и сохранения проекта, разбора карты, отмены
//                       ("##time {…}") — замеры M7b, tools/measure.py
//   --build-game [run]  открыть окно «Собрать игру…» (снимки проверок; сборку не начинает); с run — начать
//                       сборку, как кнопкой «Собрать», и закрыться не раньше её конца (ход и итог — в лог)
//   --check             проверить проект (как панель «Проверка»), вывести ошибки и закрыться: код 0 —
//                       ошибок нет, 1 — есть (окно не создаётся)
//   --size WxH          размер окна (по умолчанию 1600x900)
//   --frames N          закрыться после N кадров (автоматические проверки)
//   --screenshot PATH   снимок окна последнего кадра в PNG (вместе с --frames)
//   --settings-dir PATH папка настроек и раскладки панелей (по умолчанию — папка данных пользователя)
//   --log-dir PATH      папка файлов лога (по умолчанию — logs/ в папке настроек; «Проект → Открыть папку логов»)
//   --log-level LEVEL   самый низкий уровень лога: debug, info (по умолчанию), warning, error
//   --lang ru|en        язык редактора на этот запуск (по умолчанию — выбранный в «Вид → Язык», при первом
//                       запуске — язык системы); проверки CI — с --lang ru
//   --switch-lang ru|en сменить язык на 10-м кадре, как пункт «Вид → Язык» (проверка смены без перезапуска)
//   --migrate           перевести проект в новый формат (снаряжение до M5d — по видам, вид слота — по ID и имени;
//                       тайлсеты до M11 — в тайлмапы), сохранить, проверить и закрыться (окно не создаётся)
//   --resave            открыть проект, записать все файлы JSON в стабильном виде и закрыться
//                       (проверка «загрузить → сохранить → те же файлы»)
//   --validation / --no-validation  слой проверки Vulkan (по умолчанию включён в отладочной сборке)

#include "editor_app.hpp"

#include <rccfrg/core/file.hpp>
#include <rccfrg/core/jobs.hpp>
#include <rccfrg/core/log.hpp>
#include <rccfrg/core/platform.hpp>
#include <rccfrg/core/profiler.hpp>
#include <rccfrg/core/vfs.hpp>
#include <rccfrg/editor/history.hpp>
#include <rccfrg/editor/migrations.hpp>
#include <rccfrg/editor/project.hpp>
#include <rccfrg/editor/terms.hpp>
#include <rccfrg/render/renderer.hpp>
#include <rccfrg/shaders/compiler.hpp>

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

// Лог в файл (шаг M12a): editor_<дата>_<время>.log; не открылся — редактор работает без файла.
void openEditorLog(const std::string& directory, int argc, char** argv) {
    std::string command = "Запуск:";
    for (int i = 0; i < argc; ++i) {
        command += ' ';
        command += argv[i];
    }
    core::LogFileOptions logOptions;
    logOptions.header.push_back(std::move(command));
    std::string error;
    (void)core::openLogFile(directory, "editor", logOptions, error);
}

} // namespace

int main(int argc, char** argv) {
    core::setMainThread(); // проект, интерфейс и реестр ресурсов — только в этом потоке (отладочная сборка проверяет)
    core::bufferLogUntilFileOpens(); // предупреждения разбора параметров — тоже в файл
    editor::EditorOptions options;
    int width = 1600;
    int height = 900;
#ifdef NDEBUG
    bool validation = false;
#else
    bool validation = true;
#endif
    std::string logDir;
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
        } else if (arg == "--new-command" && hasValue) {
            options.newCommand = argv[++i];
        } else if (arg == "--command" && hasValue) {
            options.command = std::atoi(argv[++i]);
        } else if (arg == "--map-properties") {
            options.mapProperties = true;
        } else if (arg == "--database" && hasValue) {
            options.database = argv[++i];
        } else if (arg == "--window" && hasValue) {
            options.window = argv[++i];
        } else if (arg == "--tilemapper") {
            options.tilemapper = hasValue && argv[i + 1][0] != '-' ? argv[++i] : "*";
        } else if (arg == "--plugins") {
            options.plugins = hasValue && argv[i + 1][0] != '-' ? argv[++i] : "*";
        } else if (arg == "--build-game") {
            options.buildGame = true;
            if (hasValue && std::string_view(argv[i + 1]) == "run") {
                options.buildGameRun = true;
                ++i;
            }
        } else if (arg == "--import" && hasValue) {
            options.importFiles.emplace_back(argv[++i]);
        } else if (arg == "--import-folder" && hasValue) {
            options.importFolder = argv[++i];
        } else if (arg == "--convert-to-ogg" && hasValue) {
            options.convertAsset = argv[++i];
        } else if (arg == "--asset" && hasValue) {
            options.asset = argv[++i];
        } else if (arg == "--screen-tone" && hasValue) {
            options.screenTone = argv[++i];
        } else if (arg == "--weather" && hasValue) {
            options.weather = argv[++i];
        } else if (arg == "--parallax") {
            options.parallax = true;
        } else if (arg == "--lighting" && hasValue) {
            options.lighting = argv[++i];
        } else if (arg == "--plugin-filters" && hasValue) {
            options.pluginFilters = argv[++i];
        } else if (arg == "--profile-log" && hasValue) {
            options.profileLog = argv[++i];
        } else if (arg == "--profile") {
            options.profile = true;
        } else if (arg == "--check") {
            options.check = true;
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
        } else if (arg == "--log-dir" && hasValue) {
            logDir = argv[++i];
        } else if (arg == "--log-level" && hasValue) {
            if (const auto level = core::parseLogLevel(argv[++i])) {
                core::setLogLevel(*level);
            } else {
                RCCFRG_LOG_WARN("editor", "--log-level: нужно debug, info, warning или error, а не «%s»", argv[i]);
            }
        } else if (arg == "--switch-lang" && hasValue) {
            options.switchLanguage = argv[++i];
        } else if (arg == "--lang" && hasValue) {
            options.language = argv[++i];
            if (!editor::knownLanguage(options.language)) {
                RCCFRG_LOG_WARN("editor", "Неизвестный язык «%s» (есть ru, en)", options.language.c_str());
                options.language.clear();
            }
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

    core::setTimingLog(options.profile);
    // Схемы путей (шаг M12b): engine:// — ресурсы редактора (editor/ рядом с программой: шаблоны, значки, язык,
    // шрифт), user:// — папка настроек редактора; project:// монтирует открытый проект (EditorProject::open).
    {
        const char* base = SDL_GetBasePath();
        core::mountDirectory(core::kEngineScheme, std::string(base != nullptr ? base : "") + "editor/");
    }
    if (const std::string settings = editor::settingsDirectory(options.settingsDir); !settings.empty()) {
        core::mountDirectory(core::kUserScheme, settings);
        if (logDir.empty()) {
            logDir = core::realPath("user://logs");
        }
    }
    if (!logDir.empty()) {
        openEditorLog(logDir, argc, argv);
    }
    // Язык — сразу: на нём и вывод командной строки, и ошибки запуска окна (окно загружает его снова).
    (void)editor::loadLanguage("engine://lang/", editor::editorLanguage(options));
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
            const bool equipment = editor::hasLegacyEquipment(editorProject);
            const bool tilesets = editor::hasLegacyTilesets(editorProject);
            if (!equipment && !tilesets) {
                std::printf("%s\n", editor::tr("cli.migrateNotNeeded"));
            }
            if (tilesets) {
                // Тайлсеты в тайлмапы (M11a) — раньше снаряжения: проект с ними не разбирается.
                editor::History history;
                editor::Transaction edit(editorProject, editor::tr("history.migrateTilesets"), {});
                const editor::TilesetMigration migration = editor::migrateLegacyTilesets(editorProject, edit);
                if (!migration.error.empty()) {
                    edit.cancel();
                    std::fprintf(stderr, "%s\n", editor::trf("cli.migrateTilesetsFailed", migration.error).c_str());
                    return 1;
                }
                edit.commit(history);
                std::string error;
                if (!editorProject.save(error)) {
                    std::fprintf(stderr, "%s\n", error.c_str());
                    return 1;
                }
                editorProject.refresh();
                std::printf("%s\n", editor::trf("cli.migrateTilesetsDone", migration.tilemaps, migration.maps,
                                                migration.anitiles, migration.files.size())
                                        .c_str());
            }
            if (equipment) {
                const std::vector<editor::LegacySlot> slots = editor::legacySlots(editorProject);
                for (const editor::LegacySlot& slot : slots) {
                    std::printf(
                        "%s\n",
                        editor::trf("cli.migrateSlot", slot.id, slot.items, data::itemKindKey(slot.kind)).c_str());
                }
                editor::History history;
                editor::Transaction edit(editorProject, editor::tr("history.migrateEquipment"), {});
                const editor::EquipmentSplit split = editor::splitLegacyEquipment(editorProject, edit, slots);
                if (!split.error.empty()) {
                    std::fprintf(stderr, "%s\n", editor::trf("cli.migrateFailed", split.error).c_str());
                    return 1;
                }
                edit.commit(history);
                std::string error;
                if (!editorProject.save(error)) {
                    std::fprintf(stderr, "%s\n", error.c_str());
                    return 1;
                }
                std::printf("%s\n", editor::trf("cli.migrateDone", split.weapons, split.armors, split.accessories,
                                                split.references, split.markup, split.files.size())
                                        .c_str());
                for (const std::string& plugin : split.plugins) {
                    std::printf("%s\n", editor::trf("cli.migratePlugin", plugin).c_str());
                }
            }
        }
        std::vector<std::string> messages;
        for (const auto& issue : editorProject.issues()) {
            messages.push_back(issue.message);
        }
        // Шейдеры включённых плагинов (M13e): .spv рядом с исходником, ошибки компиляции — ошибки проверки. Шейдеры
        // плагинов выключены (M14b) — не компилируются: игра их не читает.
        const gameplay::GameData& checked = editorProject.game();
        const bool shadersOn = data::featureEnabled(checked.project.features, "pluginShaders");
        for (const data::ProjectPlugin& entry : checked.project.plugins) {
            const data::PluginDef* plugin = checked.plugin(entry.id);
            if (!entry.enabled || plugin == nullptr || !shadersOn) {
                continue;
            }
            for (const shaders::PluginShaderStatus& status :
                 shaders::compilePluginShaders(checked.paths.root(), *plugin, shaders::CompileMode::IfChanged)) {
                if (!status.fileError.empty()) {
                    messages.push_back(status.fileError);
                }
                for (const shaders::ShaderError& error : status.errors) {
                    messages.push_back(shaders::formatShaderError(status.source, error));
                }
            }
        }
        for (const std::string& message : messages) {
            std::printf("%s\n", message.c_str());
        }
        // Предупреждения (M14b: выключенные возможности) — после ошибок, код выхода от них не зависит.
        for (const gameplay::ProjectIssue& warning : editorProject.warnings()) {
            std::printf("%s\n", editor::trf("cli.warning", warning.message).c_str());
        }
        std::printf("%s\n", editor::trf("cli.checkDone", messages.size()).c_str());
        if (!editorProject.warnings().empty()) {
            std::printf("%s\n", editor::trf("cli.checkWarnings", editorProject.warnings().size()).c_str());
        }
        return messages.empty() ? 0 : 1;
    }

    core::Platform platform("Raccoon RPG Forge Editor", core::kEditorAppId);
    if (!platform.ok()) {
        core::showFatalError("Raccoon RPG Forge", editor::trf("cli.platformFailed", SDL_GetError()));
        return 1;
    }
    auto window = core::Window::create({.title = "Raccoon RPG Forge", .width = width, .height = height});
    if (!window) {
        core::showFatalError("Raccoon RPG Forge", editor::trf("cli.windowFailed", SDL_GetError()));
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
    // Свой кэш пайплайнов (M13b) — в папке настроек редактора.
    if (core::mountInfo(core::kUserScheme)) {
        config.pipelineCachePath = "user://cache/pipelines.bin";
    }
    std::string error;
    auto renderer = render::Renderer::create(window->handle(), config, error);
    if (!renderer) {
        core::showFatalError("Raccoon RPG Forge", editor::trf("cli.vulkanFailed", error));
        return 1;
    }
    int result = 0;
    {
        editor::EditorApp app(*window, *renderer, std::move(options));
        result = app.run();
    }
    return result;
}
