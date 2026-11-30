#pragma once

#include <rccfrg/data/autotile.hpp>
#include <rccfrg/data/direction.hpp>
#include <rccfrg/data/load_result.hpp>

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace rccfrg::data {

enum class Passage : std::uint8_t {
    Passable, // можно стоять и ходить
    Blocked,  // стена
    Above     // рисуется поверх персонажей и на проходимость не влияет (крона дерева, верх арки)
};

struct TileAnimation {
    // Кадры — это frames тайлов подряд в тайлсете, начиная с самого тайла.
    int frames = 1;
    // Длительность кадра в логических шагах (60 в секунду).
    int frameTime = 1;
};

struct TileProps {
    Passage passage = Passage::Passable;
    // Стороны клетки, через которые нельзя выйти и войти (забор по краю клетки).
    SideMask blockedSides = 0;
    // Число для логики: звуки шагов, следы и т.п.
    int terrainTag = 0;
    TileAnimation animation;
};

// Тайлсет — запись базы данных (data/database/tilesets.json):
//
//   { "format": "rccfrg.tilesets", "version": 1,
//     "tilesets": [ { "id": "field", "name": "str:tileset.field", "image": "assets/tilesets/field.png",
//                     "tileSize": 48, "columns": 8, "rows": 8, "margin": 1, "spacing": 2,
//                     "tiles": { "12": { "passage": "blocked" },
//                                "20": { "passage": "above" },
//                                "24": { "animation": { "frames": 3, "frameTime": 20 } },
//                                "30": { "blockedSides": ["down"], "terrainTag": 2 } },
//                     "autotiles": [ { "id": 1, "name": "Вода", "tile": 32, "frames": 3, "frameTime": 20 } ] } ] }
//
// Тайл с индексом i лежит в столбце i % columns и строке i / columns изображения.
// margin — поле по краю изображения, spacing — промежуток между тайлами (в пикселях). Поля
// заполняют копией крайних пикселей тайла, чтобы соседние тайлы не «подтекали» при масштабировании.
// Тайлы без записи в "tiles" проходимы. "autotiles" — наборы автотайлов (autotile.hpp, M5e).
struct TilesetDef {
    std::string id;
    std::string name;
    std::string image; // путь от корня проекта
    int tileSize = 48;
    int columns = 0;
    int rows = 0;
    int margin = 0;
    int spacing = 0;

    [[nodiscard]] int tileCount() const noexcept { return columns * rows; }
    // Свойства значения клетки слоя: тайла или набора автотайлов (код набора — свойства его тайла tile).
    [[nodiscard]] const TileProps& props(int tile) const;
    // Набор с этим ID; nullptr — нет.
    [[nodiscard]] const AutotileDef* autotile(int autotileId) const noexcept;

    std::unordered_map<int, TileProps> tiles;
    std::vector<AutotileDef> autotiles;
};

struct TilesetDatabase {
    std::vector<TilesetDef> tilesets;

    [[nodiscard]] const TilesetDef* find(std::string_view id) const noexcept;
};

[[nodiscard]] LoadResult<TilesetDatabase> parseTilesets(std::span<const std::uint8_t> bytes,
                                                        std::string_view sourceName);

} // namespace rccfrg::data
