#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace rccfrg::core {

// Прочитать файл целиком. Относительные пути на Android читаются из ресурсов APK.
// При ошибке возвращает std::nullopt и пишет причину в лог.
[[nodiscard]] std::optional<std::vector<std::uint8_t>> readFile(const std::string& path);

// Есть ли файл (на Android — в том числе в ресурсах APK). Ничего не пишет в лог.
[[nodiscard]] bool fileExists(const std::string& path);

// Записать файл целиком (с заменой).
bool writeFile(const std::string& path, std::span<const std::uint8_t> data);

// Путь к ресурсу игры.
// Десктоп: папка assets рядом с исполняемым файлом. Android: путь внутри ресурсов APK.
// Это временная замена виртуальной файловой системы (VFS) из docs/architecture/01-core.md.
[[nodiscard]] std::string assetPath(std::string_view relative);

} // namespace rccfrg::core
