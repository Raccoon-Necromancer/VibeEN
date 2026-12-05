#include <rccfrg/core/file.hpp>
#include <rccfrg/core/log.hpp>
#include <rccfrg/test/temp_folder.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <thread>
#include <vector>

using namespace rccfrg::core;

namespace {

using rccfrg::test::TempFolder;

// Файл лога закрывается и в конце теста, остановленного на REQUIRE: следующий тест открывает свой.
struct LogScope {
    LogScope() = default;
    LogScope(const LogScope&) = delete;
    LogScope& operator=(const LogScope&) = delete;
    ~LogScope() {
        closeLogFile();
        setLogLevel(LogLevel::Info);
    }
};

std::string readText(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

std::vector<std::string> lines(const std::string& text) {
    std::vector<std::string> result;
    std::size_t start = 0;
    for (std::size_t end = text.find('\n'); end != std::string::npos; end = text.find('\n', start)) {
        result.push_back(text.substr(start, end - start));
        start = end + 1;
    }
    return result;
}

std::vector<std::string> logFiles(const std::filesystem::path& folder) {
    std::vector<std::string> names;
    for (const auto& entry : std::filesystem::directory_iterator(folder)) {
        names.push_back(utf8Path(entry.path().filename()));
    }
    std::ranges::sort(names);
    return names;
}

bool open(const std::filesystem::path& folder, const LogFileOptions& options = {}) {
    std::string error;
    const bool opened = openLogFile(utf8Path(folder), "test", options, error);
    CHECK(error.empty());
    return opened;
}

} // namespace

TEST_CASE("лог в файл: шапка, формат строки, уровни, отступ многострочного текста") {
    const TempFolder folder("rccfrg-log");
    const LogScope scope;
    LogFileOptions options;
    options.header = {"Запуск: test --flag"};
    REQUIRE(open(folder.path(), options));
    const std::string path = logFilePath();
    CHECK(fsPath(path).parent_path() == folder.path());

    RCCFRG_LOG_DEBUG("test", "не видно");
    RCCFRG_LOG_INFO("test", "привет %d", 42);
    RCCFRG_LOG_WARN("render", "первая\nвторая");
    setLogLevel(LogLevel::Debug);
    RCCFRG_LOG_DEBUG("test", "теперь видно");
    closeLogFile();
    CHECK(logFilePath().empty());

    const std::vector<std::string> text = lines(readText(fsPath(path)));
    REQUIRE(text.size() == 6);
    CHECK(text[0].find(" I [core] main: Raccoon RPG Forge ") != std::string::npos);
    CHECK(text[0].find("ядер ") != std::string::npos);
    CHECK(text[1].ends_with(" I [core] main: Запуск: test --flag"));
    // 2026-12-05 14:03:22.481 I [test] main: привет 42
    REQUIRE(text[2].size() > 24);
    CHECK(text[2][4] == '-');
    CHECK(text[2][10] == ' ');
    CHECK(text[2][19] == '.');
    CHECK(text[2].substr(23) == " I [test] main: привет 42");
    CHECK(text[3].ends_with(" W [render] main: первая"));
    CHECK(text[4] == "    вторая");
    CHECK(text[5].ends_with(" D [test] main: теперь видно"));
}

TEST_CASE("лог в файл: строки из восьми потоков все и по порядку каждого потока") {
    const TempFolder folder("rccfrg-log");
    const LogScope scope;
    REQUIRE(open(folder.path()));
    constexpr int kThreads = 8;
    constexpr int kLines = 2000;
    std::vector<std::thread> threads;
    threads.reserve(kThreads);
    for (int t = 0; t < kThreads; ++t) {
        threads.emplace_back([t] {
            setLogThreadName("w" + std::to_string(t));
            for (int i = 0; i < kLines; ++i) {
                RCCFRG_LOG_INFO("test", "поток %d строка %d", t, i);
            }
        });
    }
    for (std::thread& thread : threads) {
        thread.join();
    }
    const std::string path = logFilePath();
    closeLogFile();

    std::vector<int> next(kThreads, 0);
    int count = 0;
    for (const std::string& line : lines(readText(fsPath(path)))) {
        const std::size_t at = line.find("] w");
        if (at == std::string::npos) {
            continue;
        }
        const char digit = line[at + 3];
        REQUIRE(digit >= '0');
        REQUIRE(digit < '0' + kThreads);
        const auto t = static_cast<std::size_t>(digit - '0');
        CHECK(line.ends_with("поток " + std::to_string(t) + " строка " + std::to_string(next[t])));
        ++next[t];
        ++count;
    }
    CHECK(count == kThreads * kLines);
}

TEST_CASE("лог в файл: ошибка сразу на диске вместе со строками до неё") {
    const TempFolder folder("rccfrg-log");
    const LogScope scope;
    REQUIRE(open(folder.path()));
    RCCFRG_LOG_INFO("test", "до ошибки");
    RCCFRG_LOG_ERROR("test", "ошибка");
    // Файл ещё открыт, поток записи спит до 0,5 с — строки уже в файле.
    const std::string text = readText(fsPath(logFilePath()));
    CHECK(text.find("I [test] main: до ошибки\n") != std::string::npos);
    CHECK(text.find("E [test] main: ошибка\n") != std::string::npos);
}

TEST_CASE("лог в файл: строки до открытия файла — в его начале") {
    const TempFolder folder("rccfrg-log");
    const LogScope scope;
    bufferLogUntilFileOpens();
    RCCFRG_LOG_WARN("test", "раньше файла");
    REQUIRE(open(folder.path()));
    const std::string path = logFilePath();
    closeLogFile();
    const std::vector<std::string> text = lines(readText(fsPath(path)));
    REQUIRE(text.size() >= 2);
    CHECK(text[0].find("Raccoon RPG Forge") != std::string::npos);
    CHECK(text[1].ends_with("W [test] main: раньше файла"));
}

TEST_CASE("лог в файл: остаются файлы десяти последних запусков") {
    const TempFolder folder("rccfrg-log");
    const LogScope scope;
    std::filesystem::create_directories(folder.path());
    const auto touch = [&](const std::string& name) { std::ofstream(folder / name) << "x\n"; };
    for (int day = 1; day <= 12; ++day) {
        const std::string stamp = "2020-01-" + std::string(day < 10 ? "0" : "") + std::to_string(day) + "_10-00-00";
        touch("test_" + stamp + ".log");
    }
    touch("test_2020-01-01_10-00-00_2.log"); // часть самого старого запуска — уходит вместе с ним
    touch("test_2020-01-12_10-00-00-2.log"); // второй запуск в ту же секунду — свой запуск
    touch("other_2020-01-01_10-00-00.log"); // лог другой программы
    touch("test_notes.log"); // не по шаблону имени

    REQUIRE(open(folder.path()));
    const std::string current = utf8Path(fsPath(logFilePath()).filename());
    closeLogFile();

    const std::vector<std::string> files = logFiles(folder.path());
    std::vector<std::string> expected = {"other_2020-01-01_10-00-00.log", "test_notes.log"};
    for (int day = 5; day <= 12; ++day) {
        expected.push_back("test_2020-01-" + std::string(day < 10 ? "0" : "") + std::to_string(day) + "_10-00-00.log");
    }
    expected.emplace_back("test_2020-01-12_10-00-00-2.log");
    expected.push_back(current);
    std::ranges::sort(expected);
    CHECK(files == expected);
}

TEST_CASE("лог в файл: длинный лог продолжается в следующих частях") {
    const TempFolder folder("rccfrg-log");
    const LogScope scope;
    LogFileOptions options;
    options.maxFileBytes = 4096;
    REQUIRE(open(folder.path(), options));
    const std::string first = logFilePath();
    for (int i = 0; i < 300; ++i) {
        RCCFRG_LOG_INFO("test", "строка %d — достаточно длинная, чтобы файл быстро вырос", i);
    }
    flushLog();
    const std::string last = logFilePath();
    closeLogFile();

    CHECK(last != first);
    const std::vector<std::string> files = logFiles(folder.path());
    REQUIRE(files.size() >= 3);
    std::string all;
    for (const std::string& name : files) {
        const std::uintmax_t size = std::filesystem::file_size(folder / name);
        CHECK(size <= options.maxFileBytes);
        const std::string text = readText(folder / name);
        if (name != utf8Path(fsPath(last).filename())) {
            CHECK(text.find("продолжение — в test_") != std::string::npos);
        }
        all += text;
    }
    CHECK(all.find("строка 0 —") != std::string::npos);
    CHECK(all.find("строка 299 —") != std::string::npos);
}

TEST_CASE("лог в файл: папка с русскими буквами создаётся") {
    const TempFolder folder("rccfrg-log");
    const LogScope scope;
    const std::filesystem::path logs = folder / fsPath("логи игры");
    REQUIRE(open(logs));
    RCCFRG_LOG_INFO("test", "ok");
    const std::string path = logFilePath();
    closeLogFile();
    CHECK(fsPath(path).parent_path() == logs);
    CHECK(readText(fsPath(path)).find("I [test] main: ok") != std::string::npos);
}

TEST_CASE("уровень лога из текста") {
    CHECK(parseLogLevel("debug") == LogLevel::Debug);
    CHECK(parseLogLevel("info") == LogLevel::Info);
    CHECK(parseLogLevel("warning") == LogLevel::Warning);
    CHECK(parseLogLevel("warn") == LogLevel::Warning);
    CHECK(parseLogLevel("error") == LogLevel::Error);
    CHECK_FALSE(parseLogLevel("verbose").has_value());
}
