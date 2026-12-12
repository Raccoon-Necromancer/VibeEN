#include <rccfrg/core/file.hpp>
#include <rccfrg/core/pak.hpp>
#include <rccfrg/core/vfs.hpp>
#include <rccfrg/test/temp_folder.hpp>

#include <doctest/doctest.h>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using namespace rccfrg::core;

namespace {

using rccfrg::test::TempFolder;

std::vector<std::uint8_t> bytes(const std::string& text) {
    return {text.begin(), text.end()};
}

std::string text(const std::string& path) {
    const auto data = readFile(path);
    REQUIRE_MESSAGE(data.has_value(), path);
    return {data->begin(), data->end()};
}

void writeText(const std::filesystem::path& path, const std::string& content) {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream(path, std::ios::binary) << content;
}

// Схемы глобальные: тест снимает их и при выходе по REQUIRE.
struct UnmountAll {
    UnmountAll() = default;
    UnmountAll(const UnmountAll&) = delete;
    UnmountAll& operator=(const UnmountAll&) = delete;
    ~UnmountAll() { unmountAll(); }
};

} // namespace

TEST_CASE("Виртуальный путь: схема, нормализация, отказ путям выше корня") {
    CHECK(validSchemeName("project"));
    CHECK(validSchemeName("user"));
    CHECK(validSchemeName("res2"));
    CHECK_FALSE(validSchemeName("c")); // диск Windows "C:/…" — не схема
    CHECK_FALSE(validSchemeName("C"));
    CHECK_FALSE(validSchemeName("Project"));
    CHECK_FALSE(validSchemeName("2d"));
    CHECK_FALSE(validSchemeName(""));

    CHECK(isVirtualPath("project://data/maps/meadow.json"));
    CHECK(isVirtualPath("user://"));
    CHECK_FALSE(isVirtualPath("C://games/demo"));
    CHECK_FALSE(isVirtualPath("/home/user/demo/game.rccfrg"));
    CHECK_FALSE(isVirtualPath("data/maps/meadow.json"));
    CHECK_FALSE(isVirtualPath("Project://x"));

    std::optional<VirtualPath> path = parseVirtualPath("project://data/maps/meadow.json");
    REQUIRE(path);
    CHECK(path->scheme == "project");
    CHECK(path->relative == "data/maps/meadow.json");
    CHECK_FALSE(path->directory);

    path = parseVirtualPath("project://plugins/chatter/");
    REQUIRE(path);
    CHECK(path->relative == "plugins/chatter");
    CHECK(path->directory);

    path = parseVirtualPath("project://./data/x/../maps/./a.json");
    REQUIRE(path);
    CHECK(path->relative == "data/maps/a.json");

    path = parseVirtualPath("user://");
    REQUIRE(path);
    CHECK(path->relative.empty());

    std::string error;
    CHECK_FALSE(parseVirtualPath("project://../secret.txt", &error));
    CHECK(error.find("выше корня") != std::string::npos);
    CHECK_FALSE(parseVirtualPath("project://data/../../x", &error));
    CHECK_FALSE(parseVirtualPath("project://data//maps", &error));
    CHECK(error.find("пустая часть") != std::string::npos);
    CHECK_FALSE(parseVirtualPath("project:///etc/passwd", &error));
    CHECK_FALSE(parseVirtualPath("project://data\\maps\\a.json", &error));
    CHECK(error.find('\\') != std::string::npos);
    CHECK_FALSE(parseVirtualPath("data/maps", &error));

    CHECK(joinPath("project://", "data/a.json") == "project://data/a.json");
    CHECK(joinPath("user://logs", "a.log") == "user://logs/a.log");
    CHECK(joinPath("/tmp/x/", "/a") == "/tmp/x/a");

    // Папка пути: у файла в корне схемы — корень схемы, а не "project:/" (папка «project:» в текущей).
    CHECK(parentPath("project://data/maps/a.json") == "project://data/maps");
    CHECK(parentPath("project://game.rccfrg") == "project://");
    CHECK(parentPath("project://") == "project://");
    CHECK(parentPath("user://saves/") == "user://saves");
    CHECK(parentPath("assets/a.png") == "assets");
    CHECK(parentPath("a.png").empty());
    CHECK(parentPath("C:\\games\\demo\\game.rccfrg") == "C:\\games\\demo");
}

