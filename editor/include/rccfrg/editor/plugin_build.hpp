#pragma once

// Сборка плагина редактора (план M6f, решение 5): исходники plugins/<id>/src/*.cpp → модуль WebAssembly
// plugins/<id>/<main> компилятором wasi-sdk (clang для wasm32-wasip1) с SDK редактора. Результат
// воспроизводим: те же исходники и та же версия wasi-sdk дают те же байты (пути в выводе компилятора
// заменены -ffile-prefix-map, отладочной информации нет).

#include <rccfrg/data/plugin.hpp>

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace rccfrg::editor {

struct WasiSdk {
    std::filesystem::path root;    // папка wasi-sdk (в ней bin/clang++ и share/wasi-sysroot)
    std::filesystem::path compiler; // bin/clang++(.exe)
    std::filesystem::path sysroot;  // share/wasi-sysroot
};

// Найти wasi-sdk: configured (из настроек редактора), переменная WASI_SDK_PATH, обычные папки
// (/opt/wasi-sdk, ~/wasi-sdk*, C:/wasi-sdk*, %LOCALAPPDATA%/wasi-sdk*). nullopt — не нашёлся.
[[nodiscard]] std::optional<WasiSdk> findWasiSdk(const std::string& configured = {});
// Папка — wasi-sdk (есть компилятор и sysroot).
[[nodiscard]] std::optional<WasiSdk> wasiSdkAt(const std::filesystem::path& root);

struct PluginBuildCommand {
    std::vector<std::string> args;   // компилятор и аргументы
    std::filesystem::path output;    // plugins/<id>/<main>
    std::vector<std::string> sources; // от папки плагина: src/a.cpp, …
    std::string compileFlags;        // compile_flags.txt для clangd
    std::string error;               // не из чего собирать (нет src/*.cpp)
};

// Команда сборки плагина pluginDir (манифест def) с SDK sdkDir (папка с include/rccfrg/editor_plugin.hpp).
// Пути в команде — полные; в модуль они не попадают (-ffile-prefix-map).
[[nodiscard]] PluginBuildCommand pluginBuildCommand(const WasiSdk& sdk, const std::filesystem::path& sdkDir,
                                                    const std::filesystem::path& pluginDir, const data::PluginDef& def);

} // namespace rccfrg::editor
