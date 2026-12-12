#pragma once

// Тайлмапы в редакторе (M11a): файлы data/tilemaps/<ID>.json и список data/tilemaps/index.json, тайлмапы
// карт и назначения слоёв. Окно «Тайлмаппер» правит тайлмап целиком: документ разбирается движком
// (tilemapOf), правится структура data::TilemapDef и пишется обратно (storeTilemap) — незнакомые ключи
// остаются. Что правка тайлмапа отнимает у карт (решение 4 плана M11: уменьшить палитру, удалить тайлсет,
// убрать мастер-файл…), считает tilemapLosses; applyTilemap пишет тайлмап и тем же шагом истории очищает
// эти клетки и снимает назначения без цели.

#include <rccfrg/editor/history.hpp>
#include <rccfrg/editor/json_utils.hpp>
#include <rccfrg/editor/project.hpp>
#include <rccfrg/editor/tile_ops.hpp>

#include <rccfrg/data/map.hpp>
#include <rccfrg/data/tilemap.hpp>

#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace rccfrg::editor {

inline constexpr std::string_view kTilemapsDir = "data/tilemaps/";
inline constexpr std::string_view kTilemapIndexPath = "data/tilemaps/index.json";
inline constexpr std::string_view kTilemapKeyOrder[] = {"format",   "version",   "id",       "name",       "images",
                                                        "tilesets", "autotiles", "anitiles", "shadowtiles"};
// Ключи слоя карты в порядке записи.
inline constexpr std::string_view kLayerKeyOrder[] = {"name",     "tilesets",    "autotiles",
                                                      "anitiles", "shadowtiles", "tiles"};

// Файл тайлмапа от корня проекта.
[[nodiscard]] std::string tilemapPath(std::string_view id);

// --- файлы тайлмапов

// Документ тайлмапа целиком (формат tilemap.hpp; свойства по умолчанию не пишутся).
[[nodiscard]] JsonDocument tilemapDocument(const data::TilemapDef& tilemap);
// Записать тайлмап в документ: известные ключи — из tilemap, незнакомые остаются на месте.
void storeTilemap(JsonDocument& document, const data::TilemapDef& tilemap);
// Тайлмап из документа (разборщик движка); nullopt — ошибка, текст в error.
[[nodiscard]] std::optional<data::TilemapDef> tilemapOf(const JsonDocument& document, std::string* error = nullptr);
// Новый тайлмап: мастер-файл image (путь от корня), тайлсет 1 8×8, палитры автотайлов и анитайлов 8×1.
[[nodiscard]] data::TilemapDef newTilemap(const std::string& id, const std::string& name, const std::string& image);
// Документ списка тайлмапов.
[[nodiscard]] JsonDocument tilemapIndexDocument(const std::vector<std::string>& ids);
// ID тайлмапов по списку (каким он сейчас в редакторе); нет списка или он с ошибкой — пусто.
[[nodiscard]] std::vector<std::string> tilemapIds(EditorProject& project);
// Свободный ID: base, base2, base3… (нет ни в списке, ни файла).
[[nodiscard]] std::string uniqueTilemapId(EditorProject& project, std::string_view base = "tilemap");

// Тайлмапы проекта: создать (в конец списка), копия (после исходного), удалить. Всё — в транзакции edit.
// false — не вышло (текст в error).
bool createTilemap(EditorProject& project, Transaction& edit, const data::TilemapDef& tilemap, std::string& error);
// Сменить ID тайлмапа: файл, список и ссылки на карты (тайлмапы карт, назначения слоёв, тайлы событий).
bool renameTilemap(EditorProject& project, Transaction& edit, std::string_view from, const std::string& to,
                   std::string& error);
// Удалить тайлмап: файл, строка списка, тайлмап — из карт со всем, что на картах от него.
void deleteTilemap(EditorProject& project, Transaction& edit, std::string_view id);

// --- что правка тайлмапа отнимает у карт (решение 4 плана M11)

struct TileLoss {
    std::string map; // ID карты
    std::string path; // файл от корня
    int cells = 0; // клеток очистится
    int slots = 0; // назначений слоёв снимется
    int events = 0; // страниц событий потеряют тайл
};
// Что потеряют карты, если тайлмап id станет таким, как after (nullptr — удалён): клетки, у которых пропадёт
// тайл (ячейка палитры пуста или за краем, тайлсет, автотайл, анитайл или тенетайл удалён, часть тенетайла за его
// новым краем), назначения слоёв без цели,
// тайлы событий. Только карты, которые что-то теряют.
[[nodiscard]] std::vector<TileLoss> tilemapLosses(EditorProject& project, std::string_view id,
                                                  const data::TilemapDef* after);
