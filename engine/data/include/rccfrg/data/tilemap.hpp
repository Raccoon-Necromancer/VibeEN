#pragma once

// Тайлмапы (M11a): тайлы карты собираются не из одного изображения, а из тайлмапов — наборов, которые
// автор собирает в окне «Тайлмаппер» редактора из 1–5 изображений папки assets/tilesets/ (мастер-файлов).
// В тайлмапе четыре раздела: тайлсеты (палитры тайлов), автотайлы (autotile.hpp), анитайлы — тайлы с
// анимацией из любых ячеек мастер-файлов — и тенетайлы (доработка M13d): тайлы и мультитайлы, которые рисуются вместе
// с персонажами и отбрасывают тень. Свойства тайла (проходимость, закрытые стороны, terrain-тег, свет) живут у ячейки
// палитры тайлсета и палитры тенетайлов, у автотайла и у анитайла (решение 6 плана M11).

#include <rccfrg/data/autotile.hpp>
#include <rccfrg/data/direction.hpp>
#include <rccfrg/data/lighting.hpp>
#include <rccfrg/data/load_result.hpp>

#include <optional>

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace rccfrg::data {

// Сторона тайла и клетки карты в пикселях — одна на весь движок (решение 3 плана M11).
inline constexpr int kTileSize = 48;

// Пределы тайлмапа (задача пользователя, решения 3–5 плана M11).
inline constexpr int kMaxMasterImages = 5;
inline constexpr int kMaxTilemapTilesets = 10;
inline constexpr int kMaxPaletteSide = 64; // столбцов и строк палитры тайлсета
inline constexpr int kMaxTilemapAutotiles = 64; // и ячеек палитры автотайлов
inline constexpr int kMaxTilemapAnitiles = 64; // и ячеек палитры анитайлов
inline constexpr int kMaxAutotileFrames = 16;
inline constexpr int kMinAnitileFrames = 1; // один кадр — тайл без анимации (пока кадры добавляют)
inline constexpr int kMaxAnitileFrames = 32;
inline constexpr int kMaxFrameTime = 6000; // шагов логики на кадр (100 секунд)
inline constexpr int kMaxImageMargin = 64; // поле по краю и промежуток мастер-файла, пикселей
inline constexpr int kMaxTilemapItemId = 999; // ID автотайла, анитайла и тенетайла
inline constexpr int kMaxTilemapShadowtiles = 256; // тенетайлов в тайлмапе
inline constexpr int kMaxMultitileSide = 8; // столбцов и строк мультитайла

enum class Passage : std::uint8_t {
    Passable, // можно стоять и ходить
    Blocked, // стена
    Above // рисуется поверх персонажей и на проходимость не влияет (крона дерева, верх арки)
};

struct TileProps {
    Passage passage = Passage::Passable;
    // Стороны клетки, через которые нельзя выйти и войти (забор по краю клетки).
    SideMask blockedSides = 0;
    // Число для логики: звуки шагов, следы и т.п.
    int terrainTag = 0;
    // Свет тайла (M13d, тайлмап версии 2): свеча, камин, фонарь, окно. У анитайла свет общий на все кадры, яркость
    // мерцает по кадру.
    std::optional<LightSource> light;

    friend bool operator==(const TileProps&, const TileProps&) = default;
};

// Мастер-файл: изображение из assets/tilesets/ (путь от корня проекта). Ячейки — сетка kTileSize ×
// kTileSize от левого верхнего угла; margin — поле по краю, spacing — промежуток между ячейками (у
// изображений, нарисованных с зазорами; по умолчанию 0). Неполные ячейки у правого и нижнего края не берутся.
struct MasterImage {
    std::string path;
    int margin = 0;
    int spacing = 0;

    friend bool operator==(const MasterImage&, const MasterImage&) = default;
};

// Столбцов и строк сетки мастер-файла с этими полями при размере изображения width × height.
[[nodiscard]] int masterColumns(const MasterImage& image, int width) noexcept;
[[nodiscard]] int masterRows(const MasterImage& image, int height) noexcept;
// Левый верхний пиксель ячейки (column, row) мастер-файла.
[[nodiscard]] int masterCellX(const MasterImage& image, int column) noexcept;
[[nodiscard]] int masterCellY(const MasterImage& image, int row) noexcept;

// Ячейка мастер-файла: номер изображения в списке тайлмапа ("images"), столбец и строка сетки.
// В файле — [изображение, столбец, строка].
struct ImageCell {
    int image = 0;
    int column = 0;
    int row = 0;

    friend bool operator==(const ImageCell&, const ImageCell&) = default;
};

// Ячейка палитры тайлсета: ссылка на ячейку мастер-файла (не копия пикселей — перерисованный
// мастер-файл меняет тайл везде) и свойства тайла.
struct PaletteCell {
    bool filled = false;
    ImageCell src;
    TileProps props;

    friend bool operator==(const PaletteCell&, const PaletteCell&) = default;
};

// Тайлсет тайлмапа — палитра columns × rows ячеек. Так же устроена палитра тенетайлов (у неё id и name не нужны).
struct TilesetDef {
    int id = 0; // 1–10, постоянный: по нему тайлсет знают слои карт
    std::string name;
    int columns = 8;
    int rows = 8;
    std::vector<PaletteCell> cells; // columns × rows, построчно

    [[nodiscard]] bool contains(int column, int row) const noexcept {
        return column >= 0 && row >= 0 && column < columns && row < rows;
    }
    // Заполненная ячейка палитры; nullptr — за краем или пустая.
    [[nodiscard]] const PaletteCell* cell(int column, int row) const noexcept;
    // Место ячейки палитры для записи (и пустой); nullptr — за краем.
    [[nodiscard]] PaletteCell* at(int column, int row) noexcept;
    // Сменить размер палитры: ячейки остаются на своих местах, за новым краем — пропадают.
    void resize(int newColumns, int newRows);
};

// Размер палитры автотайлов или анитайлов (columns × rows ≤ 64).
struct PaletteSize {
    int columns = 8;
    int rows = 1;

    friend bool operator==(const PaletteSize&, const PaletteSize&) = default;
};

// Автотайл (M5e) — элемент раздела "autotiles" тайлмапа: src — левая верхняя ячейка блока 2×3 в
// мастер-файле (autotile.hpp), кадры анимации — такие же блоки правее.
struct AutotileDef {
    int id = 0; // 1–999, постоянный: по нему автотайл знают слои карт
    int x = 0; // место в палитре автотайлов
    int y = 0;
    std::string name;
    ImageCell src;
    AutotileLayout layout = AutotileLayout::Quarters;
    int frames = 1;
    int frameTime = 20; // шагов логики на кадр (60 в секунду)
    TileProps props;
    // Отбрасывает тень (ещё штрих M13d, тайлмап версии 3): каждая клетка автотайла — своя форма по соседям — рисуется
    // с персонажами по нижнему краю, как тенетайл 1 × 1, и даёт тень от солнца и от источников света (живая изгородь).
    // По умолчанию — плоский (вода, дорожка, обрыв).
    bool shadow = false;

    // Ячейка мастер-файла блока кадра frame: column 0–1, row 0–2.
    [[nodiscard]] ImageCell blockCell(int frame, int column, int row) const noexcept {
        return {src.image, src.column + frame * kAutotileBlockColumns + column, src.row + row};
    }
};

// Анитайл — анимированный тайл: кадры — ячейки любых мастер-файлов тайлмапа (1–32), по кругу, длительность
// кадра одна на весь анитайл (решение 5 плана M11).
struct AnitileDef {
    int id = 0; // 1–999, постоянный
    int x = 0; // место в палитре анитайлов
    int y = 0;
    std::string name;
    int frameTime = 20; // шагов логики на кадр (60 в секунду)
    std::vector<ImageCell> frames;
    TileProps props;
    // Отбрасывает тень (последние штрихи M13d, тайлмап версии 3): анитайл рисуется с персонажами по основанию клетки,
    // как тенетайл 1 × 1, и даёт тень от солнца и от источников света (фонарь с огоньком). По умолчанию — плоский.
    bool shadow = false;
};

// Тенетайл (доработка M13d) — элемент раздела "shadowtiles": прямоугольник width × height ячеек палитры тенетайлов
// с левым верхним углом (x, y) — тайл (1 × 1) или мультитайл (до kMaxMultitileSide по каждой стороне). Свойства — у
// ячеек палитры: у дерева 1 × 2 крона проходима, а ствол — стена; свет фонаря — у его верхней ячейки. Пустые ячейки
// прямоугольника — пустые части (не рисуются и не отбрасывают тень).
struct ShadowtileDef {
    int id = 0; // 1–999, постоянный: по нему тенетайл знают слои карт
    int x = 0; // левый верхний угол в палитре тенетайлов
    int y = 0;
    int width = 1;
    int height = 1;
    std::string name;
    // Отбрасывает тень (последние штрихи M13d). Без неё тенетайл рисуется с персонажами по основанию, но тени не даёт.
    bool shadow = true;

    [[nodiscard]] bool covers(int column, int row) const noexcept {
        return column >= x && row >= y && column < x + width && row < y + height;
    }
    friend bool operator==(const ShadowtileDef&, const ShadowtileDef&) = default;
};

// Тайлмап — data/tilemaps/<ID>.json:
//
//   { "format": "rccfrg.tilemap", "version": 1, "id": "field", "name": "str:tilemap.field",
//     "images": [ { "path": "assets/tilesets/field.png", "margin": 1, "spacing": 2 },
//                 { "path": "assets/tilesets/flowers.png" } ],
//     "tilesets": [ { "id": 1, "name": "Луг", "columns": 8, "rows": 7,
//                     "cells": [ { "at": [0, 0], "src": [0, 0, 0] },
//                                { "at": [1, 1], "src": [0, 1, 1], "passage": "blocked" } ] } ],
//     "autotiles": { "columns": 8, "rows": 2,
//                    "items": [ { "id": 1, "at": [0, 0], "name": "Вода", "src": [0, 2, 4], "frames": 3,
//                                 "frameTime": 20, "passage": "blocked", "terrainTag": 1 },
//                               { "id": 2, "at": [1, 0], "name": "Изгородь", "src": [2, 0, 0], "shadow": true,
//                                 "passage": "blocked" } ] },
//     "anitiles": { "columns": 8, "rows": 2,
//                   "items": [ { "id": 1, "at": [0, 0], "name": "Цветы", "frameTime": 15,
//                                "frames": [ [1, 0, 0], [1, 1, 0], [1, 2, 0] ] },
//                              { "id": 2, "at": [1, 0], "name": "Фонарь", "frameTime": 10, "shadow": true,
//                                "frames": [ [3, 0, 0], [3, 1, 0] ], "passage": "blocked" } ] },
//     "shadowtiles": { "columns": 8, "rows": 4,
//                      "cells": [ { "at": [0, 0], "src": [0, 3, 0], "passage": "above" },
//                                 { "at": [0, 1], "src": [0, 3, 1], "passage": "blocked" } ],
//                      "items": [ { "id": 1, "at": [0, 0], "size": [1, 2], "name": "Дерево" },
//                                 { "id": 2, "at": [1, 0], "name": "Ковёр", "shadow": false } ] } }
//
// "at" — место в палитре (столбец, строка); "src" и кадры — ячейки мастер-файлов. Свойства ("passage",
// "blockedSides", "terrainTag", с версии 2 — "light": свет тайла, data/lighting.hpp) необязательны: без них ячейка
// проходима и не светит. Пределы — константы выше. Палитра тенетайлов (с версии 3) — как у тайлсета: ячейки с
// "src" и свойствами; "items" — тенетайлы: "size" — [столбцов, строк], прямоугольник — внутри палитры и не заходит на
// другие тенетайлы. "shadow" (версия 3) — у автотайла и анитайла: true — отбрасывает тень и рисуется с персонажами; у
// тенетайла: false — без тени.
// Ячейки мастер-файлов сверяются с размером изображений при загрузке карты и проверкой проекта.
// Версия формата тайлмапа: 3 — тенетайлы (доработка M13d); 2 — свет у свойств тайла (M13d). Редактор пишет самую
// младшую версию, в которой есть всё, что есть в тайлмапе: без тенетайлов и света он остаётся версии 1.
inline constexpr int kTilemapFormatVersion = 3;

struct TilemapDef {
    std::string id;
    std::string name;
    std::vector<MasterImage> images;
    std::vector<TilesetDef> tilesets;
    PaletteSize autotilePalette;
    std::vector<AutotileDef> autotiles;
    PaletteSize anitilePalette{8, 1};
    std::vector<AnitileDef> anitiles;
    TilesetDef shadowtilePalette{.id = 0, .name = {}, .columns = 8, .rows = 4, .cells = {}}; // ячейки — по запросу
    std::vector<ShadowtileDef> shadowtiles;

    [[nodiscard]] const TilesetDef* tileset(int itemId) const noexcept;
    [[nodiscard]] TilesetDef* tileset(int itemId) noexcept;
    [[nodiscard]] const AutotileDef* autotile(int itemId) const noexcept;
    [[nodiscard]] AutotileDef* autotile(int itemId) noexcept;
    [[nodiscard]] const AnitileDef* anitile(int itemId) const noexcept;
    [[nodiscard]] AnitileDef* anitile(int itemId) noexcept;
    [[nodiscard]] const ShadowtileDef* shadowtile(int itemId) const noexcept;
    [[nodiscard]] ShadowtileDef* shadowtile(int itemId) noexcept;
    // Тенетайл, которому принадлежит ячейка (column, row) палитры тенетайлов; nullptr — ничей.
    [[nodiscard]] const ShadowtileDef* shadowtileAt(int column, int row) const noexcept;
};

// Список тайлмапов по порядку — data/tilemaps/index.json:
//   { "format": "rccfrg.tilemap-index", "version": 1, "tilemaps": ["field", "house"] }
struct TilemapIndex {
    std::vector<std::string> tilemaps;
};

[[nodiscard]] LoadResult<TilemapDef> parseTilemap(std::span<const std::uint8_t> bytes, std::string_view sourceName);
[[nodiscard]] LoadResult<TilemapIndex> parseTilemapIndex(std::span<const std::uint8_t> bytes,
                                                         std::string_view sourceName);

// Тайлмапы проекта: ищутся по ID.
struct TilemapDatabase {
    std::vector<TilemapDef> tilemaps;

    [[nodiscard]] const TilemapDef* find(std::string_view id) const noexcept;
};

// ID тайлмапа — имя его файла: латинские буквы, цифры, «-» и «_», до 64 символов.
[[nodiscard]] bool isTilemapId(std::string_view id) noexcept;

// Имя проходимости в файле ("passable", "blocked", "above").
[[nodiscard]] const char* passageName(Passage passage) noexcept;

} // namespace rccfrg::data
