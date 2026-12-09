#include <rccfrg/editor/tilemap_documents.hpp>

#include <rccfrg/core/message.hpp>
#include <rccfrg/editor/inspector.hpp>

#include <algorithm>
#include <array>

namespace rccfrg::editor {

namespace {

constexpr data::Direction kSideOrder[] = {data::Direction::Up, data::Direction::Down, data::Direction::Left,
                                          data::Direction::Right};
constexpr std::array<data::CellKind, 4> kKinds = {data::CellKind::Tile, data::CellKind::Autotile,
                                                  data::CellKind::Anitile, data::CellKind::Shadowtile};

// Номер вида в kKinds.
std::size_t kindIndex(data::CellKind kind) {
    switch (kind) {
    case data::CellKind::Autotile:
        return 1;
    case data::CellKind::Anitile:
        return 2;
    case data::CellKind::Shadowtile:
        return 3;
    case data::CellKind::Tile:
    case data::CellKind::Empty:
        break;
    }
    return 0;
}

std::span<const std::uint8_t> bytesOf(const std::string& text) {
    return {reinterpret_cast<const std::uint8_t*>(text.data()), text.size()};
}

const char* slotsKey(data::CellKind kind) {
    switch (kind) {
    case data::CellKind::Autotile:
        return "autotiles";
    case data::CellKind::Anitile:
        return "anitiles";
    case data::CellKind::Shadowtile:
        return "shadowtiles";
    case data::CellKind::Tile:
    case data::CellKind::Empty:
        break;
    }
    return "tilesets";
}

const char* slotIdKey(data::CellKind kind) {
    switch (kind) {
    case data::CellKind::Autotile:
        return "autotile";
    case data::CellKind::Anitile:
        return "anitile";
    case data::CellKind::Shadowtile:
        return "shadowtile";
    case data::CellKind::Tile:
    case data::CellKind::Empty:
        break;
    }
    return "tileset";
}

JsonDocument cellJson(const data::ImageCell& cell) {
    return JsonDocument::array({cell.image, cell.column, cell.row});
}

void putProps(JsonDocument& object, const data::TileProps& props) {
    if (props.passage != data::Passage::Passable) {
        object["passage"] = data::passageName(props.passage);
    }
    if (props.blockedSides != 0) {
        JsonDocument sides = JsonDocument::array();
        for (const data::Direction side : kSideOrder) {
            if ((props.blockedSides & data::sideBit(side)) != 0) {
                sides.push_back(data::directionName(side));
            }
        }
        object["blockedSides"] = std::move(sides);
    }
    if (props.terrainTag != 0) {
        object["terrainTag"] = props.terrainTag;
    }
    if (props.light) {
        object["light"] = reflectedDocument(*props.light); // поля по умолчанию не пишутся
    }
}

// Есть ли у палитры ячейка со светом.
bool paletteLight(const data::TilesetDef& palette) {
    return std::ranges::any_of(palette.cells,
                               [](const data::PaletteCell& cell) { return cell.filled && cell.props.light; });
}

// Есть ли у тайлмапа тенетайлы (тайлмап версии 3, доработка M13d): элементы или заполненные ячейки палитры.
bool usesShadowtiles(const data::TilemapDef& tilemap) {
    return !tilemap.shadowtiles.empty() ||
           std::ranges::any_of(tilemap.shadowtilePalette.cells,
                               [](const data::PaletteCell& cell) { return cell.filled; });
}

// Есть ли анитайл или автотайл с тенью (тоже версия 3: штрихи M13d).
bool usesItemShadow(const data::TilemapDef& tilemap) {
    return std::ranges::any_of(tilemap.anitiles, [](const data::AnitileDef& anitile) { return anitile.shadow; }) ||
           std::ranges::any_of(tilemap.autotiles, [](const data::AutotileDef& autotile) { return autotile.shadow; });
}

// Есть ли у тайлмапа свет тайлов (тайлмап версии 2, M13d).
bool usesLight(const data::TilemapDef& tilemap) {
    if (std::ranges::any_of(tilemap.tilesets, paletteLight)) {
        return true;
    }
    return std::ranges::any_of(tilemap.autotiles,
                               [](const data::AutotileDef& item) { return item.props.light.has_value(); }) ||
           std::ranges::any_of(tilemap.anitiles,
                               [](const data::AnitileDef& item) { return item.props.light.has_value(); });
}

// Ячейки палитры тайлсета (и палитры тенетайлов) — заполненные, построчно.
JsonDocument paletteCellsJson(const data::TilesetDef& tileset) {
    JsonDocument cells = JsonDocument::array();
    for (int row = 0; row < tileset.rows; ++row) {
        for (int column = 0; column < tileset.columns; ++column) {
            const data::PaletteCell* cell = tileset.cell(column, row);
            if (cell == nullptr || !cell->filled) {
                continue;
            }
            JsonDocument item = JsonDocument::object();
            item["at"] = JsonDocument::array({column, row});
            item["src"] = cellJson(cell->src);
            putProps(item, cell->props);
            cells.push_back(std::move(item));
        }
    }
    return cells;
}

JsonDocument tilesetJson(const data::TilesetDef& tileset) {
    JsonDocument object = JsonDocument::object();
    object["id"] = tileset.id;
    object["name"] = tileset.name;
    object["columns"] = tileset.columns;
    object["rows"] = tileset.rows;
    object["cells"] = paletteCellsJson(tileset);
    return object;
}

// Элементы палитры автотайлов и анитайлов — по месту в палитре (строка, столбец).
template <class Item> std::vector<const Item*> byPlace(const std::vector<Item>& items) {
    std::vector<const Item*> sorted;
    sorted.reserve(items.size());
    for (const Item& item : items) {
        sorted.push_back(&item);
    }
    std::stable_sort(sorted.begin(), sorted.end(),
                     [](const Item* a, const Item* b) { return std::pair(a->y, a->x) < std::pair(b->y, b->x); });
    return sorted;
}

JsonDocument autotilesJson(const data::TilemapDef& tilemap) {
    JsonDocument section = JsonDocument::object();
    section["columns"] = tilemap.autotilePalette.columns;
    section["rows"] = tilemap.autotilePalette.rows;
    JsonDocument items = JsonDocument::array();
    for (const data::AutotileDef* autotile : byPlace(tilemap.autotiles)) {
        JsonDocument item = JsonDocument::object();
        item["id"] = autotile->id;
        item["at"] = JsonDocument::array({autotile->x, autotile->y});
        item["name"] = autotile->name;
        item["src"] = cellJson(autotile->src);
        if (autotile->frames > 1) {
            item["frames"] = autotile->frames;
            item["frameTime"] = autotile->frameTime;
        }
        if (autotile->shadow) {
            item["shadow"] = true; // отбрасывает тень (ещё штрих M13d); без поля — плоский
        }
        putProps(item, autotile->props);
        items.push_back(std::move(item));
    }
    section["items"] = std::move(items);
    return section;
}

JsonDocument anitilesJson(const data::TilemapDef& tilemap) {
    JsonDocument section = JsonDocument::object();
    section["columns"] = tilemap.anitilePalette.columns;
    section["rows"] = tilemap.anitilePalette.rows;
    JsonDocument items = JsonDocument::array();
    for (const data::AnitileDef* anitile : byPlace(tilemap.anitiles)) {
        JsonDocument item = JsonDocument::object();
        item["id"] = anitile->id;
        item["at"] = JsonDocument::array({anitile->x, anitile->y});
        item["name"] = anitile->name;
        item["frameTime"] = anitile->frameTime;
        if (anitile->shadow) {
            item["shadow"] = true; // отбрасывает тень (последние штрихи M13d); без поля — плоский
        }
        putProps(item, anitile->props);
        JsonDocument frames = JsonDocument::array();
        for (const data::ImageCell& frame : anitile->frames) {
            frames.push_back(cellJson(frame));
        }
        item["frames"] = std::move(frames);
        items.push_back(std::move(item));
    }
    section["items"] = std::move(items);
    return section;
}

// Раздел тенетайлов (доработка M13d): палитра и тенетайлы по месту; размер 1 × 1 не пишется.
JsonDocument shadowtilesJson(const data::TilemapDef& tilemap) {
    JsonDocument section = JsonDocument::object();
    section["columns"] = tilemap.shadowtilePalette.columns;
    section["rows"] = tilemap.shadowtilePalette.rows;
    section["cells"] = paletteCellsJson(tilemap.shadowtilePalette);
    JsonDocument items = JsonDocument::array();
    for (const data::ShadowtileDef* shadowtile : byPlace(tilemap.shadowtiles)) {
        JsonDocument item = JsonDocument::object();
        item["id"] = shadowtile->id;
        item["at"] = JsonDocument::array({shadowtile->x, shadowtile->y});
        if (shadowtile->width != 1 || shadowtile->height != 1) {
            item["size"] = JsonDocument::array({shadowtile->width, shadowtile->height});
        }
        item["name"] = shadowtile->name;
        if (!shadowtile->shadow) {
            item["shadow"] = false; // без тени (последние штрихи M13d); без поля — с тенью
        }
        items.push_back(std::move(item));
    }
    section["items"] = std::move(items);
    return section;
}

// --- назначения слоёв и клетки документа карты

std::vector<data::LayerSlot> readSlots(const JsonDocument& layer, data::CellKind kind) {
    std::vector<data::LayerSlot> slots;
    const JsonDocument* list = fieldOf(layer, slotsKey(kind));
    if (list == nullptr || !list->is_array()) {
        return slots;
    }
    for (const JsonDocument& item : *list) {
        slots.push_back({stringOr(item, "tilemap"), intOr(item, slotIdKey(kind), 0)});
    }
    return slots;
}

SlotLists readSlotLists(const JsonDocument& layer) {
    SlotLists slots;
    for (const data::CellKind kind : kKinds) {
        slots.of(kind) = readSlots(layer, kind);
    }
    return slots;
}

void writeSlotLists(JsonDocument& layer, const SlotLists& slots) {
    for (const data::CellKind kind : kKinds) {
        const std::vector<data::LayerSlot>& list = slots.of(kind);
        if (list.empty()) {
            layer.erase(slotsKey(kind));
            continue;
        }
        JsonDocument array = JsonDocument::array();
        for (const data::LayerSlot& slot : list) {
            JsonDocument item = JsonDocument::object();
            item["tilemap"] = slot.tilemap;
            item[slotIdKey(kind)] = slot.id;
            array.push_back(std::move(item));
        }
        setOrdered(layer, slotsKey(kind), std::move(array), kLayerKeyOrder);
    }
}

JsonDocument* layerAt(JsonDocument& map, int layer) {
    if (!map.is_object() || !map.contains("layers") || !map["layers"].is_array() || layer < 0 ||
        static_cast<std::size_t>(layer) >= map["layers"].size()) {
        return nullptr;
    }
    JsonDocument& object = map["layers"][static_cast<std::size_t>(layer)];
    return object.is_object() ? &object : nullptr;
}

const JsonDocument* layerAt(const JsonDocument& map, int layer) {
    return layerAt(const_cast<JsonDocument&>(map), layer);
}

std::size_t layerCount(const JsonDocument& map) {
    const JsonDocument* layers = fieldOf(map, "layers");
    return layers != nullptr && layers->is_array() ? layers->size() : 0;
}

// Тайл события из документа графики; пусто — нет.
data::EventTileRef eventTileOf(const JsonDocument& graphic) {
    data::EventTileRef ref;
    const JsonDocument* tile = fieldOf(graphic, "tile");
    if (tile == nullptr || !tile->is_object()) {
        return ref;
    }
    ref.tilemap = stringOr(*tile, "tilemap");
    ref.anitile = intOr(*tile, "anitile", 0);
    ref.tileset = intOr(*tile, "tileset", 0);
    if (const JsonDocument* at = fieldOf(*tile, "at"); at != nullptr && at->is_array() && at->size() == 2 &&
                                                       (*at)[0].is_number_integer() && (*at)[1].is_number_integer()) {
        ref.column = (*at)[0].get<int>();
        ref.row = (*at)[1].get<int>();
    }
    return ref;
}

// Что оставить на карте: назначение, ячейку тайлсета или часть тенетайла (у оставленного назначения), тайл события.
struct Keep {
    std::function<bool(data::CellKind, const data::LayerSlot&)> slot;
    std::function<bool(data::CellKind, const data::LayerSlot&, int, int)> cell;
    std::function<bool(const data::EventTileRef&)> event;
};

struct CleanCount {
    int cells = 0;
    int slots = 0;
    int events = 0;

