// Входы целей фаззинга (решение 2 плана M7): цель должна доходить до того, что фаззит. Тест собирается и
// без RCCFRG_FUZZ — входы проверяются в каждой сборке с тестами.

#include "fuzz_save_input.hpp"

#include <rccfrg/data/save_file.hpp>
#include <rccfrg/gameplay/save_game.hpp>

#include <doctest/doctest.h>

#include <string>

using namespace rccfrg;

TEST_CASE("Фаззинг сохранений: тело снимка в контейнере ветки снимка разбирается целиком") {
    // Тело — как его пишет движок; снимок не пустой: события, музыка, данные плагинов.
    gameplay::GameSnapshot snapshot;
    snapshot.mapId = "meadow";
    snapshot.x = 3;
    snapshot.y = 4;
    snapshot.direction = data::Direction::Left;
    snapshot.events.push_back({2, 5, 6, data::Direction::Up});
    snapshot.music = "assets/audio/music/meadow.ogg";
    snapshot.pluginData = R"({"chatter":{"talks":2}})";
    snapshot.state.setGold(120);
    snapshot.state.setSwitch(7, true);
    const std::vector<std::uint8_t> file =
        gameplay::encodeSave(gameplay::makeSaveHeader(snapshot, "Луг", 1700000000), snapshot);
    const data::LoadResult<data::SaveData> container = data::decodeSaveFile(file, "test.rccsave");
    REQUIRE_MESSAGE(container, container.error);

    const data::LoadResult<gameplay::LoadedSave> loaded =
        gameplay::decodeSave(fuzz::snapshotFile(container.value->body), "fuzz.rccsave");
    REQUIRE_MESSAGE(loaded, loaded.error);
    const gameplay::GameSnapshot& back = loaded.value->snapshot;
    CHECK(back.mapId == "meadow");
    CHECK(back.x == 3);
    CHECK(back.direction == data::Direction::Left);
    CHECK(back.events == snapshot.events);
    CHECK(back.music == snapshot.music);
    CHECK(back.state.gold() == 120);
    CHECK(back.state.switchValue(7));

    // Ошибка в теле — ошибка разбора самого снимка (первое поле состояния), а не заголовка контейнера.
    const data::LoadResult<gameplay::LoadedSave> broken =
        gameplay::decodeSave(fuzz::snapshotFile(R"({"version":2,"state":{}})"), "fuzz.rccsave");
    REQUIRE_FALSE(broken);
    CHECK(broken.error == "fuzz.rccsave: снимок повреждён: нет поля «switches»");
}
