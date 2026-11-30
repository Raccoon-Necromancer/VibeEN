#pragma once

// Тайлсеты в редакторе (решение 9 плана M5c): поля тайлсета и свойства тайлов (проходимость,
// закрытые стороны, terrain-тег, анимация) — правки документа data/database/tilesets.json.
// Свойства по умолчанию в файл не пишутся: тайл без особых свойств из "tiles" убирается, ключи
// тайлов — по возрастанию номера.

#include <rccfrg/editor/json_utils.hpp>

#include <rccfrg/data/direction.hpp>
#include <rccfrg/data/tileset.hpp>

#include <string>
#include <string_view>

namespace rccfrg::editor {

inline constexpr std::string_view kTilesetsPath = "data/database/tilesets.json";
inline constexpr std::string_view kTilesetKeyOrder[] = {"id",      "name", "image",  "tileSize", "columns",
                                                        "rows",    "margin", "spacing", "tiles"};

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

// Разобрать файл тайлсетов движком: пусто — разбирается, иначе сообщение с путём до поля.
[[nodiscard]] std::string checkTilesets(const JsonDocument& document);

} // namespace rccfrg::editor