    [[nodiscard]] bool any() const noexcept { return cells > 0 || slots > 0 || events > 0; }
};

// Убрать с карты то, что не оставляет keep: назначения (номера остальных в клетках сдвигаются), клетки, тайлы
// событий. apply = false — только посчитать.
CleanCount cleanMap(JsonDocument& map, const Keep& keep, bool apply) {
    CleanCount count;
    for (std::size_t layerIndex = 0; layerIndex < layerCount(map); ++layerIndex) {
        JsonDocument* layer = layerAt(map, static_cast<int>(layerIndex));
        if (layer == nullptr) {
            continue;
        }
        const SlotLists before = readSlotLists(*layer);
        SlotLists after;
        // Новый номер назначения по виду и старому номеру; -1 — снято.
        std::array<std::vector<int>, kKinds.size()> renumber;
        for (std::size_t k = 0; k < kKinds.size(); ++k) {
            const std::vector<data::LayerSlot>& list = before.of(kKinds[k]);
            for (const data::LayerSlot& slot : list) {
                if (keep.slot(kKinds[k], slot)) {
                    renumber[k].push_back(static_cast<int>(after.of(kKinds[k]).size()));
                    after.of(kKinds[k]).push_back(slot);
                } else {
                    renumber[k].push_back(-1);
                    ++count.slots;
                }
            }
        }
        const auto tiles = layer->find("tiles");
        if (tiles != layer->end() && tiles->is_array()) {
            for (JsonDocument& value : *tiles) {
                if (!value.is_number_integer()) {
                    continue;
                }
                const int code = value.get<int>();
                const data::CellKind kind = data::cellKind(code);
                if (kind == data::CellKind::Empty) {
                    continue;
                }
                const std::size_t k = kindIndex(kind);
                const int slot = data::cellSlot(code);
                const int moved = static_cast<std::size_t>(slot) < renumber[k].size()
                                      ? renumber[k][static_cast<std::size_t>(slot)]
                                      : -1;
                bool cleared = moved < 0;
                if (!cleared && kind == data::CellKind::Tile) {
                    cleared = !keep.cell(kind, before.tilesets[static_cast<std::size_t>(slot)], data::tileColumn(code),
                                         data::tileRow(code));
                } else if (!cleared && kind == data::CellKind::Shadowtile) {
                    cleared = !keep.cell(kind, before.shadowtiles[static_cast<std::size_t>(slot)],
                                         data::partColumn(code), data::partRow(code));
                }
                int recoded = code;
                if (cleared) {
                    recoded = data::kNoTile;
                    ++count.cells;
                } else if (moved != slot) {
                    switch (kind) {
                    case data::CellKind::Tile:
                        recoded = data::tileCode(moved, data::tileColumn(code), data::tileRow(code));
                        break;
                    case data::CellKind::Autotile:
                        recoded = data::autotileCode(moved);
                        break;
                    case data::CellKind::Anitile:
                        recoded = data::anitileCode(moved);
                        break;
                    case data::CellKind::Shadowtile:
                        recoded = data::shadowtileCode(moved, data::partColumn(code), data::partRow(code));
                        break;
                    case data::CellKind::Empty:
                        break;
                    }
                }
                if (apply && recoded != code) {
                    value = recoded;
                }
            }
        }
        if (apply && after != before) {
            writeSlotLists(*layer, after);
        }
    }
    const auto events = map.find("events");
    if (events != map.end() && events->is_array()) {
        for (JsonDocument& event : *events) {
            const auto pages = event.is_object() ? event.find("pages") : event.end();
            if (!event.is_object() || pages == event.end() || !pages->is_array()) {
                continue;
            }
            for (JsonDocument& page : *pages) {
                const auto graphic = page.is_object() ? page.find("graphic") : page.end();
                if (!page.is_object() || graphic == page.end() || !graphic->is_object()) {
                    continue;
                }
                const data::EventTileRef ref = eventTileOf(*graphic);
                if (ref.empty() || keep.event(ref)) {
                    continue;
                }
                ++count.events;
                if (apply) {
                    graphic->erase("tile");
                }
            }
        }
    }
    return count;
}

// Что тайлмап after оставляет картам от тайлмапа id (after — nullptr: ничего).
Keep keepFor(std::string_view id, const data::TilemapDef* after) {
    Keep keep;
    keep.slot = [id, after](data::CellKind kind, const data::LayerSlot& slot) {
        if (slot.tilemap != id) {
            return true;
        }
        if (after == nullptr) {
            return false;
        }
        switch (kind) {
        case data::CellKind::Tile:
            return after->tileset(slot.id) != nullptr;
        case data::CellKind::Autotile:
            return after->autotile(slot.id) != nullptr;
        case data::CellKind::Anitile:
            return after->anitile(slot.id) != nullptr;
        case data::CellKind::Shadowtile:
            return after->shadowtile(slot.id) != nullptr;
        case data::CellKind::Empty:
            break;
        }
        return false;
    };
    keep.cell = [id, after](data::CellKind kind, const data::LayerSlot& slot, int column, int row) {
        if (slot.tilemap != id) {
            return true;
        }
        if (kind == data::CellKind::Shadowtile) {
            // Часть тенетайла: он есть, часть — в его размере, ячейка палитры заполнена.
            const data::ShadowtileDef* shadowtile = after == nullptr ? nullptr : after->shadowtile(slot.id);
            return shadowtile != nullptr && column < shadowtile->width && row < shadowtile->height &&
                   after->shadowtilePalette.cell(shadowtile->x + column, shadowtile->y + row) != nullptr;
        }
        const data::TilesetDef* tileset = after == nullptr ? nullptr : after->tileset(slot.id);
        const data::PaletteCell* cell = tileset == nullptr ? nullptr : tileset->cell(column, row);
        return cell != nullptr && cell->filled;
    };
    keep.event = [id, after](const data::EventTileRef& ref) {
        if (ref.tilemap != id) {
            return true;
        }
        if (after == nullptr) {
            return false;
        }
        if (ref.anitile > 0) {
            return after->anitile(ref.anitile) != nullptr;
        }
        const data::TilesetDef* tileset = after->tileset(ref.tileset);
        const data::PaletteCell* cell = tileset == nullptr ? nullptr : tileset->cell(ref.column, ref.row);
        return cell != nullptr && cell->filled;
    };
    return keep;
}

// Пройти по документам карт дерева: path, ID карты, документ.
template <class Visit> void forEachMap(EditorProject& project, Visit&& visit) {
    for (const data::MapIndexEntry& entry : project.mapIndex().maps) {
        const std::string path = std::string(kMapsDir) + entry.file;
        if (const JsonDocument* map = project.document(path); map != nullptr && map->is_object()) {
            visit(path, entry.id, *map);
        }
    }
}

bool mapHasTilemap(const JsonDocument& map, std::string_view id) {
    const std::vector<std::string> ids = mapTilemaps(map);
    return std::find(ids.begin(), ids.end(), id) != ids.end();
}

} // namespace

std::string tilemapPath(std::string_view id) {
    return std::string(kTilemapsDir) + std::string(id) + ".json";
}

JsonDocument tilemapDocument(const data::TilemapDef& tilemap) {
    JsonDocument document = JsonDocument::object();
    document["format"] = "rccfrg.tilemap";
    document["version"] = 1;
    storeTilemap(document, tilemap);
    return document;
}

void storeTilemap(JsonDocument& document, const data::TilemapDef& tilemap) {
    if (!document.is_object()) {
        document = JsonDocument::object();
    }
    setOrdered(document, "id", tilemap.id, kTilemapKeyOrder);
    setOrdered(document, "name", tilemap.name, kTilemapKeyOrder);
    JsonDocument images = JsonDocument::array();
    for (const data::MasterImage& image : tilemap.images) {
        JsonDocument item = JsonDocument::object();
        item["path"] = image.path;
        if (image.margin != 0) {
            item["margin"] = image.margin;
        }
        if (image.spacing != 0) {
            item["spacing"] = image.spacing;
        }
        images.push_back(std::move(item));
    }
    setOrdered(document, "images", std::move(images), kTilemapKeyOrder);
    JsonDocument tilesets = JsonDocument::array();
    for (const data::TilesetDef& tileset : tilemap.tilesets) {
        tilesets.push_back(tilesetJson(tileset));
    }
    setOrdered(document, "tilesets", std::move(tilesets), kTilemapKeyOrder);
    setOrdered(document, "autotiles", autotilesJson(tilemap), kTilemapKeyOrder);
    setOrdered(document, "anitiles", anitilesJson(tilemap), kTilemapKeyOrder);
    // Тенетайлы (доработка M13d) — с версии 3, свет тайла — с версии 2; тайлмап без них остаётся версии 1 (его читает
    // и движок до M13d), раздела без тенетайлов в файле нет. Версия не понижается: убранный свет не меняет файл сверх
    // самого свойства.
    int version = usesLight(tilemap) || paletteLight(tilemap.shadowtilePalette) ? 2 : 1;
    if (usesShadowtiles(tilemap)) {
        setOrdered(document, "shadowtiles", shadowtilesJson(tilemap), kTilemapKeyOrder);
        version = 3;
    } else {
        document.erase("shadowtiles");
    }
    if (usesItemShadow(tilemap)) {
        version = 3; // анитайл или автотайл с тенью
    }
    if (intOr(document, "version", 1) < version) {
        document["version"] = version;
    }
}

std::optional<data::TilemapDef> tilemapOf(const JsonDocument& document, std::string* error) {
    const std::string text = data::writeJson(document, data::JsonStyle::Compact);
    data::LoadResult<data::TilemapDef> parsed = data::parseTilemap(bytesOf(text), "tilemap");
    if (!parsed) {
        if (error != nullptr) {
            *error = parsed.error;
        }
        return std::nullopt;
    }
    return std::move(parsed.value);
}

data::TilemapDef newTilemap(const std::string& id, const std::string& name, const std::string& image) {
    data::TilemapDef tilemap;
    tilemap.id = id;
    tilemap.name = name;
    tilemap.images.push_back({image, 0, 0});
    data::TilesetDef tileset;
    tileset.id = 1;
    tileset.name = core::msg("tilemap.defaultTileset", "Тайлсет {0}", 1);
    tileset.resize(8, 8);
    tilemap.tilesets.push_back(std::move(tileset));
    tilemap.autotilePalette = {8, 1};
    tilemap.anitilePalette = {8, 1};
    return tilemap;
}

JsonDocument tilemapIndexDocument(const std::vector<std::string>& ids) {
    JsonDocument document = JsonDocument::object();
    document["format"] = "rccfrg.tilemap-index";
    document["version"] = 1;
    JsonDocument list = JsonDocument::array();
    for (const std::string& id : ids) {
        list.push_back(id);
    }
    document["tilemaps"] = std::move(list);
    return document;
}

std::vector<std::string> tilemapIds(EditorProject& project) {
    std::vector<std::string> ids;
    const JsonDocument* index = project.document(kTilemapIndexPath);
    const JsonDocument* list = index == nullptr ? nullptr : fieldOf(*index, "tilemaps");
    if (list == nullptr || !list->is_array()) {
        return ids;
    }
    for (const JsonDocument& item : *list) {
        if (item.is_string()) {
            ids.push_back(item.get<std::string>());
        }
    }
    return ids;
}

std::string uniqueTilemapId(EditorProject& project, std::string_view base) {
    const std::vector<std::string> ids = tilemapIds(project);
    for (int n = 1;; ++n) {
        std::string id(base);
        if (n > 1) {
            id += std::to_string(n);
        }
        if (std::find(ids.begin(), ids.end(), id) == ids.end() && !project.exists(tilemapPath(id))) {
            return id;
        }
    }
}

bool createTilemap(EditorProject& project, Transaction& edit, const data::TilemapDef& tilemap, std::string& error) {
    if (!data::isTilemapId(tilemap.id)) {
        error = core::msg("tilemap.badId", "ID тайлмапа — латинские буквы, цифры, «-» и «_» (это имя его файла)");
        return false;
    }
    std::vector<std::string> ids = tilemapIds(project);
    if (std::find(ids.begin(), ids.end(), tilemap.id) != ids.end()) {
        error = core::msg("tilemap.tilemapTaken", "тайлмап \"{0}\" уже есть в списке", tilemap.id);
        return false;
    }
    const std::string path = tilemapPath(tilemap.id);
    edit.touch(path);
    edit.touch(std::string(kTilemapIndexPath));
    if (!project.createDocument(path, tilemapDocument(tilemap), error)) {
        return false;
    }
    ids.push_back(tilemap.id);
    if (JsonDocument* index = project.edit(kTilemapIndexPath); index != nullptr && index->is_object()) {
        (*index)["tilemaps"] = tilemapIndexDocument(ids)["tilemaps"];
    } else {
        project.setDocument(kTilemapIndexPath, tilemapIndexDocument(ids));
    }
    return true;
}

bool renameTilemap(EditorProject& project, Transaction& edit, std::string_view from, const std::string& to,
                   std::string& error) {
    if (from == to) {
        return true;
    }
    if (!data::isTilemapId(to)) {
        error = core::msg("tilemap.badId", "ID тайлмапа — латинские буквы, цифры, «-» и «_» (это имя его файла)");
        return false;
    }
    std::vector<std::string> ids = tilemapIds(project);
    if (std::find(ids.begin(), ids.end(), to) != ids.end() || project.exists(tilemapPath(to))) {
        error = core::msg("tilemap.tilemapTaken", "тайлмап \"{0}\" уже есть в списке", to);
        return false;
    }
    const std::string oldPath = tilemapPath(from);
    const JsonDocument* document = project.document(oldPath, &error);
    if (document == nullptr) {
        return false;
    }
    JsonDocument renamed = *document;
    renamed["id"] = to;
    const std::string newPath = tilemapPath(to);
    edit.touch(oldPath);
    edit.touch(newPath);
    edit.touch(std::string(kTilemapIndexPath));
    project.setDocument(newPath, std::move(renamed));
    project.setDocument(oldPath, std::nullopt);
    std::replace(ids.begin(), ids.end(), std::string(from), to);
    if (JsonDocument* index = project.edit(kTilemapIndexPath); index != nullptr && index->is_object()) {
        (*index)["tilemaps"] = tilemapIndexDocument(ids)["tilemaps"];
    }
    // Ссылки карт.
    std::vector<std::string> paths;
    forEachMap(project, [&](const std::string& path, const std::string&, const JsonDocument& map) {
        if (mapHasTilemap(map, from)) {
            paths.push_back(path);
        }
    });
    for (const std::string& path : paths) {
        edit.touch(path);
        JsonDocument* map = project.edit(path);
        if (map == nullptr) {
            continue;
        }
        for (JsonDocument& id : (*map)["tilemaps"]) {
            if (id.is_string() && id.get<std::string>() == from) {
                id = to;
            }
        }
        for (std::size_t layer = 0; layer < layerCount(*map); ++layer) {
            JsonDocument* object = layerAt(*map, static_cast<int>(layer));
            if (object == nullptr) {
                continue;
            }
            for (const data::CellKind kind : kKinds) {
                const auto list = object->find(slotsKey(kind));
                if (list == object->end() || !list->is_array()) {
                    continue;
                }
                for (JsonDocument& slot : *list) {
                    if (slot.is_object() && stringOr(slot, "tilemap") == from) {
                        slot["tilemap"] = to;
                    }
                }
            }
        }
        const auto events = map->find("events");
        if (events == map->end() || !events->is_array()) {
            continue;
        }
        for (JsonDocument& event : *events) {
            if (!event.is_object() || !event.contains("pages") || !event["pages"].is_array()) {
                continue;
            }
            for (JsonDocument& page : event["pages"]) {
                if (page.is_object() && page.contains("graphic") && page["graphic"].is_object() &&
                    page["graphic"].contains("tile") && page["graphic"]["tile"].is_object() &&
                    stringOr(page["graphic"]["tile"], "tilemap") == from) {
                    page["graphic"]["tile"]["tilemap"] = to;
                }
            }
        }
    }
    return true;
}

void deleteTilemap(EditorProject& project, Transaction& edit, std::string_view id) {
    std::vector<std::string> paths;
    forEachMap(project, [&](const std::string& path, const std::string&, const JsonDocument& map) {
        if (mapHasTilemap(map, id)) {
            paths.push_back(path);
        }
    });
    for (const std::string& path : paths) {
        edit.touch(path);
        if (JsonDocument* map = project.edit(path)) {
            removeMapTilemap(*map, id);
        }
    }
    const std::string path = tilemapPath(id);
    edit.touch(path);
    edit.touch(std::string(kTilemapIndexPath));
    project.setDocument(path, std::nullopt);
    std::vector<std::string> ids = tilemapIds(project);
    ids.erase(std::remove(ids.begin(), ids.end(), std::string(id)), ids.end());
    if (JsonDocument* index = project.edit(kTilemapIndexPath); index != nullptr && index->is_object()) {
        (*index)["tilemaps"] = tilemapIndexDocument(ids)["tilemaps"];
    }
}

std::vector<TileLoss> tilemapLosses(EditorProject& project, std::string_view id, const data::TilemapDef* after) {
    std::vector<TileLoss> losses;
    const Keep keep = keepFor(id, after);
    forEachMap(project, [&](const std::string& path, const std::string& mapId, const JsonDocument& map) {
        if (!mapHasTilemap(map, id)) {
            return;
        }
        const CleanCount count = cleanMap(const_cast<JsonDocument&>(map), keep, false);
        if (count.any()) {
            losses.push_back({mapId, path, count.cells, count.slots, count.events});
        }
    });
    return losses;
}

void applyTilemap(EditorProject& project, Transaction& edit, const data::TilemapDef& after) {
    const std::string path = tilemapPath(after.id);
    for (const TileLoss& loss : tilemapLosses(project, after.id, &after)) {
        edit.touch(loss.path);
        if (JsonDocument* map = project.edit(loss.path)) {
            cleanMap(*map, keepFor(after.id, &after), true);
        }
    }
    edit.touch(path);
    if (JsonDocument* document = project.edit(path)) {
        storeTilemap(*document, after);
    } else {
        project.setDocument(path, tilemapDocument(after));
    }
}

std::vector<std::string> tilemapMaps(EditorProject& project, std::string_view id) {
    std::vector<std::string> maps;
    forEachMap(project, [&](const std::string&, const std::string& mapId, const JsonDocument& map) {
        if (mapHasTilemap(map, id)) {
            maps.push_back(mapId);
        }
    });
    return maps;
}

const std::vector<data::LayerSlot>& SlotLists::of(data::CellKind kind) const noexcept {
    switch (kind) {
    case data::CellKind::Autotile:
        return autotiles;
    case data::CellKind::Anitile:
        return anitiles;
    case data::CellKind::Shadowtile:
        return shadowtiles;
    case data::CellKind::Tile:
    case data::CellKind::Empty:
        break;
    }
    return tilesets;
}

std::vector<data::LayerSlot>& SlotLists::of(data::CellKind kind) noexcept {
    return const_cast<std::vector<data::LayerSlot>&>(std::as_const(*this).of(kind));
}

SlotLists slotsOf(const data::TileLayerDef& layer) {
    return {layer.tilesets, layer.autotiles, layer.anitiles, layer.shadowtiles};
}

SlotLists layerSlots(const JsonDocument& map, int layer) {
    const JsonDocument* object = layerAt(map, layer);
    return object == nullptr ? SlotLists{} : readSlotLists(*object);
}

void setLayerSlots(JsonDocument& map, int layer, const SlotLists& slots) {
    if (JsonDocument* object = layerAt(map, layer)) {
        writeSlotLists(*object, slots);
    }
}

std::vector<std::string> mapTilemaps(const JsonDocument& map) {
    std::vector<std::string> ids;
    const JsonDocument* list = fieldOf(map, "tilemaps");
    if (list == nullptr || !list->is_array()) {
        return ids;
    }
    for (const JsonDocument& item : *list) {
        if (item.is_string()) {
            ids.push_back(item.get<std::string>());
        }
    }
    return ids;
}

bool addMapTilemap(JsonDocument& map, const std::string& id) {
    std::vector<std::string> ids = mapTilemaps(map);
    if (std::find(ids.begin(), ids.end(), id) != ids.end() ||
        ids.size() >= static_cast<std::size_t>(data::kMaxMapTilemaps)) {
        return false;
    }
    ids.push_back(id);
    JsonDocument list = JsonDocument::array();
    for (const std::string& item : ids) {
        list.push_back(item);
    }
    map["tilemaps"] = std::move(list);
    return true;
}

int removeMapTilemap(JsonDocument& map, std::string_view id) {
    const int cleared = cleanMap(map, keepFor(id, nullptr), true).cells;
    std::vector<std::string> ids = mapTilemaps(map);
    ids.erase(std::remove(ids.begin(), ids.end(), std::string(id)), ids.end());
    JsonDocument list = JsonDocument::array();
    for (const std::string& item : ids) {
        list.push_back(item);
    }
    map["tilemaps"] = std::move(list);
    return cleared;
}

int mapTilemapUses(const JsonDocument& map, std::string_view id) {
    const CleanCount count = cleanMap(const_cast<JsonDocument&>(map), keepFor(id, nullptr), false);
    return count.cells + count.events;
}

void moveMapTilemap(JsonDocument& map, int index, int delta) {
    std::vector<std::string> ids = mapTilemaps(map);
    const int target = index + delta;
    if (index < 0 || target < 0 || static_cast<std::size_t>(index) >= ids.size() ||
        static_cast<std::size_t>(target) >= ids.size()) {
        return;
    }
    std::swap(ids[static_cast<std::size_t>(index)], ids[static_cast<std::size_t>(target)]);
    JsonDocument list = JsonDocument::array();
    for (const std::string& item : ids) {
        list.push_back(item);
    }
    map["tilemaps"] = std::move(list);
}

int addLayerSlot(JsonDocument& map, int layer, data::CellKind kind, const data::LayerSlot& slot) {
    SlotLists slots = layerSlots(map, layer);
    std::vector<data::LayerSlot>& list = slots.of(kind);
    if (const auto found = std::find(list.begin(), list.end(), slot); found != list.end()) {
        return static_cast<int>(found - list.begin());
    }
    if (list.size() >= static_cast<std::size_t>(data::maxLayerSlots(kind)) || layerAt(map, layer) == nullptr) {
        return -1;
    }
    list.push_back(slot);
    setLayerSlots(map, layer, slots);
    return static_cast<int>(list.size()) - 1;
}

int removeLayerSlot(JsonDocument& map, int layer, data::CellKind kind, int index) {
    JsonDocument* object = layerAt(map, layer);
    if (object == nullptr) {
        return 0;
    }
    // Чистится только этот слой: остальные слои — в «оставить всё».
    JsonDocument single = JsonDocument::object();
    single["layers"] = JsonDocument::array({std::move(*object)});
    int position = 0;
    Keep keep;
    keep.slot = [&](data::CellKind slotKind, const data::LayerSlot&) {
        if (slotKind != kind) {
            return true;
        }
        return position++ != index;
    };
    keep.cell = [](data::CellKind, const data::LayerSlot&, int, int) { return true; };
    keep.event = [](const data::EventTileRef&) { return true; };
    const int cleared = cleanMap(single, keep, true).cells;
    *object = std::move(single["layers"][0]);
    return cleared;
}

int layerSlotUses(const JsonDocument& map, int layer, data::CellKind kind, int index) {
    const JsonDocument* object = layerAt(map, layer);
    const JsonDocument* tiles = object == nullptr ? nullptr : fieldOf(*object, "tiles");
    if (tiles == nullptr || !tiles->is_array()) {
        return 0;
    }
    int count = 0;
    for (const JsonDocument& value : *tiles) {
        if (value.is_number_integer() && data::cellKind(value.get<int>()) == kind &&
            data::cellSlot(value.get<int>()) == index) {
            ++count;
        }
    }
    return count;
}

TileRef tileRefOf(const SlotLists& slots, int code) {
    TileRef ref;
    const data::CellKind kind = data::cellKind(code);
    const auto slot = static_cast<std::size_t>(data::cellSlot(code));
    if (kind == data::CellKind::Empty || slot >= slots.of(kind).size()) {
        return ref;
    }
    ref.kind = kind;
    ref.slot = slots.of(kind)[slot];
    if (kind == data::CellKind::Tile) {
        ref.column = data::tileColumn(code);
        ref.row = data::tileRow(code);
    } else if (kind == data::CellKind::Shadowtile) {
        ref.column = data::partColumn(code);
        ref.row = data::partRow(code);
    }
    return ref;
}

std::optional<int> codeOf(SlotLists& slots, const TileRef& ref, bool add) {
    if (ref.kind == data::CellKind::Empty) {
        return data::kNoTile;
    }
    std::vector<data::LayerSlot>& list = slots.of(ref.kind);
    auto found = std::find(list.begin(), list.end(), ref.slot);
    if (found == list.end()) {
        if (!add || list.size() >= static_cast<std::size_t>(data::maxLayerSlots(ref.kind))) {
            return std::nullopt;
        }
        list.push_back(ref.slot);
        found = list.end() - 1;
    }
    const int slot = static_cast<int>(found - list.begin());
    switch (ref.kind) {
    case data::CellKind::Tile:
        return data::tileCode(slot, ref.column, ref.row);
    case data::CellKind::Autotile:
        return data::autotileCode(slot);
    case data::CellKind::Anitile:
        return data::anitileCode(slot);
    case data::CellKind::Shadowtile:
        return data::shadowtileCode(slot, ref.column, ref.row);
    case data::CellKind::Empty:
        break;
    }
    return data::kNoTile;
}

TileBlock translateBlock(const TileBlock& block, const SlotLists& from, SlotLists& to, int& skipped) {
    TileBlock result = block;
    for (int& value : result.cells) {
        if (value == data::kNoTile) {
            continue;
        }
        const TileRef ref = tileRefOf(from, value);
        const std::optional<int> code = codeOf(to, ref, true);
        if (!code || (ref.kind == data::CellKind::Empty && value != data::kNoTile)) {
            ++skipped;
            value = data::kNoTile;
            continue;
        }
        value = *code;
    }
    return result;
}

int replaceMapTiles(JsonDocument& map, std::optional<int> layer, const TileRef& from, const TileRef& to,
                    int* skippedLayers) {
    int replaced = 0;
    for (std::size_t index = 0; index < layerCount(map); ++index) {
        if (layer && *layer != static_cast<int>(index)) {
            continue;
        }
        JsonDocument* object = layerAt(map, static_cast<int>(index));
        if (object == nullptr || !object->contains("tiles") || !(*object)["tiles"].is_array()) {
            continue;
        }
        SlotLists slots = readSlotLists(*object);
        const std::optional<int> fromCode = codeOf(slots, from, false);
        if (!fromCode || countMapTiles(map, static_cast<int>(index), from) == 0) {
            continue;
        }
        const std::optional<int> toCode = codeOf(slots, to, true);
        if (!toCode) {
            if (skippedLayers != nullptr) {
                ++*skippedLayers;
            }
            continue;
        }
        writeSlotLists(*object, slots);
        for (JsonDocument& value : (*object)["tiles"]) {
            if (value.is_number_integer() && value.get<int>() == *fromCode) {
                value = *toCode;
                ++replaced;
            }
        }
    }
    return replaced;
}

int countMapTiles(const JsonDocument& map, std::optional<int> layer, const TileRef& ref) {
    int count = 0;
    for (std::size_t index = 0; index < layerCount(map); ++index) {
        if (layer && *layer != static_cast<int>(index)) {
            continue;
        }
        const JsonDocument* object = layerAt(map, static_cast<int>(index));
        const JsonDocument* tiles = object == nullptr ? nullptr : fieldOf(*object, "tiles");
        if (tiles == nullptr || !tiles->is_array()) {
            continue;
        }
        SlotLists slots = readSlotLists(*object);
        const std::optional<int> code = codeOf(slots, ref, false);
        if (!code) {
            continue;
        }
        for (const JsonDocument& value : *tiles) {
            if (value.is_number_integer() && value.get<int>() == *code) {
                ++count;
            }
        }
    }
    return count;
}

} // namespace rccfrg::editor
