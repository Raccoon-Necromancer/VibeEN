#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace rccfrg::core {

enum class LogLevel { Debug, Info, Warning, Error };

#if defined(__GNUC__) || defined(__clang__)
#define RCCFRG_PRINTF_LIKE(formatIndex, firstArg) __attribute__((format(printf, formatIndex, firstArg)))
#else
#define RCCFRG_PRINTF_LIKE(formatIndex, firstArg)
#endif

// Запись в лог в стиле printf. Канал — короткое имя модуля: "core", "render", "input"…
// Вывод идёт через SDL: в консоль на десктопе и в logcat на Android; если открыт файл лога — ещё и в него.
void log(LogLevel level, const char* channel, const char* format, ...) RCCFRG_PRINTF_LIKE(3, 4);
// Готовый текст любой длины (log() обрезает сообщение до 2 КБ): сводка профайлера и т.п.
void logText(LogLevel level, const char* channel, std::string_view text);
// Только в файл лога, не в консоль: вывод программы, который и так идёт в stdout (ход сборки rccfrg-build).
void logFileOnly(LogLevel level, const char* channel, std::string_view text);

// Самый низкий уровень, который пишется (в консоль и в файл); по умолчанию Info. Можно из любого потока.
void setLogLevel(LogLevel minimum) noexcept;
[[nodiscard]] LogLevel logLevel() noexcept;
// "debug", "info", "warning", "error" (флаг --log-level); nullopt — не уровень.
[[nodiscard]] std::optional<LogLevel> parseLogLevel(std::string_view text) noexcept;

// Лог в файл (шаг M12a, решение 10 плана M12). Файл — на запуск: <папка>/<имя>_2026-12-05_14-03-22.log;
// строка — «2026-12-05 14:03:22.481 I [render] main: текст» (местное время, уровень буквой D/I/W/E, канал,
// поток). Строки копит буфер, на диск их пишет свой поток — раз в 0,5 с или по 64 КБ; строка уровня Error
// пишется сразу, вместе со всем, что накопилось до неё, и сбрасывается на диск. Так же — при выходе,
// в showFatalError и в std::terminate.
struct LogFileOptions {
    int keepLaunches = 10; // файлов скольких последних запусков держать (с этим вместе)
    std::uint64_t maxFileBytes = 10ull * 1024 * 1024; // длиннее — продолжение в <имя>_…_2.log, _3…
    std::vector<std::string> header; // строки после шапки (версия, ОС, ядра, язык): аргументы запуска и т.п.
};

// Открыть файл лога (папка создаётся; путь UTF-8). Из главного потока: его строки подписаны «main».
// Уже открытый файл сначала закрывается. false — не открылся (причина — в error и в консоли).
bool openLogFile(const std::string& directory, std::string_view name, const LogFileOptions& options,
                 std::string& error);
// Дописать буфер, сбросить на диск и закрыть файл (при выходе из программы — и само).
void closeLogFile();
// Записать буфер в файл и сбросить на диск.
void flushLog();
// Путь к файлу лога, в который сейчас идут строки (с продолжением — к последней части); пусто — файла нет.
[[nodiscard]] std::string logFilePath();

// Копить строки лога, пока файл не открыт (до 1 МБ), и записать их в начало файла. Для программ, которые
// узнают папку лога не сразу (плееру нужен ID проекта): ошибки до этого тоже попадут в файл.
void bufferLogUntilFileOpens();

// Имя текущего потока в строках файла лога; без имени — «main» у главного потока, иначе T1, T2…
void setLogThreadName(std::string_view name);

} // namespace rccfrg::core

#define RCCFRG_LOG_DEBUG(channel, ...) ::rccfrg::core::log(::rccfrg::core::LogLevel::Debug, channel, __VA_ARGS__)
#define RCCFRG_LOG_INFO(channel, ...) ::rccfrg::core::log(::rccfrg::core::LogLevel::Info, channel, __VA_ARGS__)
#define RCCFRG_LOG_WARN(channel, ...) ::rccfrg::core::log(::rccfrg::core::LogLevel::Warning, channel, __VA_ARGS__)
#define RCCFRG_LOG_ERROR(channel, ...) ::rccfrg::core::log(::rccfrg::core::LogLevel::Error, channel, __VA_ARGS__)
