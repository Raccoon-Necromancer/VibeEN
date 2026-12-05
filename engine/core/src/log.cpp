#include <rccfrg/core/file.hpp>
#include <rccfrg/core/log.hpp>
#include <rccfrg/core/version.hpp>

#include <SDL3/SDL_cpuinfo.h>
#include <SDL3/SDL_locale.h>
#include <SDL3/SDL_log.h>
#include <SDL3/SDL_platform.h>
#include <SDL3/SDL_stdinc.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdarg>
#include <cstdio>
#include <ctime>
#include <exception>
#include <filesystem>
#include <map>
#include <mutex>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#if defined(_WIN32)
#include <io.h>
#include <share.h>
#else
#include <unistd.h>
#endif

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

char levelLetter(LogLevel level) {
    switch (level) {
    case LogLevel::Debug:
        return 'D';
    case LogLevel::Info:
        return 'I';
    case LogLevel::Warning:
        return 'W';
    case LogLevel::Error:
        return 'E';
    }
    return 'I';
}

std::atomic<LogLevel> g_minimum{LogLevel::Info};

// Имена потоков для строк файла: «main» ставят openLogFile и bufferLogUntilFileOpens (их зовёт главный поток),
// остальные без своего имени — T1, T2… по порядку первой строки.
std::atomic<int> g_threadCounter{0};
thread_local std::string t_threadName; // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

const std::string& threadName() {
    if (t_threadName.empty()) {
        t_threadName = "T" + std::to_string(++g_threadCounter);
    }
    return t_threadName;
}

std::tm localTime(std::time_t time) {
    std::tm result{};
#if defined(_WIN32)
    localtime_s(&result, &time);
#else
    localtime_r(&time, &result);
#endif
    return result;
}

// «2026-12-05 14:03:22.481 I [render] main: текст\n»; следующие строки текста — с отступом.
std::string formatLine(LogLevel level, std::string_view channel, std::string_view message) {
    const auto now = std::chrono::system_clock::now();
    const std::tm time = localTime(std::chrono::system_clock::to_time_t(now));
    const auto millis = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count() % 1000;
    char stamp[64];
    std::snprintf(stamp, sizeof(stamp), "%04d-%02d-%02d %02d:%02d:%02d.%03d %c [", time.tm_year + 1900, time.tm_mon + 1,
                  time.tm_mday, time.tm_hour, time.tm_min, time.tm_sec, static_cast<int>(millis), levelLetter(level));
    while (!message.empty() && (message.back() == '\n' || message.back() == '\r')) {
        message.remove_suffix(1);
    }
    std::string line;
    line.reserve(64 + message.size());
    line += stamp;
    line += channel;
    line += "] ";
    line += threadName();
    line += ": ";
    for (const char c : message) {
        line += c;
        if (c == '\n') {
            line += "    ";
        }
    }
    line += '\n';
    return line;
}

// Отметка запуска в имени файла: 2026-12-05_14-03-22.
std::string launchStamp() {
    const std::tm time = localTime(std::chrono::system_clock::to_time_t(std::chrono::system_clock::now()));
    char stamp[64];
    std::snprintf(stamp, sizeof(stamp), "%04d-%02d-%02d_%02d-%02d-%02d", time.tm_year + 1900, time.tm_mon + 1,
                  time.tm_mday, time.tm_hour, time.tm_min, time.tm_sec);
    return stamp;
}

bool isDigits(std::string_view text) {
    return !text.empty() && std::ranges::all_of(text, [](char c) { return c >= '0' && c <= '9'; });
}

