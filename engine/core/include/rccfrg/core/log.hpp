#pragma once

#include <string_view>

namespace rccfrg::core {

enum class LogLevel { Debug, Info, Warning, Error };

#if defined(__GNUC__) || defined(__clang__)
#define RCCFRG_PRINTF_LIKE(formatIndex, firstArg) __attribute__((format(printf, formatIndex, firstArg)))
#else
#define RCCFRG_PRINTF_LIKE(formatIndex, firstArg)
#endif

// Запись в лог в стиле printf. Канал — короткое имя модуля: "core", "render", "input"…
// Вывод идёт через SDL: в консоль на десктопе и в logcat на Android.
void log(LogLevel level, const char* channel, const char* format, ...) RCCFRG_PRINTF_LIKE(3, 4);
// Готовый текст любой длины (log() обрезает сообщение до 2 КБ): сводка профайлера и т.п.
void logText(LogLevel level, const char* channel, std::string_view text);

} // namespace rccfrg::core

#define RCCFRG_LOG_DEBUG(channel, ...) ::rccfrg::core::log(::rccfrg::core::LogLevel::Debug, channel, __VA_ARGS__)
#define RCCFRG_LOG_INFO(channel, ...) ::rccfrg::core::log(::rccfrg::core::LogLevel::Info, channel, __VA_ARGS__)
#define RCCFRG_LOG_WARN(channel, ...) ::rccfrg::core::log(::rccfrg::core::LogLevel::Warning, channel, __VA_ARGS__)
#define RCCFRG_LOG_ERROR(channel, ...) ::rccfrg::core::log(::rccfrg::core::LogLevel::Error, channel, __VA_ARGS__)
