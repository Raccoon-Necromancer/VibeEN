#include <rccfrg/anim/clip_player.hpp>
#include <rccfrg/anim/effect_player.hpp>
#include <rccfrg/anim/sprite_sheet.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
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

    CHECK(anim::animationFrame(3, 20, 0) == 0);
    CHECK(anim::animationFrame(3, 20, 19) == 0);
    CHECK(anim::animationFrame(3, 20, 20) == 1);
    CHECK(anim::animationFrame(3, 20, 59) == 2);
    CHECK(anim::animationFrame(3, 20, 60) == 0);
    CHECK(anim::animationFrame(1, 20, 1000) == 0);

    data::MasterImage image;
    const anim::FrameRect tile = anim::masterCellRect(image, 2, 1);
    CHECK(tile.x == 96);
    CHECK(tile.y == 48);
    CHECK(tile.width == 48);

    image.margin = 1;
    image.spacing = 2;
    const anim::FrameRect padded = anim::masterCellRect(image, 2, 1);
    CHECK(padded.x == 1 + 2 * 50);
    CHECK(padded.y == 1 + 50);
    CHECK(padded.width == 48);
    CHECK(data::masterColumns(image, 400) == 8); // field.png демо: 1 + 8 · 50 - 2 + 1 = 400
    CHECK(data::masterRows(image, 350) == 7);
    CHECK(data::masterColumns(image, 399) == 7);

    const anim::FrameRect quarter = anim::quarterInCell(padded, {3, 5});
    CHECK(quarter.x == padded.x + 24);
    CHECK(quarter.y == padded.y + 24);
    CHECK(quarter.width == 24);
}

namespace {

data::AnimationDef slashAnimation() {
    data::AnimationDef def;
    def.id = 1;
    def.frameSteps = 3;
    def.frames = {{{0}}, {{1}}, {{2}}, {}}; // 4 кадра, последний пустой
    data::AnimationEvent sound;
    sound.frame = 0;
    sound.type = data::AnimationEventType::Sound;
    sound.file = "slash.ogg";
    data::AnimationEvent flash;
    flash.frame = 2;
    flash.type = data::AnimationEventType::FlashTarget;
    flash.steps = 10;
    def.events = {sound, flash};
    def.hit = 2;
    return def;
}

} // namespace

TEST_CASE("Таймлайн эффекта: кадры, события, кадр удара") {
    const data::AnimationDef def = slashAnimation();
    REQUIRE(def.durationSteps() == 16); // вспышка с кадра 2 (шаг 6) на 10 шагов
    anim::EffectPlayer player;
    CHECK_FALSE(player.playing());
    player.play(&def);
    CHECK(player.playing());
    CHECK(player.frame() == -1);

    std::vector<int> frames;
    int sounds = 0;
    int flashes = 0;
    int hitStep = -1;
    int steps = 0;
    while (player.playing()) {
        player.advance();
        ++steps;
        frames.push_back(player.frame());
        for (const data::AnimationEvent* event : player.events()) {
            sounds += event->type == data::AnimationEventType::Sound ? 1 : 0;
            flashes += event->type == data::AnimationEventType::FlashTarget ? 1 : 0;
        }
        if (player.hitNow()) {
            CHECK(hitStep == -1);
            hitStep = steps;
        }
    }
    CHECK(sounds == 1);
    CHECK(flashes == 1);
    CHECK(hitStep == 7); // кадр 2 начинается на 7-м шаге
    // Каждый кадр виден frameSteps шагов, потом — только вспышка (кадр -1), на 17-м шаге — конец.
    const std::vector<int> expected = {0, 0, 0, 1, 1, 1, 2, 2, 2, 3, 3, 3, -1, -1, -1, -1, -1};
    CHECK(frames == expected);
    CHECK(player.finished());
    CHECK(player.cells().empty());

    // Ускорение ×3: события пропущенных кадров не теряются, кадр удара — ровно один раз.
    player.play(&def);
    sounds = 0;
    flashes = 0;
    int hits = 0;
    steps = 0;
    while (player.playing()) {
        player.advance(3);
        ++steps;
        for (const data::AnimationEvent* event : player.events()) {
            sounds += event->type == data::AnimationEventType::Sound ? 1 : 0;
            flashes += event->type == data::AnimationEventType::FlashTarget ? 1 : 0;
        }
        hits += player.hitNow() ? 1 : 0;
    }
    CHECK(sounds == 1);
    CHECK(flashes == 1);
    CHECK(hits == 1);
    CHECK(steps == 6);

    // Без кадров с событиями и без своего "hit": удар — в середине.
    data::AnimationDef single;
    single.frames = {{{5}}};
    single.frameSteps = 2;
    player.play(&single);
    player.advance();
    CHECK(player.hitNow());
    REQUIRE(player.cells().size() == 1);
    CHECK(player.cells()[0].cell == 5);
    player.stop();
    CHECK_FALSE(player.playing());
}

TEST_CASE("Вспышка и тряска") {
    anim::Flash flash;
    CHECK_FALSE(flash.active());
    CHECK(flash.color().a == 0);
    flash.start({255, 255, 255, 200}, 4);
    CHECK(flash.color().a == 200);
    flash.advance();
    CHECK(flash.color().a == 150);
    flash.advance(2);
    CHECK(flash.color().a == 50);
    flash.advance();
    CHECK_FALSE(flash.active());
    CHECK(flash.color().a == 0);

    anim::Shake shake;
    CHECK(shake.offset() == 0.0f);
    shake.start(8, 12);
    std::vector<float> offsets;
    for (int i = 0; i < 12; ++i) {
        shake.advance();
        offsets.push_back(shake.offset());
    }
    CHECK_FALSE(shake.active());
    CHECK(offsets.back() == 0.0f);
    // Туда-обратно: есть и положительные, и отрицательные смещения, не больше силы.
    CHECK(std::any_of(offsets.begin(), offsets.end(), [](float v) { return v > 0.5f; }));
    CHECK(std::any_of(offsets.begin(), offsets.end(), [](float v) { return v < -0.5f; }));
    CHECK(std::all_of(offsets.begin(), offsets.end(), [](float v) { return std::abs(v) <= 8.0f; }));
}
