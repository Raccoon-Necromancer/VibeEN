#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace rccfrg::core {

// Пути всех функций ниже — виртуальные ("project://data/maps/meadow.json", vfs.hpp) или обычные пути диска.
// Относительные пути на Android читаются из ресурсов APK.

// Прочитать файл целиком. При ошибке возвращает std::nullopt и пишет причину в лог.
[[nodiscard]] std::optional<std::vector<std::uint8_t>> readFile(const std::string& path);
// То же без лога: причина — в error (асинхронное чтение, разбор данных — сообщение собирает вызывающий).
[[nodiscard]] std::optional<std::vector<std::uint8_t>> readFile(const std::string& path, std::string& error);

// Путь std::filesystem из пути UTF-8 и обратно (с «/»). std::filesystem::path(std::string) и .string()
// на Windows (MSVC) идут через кодовую страницу ANSI: путь с буквами вне неё портился (список файлов
// пустой, «файла нет») или бросал исключение. Через u8string — UTF-8 на всех платформах.
// Виртуальный путь схемы, смонтированной в папку, fsPath переводит в путь на диске (realPath); путь в
// архиве или APK остаётся как есть — на диске его нет.
[[nodiscard]] std::filesystem::path fsPath(std::string_view utf8);
[[nodiscard]] std::string utf8Path(const std::filesystem::path& path);

// Ссылка file:// на абсолютный путь UTF-8 с «/» (C:/… на Windows). Процентами кодируются байты ASCII
// вне [A-Za-z0-9-._~/:]: «#», «%», «?» и пробел в пути (…/C#Games/…) иначе обрывали или портили ссылку.
// Буквы не ASCII (байты UTF-8 от 0x80) — тоже процентами, кроме windowsShell: оболочка Windows читает
// %XX в ссылке file:// как байт кодовой страницы ANSI, а не UTF-8, и папка C:/Users/Иван/… не открылась
// бы. Ей — сами буквы: SDL_OpenURL передаёт ссылку ShellExecuteW в UTF-16.
[[nodiscard]] std::string fileUrl(std::string_view absolutePath, bool windowsShell);

// Открыть файл или папку (путь UTF-8) программой системы — ссылкой fileUrl. false — система не открыла
// (причина — в лог).
bool openInSystem(const std::string& path);

// Есть ли файл (на Android — в том числе в ресурсах APK, у схемы в архиве — в архиве). Ничего не
// пишет в лог.
[[nodiscard]] bool fileExists(const std::string& path);

// Поток, созданный не через SDL (std::thread, std::async), держит этот объект, пока работает с файлами: при
// выходе из потока он освобождает данные SDL этого потока. Функции файлов идут через SDL, а SDL пишет текст
// ошибки (например, fileExists для файла, которого нет) в буфер потока — без объекта буфер остаётся до конца
// процесса, по утечке на каждый такой поток.
class FileThreadScope {
public:
    FileThreadScope() = default;
    FileThreadScope(const FileThreadScope&) = delete;
    FileThreadScope& operator=(const FileThreadScope&) = delete;
    ~FileThreadScope();
};

// Запись, удаление и создание папок — только по обычному пути или в схеме, смонтированной в папку (у архива и
// APK — ошибка в лог).

// Записать файл целиком (с заменой).
bool writeFile(const std::string& path, std::span<const std::uint8_t> data);

// Записать файл «атомарно»: во временный файл рядом, затем заменить им прежний. Если запись
// оборвалась, прежний файл цел. keepBackup — прежний файл остаётся как <path>.bak.
bool writeFileAtomic(const std::string& path, std::span<const std::uint8_t> data, bool keepBackup = false);

// Удалить файл (нет файла — не ошибка).
bool removeFile(const std::string& path);

// Создать папку вместе с родительскими (есть — не ошибка).
bool createDirectories(const std::string& path);

// Все файлы папки и вложенных папок (не папки): пути от directory через "/", по алфавиту, с точным
// регистром букв (как на диске). Нет папки — пусто. Папка на диске или в архиве схемы; в ресурсах APK списка
// нет — пусто.
[[nodiscard]] std::vector<std::string> listFiles(const std::string& directory);

// Имена файлов и папок в папке (без вложенных), по алфавиту, с точным регистром букв. Диск или архив.
[[nodiscard]] std::vector<std::string> listDirectory(const std::string& directory);

// Первые count байт файла (меньше — если файл короче); nullopt — файла нет. Ничего не пишет в лог.
[[nodiscard]] std::optional<std::vector<std::uint8_t>> readFileHead(const std::string& path, std::size_t count);

// Время последнего изменения файла в наносекундах от 1970 года; nullopt — файла нет (и у файлов архива).
[[nodiscard]] std::optional<std::int64_t> fileModifiedTime(const std::string& path);

// Прочитать из стандартного ввода процесса до size байт (ждёт, пока они есть). 0 — ввод закрыт или ошибка.
// Системным вызовом, без stdio: поток, который ждал бы в fgets, держал бы блокировку stdin, и выход из
// программы (сброс потоков stdio) ждал бы её вечно. Для отдельного потока (команды редактора плейтесту).
[[nodiscard]] std::size_t readStandardInput(char* buffer, std::size_t size);

// Папка данных пользователя для игры (сохранения, настройки): %APPDATA%\<org>\<app> на Windows,
// ~/.local/share/<org>/<app> на Linux, внутреннее хранилище приложения на Android. С '/' на конце;
// пусто — не удалось.
[[nodiscard]] std::string userDataPath(const std::string& organization, const std::string& application);

// Папка логов программы (шаг M12a): logs/ в папке данных пользователя; на Android — во внешней папке приложения
// (Android/data/<пакет>/files/logs/ — её видно с компьютера по USB; нет её — во внутренней). С '/' на конце;
// пусто — не удалось.
[[nodiscard]] std::string logDirectory(const std::string& organization, const std::string& application);

// Путь к ресурсу игры.
// Десктоп: папка assets рядом с исполняемым файлом. Android: путь внутри ресурсов APK.
// Это временная замена виртуальной файловой системы (VFS) из docs/architecture/01-core.md.
[[nodiscard]] std::string assetPath(std::string_view relative);

} // namespace rccfrg::core
