#include <rccfrg/editor/event_documents.hpp>

#include <rccfrg/core/message.hpp>

#include <rccfrg/editor/project.hpp>

#include <rccfrg/data/strings.hpp>

#include <algorithm>
#include <cstdint>

namespace rccfrg::editor {

namespace {

// Список общих событий не разбирается как JSON: новый список затёр бы его при сохранении, а удаление
// файла события оставило бы запись о нём.
std::string brokenIndexError() {
    return core::msg("editor.unparsed", "{0} не разбирается — исправьте его (панель «Проверка» → файл)",
                     std::string(kCommonIndexPath));
}

JsonDocument* eventsOf(JsonDocument& map) {
    if (!map.is_object()) {
        return nullptr;
    }
    if (!map.contains("events") || !map["events"].is_array()) {
        map["events"] = JsonDocument::array();
    }
    return &map["events"];
}

JsonDocument* pagesOf(JsonDocument& event) {
    if (!event.is_object()) {
        return nullptr;
    }
    if (!event.contains("pages") || !event["pages"].is_array()) {
        setOrdered(event, "pages", JsonDocument::array(), kEventKeyOrder);
    }
    return &event["pages"];
}

} // namespace

int eventIndex(const JsonDocument& map, int id) {
    const JsonDocument* events = fieldOf(map, "events");
    if (events == nullptr || !events->is_array()) {
        return -1;
    }
    for (std::size_t i = 0; i < events->size(); ++i) {
        if (intOr((*events)[i], "id", 0) == id) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

int eventAt(const JsonDocument& map, int x, int y) {
    const JsonDocument* events = fieldOf(map, "events");
    if (events == nullptr || !events->is_array()) {
        return 0;
    }
    for (std::size_t i = events->size(); i-- > 0;) {
        const JsonDocument& event = (*events)[i];
        if (intOr(event, "x", -1) == x && intOr(event, "y", -1) == y) {
            return intOr(event, "id", 0);
        }
    }
    return 0;
}

int nextEventId(const JsonDocument& map) {
    int highest = 0;
    if (const JsonDocument* events = fieldOf(map, "events"); events != nullptr && events->is_array()) {
        for (const JsonDocument& event : *events) {
            highest = std::max(highest, intOr(event, "id", 0));
        }
    }
    return highest + 1;
}

JsonPointer eventPointer(int index) {
    return JsonPointer("/events") / static_cast<std::size_t>(index);
}

JsonDocument newEventPage() {
    JsonDocument page = JsonDocument::object();
    page["commands"] = JsonDocument::array();
    return page;
}

JsonDocument newEvent(int id, const std::string& name, int x, int y) {
    JsonDocument event = JsonDocument::object();
    event["id"] = id;
    event["name"] = name;
    event["x"] = x;
    event["y"] = y;
    event["pages"] = JsonDocument::array({newEventPage()});
    return event;
}

int addEvent(JsonDocument& map, JsonDocument event, int x, int y) {
    JsonDocument* events = eventsOf(map);
    if (events == nullptr) {
        return 0;
    }
    const int id = nextEventId(map);
    if (!event.is_object()) {
        event = newEvent(id, {}, x, y);
    }
    setOrdered(event, "id", id, kEventKeyOrder);
    setOrdered(event, "x", x, kEventKeyOrder);
    setOrdered(event, "y", y, kEventKeyOrder);
    if (!event.contains("pages") || !event["pages"].is_array() || event["pages"].empty()) {
        setOrdered(event, "pages", JsonDocument::array({newEventPage()}), kEventKeyOrder);
    }
    events->push_back(std::move(event));
    return id;
}

namespace {

// Тайл графики события ("tilemap" и "tileset" с "at" или "anitile") есть в тайлмапах карты mapTilemaps.
bool eventTileAvailable(const JsonDocument& tile, const JsonDocument& mapTilemaps,
                        const data::TilemapDatabase& tilemaps) {
    if (!tile.is_object()) {
        return false;
    }
    const std::string id = stringOr(tile, "tilemap");
    const bool onMap =
        mapTilemaps.is_array() && std::any_of(mapTilemaps.begin(), mapTilemaps.end(), [&](const JsonDocument& entry) {
            return entry.is_string() && entry.get<std::string>() == id;
        });
    const data::TilemapDef* tilemap = onMap ? tilemaps.find(id) : nullptr;
    if (tilemap == nullptr) {
        return false;
    }
    if (tile.contains("anitile")) {
        return tilemap->anitile(intOr(tile, "anitile", 0)) != nullptr;
    }
    const data::TilesetDef* tileset = tilemap->tileset(intOr(tile, "tileset", 0));
    const JsonDocument* at = tile.contains("at") ? &tile["at"] : nullptr;
    if (tileset == nullptr || at == nullptr || !at->is_array() || at->size() != 2 || !(*at)[0].is_number_integer() ||
        !(*at)[1].is_number_integer()) {
        return false;
    }
    return tileset->cell((*at)[0].get<int>(), (*at)[1].get<int>()) != nullptr;
}

} // namespace

PastedEvents pasteEvents(JsonDocument& map, const JsonDocument& items, int x, int y, int width, int height,
                         const data::TilemapDatabase& tilemaps) {
    PastedEvents result;
    const JsonDocument mapTilemaps = map.contains("tilemaps") ? map["tilemaps"] : JsonDocument::array();
    if (!items.is_array() || items.empty() || width <= 0 || height <= 0) {
        return result;
    }
    // События встают вокруг клетки (x, y) так же, как стояли относительно первого из них.
    const int baseX = intOr(items[0], "x", 0);
    const int baseY = intOr(items[0], "y", 0);
    for (const JsonDocument& item : items) {
        JsonDocument event = item;
        if (event.is_object() && event.contains("pages") && event["pages"].is_array()) {
            for (JsonDocument& page : event["pages"]) {
                if (!page.is_object() || !page.contains("graphic") || !page["graphic"].is_object()) {
                    continue;
                }
                JsonDocument& graphic = page["graphic"];
                if (graphic.contains("tile") && !eventTileAvailable(graphic["tile"], mapTilemaps, tilemaps)) {
                    graphic.erase("tile");
                    ++result.droppedTiles;
                }
            }
        }
        const int cellX = std::clamp(x + intOr(item, "x", baseX) - baseX, 0, width - 1);
        const int cellY = std::clamp(y + intOr(item, "y", baseY) - baseY, 0, height - 1);
        const int id = addEvent(map, std::move(event), cellX, cellY);
        result.first = result.first == 0 ? id : result.first;
    }
    return result;
}

bool moveEvent(JsonDocument& map, int id, int x, int y) {
    const int index = eventIndex(map, id);
    if (index < 0) {
        return false;
    }
    JsonDocument& event = map["events"][static_cast<std::size_t>(index)];
    if (intOr(event, "x", -1) == x && intOr(event, "y", -1) == y) {
        return false;
    }
    setOrdered(event, "x", x, kEventKeyOrder);
    setOrdered(event, "y", y, kEventKeyOrder);
    return true;
}

bool removeEvent(JsonDocument& map, int id) {
    const int index = eventIndex(map, id);
    if (index < 0) {
        return false;
    }
    map["events"].erase(static_cast<std::size_t>(index));
    return true;
}

void insertPage(JsonDocument& event, std::size_t index, JsonDocument page) {
    JsonDocument* pages = pagesOf(event);
    if (pages == nullptr) {
        return;
    }
    index = std::min(index, pages->size());
    pages->insert(pages->begin() + static_cast<std::ptrdiff_t>(index), std::move(page));
}

bool removePage(JsonDocument& event, std::size_t index) {
    JsonDocument* pages = pagesOf(event);
    if (pages == nullptr || pages->size() <= 1 || index >= pages->size()) {
        return false;
    }
    pages->erase(index);
    return true;
}

bool movePage(JsonDocument& event, std::size_t index, int delta) {
    JsonDocument* pages = pagesOf(event);
    if (pages == nullptr || index >= pages->size()) {
        return false;
    }
    const auto target = static_cast<long long>(index) + delta;
    if (target < 0 || target >= static_cast<long long>(pages->size()) || delta == 0) {
        return false;
    }
    JsonDocument page = (*pages)[index];
    pages->erase(index);
    pages->insert(pages->begin() + static_cast<std::ptrdiff_t>(target), std::move(page));
    return true;
}

std::size_t pageCount(const JsonDocument& event) {
    const JsonDocument* pages = fieldOf(event, "pages");
    return pages != nullptr && pages->is_array() ? pages->size() : 0;
}

std::string commonEventPath(int id) {
    return "data/common-events/" + std::to_string(id) + ".json";
}

JsonDocument newCommonEventIndex() {
    JsonDocument index = JsonDocument::object();
    index["format"] = "rccfrg.common-events";
    index["version"] = 1;
    index["events"] = JsonDocument::array();
    return index;
}

JsonDocument newCommonEvent(int id, const std::string& name) {
    JsonDocument event = JsonDocument::object();
    event["format"] = "rccfrg.common-event";
    event["version"] = 1;
    event["id"] = id;
    event["name"] = name;
    event["trigger"] = "none";
    event["commands"] = JsonDocument::array();
    return event;
}

std::vector<int> commonEventIds(const JsonDocument& index) {
    std::vector<int> ids;
    if (const JsonDocument* events = fieldOf(index, "events"); events != nullptr && events->is_array()) {
        for (const JsonDocument& id : *events) {
            if (id.is_number_integer()) {
                ids.push_back(id.get<int>());
            }
        }
    }
    return ids;
}

int nextCommonEventId(const JsonDocument& index) {
    int highest = 0;
    for (const int id : commonEventIds(index)) {
        highest = std::max(highest, id);
    }
    return highest + 1;
}

void addCommonEventId(JsonDocument& index, int id) {
    if (!index.is_object()) {
        index = newCommonEventIndex();
    }
    if (!index.contains("events") || !index["events"].is_array()) {
        index["events"] = JsonDocument::array();
    }
    index["events"].push_back(id);
}

bool removeCommonEventId(JsonDocument& index, int id) {
    if (!index.is_object() || !index.contains("events") || !index["events"].is_array()) {
        return false;
    }
    JsonDocument& events = index["events"];
    for (std::size_t i = 0; i < events.size(); ++i) {
        if (events[i].is_number_integer() && events[i].get<int>() == id) {
            events.erase(i);
            return true;
        }
    }
    return false;
}

int newCommonEventId(EditorProject& project, std::string& error) {
    const std::string indexPath(kCommonIndexPath);
    if (project.broken(indexPath)) {
        error = brokenIndexError();
        return 0;
    }
    const JsonDocument* index = project.document(indexPath);
    int id = index != nullptr ? nextCommonEventId(*index) : 1;
    while (project.exists(commonEventPath(id))) {
        ++id;
    }
    return id;
}

bool addCommonEvent(EditorProject& project, int id, const std::string& name, std::string& error) {
    const std::string indexPath(kCommonIndexPath);
    const std::string path = commonEventPath(id);
    // Всё проверить до правок: не созданное событие не оставляет запись в списке.
    if (project.broken(indexPath)) {
        error = brokenIndexError();
        return false;
    }
    if (project.exists(path)) {
        error = core::msg("editor.fileExists", "{0}: файл уже есть", path);
        return false;
    }
    if (project.document(indexPath) == nullptr && !project.createDocument(indexPath, newCommonEventIndex(), error)) {
        return false;
    }
    addCommonEventId(*project.edit(indexPath), id);
    return project.createDocument(path, newCommonEvent(id, name), error);
}

bool removeCommonEvent(EditorProject& project, int id, std::string& error) {
    const std::string indexPath(kCommonIndexPath);
    if (project.broken(indexPath)) {
        error = brokenIndexError();
        return false;
    }
    const JsonDocument* index = project.document(indexPath);
    const std::vector<int> ids = index != nullptr ? commonEventIds(*index) : std::vector<int>{};
    if (std::find(ids.begin(), ids.end(), id) == ids.end()) {
        error = core::msg("editor.noCommonEvent", "общего события #{0} нет в {1}", id, indexPath);
        return false;
    }
    removeCommonEventId(*project.edit(indexPath), id);
    project.setDocument(commonEventPath(id), std::nullopt);
    return true;
}

std::string clipboardText(ClipboardKind kind, const JsonDocument& items) {
    JsonDocument document = JsonDocument::object();
    document["format"] = "rccfrg.clipboard";
    document["kind"] = kind == ClipboardKind::Events ? "events" : "commands";
    document["items"] = items.is_array() ? items : JsonDocument::array();
    return data::writeJson(document, data::JsonStyle::Expanded);
}

std::optional<ClipboardContent> parseClipboard(std::string_view text) {
    std::string error;
    std::optional<JsonDocument> document =
        data::parseJsonDocument({reinterpret_cast<const std::uint8_t*>(text.data()), text.size()}, error);
    if (!document || stringOr(*document, "format") != "rccfrg.clipboard") {
        return std::nullopt;
    }
    const std::string kind = stringOr(*document, "kind");
    const JsonDocument* items = fieldOf(*document, "items");
    if ((kind != "events" && kind != "commands") || items == nullptr || !items->is_array()) {
        return std::nullopt;
    }
    return ClipboardContent{kind == "events" ? ClipboardKind::Events : ClipboardKind::Commands, *items};
}

void countStringKeys(const JsonDocument& document, std::map<std::string, int, std::less<>>& uses) {
    if (document.is_string()) {
        const std::string& value = document.get_ref<const std::string&>();
        if (value.starts_with(data::kStringKeyPrefix)) {
            ++uses[value];
        }
        return;
    }
    if (document.is_array() || document.is_object()) {
        for (const JsonDocument& child : document) {
            countStringKeys(child, uses);
        }
    }
}

} // namespace rccfrg::editor
