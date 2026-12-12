#pragma once

// Тайлы в окнах ImGui: палитра «Тайлы» и окно карты (тайлы таблицы карты из её атласа, M11a), окно
// «Тайлмаппер» (ячейки мастер-файлов), «Заменить тайл…», мини-карта формы команды. Клетка автотайла
// собирается из четырёх четвертинок по маске соседей — как в графике карты. Сетки клеток крупных картинок
// (до 2048×2048 и больше, M9a) рисуются только в видимой части окна.

#include <rccfrg/anim/sprite_sheet.hpp>
#include <rccfrg/data/tile_table.hpp>
#include <rccfrg/data/tilemap.hpp>
#include <rccfrg/gameplay/tile_atlas.hpp>
#include <rccfrg/render/renderer.hpp>

#include <imgui.h>

#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <vector>

namespace rccfrg::editor {

// Прямоугольник source картинки texture в [a, b).
void drawTextureRect(ImDrawList& list, const render::Texture& texture, const anim::FrameRect& source, ImVec2 a,
                     ImVec2 b);

// Рамка-заглушка на месте картинки, которая ещё читается в фоне (шаг M12b): контур размера size с подписью label
// (nullptr — без подписи) посередине. Занимает место в окне, как картинка.
void drawLoadingFrame(ImVec2 size, const char* label = nullptr);
// То же в прямоугольнике [a, b) списка отрисовки (клетки сеток).
void drawLoadingRect(ImDrawList& list, ImVec2 a, ImVec2 b);

// Мастер-файлы тайлмапа: поля сетки ("images") и текстуры по тому же порядку (невалидная — не прочитано).
struct MasterSet {
    std::vector<data::MasterImage> images;
    std::vector<render::Texture> textures;
    std::vector<bool> loading; // по тому же порядку: картинка ещё читается в фоне — на месте ячеек рамка-заглушка

    [[nodiscard]] bool has(int image) const noexcept {
        return image >= 0 && static_cast<std::size_t>(image) < images.size() &&
               static_cast<std::size_t>(image) < textures.size() && textures[static_cast<std::size_t>(image)].valid();
    }
    [[nodiscard]] bool isLoading(int image) const noexcept {
        return image >= 0 && static_cast<std::size_t>(image) < loading.size() &&
               loading[static_cast<std::size_t>(image)];
    }
    // Ячейка мастер-файла в [a, b).
    void draw(ImDrawList& list, const data::ImageCell& cell, ImVec2 a, ImVec2 b) const;
    // Четвертинка quarter блока автотайла autotile (кадр frame) в [a, b).
    void drawQuarter(ImDrawList& list, const data::AutotileDef& autotile, int frame, data::AutotileQuarter quarter,
                     ImVec2 a, ImVec2 b) const;
    // Клетка автотайла по маске соседей neighbors.
    void drawAutotile(ImDrawList& list, const data::AutotileDef& autotile, int frame, std::uint8_t neighbors, ImVec2 a,
                      float size) const;
    // Значок автотайла — левая верхняя ячейка блока кадра frame.
    void drawAutotileIcon(ImDrawList& list, const data::AutotileDef& autotile, int frame, ImVec2 a, float size) const;
    // Кадр анитайла.
    void drawAnitile(ImDrawList& list, const data::AnitileDef& anitile, int frame, ImVec2 a, float size) const;
};

// Тайл index таблицы карты из её атласа (кадр — по времени time в логических шагах; форма автотайла — по
// маске соседей neighbors). Нет тайла — ничего не рисуется.
void drawTableTile(ImDrawList& list, const gameplay::TileAtlas& atlas, const data::MapTileTable& table, int index,
                   std::uint8_t neighbors, ImVec2 a, float size, std::uint64_t time);
// Значок тайла таблицы: у автотайла — левая верхняя ячейка блока, у остальных — сам тайл.
void drawTableIcon(ImDrawList& list, const gameplay::TileAtlas& atlas, const data::MapTileTable& table, int index,
                   ImVec2 a, float size, std::uint64_t time);

// Предпросмотр форм автотайла: сетка width × height, в клетках "1" — автотайл, иначе пусто.
void drawAutotilePreview(ImDrawList& list, const MasterSet& masters, const data::AutotileDef& autotile,
                         std::span<const int> cells, int width, int height, ImVec2 origin, float cell,
                         std::uint64_t time);

// Значки свойств тайла поверх клетки [a, b): проходимость, закрытые стороны (полосы у краёв), terrain-тег.
void drawPropsBadge(ImDrawList& list, const data::TileProps& props, ImVec2 a, ImVec2 b);
// Значок «отбрасывает тень» (штрихи M13d) — тёмный кружок у нижнего левого угла клетки [a, b): автотайл или анитайл
// с тенью на палитре «Тайлмаппера».
void drawShadowBadge(ImDrawList& list, ImVec2 a, ImVec2 b);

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

// Выбор клетки картинки (иконки, тайла) во всплывающем окне: сетка columns × rows клеток по cell точек в области
// с прокруткой по обеим осям не больше половины экрана; рисуются только видимые клетки, выбранная selected —
// в рамке, при открытии область прокручивается к ней. source(i) — прямоугольник клетки i в картинке texture,
// label(i) — подсказка под мышью. Возвращает номер нажатой клетки или -1.
int pickImageCell(const char* id, const render::Texture& texture, int columns, int rows, float cell, int selected,
                  const std::function<anim::FrameRect(int)>& source, const std::function<std::string(int)>& label);
// То же для клеток, которые рисует draw(list, i, a, b) (тайлы разных мастер-файлов). Пустая строка label(i) —
// клетку выбрать нельзя.
int pickGridCell(const char* id, int columns, int rows, float cell, int selected,
                 const std::function<void(ImDrawList&, int, ImVec2, ImVec2)>& draw,
                 const std::function<std::string(int)>& label);

} // namespace rccfrg::editor
