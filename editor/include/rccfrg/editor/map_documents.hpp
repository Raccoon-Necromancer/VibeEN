#pragma once

// Правки документов карт и дерева карт: создание, размер, слои, дерево. Документы — JSON
// (project.hpp); после правки их проверяет разборщик движка.

#include <rccfrg/editor/project.hpp>

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace rccfrg::editor {

// Новая карта: слои "ground" (заполнен fillTile) и "decor" (пустой), без событий.
[[nodiscard]] JsonDocument newMapDocument(const std::string& id, const std::string& name, int width, int height,
                                          const std::string& tileset, int fillTile);

// Изменить размер: левый верхний угол на месте, новые клетки слоёв пусты, регионов — 0. События
// за новым краем переносятся на край. Возвращает число перенесённых событий.
int resizeMapDocument(JsonDocument& map, int width, int height);

// Клетки слоя (или регионов, layer = kRegionsLayer) как числа; нет регионов — нули.
inline constexpr int kRegionsLayer = -1;
[[nodiscard]] std::vector<int> mapCells(const JsonDocument& map, int layer);
// Записать клетки из прямоугольника [x, x+w) × [y, y+h) в документ.
void writeMapCells(JsonDocument& map, int layer, const std::vector<int>& cells, int x, int y, int w, int h);

// Заменить значение клеток from на to (тайл, код набора автотайлов или пусто) на слое layer или, без
// него, на всех слоях тайлов («Карта → Заменить тайл…», M5e). Возвращает число заменённых клеток.
int replaceMapCells(JsonDocument& map, std::optional<int> layer, int from, int to);
// Число клеток со значением value на слое layer или на всех слоях тайлов.
[[nodiscard]] int countMapCells(const JsonDocument& map, std::optional<int> layer, int value);

// Где используется набор автотайлов: карты проекта с тайлсетом tileset и число клеток набора на них.
struct AutotileUse {
    std::string map; // ID карты
    std::string path; // файл от корня проекта
    int cells = 0;
};
[[nodiscard]] std::vector<AutotileUse> autotileUses(EditorProject& project, std::string_view tileset, int autotileId);

// Слои.
void addMapLayer(JsonDocument& map, const std::string& name);
void removeMapLayer(JsonDocument& map, int layer);
void moveMapLayer(JsonDocument& map, int layer, int delta);
// Имя слоя, которого ещё нет: base, base 2, base 3…
[[nodiscard]] std::string uniqueLayerName(const JsonDocument& map, const std::string& base);

// Дерево карт (data/maps/index.json).
// Новый ID карты: map001, map002…
[[nodiscard]] std::string uniqueMapId(const JsonDocument& index);
// То же, и файла data/maps/<ID>.json в проекте нет: файл без записи в дереве (дерево правлено вручную) новая
// карта не затирает.
[[nodiscard]] std::string uniqueMapId(const JsonDocument& index, EditorProject& project);
void addMapEntry(JsonDocument& index, const std::string& id, const std::string& file, const std::string& parent);
// Удалить карту из дерева; её дочерние карты переходят к её родителю. Возвращает имя файла карты.
std::string removeMapEntry(JsonDocument& index, const std::string& id);
// Сменить родителя; false — карта стала бы потомком самой себя.
bool setMapParent(JsonDocument& index, const std::string& id, const std::string& parent);
[[nodiscard]] std::string mapParent(const JsonDocument& index, const std::string& id);

} // namespace rccfrg::editor
