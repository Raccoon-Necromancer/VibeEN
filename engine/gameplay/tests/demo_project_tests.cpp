// Демо-проект целиком: загрузка, правка документов JSON (как в редакторе) и разбор движком.

#include <rccfrg/data/character_sheet.hpp>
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
    // В клетку (0, 0) слоя decor — код его первой непустой клетки (назначение у слоя есть).
    int code = data::kNoTile;
    for (const data::JsonDocument& value : (*document)["layers"][1]["tiles"]) {
        if (value.get<int>() != data::kNoTile) {
            code = value.get<int>();
            break;
        }
    }
    REQUIRE(code != data::kNoTile);
    (*document)["layers"][1]["tiles"][0] = code;
    (*document)["name"] = "Дом";
    const std::string written = data::writeJson(*document, data::JsonStyle::Map);

    const data::LoadResult<data::MapDef> map = data::parseMap(bytesOf(written), "house.json", &game.value->database);
    INFO(map.error);
    REQUIRE(map);
    CHECK(map.value->name == "Дом");
    CHECK(map.value->tileAt(1, 0, 0) == code);
    CHECK(data::validateMapTiles(*map.value, game.value->tilemaps).empty());
}

TEST_CASE("демо (план M9): кадр листов персонажей — клетка карты, без опоры") {
    const std::filesystem::path root = RCCFRG_DEMO_DIR;
    const data::LoadResult<gameplay::GameData> game = gameplay::loadGameData((root / "game.rccfrg").string());
    REQUIRE_MESSAGE(game, game.error);
    int sheets = 0;
    for (const auto& entry : std::filesystem::directory_iterator(root / "assets/characters")) {
        const std::string name = entry.path().filename().string();
        if (!name.ends_with(".meta.json")) {
            continue;
        }
        INFO(name);
        const std::string text = readText(entry.path());
        const auto sheet = data::parseCharacterSheet(bytesOf(text), name);
        REQUIRE_MESSAGE(sheet, sheet.error);
        CHECK(sheet.value->frameWidth == game.value->project.tileSize);
        CHECK(sheet.value->frameHeight == game.value->project.tileSize);
        CHECK(text.find("\"anchor\"") == std::string::npos);
        ++sheets;
    }
    CHECK(sheets == 8); // с M15d — шкатулка
}
