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

// Записать файл «атомарно»: во временный файл рядом, затем заменить им прежний. Если запись
// оборвалась, прежний файл цел. keepBackup — прежний файл остаётся как <path>.bak.
bool writeFileAtomic(const std::string& path, std::span<const std::uint8_t> data, bool keepBackup = false);

// Удалить файл (нет файла — не ошибка).
bool removeFile(const std::string& path);

// Создать папку вместе с родительскими (есть — не ошибка).
bool createDirectories(const std::string& path);

// Время последнего изменения файла в наносекундах от 1970 года; nullopt — файла нет.
[[nodiscard]] std::optional<std::int64_t> fileModifiedTime(const std::string& path);

// Папка данных пользователя для игры (сохранения, настройки): %APPDATA%\<org>\<app> на Windows,
// ~/.local/share/<org>/<app> на Linux, внутреннее хранилище приложения на Android. С '/' на конце;
// пусто — не удалось.
[[nodiscard]] std::string userDataPath(const std::string& organization, const std::string& application);

// Путь к ресурсу игры.
// Десктоп: папка assets рядом с исполняемым файлом. Android: путь внутри ресурсов APK.
// Это временная замена виртуальной файловой системы (VFS) из docs/architecture/01-core.md.
[[nodiscard]] std::string assetPath(std::string_view relative);

} // namespace rccfrg::core
