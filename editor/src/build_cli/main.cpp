// Консольный сборщик игры rccfrg-build (план M6d): тот же конвейер, что окно «Собрать игру…» редактора
// (редактор запускает эту программу отдельным процессом), — для CI и командной строки.
//
//   rccfrg-build --project PATH [--platform windows|linux|android|all]… [--out DIR]
//
// Параметры:
//   --project PATH          файл проекта *.rccfrg или папка с game.rccfrg
//   --platform P            платформа (можно несколько раз): windows, linux, android, all; по умолчанию —
//                           своя ОС
//   --out DIR               папка сборки (по умолчанию — build/ в папке проекта)
//   --files used|all        файлы игры: только нужные или весь проект (по умолчанию — как в проекте)
//   --android-x86_64        библиотеки x86_64 в APK (эмуляторы, Chromebook)
//   --keystore PATH         ключ подписи APK (по умолчанию — отладочный); пароль — переменная окружения
//   --key-alias ALIAS       RCCFRG_KS_PASS, пароль ключа (если другой) — RCCFRG_KEY_PASS
//   --jdk PATH              папка JDK (по умолчанию — JAVA_HOME, JBR Android Studio, PATH)
//   --android-sdk PATH      папка Android SDK (по умолчанию — ANDROID_HOME, ANDROID_SDK_ROOT, стандартные)
//   --player-windows PATH   плеер Windows (по умолчанию — рядом с программой или editor/players/windows/)
//   --player-linux PATH     плеер Linux (по умолчанию — рядом с программой или editor/players/linux/)
//   --android-template PATH шаблон APK (по умолчанию — editor/players/android/player-template.apk)
//   --licenses DIR          лицензии библиотек движка (по умолчанию — editor/licenses/)
//   --android-tools         показать найденные JDK и Android SDK Build-Tools и закрыться
//   --lang ru|en            язык сообщений и отчёта (по умолчанию — язык системы: русский или английский);
//                           окно сборки редактора передаёт язык редактора, CI — --lang ru
//   --log-dir PATH          папка файлов лога build_….log (по умолчанию — logs/ в папке данных редактора; окно
//                           сборки передаёт папку логов редактора)
//
// Код выхода: 0 — собрано, 1 — ошибка (причина — в выводе), 2 — неверные параметры.

#include <rccfrg/build/android_tools.hpp>
#include <rccfrg/build/pipeline.hpp>
#include <rccfrg/core/file.hpp>
#include <rccfrg/core/log.hpp>
#include <rccfrg/core/message.hpp>
#include <rccfrg/editor/terms.hpp>

#include <SDL3/SDL_filesystem.h>

#include <cstdio>
#include <string>
#include <string_view>

#ifdef _WIN32
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

using namespace rccfrg;

namespace {

// Строка хода сборки: в вывод (его читает окно «Собрать игру…») и в файл лога.
void print(const std::string& line) {
    std::fwrite(line.data(), 1, line.size(), stdout);
    std::fputc('\n', stdout);
    std::fflush(stdout);
    core::logFileOnly(core::LogLevel::Info, "build", line);
}

// Лог в файл (шаг M12a): build_<дата>_<время>.log; не открылся — сборка идёт без файла.
void openBuildLog(const std::string& directory, int argc, char** argv) {
    if (directory.empty()) {
        return;
    }
    std::string command = "Запуск:";
    for (int i = 0; i < argc; ++i) {
        command += ' ';
        command += argv[i];
    }
    core::LogFileOptions logOptions;
    logOptions.header.push_back(std::move(command));
    std::string error;
    (void)core::openLogFile(directory, "build", logOptions, error);
}

int usage(const std::string& problem) {
    std::fprintf(
        stderr, "%s\n%s\n", problem.c_str(),
        core::msg("buildCli.example", "Пример: rccfrg-build --project samples/demo --platform linux --platform android")
            .c_str());
    return 2;
}

std::string projectFile(std::string path) {
    if (path.ends_with(".rccfrg")) {
        return path;
    }
    if (!path.ends_with('/') && !path.ends_with('\\')) {
        path += '/';
    }
    return path + "game.rccfrg";
}

} // namespace

