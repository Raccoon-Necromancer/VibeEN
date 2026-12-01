// Раскладка экрана боя, открытая для предпросмотров редактора (M6a, M6b): поле боя, враг, ячейка бойца
// партии, ячейки анимации эффекта.

#include <rccfrg/ui/screens.hpp>

#include <doctest/doctest.h>

#include <cmath>

using namespace rccfrg;

TEST_CASE("Экран боя 1280×720: поле, враг, ячейки партии") {
    const render::RectF field = ui::battleFieldRect(1280.0f, 720.0f, 1);
    CHECK(field.x == doctest::Approx(0.0f));
    CHECK(field.width == doctest::Approx(1280.0f));
    CHECK(field.y > 0.0f);
    CHECK(field.y + field.height < 720.0f);
    // Враг 230×230: середина по x, низ — на 0,85 высоты поля, размер как нарисован.
    const render::RectF enemy = ui::battleEnemyRect(field, 720.0f, 0.5, 0.85, 230, 230);
    CHECK(enemy.width == doctest::Approx(230.0f));
    CHECK(enemy.x + enemy.width / 2.0f == doctest::Approx(640.0f));
    CHECK(enemy.y + enemy.height == doctest::Approx(std::round(field.y + field.height * 0.85f)));
    // Двое в партии — две колонки одной строки; пятеро — три строки.
    const render::RectF first = ui::battlePartyCellRect(1280.0f, 720.0f, 2, 0);
    const render::RectF second = ui::battlePartyCellRect(1280.0f, 720.0f, 2, 1);
    CHECK(first.y == doctest::Approx(second.y));
    CHECK(second.x > first.x + first.width);
    CHECK(first.y + first.height < 720.0f);
    CHECK(ui::battlePartyCellRect(1280.0f, 720.0f, 1, 0).width > first.width);
}

TEST_CASE("Ячейка эффекта: клетка листа, точка привязки, сдвиг и масштаб") {
    data::AnimationDef animation;
    animation.cellWidth = 192; // клетки 192 × высота листа
    animation.scale = 100;
    // Лист 1152×192 — шесть клеток в строке.
    const render::RectF source = ui::effectCellSource(animation, 4, 1152, 192);
    CHECK(source.x == doctest::Approx(768.0f));
    CHECK(source.y == doctest::Approx(0.0f));
    CHECK(source.width == doctest::Approx(192.0f));
    CHECK(source.height == doctest::Approx(192.0f));

    const render::RectF enemy{500.0f, 200.0f, 200.0f, 100.0f};
    const ui::EffectAnchor onEnemy = ui::battleEffectAnchor(ui::EffectAnchorKind::Enemy, enemy);
    CHECK(onEnemy.x == doctest::Approx(600.0f));
    CHECK(onEnemy.y == doctest::Approx(250.0f));
    data::AnimationCell cell;
    cell.cell = 4;
    const render::RectF centered = ui::battleEffectCellRect(animation, cell, 1152, 192, 720.0f, onEnemy);
    CHECK(centered.x == doctest::Approx(600.0f - 96.0f));
    CHECK(centered.y == doctest::Approx(250.0f - 96.0f));
    // Сдвиг — в пикселях листа, масштаб ячейки и анимации умножаются, экран выше — крупнее.
    cell.x = 10;
    cell.scale = 50;
    animation.scale = 200;
    const render::RectF moved = ui::battleEffectCellRect(animation, cell, 1152, 192, 1440.0f, onEnemy);
    CHECK(moved.width == doctest::Approx(192.0f * 2.0f * 2.0f * 0.5f));
    CHECK(moved.x + moved.width / 2.0f == doctest::Approx(600.0f + 10.0f * 2.0f * 2.0f));
    // На бойце партии — середина верха ячейки, ×0,8.
    const ui::EffectAnchor onParty =
        ui::battleEffectAnchor(ui::EffectAnchorKind::Party, {100.0f, 600.0f, 300.0f, 40.0f});
    CHECK(onParty.y == doctest::Approx(600.0f));
    CHECK(onParty.scale == doctest::Approx(0.8f));
}