// Запуск, к которому относится файл <name>_<отметка>[-N][_часть].log; пусто — файл не лога этой программы.
std::string launchOf(std::string_view file, std::string_view name) {
    if (!file.starts_with(name) || file.size() <= name.size() + 1 || file[name.size()] != '_' ||
        !file.ends_with(".log")) {
        return {};
    }
    std::string_view rest = file.substr(name.size() + 1, file.size() - name.size() - 1 - 4);
    // Отметка: 2026-12-05_14-03-22 (19 символов), затем «-N» (два запуска в одну секунду) и «_N» (часть).
    constexpr std::size_t kStamp = 19;
    if (rest.size() < kStamp || rest[4] != '-' || rest[10] != '_' || rest[13] != '-') {
        return {};
    }
    std::string_view launch = rest.substr(0, kStamp);
    std::string_view tail = rest.substr(kStamp);
    if (tail.starts_with('-')) {
        const std::size_t end = tail.find('_');
        if (!isDigits(tail.substr(1, end == std::string_view::npos ? std::string_view::npos : end - 1))) {
            return {};
        }
        launch = rest.substr(0, kStamp + (end == std::string_view::npos ? tail.size() : end));
        tail = end == std::string_view::npos ? std::string_view{} : tail.substr(end);
    }
    if (!tail.empty() && (!tail.starts_with('_') || !isDigits(tail.substr(1)))) {
        return {};
    }
    return std::string(launch);
}

// Удалить файлы старых запусков: остаются keep самых новых (отметки сравниваются как строки).
void pruneLaunches(const std::filesystem::path& directory, std::string_view name, int keep) {
    std::map<std::string, std::vector<std::filesystem::path>> launches;
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(directory, ec)) {
        if (!entry.is_regular_file(ec)) {
            continue;
        }
        const std::string launch = launchOf(utf8Path(entry.path().filename()), name);
        if (!launch.empty()) {
            launches[launch].push_back(entry.path());
        }
    }
    const auto keepCount = static_cast<std::size_t>(std::max(keep, 0));
    while (launches.size() > keepCount) {
        for (const auto& file : launches.begin()->second) {
            std::filesystem::remove(file, ec);
        }
        launches.erase(launches.begin());
    }
}

std::string systemSummary(std::string_view program) {
    std::string language = "?";
    int count = 0;
    if (SDL_Locale** locales = SDL_GetPreferredLocales(&count); locales != nullptr) {
        if (count > 0 && locales[0] != nullptr && locales[0]->language != nullptr) {
            language = locales[0]->language;
            if (locales[0]->country != nullptr) {
                language += std::string("_") + locales[0]->country;
            }
        }
        SDL_free(static_cast<void*>(locales));
    }
    char text[256];
    std::snprintf(text, sizeof(text), "Raccoon RPG Forge %s, %.*s; %s, ядер %d, память %d МБ, язык %s", versionString(),
                  static_cast<int>(program.size()), program.data(), SDL_GetPlatform(), SDL_GetNumLogicalCPUCores(),
                  SDL_GetSystemRAM(), language.c_str());
    return text;
}

// Файл лога: буфер строк под m_mutex, запись — под m_fileMutex (всегда раньше m_mutex: так куски буфера
// ложатся в файл по порядку, кто бы их ни писал — поток записи или поток, сбросивший ошибку).
// Файл лога открыт на запись, но читать его можно и другим: блокноту, tail -f, тесту. SDL_IOFromFile так не
// умеет — на Windows он открывает файл на запись без общего доступа.
std::FILE* openSharedFile(const std::string& path) {
#if defined(_WIN32)
    return _wfsopen(fsPath(path).c_str(), L"wb", _SH_DENYWR);
#else
    return std::fopen(path.c_str(), "wb");
#endif
}

// Буфер stdio — в ОС, а из ОС — на диск: строка ошибки переживёт и падение программы, и сбой питания.
void syncFile(std::FILE* file) {
    std::fflush(file);
#if defined(_WIN32)
    _commit(_fileno(file));
#elif defined(__APPLE__)
    fsync(fileno(file));
#else
    fdatasync(fileno(file));
#endif
}

class FileLog {
public:
    FileLog() = default;
    FileLog(const FileLog&) = delete;
    FileLog& operator=(const FileLog&) = delete;
    ~FileLog() { close(); }

