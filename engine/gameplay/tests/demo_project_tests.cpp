// Демо-проект целиком: загрузка, правка документов JSON (как в редакторе) и разбор движком.

#include <rccfrg/data/json_writer.hpp>
#include <rccfrg/gameplay/game_data.hpp>

#include <doctest/doctest.h>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

using namespace rccfrg;

namespace {

std::string readText(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

std::span<const std::uint8_t> bytesOf(const std::string& text) {
    return {reinterpret_cast<const std::uint8_t*>(text.data()), text.size()};
}

} // namespace

TEST_CASE("демо: правка документа карты — разбор движком проходит") {
    const std::filesystem::path root = RCCFRG_DEMO_DIR;
    const data::LoadResult<gameplay::GameData> game = gameplay::loadGameData((root / "game.rccfrg").string());
    INFO(game.error);
    REQUIRE(game);

    std::string error;
    std::optional<data::JsonDocument> document =
        data::parseJsonDocument(bytesOf(readText(root / "data/maps/house.json")), error);
    INFO(error);
    REQUIRE(document);
    (*document)["layers"][1]["tiles"][0] = 29;
    (*document)["name"] = "Дом";
    const std::string written = data::writeJson(*document, data::JsonStyle::Map);

    const data::LoadResult<data::MapDef> map = data::parseMap(bytesOf(written), "house.json", &game.value->database);
    INFO(map.error);
    REQUIRE(map);
    CHECK(map.value->name == "Дом");
    CHECK(map.value->tileAt(1, 0, 0) == 29);
    CHECK(data::validateMapTiles(*map.value, *game.value->tilesets.find(map.value->tileset)).empty());
}