TEST_CASE("Схема в папке: чтение, запись, список, путь на диске") {
    const UnmountAll cleanup;
    const TempFolder folder("rccfrg_vfs_dir");
    const std::filesystem::path& dir = folder.path();
    writeText(dir / "data" / "maps" / "index.json", "[1]");
    // Имена не ASCII — через fsPath: std::filesystem::path("…") на Windows читает байты в кодовой странице ANSI.
    writeText(dir / fsPath("Игра/файл.txt"), "буквы");

    CHECK_FALSE(fileExists("project://data/maps/index.json")); // не смонтирована
    std::string error;
    CHECK_FALSE(readFile("project://data/maps/index.json", error));
    CHECK(error.find("не смонтирована") != std::string::npos);

    REQUIRE(mountDirectory("project", utf8Path(dir)));
    REQUIRE(mountInfo("project"));
    CHECK(mountInfo("project")->kind == MountKind::Directory);
    CHECK(text("project://data/maps/index.json") == "[1]");
    CHECK(text("project://data/x/../maps/index.json") == "[1]");
    CHECK(text("project://Игра/файл.txt") == "буквы");
    CHECK(fileExists("project://data/maps/index.json"));
    CHECK_FALSE(fileExists("project://data/maps/nope.json"));
    CHECK_FALSE(fileExists("project://../escape.json"));
    CHECK(fileModifiedTime("project://data/maps/index.json").has_value());
    CHECK(readFileHead("project://data/maps/index.json", 2) == bytes("[1"));

    // Запись в схему в папке; атомарная — с резервной копией рядом.
    REQUIRE(createDirectories("project://saves"));
    REQUIRE(writeFileAtomic("project://saves/slot1.sav", bytes("one"), true));
    REQUIRE(writeFileAtomic("project://saves/slot1.sav", bytes("two"), true));
    CHECK(text((dir / "saves" / "slot1.sav").string()) == "two");
    CHECK(text("project://saves/slot1.sav.bak") == "one");
    REQUIRE(writeFile("project://saves/plain.txt", bytes("p")));
    CHECK(listFiles("project://saves") == std::vector<std::string>{"plain.txt", "slot1.sav", "slot1.sav.bak"});
    CHECK(listDirectory("project://") == std::vector<std::string>{"data", "saves", "Игра"});
    CHECK(removeFile("project://saves/plain.txt"));
    CHECK_FALSE(fileExists("project://saves/plain.txt"));
    CHECK_FALSE(writeFile("project://../outside.txt", bytes("x")));
    CHECK_FALSE(std::filesystem::exists(dir.parent_path() / "outside.txt"));

    // Путь на диске: для окон системы и других программ.
    const std::string real = realPath("project://data/maps/index.json");
    CHECK(real == utf8Path(dir) + "/data/maps/index.json");
    CHECK(std::filesystem::exists(fsPath("project://data/maps/index.json")));
    CHECK(realPath("/tmp/plain.txt") == "/tmp/plain.txt"); // обычный путь — как есть
    CHECK(realPath("engine://x").empty()); // не смонтирована

    unmount("project");
    CHECK_FALSE(fileExists("project://data/maps/index.json"));
}

