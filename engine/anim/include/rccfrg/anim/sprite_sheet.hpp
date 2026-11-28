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

} // namespace rccfrg::anim
