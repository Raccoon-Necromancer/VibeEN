#pragma once

// Тайлсеты в редакторе (решение 9 плана M5c): поля тайлсета и свойства тайлов (проходимость,
// закрытые стороны, terrain-тег, анимация) — правки документа data/database/tilesets.json.
// Свойства по умолчанию в файл не пишутся: тайл без особых свойств из "tiles" убирается, ключи
// тайлов — по возрастанию номера. Наборы автотайлов (M5e) — список "autotiles" записи тайлсета.

#include <rccfrg/editor/json_utils.hpp>

#include <rccfrg/data/direction.hpp>
#include <rccfrg/data/tileset.hpp>

#include <string>
#include <string_view>
#include <vector>

namespace rccfrg::editor {

inline constexpr std::string_view kTilesetsPath = "data/database/tilesets.json";
inline constexpr std::string_view kTilesetKeyOrder[] = {"id",   "name",   "image",   "tileSize",  "columns",
                                                        "rows", "margin", "spacing", "autotiles", "tiles"};
inline constexpr std::string_view kAutotileKeyOrder[] = {"id", "name", "tile", "layout", "frames", "frameTime"};

// Номер тайлсета в массиве "tilesets"; -1 — нет такого.
[[nodiscard]] int tilesetIndex(const JsonDocument& document, std::string_view id);
// Свободный ID вида "tileset2".
[[nodiscard]] std::string uniqueTilesetId(const JsonDocument& document);
// Новый тайлсет (изображение и размеры — как у образца sample, если он есть).
[[nodiscard]] JsonDocument newTileset(const std::string& id, const std::string& name, const JsonDocument* sample);

// Свойства тайла tile тайлсета (объект записи тайлсета).
[[nodiscard]] data::TileProps tileProps(const JsonDocument& tileset, int tile);
void setTilePassage(JsonDocument& tileset, int tile, data::Passage passage);
void setTileSide(JsonDocument& tileset, int tile, data::Direction side, bool blocked);
void setTileTerrain(JsonDocument& tileset, int tile, int tag);
// frames ≤ 1 — без анимации.
void setTileAnimation(JsonDocument& tileset, int tile, int frames, int frameTime);

// Наборы автотайлов записи тайлсета — как их видит редактор (без проверок: в данных может быть ошибка).
[[nodiscard]] std::vector<data::AutotileDef> autotilesOf(const JsonDocument& tileset);
// Размеры тайлсета (тайл, столбцы, строки, поля) и наборы из записи — для картинок в формах; свойства
// тайлов не читаются.
[[nodiscard]] data::TilesetDef tilesetOf(const JsonDocument& tileset);
// Номер набора в "autotiles"; -1 — нет такого.
[[nodiscard]] int autotileIndex(const JsonDocument& tileset, int id);
// Новый набор с блоком от тайла tile: ID — на 1 больше наибольшего, раскладка — четвертинки. Возвращает ID.
int addAutotile(JsonDocument& tileset, const std::string& name, int tile);
// Убрать набор; пустой "autotiles" — тоже.
void removeAutotile(JsonDocument& tileset, int id);
// Поля набора: имя, тайл блока, кадры (frames ≤ 1 — без "frames" и "frameTime").
void setAutotileName(JsonDocument& tileset, int id, const std::string& name);
void setAutotileTile(JsonDocument& tileset, int id, int tile);
void setAutotileFrames(JsonDocument& tileset, int id, int frames, int frameTime);

// Разобрать файл тайлсетов движком: пусто — разбирается, иначе сообщение с путём до поля.
[[nodiscard]] std::string checkTilesets(const JsonDocument& document);

} // namespace rccfrg::editor