// Записать тайлмап after (файл data/tilemaps/<after.id>.json) и убрать с карт то, что он потерял.
void applyTilemap(EditorProject& project, Transaction& edit, const data::TilemapDef& after);
// Карты, которые берут тайлмап id (по ID карты).
[[nodiscard]] std::vector<std::string> tilemapMaps(EditorProject& project, std::string_view id);

// --- карта: тайлмапы и назначения слоёв

// Назначения слоя по видам.
struct SlotLists {
    std::vector<data::LayerSlot> tilesets;
    std::vector<data::LayerSlot> autotiles;
    std::vector<data::LayerSlot> anitiles;
    std::vector<data::LayerSlot> shadowtiles;

    [[nodiscard]] const std::vector<data::LayerSlot>& of(data::CellKind kind) const noexcept;
    [[nodiscard]] std::vector<data::LayerSlot>& of(data::CellKind kind) noexcept;
    friend bool operator==(const SlotLists&, const SlotLists&) = default;
};
[[nodiscard]] SlotLists slotsOf(const data::TileLayerDef& layer);
// Назначения слоя layer документа карты (без проверок).
[[nodiscard]] SlotLists layerSlots(const JsonDocument& map, int layer);
// Записать назначения слоя (пустой список — без ключа). Клетки не трогаются.
void setLayerSlots(JsonDocument& map, int layer, const SlotLists& slots);
// Тайлмапы карты по порядку.
[[nodiscard]] std::vector<std::string> mapTilemaps(const JsonDocument& map);
// Добавить тайлмап в "tilemaps" карты; false — он уже есть или их уже kMaxMapTilemaps.
bool addMapTilemap(JsonDocument& map, const std::string& id);
// Убрать тайлмап из карты со всем, что на ней от него (назначения, клетки, тайлы событий). Возвращает
// число очищенных клеток.
int removeMapTilemap(JsonDocument& map, std::string_view id);
// Сколько клеток карты и тайлов событий от тайлмапа id.
[[nodiscard]] int mapTilemapUses(const JsonDocument& map, std::string_view id);
// Переставить тайлмап карты на delta мест.
void moveMapTilemap(JsonDocument& map, int index, int delta);
// Назначить слою; номер назначения в списке вида или -1 (уже назначено — его номер; места нет — -1).
int addLayerSlot(JsonDocument& map, int layer, data::CellKind kind, const data::LayerSlot& slot);
// Снять назначение index вида kind со слоя: его клетки очищаются, номера остальных назначений в клетках
// сдвигаются. Возвращает число очищенных клеток.
int removeLayerSlot(JsonDocument& map, int layer, data::CellKind kind, int index);
// Клеток назначения на слое.
[[nodiscard]] int layerSlotUses(const JsonDocument& map, int layer, data::CellKind kind, int index);

// --- клетки по источнику

// Что лежит в клетке, независимо от слоя: тайл (тайлмап, тайлсет, ячейка палитры), автотайл, анитайл или часть
// тенетайла (column, row — часть мультитайла).
struct TileRef {
    data::CellKind kind = data::CellKind::Empty;
    data::LayerSlot slot;
    int column = 0;
    int row = 0;

    friend bool operator==(const TileRef&, const TileRef&) = default;
};
// Источник кода клетки по назначениям слоя; назначения нет — пусто.
[[nodiscard]] TileRef tileRefOf(const SlotLists& slots, int code);
// Код клетки для источника на слое со списками slots: нужного назначения нет — add: добавить, если есть
// место; иначе nullopt.
[[nodiscard]] std::optional<int> codeOf(SlotLists& slots, const TileRef& ref, bool add);
// Перевести блок клеток, снятый со слоя со списками from, на слой со списками to: недостающие назначения
// добавляются, пока есть место; клетки, которым места не хватило, — пустые (skipped).
[[nodiscard]] TileBlock translateBlock(const TileBlock& block, const SlotLists& from, SlotLists& to, int& skipped);

// «Карта → Заменить тайл…»: клетки from на слое layer (или на всех слоях) заменить на to; назначение to
// добавляется слою, где есть from (места нет — слой пропускается, skippedLayers). Возвращает число замен.
int replaceMapTiles(JsonDocument& map, std::optional<int> layer, const TileRef& from, const TileRef& to,
                    int* skippedLayers = nullptr);
// Клеток источника ref на слое layer или на всех слоях.
[[nodiscard]] int countMapTiles(const JsonDocument& map, std::optional<int> layer, const TileRef& ref);

} // namespace rccfrg::editor