int main(int argc, char** argv) {
#ifdef _WIN32
    SetConsoleOutputCP(CP_UTF8);
#endif
    core::bufferLogUntilFileOpens();
    build::BuildOptions options;
    options.resources = build::defaultBuildResources();
    bool showTools = false;
    // Язык — до разбора параметров: сообщения о неверных параметрах уже на нём.
    std::string language;
    std::string logDir;
    for (int i = 1; i + 1 < argc; ++i) {
        if (std::string_view(argv[i]) == "--lang") {
            language = argv[i + 1];
        } else if (std::string_view(argv[i]) == "--log-dir") {
            logDir = argv[i + 1];
        }
    }
    openBuildLog(logDir.empty() ? core::logDirectory("RaccoonRPGForge", "editor") : logDir, argc, argv);
    const bool knownLanguage = language.empty() || editor::knownLanguage(language);
    const char* basePath = SDL_GetBasePath();
    (void)editor::loadLanguage(std::string(basePath != nullptr ? basePath : "") + "editor/lang/",
                               language.empty() || !knownLanguage ? editor::systemLanguage() : language);
    if (!knownLanguage) {
        return usage(core::msg("buildCli.unknownLanguage", "Неизвестный язык «{0}»: ru или en", language));
    }
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        const bool hasValue = i + 1 < argc;
        if ((arg == "--lang" || arg == "--log-dir") && hasValue) {
            ++i; // уже разобран
        } else if (arg == "--project" && hasValue) {
            options.projectFile = projectFile(argv[++i]);
        } else if (arg == "--platform" && hasValue) {
            const std::string_view key = argv[++i];
            if (key == "all") {
                options.platforms = {build::Platform::Windows, build::Platform::Linux, build::Platform::Android};
            } else if (const std::optional<build::Platform> platform = build::platformByKey(key)) {
                options.platforms.push_back(*platform);
            } else {
                return usage(core::msg("buildCli.unknownPlatform",
                                       "Неизвестная платформа «{0}»: windows, linux, android или all", key));
            }
        } else if (arg == "--out" && hasValue) {
            options.outDir = argv[++i];
        } else if (arg == "--files" && hasValue) {
            const std::string_view files = argv[++i];
            if (files != "used" && files != "all") {
                return usage(core::msg("buildCli.files", "--files: used (только нужные) или all (весь проект)"));
            }
            options.allFiles = files == "all";
        } else if (arg == "--android-x86_64") {
            options.androidX86 = true;
        } else if (arg == "--keystore" && hasValue) {
            options.key.keystore = argv[++i];
        } else if (arg == "--key-alias" && hasValue) {
            options.key.alias = argv[++i];
        } else if (arg == "--jdk" && hasValue) {
            options.jdk = argv[++i];
        } else if (arg == "--android-sdk" && hasValue) {
            options.sdk = argv[++i];
        } else if (arg == "--player-windows" && hasValue) {
            options.resources.windowsPlayer = argv[++i];
        } else if (arg == "--player-linux" && hasValue) {
            options.resources.linuxPlayer = argv[++i];
        } else if (arg == "--android-template" && hasValue) {
            options.resources.androidTemplate = argv[++i];
        } else if (arg == "--licenses" && hasValue) {
            options.resources.engineLicenses = argv[++i];
        } else if (arg == "--android-tools") {
            showTools = true;
        } else {
            return usage(core::msg("buildCli.unknownParam", "Неизвестный параметр «{0}»", arg));
        }
    }
    if (showTools) {
        const build::AndroidTools tools = build::findAndroidTools(options.jdk, options.sdk);
        const std::string none = core::msg("buildCli.none", "нет");
        print("JDK: " + (tools.java.empty() ? none : tools.java + " (Java " + std::to_string(tools.javaVersion) + ")"));
        print("keytool: " + (tools.keytool.empty() ? none : tools.keytool));
        print("Android SDK Build-Tools: " +
              (tools.apksignerJar.empty() ? none : tools.buildTools + " (" + tools.sdk + ")"));
        for (const std::string& note : tools.notes) {
            print("  — " + note);
        }
        return tools.ready() ? 0 : 1;
    }
    if (options.projectFile.empty()) {
        return usage(core::msg("buildCli.noProject", "Не указан проект (--project)"));
    }
    if (options.platforms.empty()) {
        options.platforms.push_back(build::hostPlatform());
    }
    const build::BuildResult result = build::buildGame(options, print);
    return result.ok ? 0 : 1;
}