    void startBuffering() {
        const std::lock_guard lock(m_mutex);
        m_buffering = true;
    }

    bool open(const std::string& directory, std::string_view name, const LogFileOptions& options, std::string& error) {
        close();
        const std::filesystem::path folder = fsPath(directory);
        std::error_code ec;
        std::filesystem::create_directories(folder, ec);
        if (ec) {
            error = "не удалось создать папку " + directory + ": " + ec.message();
            return false;
        }
        pruneLaunches(folder, name, options.keepLaunches - 1);
        std::string base = std::string(name) + "_" + launchStamp();
        for (int same = 2; std::filesystem::exists(folder / fsPath(base + ".log"), ec); ++same) {
            base = std::string(name) + "_" + launchStamp() + "-" + std::to_string(same);
        }

        const std::lock_guard fileLock(m_fileMutex);
        m_base = utf8Path(folder / fsPath(base));
        m_maxBytes = std::max<std::uint64_t>(options.maxFileBytes, 4 * kTailReserve);
        m_part = 0;
        if (!openPart(1)) {
            error = "не удалось открыть " + m_base + ".log: " + SDL_GetError();
            return false;
        }
        std::string head = formatLine(LogLevel::Info, "core", systemSummary(name));
        for (const std::string& line : options.header) {
            head += formatLine(LogLevel::Info, "core", line);
        }
        {
            const std::lock_guard lock(m_mutex);
            m_pending.insert(0, head);
            m_buffering = false;
            m_stop = false;
        }
        m_open.store(true);
        m_writer = std::thread([this] { writerLoop(); });
        return true;
    }

    void close() {
        if (m_writer.joinable()) {
            {
                const std::lock_guard lock(m_mutex);
                m_stop = true;
            }
            m_wake.notify_all();
            m_writer.join();
        }
        if (!m_open.exchange(false)) {
            return;
        }
        flush(true);
        const std::lock_guard fileLock(m_fileMutex);
        if (m_stream != nullptr) {
            syncFile(m_stream);
            std::fclose(m_stream);
            m_stream = nullptr;
        }
        m_path.clear();
    }

    // Строка лога: в буфер, а строка ошибки — сразу на диск (flushError = false — только в буфер).
    void append(LogLevel level, std::string_view channel, std::string_view message, bool flushError = true) {
        if (!m_open.load(std::memory_order_relaxed) && !m_buffering.load(std::memory_order_relaxed)) {
            return;
        }
        std::string line = formatLine(level, channel, message);
        bool wake = false;
        {
            const std::lock_guard lock(m_mutex);
            if (!m_open.load() && !m_buffering.load()) {
                return;
            }
            if (!m_open.load() && m_pending.size() + line.size() > kEarlyLimit) {
                if (!m_earlyCut) {
                    m_earlyCut = true;
                    m_pending +=
                        formatLine(LogLevel::Warning, "core", "лог до открытия файла длиннее 1 МБ, дальше — пропуск");
                }
                return;
            }
            m_pending += line;
            wake = m_pending.size() >= kChunk;
        }
        if (level == LogLevel::Error && flushError && m_open.load()) {
            flush(true);
        } else if (wake) {
            m_wake.notify_one();
        }
    }

    void flush(bool toDisk) {
        const std::lock_guard fileLock(m_fileMutex);
        std::string chunk;
        {
            const std::lock_guard lock(m_mutex);
            chunk.swap(m_pending);
        }
        if (m_stream == nullptr) {
            return;
        }
        write(chunk);
        if (m_stream == nullptr) {
            return; // следующая часть не открылась
        }
        if (toDisk) {
            syncFile(m_stream);
        } else {
            std::fflush(m_stream);
        }
    }

