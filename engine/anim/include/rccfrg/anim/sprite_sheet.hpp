#pragma once

#include <rccfrg/data/character_sheet.hpp>
#include <rccfrg/data/tileset.hpp>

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

// Тайл с учётом анимации: кадры — тайлы подряд, переключаются по общему таймеру time
// (в логических шагах), поэтому вся вода на карте анимируется синхронно и без перестройки карты.
[[nodiscard]] int animatedTile(int tile, const data::TileProps& props, std::uint64_t time) noexcept;

// Положение тайла в изображении тайлсета.
[[nodiscard]] FrameRect tileRect(const data::TilesetDef& tileset, int tile) noexcept;

// Кадр набора автотайлов по общему таймеру (как у анимированных тайлов): 0 … frames - 1.
[[nodiscard]] int autotileFrame(const data::AutotileDef& autotile, std::uint64_t time) noexcept;

// Тайл блока набора: столбец 0–1 и строка 0–2 блока кадра frame (кадр — блок правее на 2·frame столбцов).
[[nodiscard]] int autotileBlockTile(const data::TilesetDef& tileset, const data::AutotileDef& autotile, int frame,
                                    int column, int row) noexcept;

// Четвертинка набора в изображении тайлсета (кадр frame).
[[nodiscard]] FrameRect autotileQuarterRect(const data::TilesetDef& tileset, const data::AutotileDef& autotile,
                                            int frame, data::AutotileQuarter quarter) noexcept;

} // namespace rccfrg::anim