TEST_CASE("Схема в архиве: только чтение, точный регистр, перемонтирование в папку") {
    const UnmountAll cleanup;
    const TempFolder folder("rccfrg_vfs_pak");
    const std::filesystem::path& dir = folder.path();
    std::filesystem::create_directories(dir);
    const std::string archive = utf8Path(dir / "game.rccpak");
    {
        PakWriter writer;
        REQUIRE(writer.open(archive));
        REQUIRE(writer.add("game.rccfrg", bytes("{}")));
        REQUIRE(writer.add("data/maps/index.json", bytes("[1, 2, 3]")));
        REQUIRE(writer.add("data/maps/meadow.json", bytes("{\"id\": \"meadow\"}")));
        REQUIRE(writer.add("plugins/chatter/main.js", bytes("export {}")));
        REQUIRE(writer.finish());
    }
    std::string error;
    CHECK_FALSE(mountArchive("project", utf8Path(dir / "missing.rccpak"), error));
    CHECK_FALSE(error.empty());
    CHECK_FALSE(mountInfo("project"));
    REQUIRE_MESSAGE(mountArchive("project", archive, error), error);
    CHECK(mountInfo("project")->kind == MountKind::Archive);

    CHECK(fileExists("project://game.rccfrg"));
    CHECK(fileExists("project://./data/maps/index.json"));
    CHECK_FALSE(fileExists("project://Game.rccfrg")); // регистр букв различается
    CHECK_FALSE(fileExists("project://data/maps/other.json"));
    CHECK(text("project://data/maps/index.json") == "[1, 2, 3]");
    CHECK_FALSE(readFile("project://nope.json", error));
    CHECK(error.find("нет в архиве") != std::string::npos);
    CHECK(readFileHead("project://game.rccfrg", 1) == bytes("{"));
    CHECK_FALSE(fileModifiedTime("project://game.rccfrg"));
    CHECK(listFiles("project://data") == std::vector<std::string>{"maps/index.json", "maps/meadow.json"});
    CHECK(listFiles("project://") == std::vector<std::string>{"data/maps/index.json", "data/maps/meadow.json",
                                                              "game.rccfrg", "plugins/chatter/main.js"});
    CHECK(listDirectory("project://") == std::vector<std::string>{"data", "game.rccfrg", "plugins"});
    CHECK(listDirectory("project://data/maps/") == std::vector<std::string>{"index.json", "meadow.json"});
    CHECK(realPath("project://game.rccfrg").empty()); // на диске такого пути нет

    // Запись в архив — ошибка; файл на диске рядом не появляется.
    CHECK_FALSE(writeFile("project://new.json", bytes("{}")));
    CHECK_FALSE(writeFileAtomic("project://game.rccfrg", bytes("{}")));
    CHECK_FALSE(createDirectories("project://saves"));
    CHECK_FALSE(std::filesystem::exists(dir / "new.json"));

    // Та же схема — в папку: архив забыт, читается папка.
    writeText(dir / "folder" / "game.rccfrg", "{\"folder\": true}");
    REQUIRE(mountDirectory("project", utf8Path(dir / "folder")));
    CHECK(text("project://game.rccfrg") == "{\"folder\": true}");
    CHECK_FALSE(fileExists("project://data/maps/index.json"));
    CHECK(fileExists(archive)); // сам архив — обычный файл на диске
}

TEST_CASE("Схемы независимы: project, user и engine — в разных местах") {
    const UnmountAll cleanup;
    const TempFolder folder("rccfrg_vfs_schemes");
    const std::filesystem::path& dir = folder.path();
    writeText(dir / "game" / "game.rccfrg", "game");
    writeText(dir / "saves" / "settings.json", "settings");
    writeText(dir / "program" / "assets" / "font.ttf", "font");
    REQUIRE(mountDirectory("project", utf8Path(dir / "game")));
    REQUIRE(mountDirectory("user", utf8Path(dir / "saves") + "/"));
    REQUIRE(mountDirectory("engine", utf8Path(dir / "program")));
    CHECK(text("project://game.rccfrg") == "game");
    CHECK(text("user://settings.json") == "settings");
    CHECK(text("engine://assets/font.ttf") == "font");
    CHECK_FALSE(fileExists("user://game.rccfrg"));
    CHECK_FALSE(mountDirectory("Bad", utf8Path(dir)));
    unmount("user");
    CHECK_FALSE(fileExists("user://settings.json"));
    CHECK(fileExists("project://game.rccfrg"));
}