    // Сброс из std::terminate: блокировку мог держать упавший поток — тогда без записи.
    void flushForCrash() {
        const std::unique_lock fileLock(m_fileMutex, std::try_to_lock);
        if (!fileLock.owns_lock()) {
            return;
        }
        std::string chunk;
        {
            const std::unique_lock lock(m_mutex, std::try_to_lock);
            if (!lock.owns_lock()) {
                return;
            }
            chunk.swap(m_pending);
        }
        if (m_stream != nullptr) {
            write(chunk);
        }
        if (m_stream != nullptr) {
            syncFile(m_stream);
        }
    }

    [[nodiscard]] std::string path() {
        const std::lock_guard fileLock(m_fileMutex);
        return m_path;
    }

    [[nodiscard]] bool isOpen() const noexcept { return m_open.load(); }

private:
    static constexpr std::size_t kChunk = std::size_t{64} * 1024;
    static constexpr std::size_t kEarlyLimit = std::size_t{1024} * 1024;
    static constexpr std::uint64_t kTailReserve = 512;

    void writerLoop() {
        setLogThreadName("log");
        const FileThreadScope scope;
        std::unique_lock lock(m_mutex);
        while (!m_stop) {
            m_wake.wait_for(lock, std::chrono::milliseconds(500),
                            [this] { return m_stop || m_pending.size() >= kChunk; });
            lock.unlock();
            flush(false);
            lock.lock();
        }
    }

    // Под m_fileMutex.
    bool openPart(int part) {
        std::string path = part == 1 ? m_base + ".log" : m_base + "_" + std::to_string(part) + ".log";
        std::FILE* stream = openSharedFile(path);
        if (stream == nullptr) {
            return false;
        }
        m_stream = stream;
        m_part = part;
        m_path = std::move(path);
        m_written = 0;
        return true;
    }

    // Под m_fileMutex: по строкам, чтобы файл не вырос больше предела; на пределе — следующая часть. Запас
    // kTailReserve — строке «продолжение — в …» в конце части.
    void write(std::string_view chunk) {
        const std::uint64_t limit = m_maxBytes - kTailReserve;
        while (!chunk.empty() && m_stream != nullptr) {
            std::size_t take = chunk.size();
            if (m_written + take > limit) {
                // Целые строки, которые ещё помещаются; ни одна — переход к следующей части (строка длиннее
                // предела пишется в пустую часть целиком).
                take = 0;
                for (std::size_t end = chunk.find('\n'); end != std::string_view::npos && m_written + end + 1 <= limit;
                     end = chunk.find('\n', end + 1)) {
                    take = end + 1;
                }
                if (take == 0 && m_written > 0) {
                    nextPart();
                    continue;
                }
                if (take == 0) {
                    take = chunk.size();
                }
            }
            if (std::fwrite(chunk.data(), 1, take, m_stream) != take) {
                return; // диск полон или файл пропал — строки теряются, программа работает дальше
            }
            m_written += take;
            chunk.remove_prefix(take);
        }
    }

    void nextPart() {
        const std::string previous = m_path;
        const std::string next = m_base + "_" + std::to_string(m_part + 1) + ".log";
        const std::string tail =
            formatLine(LogLevel::Info, "core", "продолжение — в " + utf8Path(fsPath(next).filename()));
        std::fwrite(tail.data(), 1, tail.size(), m_stream);
        std::fclose(m_stream);
        m_stream = nullptr;
        if (!openPart(m_part + 1)) {
            return;
        }
        const std::string head =
            formatLine(LogLevel::Info, "core", "начало — в " + utf8Path(fsPath(previous).filename()));
        std::fwrite(head.data(), 1, head.size(), m_stream);
        m_written = head.size();
    }

    std::mutex m_mutex;
    std::condition_variable m_wake;
    std::string m_pending;
    bool m_stop = false;
    bool m_earlyCut = false;
    std::atomic<bool> m_buffering{false};
    std::atomic<bool> m_open{false};

