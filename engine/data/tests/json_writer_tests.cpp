#include <rccfrg/data/json_writer.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

using namespace rccfrg::data;

namespace {

std::string readText(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

std::span<const std::uint8_t> bytesOf(const std::string& text) {
    return {reinterpret_cast<const std::uint8_t*>(text.data()), text.size()};
}

JsonDocument parse(const std::string& text) {
    std::string error;
    std::optional<JsonDocument> document = parseJsonDocument(bytesOf(text), error);
    INFO(error);
    REQUIRE(document);
    return std::move(*document);
}

} // namespace

TEST_CASE("стиль записи — по пути файла") {
    CHECK(jsonStyleForPath("game.rccfrg") == JsonStyle::Compact);
    CHECK(jsonStyleForPath("data/maps/index.json") == JsonStyle::Compact);
    CHECK(jsonStyleForPath("data/maps/meadow.json") == JsonStyle::Map);
    CHECK(jsonStyleForPath("data\\maps\\house.json") == JsonStyle::Map);
    CHECK(jsonStyleForPath("data/database/items.json") == JsonStyle::Expanded);
    CHECK(jsonStyleForPath("data/tilemaps/field.json") == JsonStyle::Compact);
    CHECK(jsonStyleForPath("data/tilemaps/index.json") == JsonStyle::Compact);
    CHECK(jsonStyleForPath("assets/characters/hero.meta.json") == JsonStyle::Compact);
    CHECK(jsonStyleForPath("assets/system/window.meta.json") == JsonStyle::Expanded);
    CHECK(jsonStyleForPath("assets/audio/music/house.meta.json") == JsonStyle::Compact);
    CHECK(jsonStyleForPath("game/assets/audio/ambience/fire.meta.json") == JsonStyle::Compact);
    CHECK(jsonStyleForPath("assets/audio/music/house.json") == JsonStyle::Expanded);
    CHECK(jsonStyleForPath("data/strings/ru.json") == JsonStyle::Expanded);
}

TEST_CASE("Expanded — как json.dumps(indent=2) в Python") {
    const JsonDocument document = parse(R"({"b": [1, {"x": "ё\n"}], "a": {}, "c": [], "d": 2.5, "e": null})");
    CHECK(writeJson(document, JsonStyle::Expanded) ==
          "{\n  \"b\": [\n    1,\n    {\n      \"x\": \"ё\\n\"\n    }\n  ],\n  \"a\": {},\n  \"c\": [],\n"
          "  \"d\": 2.5,\n  \"e\": null\n}\n");
    CHECK(writeJsonLine(document) == R"({"b": [1, {"x": "ё\n"}], "a": {}, "c": [], "d": 2.5, "e": null})");
}

TEST_CASE("Compact — короткие объекты из значений в строку") {
    const std::string longText(110, 'a');
    const JsonDocument document =
        parse(R"({"start": {"map": "m", "x": 1}, "list": ["a"], "clip": {"f": [0, 1], "e": {"0": "s"}},
        "maps": [{"id": "a"}], "deep": {"a": {"b": {}}}, "long": {"k": ")" +
              longText + R"("}})");
    CHECK(writeJson(document, JsonStyle::Compact) ==
          "{\n  \"start\": { \"map\": \"m\", \"x\": 1 },\n  \"list\": [\"a\"],\n"
          "  \"clip\": { \"f\": [0, 1], \"e\": { \"0\": \"s\" } },\n  \"maps\": [\n    { \"id\": \"a\" }\n  ],\n"
          "  \"deep\": {\n    \"a\": { \"b\": {} }\n  },\n  \"long\": {\n    \"k\": \"" +
              longText + "\"\n  }\n}\n");
}

TEST_CASE("карта — строка тайлов на строку файла, незнакомые поля не теряются") {
    const JsonDocument document = parse(R"({"format": "rccfrg.map", "version": 3, "id": "m", "width": 2, "height": 2,
        "tilemaps": ["t"], "plugin.weather": {"rain": true},
        "layers": [{"name": "g", "tilesets": [{"tilemap": "t", "tileset": 1}], "tiles": [0, 1, 65, -1]}],
        "regions": [0, 1, 0, 0],
        "encounters": {"steps": 5, "troops": [{"troop": 1}]}, "events": []})");
    CHECK(writeJson(document, JsonStyle::Map) ==
          "{\n  \"format\": \"rccfrg.map\",\n  \"version\": 3,\n  \"id\": \"m\",\n  \"width\": 2,\n  \"height\": 2,\n"
          "  \"tilemaps\": [\"t\"],\n  \"plugin.weather\": {\n    \"rain\": true\n  },\n  \"layers\": [\n"
          "    { \"name\": \"g\",\n      \"tilesets\": [{\"tilemap\": \"t\", \"tileset\": 1}], \"tiles\": [\n"
          "       0,  1,\n      65, -1\n    ] }\n  ],\n"
          "  \"regions\": [\n    0, 1,\n    0, 0\n  ],\n"
          "  \"encounters\": {\"steps\": 5, \"troops\": [{\"troop\": 1}]},\n  \"events\": []\n}\n");
}

TEST_CASE("все файлы демо: загрузить → записать → те же байты") {
    const std::filesystem::path root = RCCFRG_DEMO_DIR;
    std::vector<std::filesystem::path> files;
    for (const auto& entry : std::filesystem::recursive_directory_iterator(root)) {
        const std::string extension = entry.path().extension().string();
        if (entry.is_regular_file() && (extension == ".json" || extension == ".rccfrg")) {
            files.push_back(entry.path());
        }
    }
    std::sort(files.begin(), files.end());
    REQUIRE(files.size() > 20);
    for (const std::filesystem::path& path : files) {
        const std::string relative = std::filesystem::relative(path, root).generic_string();
        CAPTURE(relative);
        const std::string original = readText(path);
        const std::string written = writeJson(parse(original), jsonStyleForPath(relative));
        CHECK(written == original);
    }
}
