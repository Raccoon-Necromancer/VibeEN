#include <rccfrg/core/file.hpp>

#include <doctest/doctest.h>

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

using namespace rccfrg::core;

namespace {

std::vector<std::uint8_t> bytes(const std::string& text) {
    return {text.begin(), text.end()};
}

std::string read(const std::string& path) {
    const auto data = readFile(path);
    REQUIRE(data.has_value());
    return {data->begin(), data->end()};
}

} // namespace

TEST_CASE("Атомарная запись: замена файла и резервная копия") {
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "rccfrg_file_tests";
    std::filesystem::remove_all(dir);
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
    std::filesystem::remove_all(dir);
}