    std::mutex m_fileMutex;
    std::FILE* m_stream = nullptr;
    std::string m_base; // путь без «.log»
    std::string m_path;
    std::uint64_t m_maxBytes = 0;
    std::uint64_t m_written = 0;
    int m_part = 0;

    std::thread m_writer;
};

FileLog& fileLog() {
    static FileLog instance;
    return instance;
}

std::terminate_handler g_previousTerminate = nullptr;

[[noreturn]] void onTerminate() {
    std::string what = "неизвестная причина";
    if (const std::exception_ptr error = std::current_exception()) {
        try {
            std::rethrow_exception(error);
        } catch (const std::exception& exception) {
            what = std::string("исключение: ") + exception.what();
        } catch (...) {
            what = "исключение не std::exception";
        }
    }
    SDL_LogMessage(SDL_LOG_CATEGORY_APPLICATION, SDL_LOG_PRIORITY_CRITICAL, "[core] Аварийное завершение: %s",
                   what.c_str());
    FileLog& file = fileLog();
    if (file.isOpen()) {
        file.append(LogLevel::Error, "core", "Аварийное завершение: " + what, false);
        file.flushForCrash();
    }
    if (g_previousTerminate != nullptr) {
        g_previousTerminate();
    }
    std::abort();
}

void write(LogLevel level, const char* channel, const char* message) {
    SDL_LogMessage(SDL_LOG_CATEGORY_APPLICATION, toSdlPriority(level), "[%s] %s", channel, message);
    fileLog().append(level, channel, message);
}

} // namespace

void log(LogLevel level, const char* channel, const char* format, ...) {
    if (level < g_minimum.load(std::memory_order_relaxed)) {
        return;
    }
    char message[2048];
    va_list args;
    va_start(args, format);
    std::vsnprintf(message, sizeof(message), format, args);
    va_end(args);
    write(level, channel, message);
}

void logText(LogLevel level, const char* channel, std::string_view text) {
    if (level < g_minimum.load(std::memory_order_relaxed)) {
        return;
    }
    const std::string message(text);
    write(level, channel, message.c_str());
}

void logFileOnly(LogLevel level, const char* channel, std::string_view text) {
    if (level >= g_minimum.load(std::memory_order_relaxed)) {
        fileLog().append(level, channel, text);
    }
}

void setLogLevel(LogLevel minimum) noexcept {
    g_minimum.store(minimum);
    SDL_SetLogPriority(SDL_LOG_CATEGORY_APPLICATION, toSdlPriority(minimum));
}

LogLevel logLevel() noexcept {
    return g_minimum.load();
}

std::optional<LogLevel> parseLogLevel(std::string_view text) noexcept {
    if (text == "debug") {
        return LogLevel::Debug;
    }
    if (text == "info") {
        return LogLevel::Info;
    }
    if (text == "warning" || text == "warn") {
        return LogLevel::Warning;
    }
    if (text == "error") {
        return LogLevel::Error;
    }
    return std::nullopt;
}

bool openLogFile(const std::string& directory, std::string_view name, const LogFileOptions& options,
                 std::string& error) {
    t_threadName = "main";
    if (!fileLog().open(directory, name, options, error)) {
        SDL_LogMessage(SDL_LOG_CATEGORY_APPLICATION, SDL_LOG_PRIORITY_WARN, "[core] Лог в файл не пишется: %s",
                       error.c_str());
        return false;
    }
    static std::once_flag handlerSet;
    std::call_once(handlerSet, [] { g_previousTerminate = std::set_terminate(onTerminate); });
    return true;
}

void closeLogFile() {
    fileLog().close();
}

void flushLog() {
    fileLog().flush(true);
}

std::string logFilePath() {
    return fileLog().path();
}

void bufferLogUntilFileOpens() {
    t_threadName = "main";
    fileLog().startBuffering();
}

void setLogThreadName(std::string_view name) {
    t_threadName = name;
}

} // namespace rccfrg::core
