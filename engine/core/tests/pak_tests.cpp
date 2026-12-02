#include <rccfrg/core/file.hpp>
#include <rccfrg/core/pak.hpp>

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
        std::filesystem::create_directories(m_path);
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

TEST_CASE("Архив .rccpak: повреждения и чужие файлы") {
    const TempFolder folder("rccfrg_pak_broken");
    const std::filesystem::path& dir = folder.path();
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

TEST_CASE("Смонтированный архив: readFile и fileExists читают из него") {
    const TempFolder folder("rccfrg_pak_mount");
    const std::filesystem::path& dir = folder.path();
    const std::string path = (dir / "game.rccpak").string();
    {
        PakWriter writer;
        REQUIRE(writer.open(path));
        REQUIRE(writer.add("game.rccfrg", bytes("{}")));
        REQUIRE(writer.add("data/maps/index.json", bytes("[1, 2, 3]")));
        REQUIRE(writer.finish());
    }
    std::string error;
    CHECK_FALSE(mountArchive((dir / "missing.rccpak").string(), path + "/", error));
    REQUIRE(mountArchive(path, path + "/", error));
    const std::string root = path + "/";
    CHECK(fileExists(root + "game.rccfrg"));
    CHECK(fileExists(root + "./data/maps/index.json"));
    CHECK_FALSE(fileExists(root + "data/maps/other.json"));
    CHECK_FALSE(fileExists(root + "Game.rccfrg"));
    const auto data = readFile(root + "data/maps/index.json");
    REQUIRE(data.has_value());
    CHECK(std::string(data->begin(), data->end()) == "[1, 2, 3]");
    CHECK_FALSE(readFile(root + "nope.json").has_value());
    CHECK(fileExists(path)); // сам архив — обычный файл на диске
    unmountArchives();
    CHECK_FALSE(fileExists(root + "game.rccfrg"));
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
