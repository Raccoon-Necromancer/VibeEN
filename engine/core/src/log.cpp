#include <rccfrg/core/log.hpp>

#include <SDL3/SDL_log.h>

#include <cstdarg>
#include <cstdio>
#include <string>

namespace rccfrg::core {

namespace {

SDL_LogPriority toSdlPriority(LogLevel level) {
    switch (level) {
    case LogLevel::Debug:
        return SDL_LOG_PRIORITY_DEBUG;
    case LogLevel::Info:
        return SDL_LOG_PRIORITY_INFO;
    case LogLevel::Warning:
        return SDL_LOG_PRIORITY_WARN;
    case LogLevel::Error:
        return SDL_LOG_PRIORITY_ERROR;
    }
    return SDL_LOG_PRIORITY_INFO;
}

} // namespace

void log(LogLevel level, const char* channel, const char* format, ...) {
    char message[2048];
    va_list args;
    va_start(args, format);
    std::vsnprintf(message, sizeof(message), format, args);
    va_end(args);

    SDL_LogMessage(SDL_LOG_CATEGORY_APPLICATION, toSdlPriority(level), "[%s] %s", channel, message);
}

void logText(LogLevel level, const char* channel, std::string_view text) {
    const std::string message(text);
    SDL_LogMessage(SDL_LOG_CATEGORY_APPLICATION, toSdlPriority(level), "[%s] %s", channel, message.c_str());
}

} // namespace rccfrg::core
