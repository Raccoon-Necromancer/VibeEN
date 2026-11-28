#include <rccfrg/anim/clip_player.hpp>
#include <rccfrg/anim/sprite_sheet.hpp>

#include <doctest/doctest.h>

#include <vector>

using namespace rccfrg;
using anim::ClipPlayer;
using data::ClipDef;
using data::LoopMode;

namespace {

std::vector<int> run(ClipPlayer& player, int steps, int speed = 100) {
    std::vector<int> frames;
    for (int i = 0; i < steps; ++i) {
        player.advance(speed);
        frames.push_back(player.frame());
    }
    return frames;
}

} // namespace

TEST_CASE("Зацикленный клип: кадр меняется каждые frameTime шагов") {
    const ClipDef walk{{1, 2, 3, 0}, 2, LoopMode::Loop, {}};
    ClipPlayer player;
    player.play(&walk);
    CHECK(player.frame() == 1);
    CHECK(run(player, 8) == std::vector<int>{1, 2, 2, 3, 3, 0, 0, 1});
    CHECK_FALSE(player.finished());
}

TEST_CASE("Бег: скорость 200% — вдвое чаще") {
    const ClipDef walk{{0, 1, 2, 3}, 2, LoopMode::Loop, {}};
    ClipPlayer player;
    player.play(&walk);
    CHECK(run(player, 4, 200) == std::vector<int>{1, 2, 3, 0});
    // 150%: накопленное время 1,5 → 3 → 4,5 → 6 шагов, кадр длиной 2 шага.
    player.play(&walk, true);
    CHECK(run(player, 5, 150) == std::vector<int>{0, 1, 2, 3, 3});
}

TEST_CASE("Маятник и однократный клип") {
    const ClipDef wave{{0, 1, 2}, 1, LoopMode::PingPong, {}};
    ClipPlayer player;
    player.play(&wave);
    CHECK(run(player, 6) == std::vector<int>{1, 2, 1, 0, 1, 2});

    const ClipDef fall{{5, 6}, 1, LoopMode::Once, {}};
    player.play(&fall);
    CHECK(run(player, 3) == std::vector<int>{6, 6, 6});
    CHECK(player.finished());
}

TEST_CASE("Повторный play того же клипа не сбрасывает его") {
    const ClipDef walk{{0, 1, 2, 3}, 1, LoopMode::Loop, {}};
    const ClipDef idle{{0}, 1, LoopMode::Loop, {}};
    ClipPlayer player;
    player.play(&walk);
    player.advance();
    player.play(&walk);
    CHECK(player.frame() == 1);
    player.play(&idle);
    CHECK(player.frame() == 0);
    player.play(&walk);
    CHECK(player.position() == 0);
}

TEST_CASE("События кадров") {
    const ClipDef walk{{0, 1, 2, 3}, 1, LoopMode::Loop, {{1, "footstep"}, {3, "footstep"}}};
    ClipPlayer player;
    player.play(&walk);
    CHECK(player.event() == nullptr);
    player.advance();
    REQUIRE(player.event() != nullptr);
    CHECK(*player.event() == "footstep");
    player.advance();
    CHECK(player.event() == nullptr);
}

TEST_CASE("Кадры листа и анимированные тайлы") {
    data::CharacterSheetDef sheet;
    sheet.frameWidth = 48;
    sheet.frameHeight = 64;
    sheet.directions = {data::Direction::Down, data::Direction::Left, data::Direction::Right, data::Direction::Up};
    const anim::FrameRect frame = anim::characterFrame(sheet, data::Direction::Right, 3);
    CHECK(frame.x == 144);
    CHECK(frame.y == 128);
    CHECK(frame.width == 48);
    CHECK(frame.height == 64);

    data::TileProps water;
    water.animation = {3, 20};
    CHECK(anim::animatedTile(8, water, 0) == 8);
    CHECK(anim::animatedTile(8, water, 19) == 8);
    CHECK(anim::animatedTile(8, water, 20) == 9);
    CHECK(anim::animatedTile(8, water, 59) == 10);
    CHECK(anim::animatedTile(8, water, 60) == 8);
    CHECK(anim::animatedTile(8, data::TileProps{}, 1000) == 8);

    data::TilesetDef tileset;
    tileset.tileSize = 48;
    tileset.columns = 8;
    tileset.rows = 4;
    const anim::FrameRect tile = anim::tileRect(tileset, 10);
    CHECK(tile.x == 96);
    CHECK(tile.y == 48);

    tileset.margin = 1;
    tileset.spacing = 2;
    const anim::FrameRect padded = anim::tileRect(tileset, 10);
    CHECK(padded.x == 1 + 2 * 50);
    CHECK(padded.y == 1 + 50);
    CHECK(padded.width == 48);
}
