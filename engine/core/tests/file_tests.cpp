#include <rccfrg/core/file.hpp>

#include <doctest/doctest.h>

#include <cstdint>
#include <filesystem>
#include <random>
#include <string>
#include <system_error>
#include <vector>

using namespace rccfrg::core;

namespace {

std::vector<std::uint8_t> bytes(const std::string& text) {
    return {text.begin(), text.end()};
}

// Временная папка теста. Имя — своё у каждого процесса: тесты из нескольких папок сборки (linux-debug, linux-asan)
// идут одновременно и с общим именем удаляли бы файлы друг друга. Папка удаляется в деструкторе — и когда тест
// остановился на REQUIRE.
class TempFolder {
public:
    explicit TempFolder(const char* name) : m_path(std::filesystem::temp_directory_path() / (name + processSuffix())) {
        std::filesystem::remove_all(m_path);
    }
    ~TempFolder() {
        std::error_code error;
        std::filesystem::remove_all(m_path, error);
    }
    TempFolder(const TempFolder&) = delete;
    TempFolder& operator=(const TempFolder&) = delete;

    [[nodiscard]] const std::filesystem::path& path() const noexcept { return m_path; }

private:
    // Случайный суффикс, один на процесс.
    static std::string processSuffix() {
        static const std::string suffix = [] {
            std::random_device random;
            return '-' + std::to_string((std::uint64_t{random()} << 32U) | random());
        }();
        return suffix;
    }

    std::filesystem::path m_path;
};

std::string read(const std::string& path) {
    const auto data = readFile(path);
    REQUIRE(data.has_value());
    return {data->begin(), data->end()};
}

} // namespace

TEST_CASE("Атомарная запись: замена файла и резервная копия") {
    const TempFolder folder("rccfrg_file_tests");
    const std::filesystem::path& dir = folder.path();
    REQUIRE(createDirectories((dir / "a" / "b").string()));
    REQUIRE(createDirectories((dir / "a" / "b").string())); // уже есть — не ошибка
    const std::string path = (dir / "a" / "b" / "slot.sav").string();

    CHECK_FALSE(fileModifiedTime(path).has_value());
    REQUIRE(writeFileAtomic(path, bytes("first"), true));
    CHECK(read(path) == "first");
    CHECK_FALSE(fileExists(path + ".bak")); // прежнего файла не было
    CHECK(fileModifiedTime(path).has_value());

    REQUIRE(writeFileAtomic(path, bytes("second"), true));
    CHECK(read(path) == "second");
    CHECK(read(path + ".bak") == "first");
    CHECK_FALSE(fileExists(path + ".tmp"));

    REQUIRE(writeFileAtomic(path, bytes("third")));
    CHECK(read(path) == "third");
    CHECK(read(path + ".bak") == "first"); // без keepBackup копия не трогается

    CHECK(removeFile(path));
    CHECK_FALSE(fileExists(path));
    CHECK(removeFile(path)); // нет файла — не ошибка
}

TEST_CASE("Ссылка file://: процентами — ASCII вне безопасных, буквы UTF-8 — по системе") {
    // «#», «%», «?» и пробел обрывали или портили ссылку — кодируются везде.
    CHECK(fileUrl("/home/user/C#Games/50% off?/demo", false) == "file:///home/user/C%23Games/50%25%20off%3F/demo");
    CHECK(fileUrl("C:/Users/user/C#Games/50% off?/demo", true) ==
          "file:///C:/Users/user/C%23Games/50%25%20off%3F/demo");
    CHECK(fileUrl("/home/user/Game-1_v2.~/a.b", false) == "file:///home/user/Game-1_v2.~/a.b");
    CHECK(fileUrl("C:/Games/demo", true) == "file:///C:/Games/demo");
    CHECK(fileUrl("/tmp/a\tb\x7F", false) == "file:///tmp/a%09b%7F");
    CHECK(fileUrl("C:/a\tb\x7F", true) == "file:///C:/a%09b%7F");
    // Буквы не ASCII: xdg-open и прочие читают %XX как UTF-8, а оболочка Windows — как байт кодовой
    // страницы ANSI, поэтому для неё — сами буквы (SDL_OpenURL передаёт их ShellExecuteW в UTF-16).
    CHECK(fileUrl("/home/Иван/Игра", false) == "file:///home/%D0%98%D0%B2%D0%B0%D0%BD/%D0%98%D0%B3%D1%80%D0%B0");
    CHECK(fileUrl("C:/Users/Иван/C#Игры/日本", true) == "file:///C:/Users/Иван/C%23Игры/日本");
}
