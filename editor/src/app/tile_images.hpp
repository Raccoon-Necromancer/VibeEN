#pragma once

// Тайлы и наборы автотайлов в окнах ImGui (M5e): палитра, форма тайлсета, «Заменить тайл…», мини-карта
// формы команды. Клетка набора собирается из четырёх четвертинок по маске соседей — как в тайлмапе.
// Сетки клеток крупных картинок (до 2048×2048 и больше, M9a) рисуются только в видимой части окна.

#include <rccfrg/anim/sprite_sheet.hpp>
#include <rccfrg/data/tileset.hpp>
#include <rccfrg/render/renderer.hpp>

#include <imgui.h>

#include <cstdint>
#include <functional>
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

// Видимая часть сетки columns × rows клеток с шагом step от origin: столбцы [firstColumn, lastColumn) и
// строки [firstRow, lastRow), которые пересекают область обрезки списка list (окно с прокруткой).
struct GridSpan {
    int firstColumn = 0;
    int lastColumn = 0;
    int firstRow = 0;
    int lastRow = 0;
};
[[nodiscard]] GridSpan visibleCells(const ImDrawList& list, ImVec2 origin, ImVec2 step, int columns, int rows);

// Размер клетки сетки тайлов: по ширине available на columns столбцов, но не меньше minCell и не больше
// натурального natural (тайл мельче minCell увеличивается до minCell).
[[nodiscard]] float fitCell(float available, int columns, float minCell, float natural);

// Тайлы тайлсета сеткой columns × rows с клеткой cell от origin — только видимые.
void drawTileGrid(ImDrawList& list, const render::Texture& texture, const data::TilesetDef& tileset, ImVec2 origin,
                  float cell);

// Выбор клетки картинки (иконки, тайла) во всплывающем окне: сетка columns × rows клеток по cell точек в области
// с прокруткой по обеим осям не больше половины экрана; рисуются только видимые клетки, выбранная selected —
// в рамке, при открытии область прокручивается к ней. source(i) — прямоугольник клетки i в картинке texture,
// label(i) — подсказка под мышью. Возвращает номер нажатой клетки или -1.
int pickImageCell(const char* id, const render::Texture& texture, int columns, int rows, float cell, int selected,
                  const std::function<anim::FrameRect(int)>& source, const std::function<std::string(int)>& label);

} // namespace rccfrg::editor
