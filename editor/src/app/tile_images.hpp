#pragma once

// Тайлы и наборы автотайлов в окнах ImGui (M5e): палитра, форма тайлсета, «Заменить тайл…», мини-карта
// формы команды. Клетка набора собирается из четырёх четвертинок по маске соседей — как в тайлмапе.

#include <rccfrg/data/tileset.hpp>
#include <rccfrg/render/renderer.hpp>

#include <imgui.h>

#include <cstdint>
#include <span>
#include <string>

namespace rccfrg::editor {

// Тайл tile в квадрате [a, a + size).
void drawTile(ImDrawList& list, const render::Texture& texture, const data::TilesetDef& tileset, int tile, ImVec2 a,
              float size);

// Значение клетки слоя — тайл или код набора (форма — по маске соседей neighbors, кадр — по времени
// time в логических шагах). Пусто или неизвестный набор — ничего не рисуется.
void drawCellValue(ImDrawList& list, const render::Texture& texture, const data::TilesetDef& tileset, int value,
                   std::uint8_t neighbors, ImVec2 a, float size, std::uint64_t time);

// Значок набора — тайл 0 строки 0 блока (кадр по времени).
void drawAutotileIcon(ImDrawList& list, const render::Texture& texture, const data::TilesetDef& tileset,
                      const data::AutotileDef& autotile, ImVec2 a, float size, std::uint64_t time);

// Сетка width × height значений клеток (предпросмотр форм набора): каждая клетка — по своим соседям.
void drawCellGrid(ImDrawList& list, const render::Texture& texture, const data::TilesetDef& tileset,
                  std::span<const int> cells, int width, int height, ImVec2 origin, float cell, std::uint64_t time);

// Подпись значения клетки: «тайл 12», «набор «Вода» (1)», «пусто».
[[nodiscard]] std::string cellValueLabel(const data::TilesetDef& tileset, int value);

} // namespace rccfrg::editor
