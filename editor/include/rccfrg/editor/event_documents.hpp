#pragma once

// Правки событий в документах карт и общих событий (M5b): создание, перенос, копия, удаление,
// страницы; буфер обмена событий и команд (решение 8 плана M5b). Документы — JSON (project.hpp),
// после правки их проверяет разборщик движка.

#include <rccfrg/data/tilemap.hpp>
#include <rccfrg/editor/json_utils.hpp>

#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace rccfrg::editor {

class EditorProject;

// Ключи события и страницы в привычном порядке (новые поля встают на место — json_utils.hpp).
inline constexpr std::string_view kEventKeyOrder[] = {"id", "name", "x", "y", "pages"};
inline constexpr std::string_view kPageKeyOrder[] = {"conditions",   "graphic",  "trigger",   "priority", "through",
                                                     "directionFix", "movement", "particles", "light",    "shadow",
                                                     "material",     "sound",    "commands"};

// --- события карты ("events" в документе карты)

// Номер события в массиве "events" по ID; -1 — нет такого.
[[nodiscard]] int eventIndex(const JsonDocument& map, int id);
// ID события в клетке (последнее в списке — верхнее); 0 — нет.
[[nodiscard]] int eventAt(const JsonDocument& map, int x, int y);
// Следующий свободный ID: на 1 больше наибольшего.
[[nodiscard]] int nextEventId(const JsonDocument& map);
[[nodiscard]] JsonPointer eventPointer(int index);

[[nodiscard]] JsonDocument newEventPage();
[[nodiscard]] JsonDocument newEvent(int id, const std::string& name, int x, int y);
// Добавить событие (копию из буфера или новое): ID — следующий свободный, клетка — (x, y).
// Возвращает новый ID.
int addEvent(JsonDocument& map, JsonDocument event, int x, int y);
struct PastedEvents {
    int first = 0; // ID первого нового события; 0 — ничего не вставлено
    int droppedTiles = 0; // страниц, у которых снята графика-тайл
};
// Вставить события буфера обмена (items — массив событий) вокруг клетки (x, y) так же, как они стояли
// относительно первого; клетки — в пределах карты width × height. Графика-тайл, которого нет в тайлмапах
// карты (список "tilemaps" документа map, описания — tilemaps; событие скопировано с карты с другими
// тайлмапами), снимается: иначе карта перестала бы разбираться до отмены.
PastedEvents pasteEvents(JsonDocument& map, const JsonDocument& items, int x, int y, int width, int height,
                         const data::TilemapDatabase& tilemaps);
bool moveEvent(JsonDocument& map, int id, int x, int y);
bool removeEvent(JsonDocument& map, int id);

// --- страницы события
// Вставить страницу перед index (index ≥ числа страниц — в конец).
void insertPage(JsonDocument& event, std::size_t index, JsonDocument page);
// Последнюю страницу удалить нельзя (у события должна быть хотя бы одна).
bool removePage(JsonDocument& event, std::size_t index);
// Переставить страницу на delta позиций; false — некуда.
bool movePage(JsonDocument& event, std::size_t index, int delta);
[[nodiscard]] std::size_t pageCount(const JsonDocument& event);

// --- общие события (data/common-events/<id>.json и index.json)
inline constexpr std::string_view kCommonIndexPath = "data/common-events/index.json";
[[nodiscard]] std::string commonEventPath(int id);
[[nodiscard]] JsonDocument newCommonEventIndex();
[[nodiscard]] JsonDocument newCommonEvent(int id, const std::string& name);
[[nodiscard]] std::vector<int> commonEventIds(const JsonDocument& index);
[[nodiscard]] int nextCommonEventId(const JsonDocument& index);
void addCommonEventId(JsonDocument& index, int id);
bool removeCommonEventId(JsonDocument& index, int id);
// Номер нового общего события (кнопка «Новое»): следующий за наибольшим в списке, файл которого свободен —
// файл без записи в списке (список потерян или правлен вручную) не затирается. 0 — создать нельзя (текст в
// error): index.json не разбирается — новый список затёр бы его при сохранении.
[[nodiscard]] int newCommonEventId(EditorProject& project, std::string& error);
// Создать общее событие id с именем name: запись в index.json (файла нет — новый список) и файл события;
// оба файла — в транзакции вызывающего. false — ничего не изменено (текст в error): index.json не
// разбирается или файл события уже есть.
bool addCommonEvent(EditorProject& project, int id, const std::string& name, std::string& error);
// Удалить общее событие id: запись в index.json и файл события; оба файла — в транзакции вызывающего.
// false — ничего не изменено (текст в error): index.json не разбирается или события id в нём нет — панель
// такого списка (события) не показывает, а «Удалить» по выбору, оставшемуся от прежнего списка, удаляло
// файл события, и запись о нём оставалась в списке с ошибкой.
bool removeCommonEvent(EditorProject& project, int id, std::string& error);

// --- буфер обмена (решение 8): текст JSON
//   { "format": "rccfrg.clipboard", "kind": "events" | "commands", "items": [ … ] }
// — вставляется в другой проект или в текстовый редактор.
enum class ClipboardKind { Events, Commands };
struct ClipboardContent {
    ClipboardKind kind = ClipboardKind::Commands;
    JsonDocument items = JsonDocument::array();
};
[[nodiscard]] std::string clipboardText(ClipboardKind kind, const JsonDocument& items);
// nullopt — это не буфер редактора (или в нём не массив).
[[nodiscard]] std::optional<ClipboardContent> parseClipboard(std::string_view text);

// --- ключи строк "str:…" (решение 7 плана M5b)
// Сколько раз встречается каждый ключ в значениях-строках документа (добавляется к uses).
void countStringKeys(const JsonDocument& document, std::map<std::string, int, std::less<>>& uses);

} // namespace rccfrg::editor
