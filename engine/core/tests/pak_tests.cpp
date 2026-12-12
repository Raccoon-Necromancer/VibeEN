#include <rccfrg/core/file.hpp>
#include <rccfrg/core/pak.hpp>
#include <rccfrg/test/temp_folder.hpp>

#include <doctest/doctest.h>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <system_error>
#include <vector>

using namespace rccfrg::core;

namespace {

using rccfrg::test::TempFolder;

std::vector<std::uint8_t> bytes(const std::string& text) {
    return {text.begin(), text.end()};
}

std::vector<std::uint8_t> fileBytes(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

void writeBytes(const std::filesystem::path& path, const std::vector<std::uint8_t>& data) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
}

} // namespace

TEST_CASE("CRC-32: известные значения и счёт частями") {
    CHECK(crc32(bytes("123456789")) == 0xCBF43926u);
    CHECK(crc32({}) == 0u);
    const std::vector<std::uint8_t> all = bytes("hello, raccoon");
    const std::uint32_t first = crc32(std::span<const std::uint8_t>(all).first(5));
    CHECK(crc32(std::span<const std::uint8_t>(all).subspan(5), first) == crc32(all));
}

TEST_CASE("Архив .rccpak: запись, чтение, сжатие") {
    const TempFolder folder("rccfrg_pak_tests");
    const std::filesystem::path& dir = folder.path();
    std::filesystem::create_directories(dir);
    const std::string path = (dir / "game.rccpak").string();

    std::string json = "{\"format\": \"rccfrg.project\", \"items\": [";
    for (int i = 0; i < 200; ++i) {
        json += "{\"id\": " + std::to_string(i) + ", \"name\": \"Морковка\"},";
    }
    json += "{}]}";
    const std::vector<std::uint8_t> png = {0x89, 'P', 'N', 'G', 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    std::vector<std::uint8_t> noise(1000);
    std::uint32_t seed = 12345;
    for (std::uint8_t& b : noise) {
        seed = seed * 1103515245u + 12345u;
        b = static_cast<std::uint8_t>(seed >> 16);
    }

    PakWriter writer;
    REQUIRE(writer.open(path));
    REQUIRE(writer.add("game.rccfrg", bytes(json)));
    REQUIRE(writer.add("assets/system/icon.png", png));
    REQUIRE(writer.add("data/noise.bin", noise));
    REQUIRE(writer.add("data/empty.json", {}));
    CHECK_FALSE(writer.add("game.rccfrg", bytes("{}"))); // повтор пути
    CHECK(writer.error().find("уже есть") != std::string::npos);
    REQUIRE(writer.finish());
    CHECK(writer.size() == std::filesystem::file_size(path));

    std::string error;
    std::unique_ptr<PakArchive> archive = PakArchive::open(path, error);
    REQUIRE_MESSAGE(archive != nullptr, error);
    REQUIRE(archive->entries().size() == 4);
    const PakEntry* project = archive->find("game.rccfrg");
    REQUIRE(project != nullptr);
    CHECK(project->method == PakMethod::Zstd); // JSON сжимается
    CHECK(project->packedSize < project->size);
    CHECK(archive->find("assets/system/icon.png")->method == PakMethod::Store); // PNG — как есть
    CHECK(archive->find("data/noise.bin")->method == PakMethod::Store); // не сжимается — как есть
    CHECK(archive->find("Game.rccfrg") == nullptr); // регистр букв различается
    CHECK(archive->find("data") == nullptr);

    const auto read = archive->read(*project, error);
    REQUIRE(read.has_value());
    CHECK(*read == bytes(json));
    CHECK(*archive->read(*archive->find("data/noise.bin"), error) == noise);
    CHECK(archive->read(*archive->find("data/empty.json"), error)->empty());
    archive.reset(); // на Windows открытый файл не удалить
}

TEST_CASE("Архив .rccpak: файлы, подготовленные заранее (параллельно), — тот же архив") {
    const TempFolder folder("rccfrg_pak_prepared");
    const std::filesystem::path& dir = folder.path();
    std::filesystem::create_directories(dir);
    std::string json = "{\"items\": [";
    for (int i = 0; i < 100; ++i) {
        json += "{\"id\": " + std::to_string(i) + "},";
    }
    json += "{}]}";
    const std::vector<std::uint8_t> png = {0x89, 'P', 'N', 'G', 1, 2, 3, 4};
    const auto build = [&](const std::string& name, bool prepared) {
        const std::string path = (dir / name).string();
        PakWriter writer;
        REQUIRE(writer.open(path));
        if (prepared) {
            REQUIRE(writer.add(PakWriter::prepare("data/items.json", bytes(json))));
            REQUIRE(writer.add(PakWriter::prepare("assets/a.png", png)));
            CHECK_FALSE(writer.add(PakWriter::prepare("assets/a.png", png))); // повтор пути
        } else {
            REQUIRE(writer.add("data/items.json", bytes(json)));
            REQUIRE(writer.add("assets/a.png", png));
        }
        REQUIRE(writer.finish());
        return fileBytes(path);
    };
    const PakPreparedFile file = PakWriter::prepare("data/items.json", bytes(json));
    CHECK(file.method == PakMethod::Zstd);
    CHECK(file.packed.size() < file.bytes.size());
    CHECK(file.crc == crc32(bytes(json)));
    CHECK(PakWriter::prepare("assets/a.png", png).method == PakMethod::Store);
    CHECK(build("prepared.rccpak", true) == build("direct.rccpak", false));
}

TEST_CASE("Архив .rccpak: повреждения и чужие файлы") {
    const TempFolder folder("rccfrg_pak_broken");
    const std::filesystem::path& dir = folder.path();
    std::filesystem::create_directories(dir);
    const std::filesystem::path path = dir / "game.rccpak";
    {
        PakWriter writer;
        REQUIRE(writer.open(path.string()));
        REQUIRE(writer.add("a.txt", bytes("первый файл первый файл первый файл первый файл")));
        REQUIRE(writer.add("b.txt", bytes("второй")));
        REQUIRE(writer.finish());
    }
    const std::vector<std::uint8_t> good = fileBytes(path);
    std::string error;

    SUBCASE("не архив") {
        writeBytes(path, bytes("{\"format\": \"rccfrg.project\"}"));
        CHECK(PakArchive::open(path.string(), error) == nullptr);
        CHECK(error.find("не архив") != std::string::npos);
    }
    SUBCASE("испорчено оглавление") {
        std::vector<std::uint8_t> broken = good;
        broken[broken.size() - 10] ^= 0xFFu;
        writeBytes(path, broken);
        CHECK(PakArchive::open(path.string(), error) == nullptr);
        CHECK(error.find("оглавления") != std::string::npos);
    }
    SUBCASE("испорчены данные файла") {
        std::vector<std::uint8_t> broken = good;
        broken[32 + 1] ^= 0xFFu; // первый байт данных первого файла
        writeBytes(path, broken);
        const auto archive = PakArchive::open(path.string(), error);
        REQUIRE(archive != nullptr);
        CHECK_FALSE(archive->read(*archive->find("a.txt"), error).has_value());
        CHECK(error.find("повреждён") != std::string::npos);
        CHECK(archive->read(*archive->find("b.txt"), error).has_value()); // другой файл цел
    }
    SUBCASE("обрезан") {
        std::vector<std::uint8_t> broken(good.begin(), good.begin() + static_cast<std::ptrdiff_t>(good.size() / 2));
        writeBytes(path, broken);
        CHECK(PakArchive::open(path.string(), error) == nullptr);
    }
}

TEST_CASE("Список файлов папки — с точным регистром, без папок") {
    const TempFolder folder("rccfrg_list_files");
    const std::filesystem::path& dir = folder.path();
    std::filesystem::create_directories(dir / "assets" / "Characters");
    writeBytes(dir / "assets" / "Characters" / "Hero.png", bytes("x"));
    writeBytes(dir / "assets" / "icon.png", bytes("x"));
    std::filesystem::create_directories(dir / "assets" / "empty");
    const std::vector<std::string> files = listFiles((dir / "assets").string());
    CHECK(files == std::vector<std::string>{"Characters/Hero.png", "icon.png"});
    CHECK(listFiles((dir / "nothing").string()).empty());
}
