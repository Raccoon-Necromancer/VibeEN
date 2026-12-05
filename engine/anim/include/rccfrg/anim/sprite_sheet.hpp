#pragma once

#include <rccfrg/data/character_sheet.hpp>
#include <rccfrg/data/tilemap.hpp>

#include <cstdint>

namespace rccfrg::anim {

// Прямоугольник кадра в пикселях изображения.
struct FrameRect {
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
};

// Кадр листа персонажа: строка — направление, столбец — кадр.
[[nodiscard]] FrameRect characterFrame(const data::CharacterSheetDef& sheet, data::Direction direction,
                                       int column) noexcept;

// Кадр анимации по общему таймеру time (в логических шагах): 0 … frames - 1. Вся вода на карте
// анимируется синхронно и без перестройки карты.
[[nodiscard]] int animationFrame(int frames, int frameTime, std::uint64_t time) noexcept;

// Ячейка мастер-файла (сетка data::kTileSize с полем и промежутком) в пикселях изображения.
[[nodiscard]] FrameRect masterCellRect(const data::MasterImage& image, int column, int row) noexcept;

// Четвертинка автотайла внутри ячейки cell (блок 2×3 ячеек — 4×6 четвертинок; ячейка — 2×2 из них).
[[nodiscard]] FrameRect quarterInCell(const FrameRect& cell, data::AutotileQuarter quarter) noexcept;

} // namespace rccfrg::anim
