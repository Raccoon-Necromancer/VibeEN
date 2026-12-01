#pragma once

// Таблица ресурсов APK (resources.arsc): где лежат значки приложения. Gradle в release укорачивает
// пути ресурсов (res/mipmap-hdpi-v4/ic_launcher.png → res/8c.png), поэтому файлы значков шаблона APK
// сборщик находит по таблице: записи mipmap/ic_launcher, ic_launcher_round, ic_launcher_foreground и
// плотность их конфигурации (решение 5 плана M6d).

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace rccfrg::build {

struct LauncherIconFile {
    std::string path;    // файл в APK ("res/8c.png")
    std::string density; // "mdpi" … "xxxhdpi"
    std::string kind;    // "legacy" (ic_launcher), "round", "foreground"
};

// Файлы PNG значков приложения по плотностям. nullopt — таблица не разбирается (причина — в error).
[[nodiscard]] std::optional<std::vector<LauncherIconFile>> launcherIconFiles(std::span<const std::uint8_t> arsc,
                                                                              std::string& error);

} // namespace rccfrg::build
