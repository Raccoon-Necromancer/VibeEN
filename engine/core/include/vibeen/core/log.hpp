#pragma once

namespace vibeen::core {

enum class LogLevel { Debug, Info, Warning, Error };

#if defined(__GNUC__) || defined(__clang__)
#define VIBEEN_PRINTF_LIKE(formatIndex, firstArg) __attribute__((format(printf, formatIndex, firstArg)))
#else
#define VIBEEN_PRINTF_LIKE(formatIndex, firstArg)
#endif

// Запись в лог в стиле printf. Канал — короткое имя модуля: "core", "render", "input"…
// Вывод идёт через SDL: в консоль на десктопе и в logcat на Android.
void log(LogLevel level, const char* channel, const char* format, ...) VIBEEN_PRINTF_LIKE(3, 4);

} // namespace vibeen::core

#define VIBEEN_LOG_DEBUG(channel, ...) ::vibeen::core::log(::vibeen::core::LogLevel::Debug, channel, __VA_ARGS__)
#define VIBEEN_LOG_INFO(channel, ...) ::vibeen::core::log(::vibeen::core::LogLevel::Info, channel, __VA_ARGS__)
#define VIBEEN_LOG_WARN(channel, ...) ::vibeen::core::log(::vibeen::core::LogLevel::Warning, channel, __VA_ARGS__)
#define VIBEEN_LOG_ERROR(channel, ...) ::vibeen::core::log(::vibeen::core::LogLevel::Error, channel, __VA_ARGS__)
