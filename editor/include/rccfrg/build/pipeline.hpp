#pragma once

// Конвейер сборки игры (план M6d): проверка проекта → отбор файлов → архив game.rccpak → лицензии →
// сборка под платформы (Windows, Linux, Android) → отчёт build-report.md. Его запускают консольный
// сборщик rccfrg-build и (через него, отдельным процессом) окно «Собрать игру…» редактора.
//
// Папка сборки:
//   <id>-windows/<id>.exe, game.rccpak, licenses/
//   <id>-linux/<id>, game.rccpak, icons/, <id>.desktop, install.sh, licenses/
//   <id>-<версия>.apk
//   build-report.md

#include <rccfrg/data/project.hpp>
#include <rccfrg/gameplay/asset_refs.hpp>
#include <rccfrg/gameplay/game_data.hpp>

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace rccfrg::build {

enum class Platform : std::uint8_t { Windows, Linux, Android };

[[nodiscard]] std::string_view platformKey(Platform platform) noexcept;
[[nodiscard]] std::optional<Platform> platformByKey(std::string_view key) noexcept;
// Платформа, на которой работает сборщик (Windows или Linux).
[[nodiscard]] Platform hostPlatform() noexcept;

// Ресурсы сборщика рядом с программой: плееры, шаблон APK, лицензии движка, значок плеера.
struct BuildResources {
    std::string windowsPlayer; // rccfrg-player.exe
    std::string linuxPlayer; // rccfrg-player (Linux)
    std::string androidTemplate; // player-template.apk
    std::string engineLicenses; // папка с лицензиями библиотек движка
    std::string playerIcon; // PNG значка плеера (для Linux-игры без "icon")
};

// Пути по умолчанию: плеер своей ОС — рядом с программой (переменная RCCFRG_PLAYER важнее), чужой и
// шаблон APK — editor/players/<платформа>/, лицензии — editor/licenses/, значок — editor/players/player-icon.png.
[[nodiscard]] BuildResources defaultBuildResources();

struct SigningKey {
    std::string keystore; // пусто — отладочный ключ (debugKeystore)
    std::string alias;
    // Пароли — из переменных окружения RCCFRG_KS_PASS (хранилище) и RCCFRG_KEY_PASS (ключ; пусто — как у
    // хранилища): в командной строке их видят другие программы.
};

struct BuildOptions {
    std::string projectFile; // *.rccfrg
    std::string outDir; // папка сборки; пусто — build/ в папке проекта
    std::vector<Platform> platforms;
    std::optional<bool> allFiles; // пусто — как в проекте ("build.files")
    BuildResources resources;
    bool androidX86 = false; // библиотеки x86_64 в APK (эмуляторы, Chromebook)
    SigningKey key;
    std::string jdk; // подсказки поиска JDK и SDK
    std::string sdk;
};

using BuildLog = std::function<void(const std::string& line)>;

struct BuildResult {
    bool ok = false;
    std::vector<std::string> outputs; // что собрано (пути)
    std::string reportPath;
};

[[nodiscard]] BuildResult buildGame(const BuildOptions& options, const BuildLog& log);

// Папка сборки для окна «Собрать игру…» редактора: выбранная (chosen) или build/ в папке проекта — путем на
// диске. Сборщик — отдельная программа, схема project:// в ней не смонтирована: виртуальный путь переводится
// в путь на диске (core::realPath).
[[nodiscard]] std::string buildOutDir(const data::ProjectPaths& paths, const std::string& chosen);

// --- части конвейера (открыты для тестов) ------------------------------------------------------------

struct GameFiles {
    std::vector<std::string> files; // от корня проекта, без файла проекта (он идёт в архив как game.rccfrg)
    std::vector<std::string> unused; // файлы assets/, на которые данные не ссылаются (и не из build.include)
    // Файлы, на которые ссылаются только выключенные возможности (M14b): путь → ID возможности. В игру не идут.
    std::map<std::string, std::string> disabled;
    std::vector<std::string> missingIncludes; // строки "build.include", которых нет в проекте
};

// Отбор файлов игры (решение 1): allFiles — весь проект (кроме скрытых, *.bak, *.tmp и папки
// excludeDir — сборки, от корня проекта с "/" на конце); иначе — data/, файлы по ссылкам refs,
// папки включённых плагинов (без rccfrg.d.ts и jsconfig.json) и build.include. Выключенные возможности
// (M14b): ссылки, нужные только им, не берутся (гром без погоды, враги без боя), плагины без возможности
// «Плагины» — тоже, шейдеры плагинов без возможности «Шейдеры плагинов» — без исходников, .spv и картинок.
[[nodiscard]] GameFiles selectGameFiles(const gameplay::GameData& game, const std::vector<gameplay::AssetRef>& refs,
                                        std::string_view projectFileName, bool allFiles, std::string_view excludeDir);

// Имя файла программы игры: ID проекта (пусто — "game").
[[nodiscard]] std::string gameFileName(const data::ProjectDef& project);

// Ярлык и скрипт установки Linux-игры.
[[nodiscard]] std::string linuxDesktopFile(const std::string& title, const std::string& program,
                                           const std::string& appId);
[[nodiscard]] std::string linuxInstallScript(const std::string& program, const std::string& appId,
                                             const std::string& title);

} // namespace rccfrg::build
