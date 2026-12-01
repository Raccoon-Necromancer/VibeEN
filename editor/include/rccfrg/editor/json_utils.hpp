#pragma once

// Помощники для правки документов JSON (решение 2 плана M5): чтение полей без исключений (в данных
// может быть ошибка — редактор её показывает, а не падает), вставка ключа на своё место и пути
// внутри документа — указатели JSON ("/events/2/pages/0") и пути движка ("events[2].pages[0]").

#include <rccfrg/data/json_writer.hpp>

#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace rccfrg::editor {

using data::JsonDocument;
using JsonPointer = JsonDocument::json_pointer;

// Поле объекта нужного типа или fallback (не объект, нет поля или другой тип).
[[nodiscard]] int intOr(const JsonDocument& object, std::string_view key, int fallback);
[[nodiscard]] bool boolOr(const JsonDocument& object, std::string_view key, bool fallback);
[[nodiscard]] std::string stringOr(const JsonDocument& object, std::string_view key, std::string_view fallback = {});
// Поле объекта (любого типа) или fallback. В отличие от JsonDocument::value() не бросает исключение, если
// object — не объект (документ с ошибкой типа из окна JSON-файла ронял редактор).
[[nodiscard]] JsonDocument valueOr(const JsonDocument& object, std::string_view key, JsonDocument fallback);
// Поле объекта или nullptr.
[[nodiscard]] const JsonDocument* fieldOf(const JsonDocument& object, std::string_view key);

// Задать поле объекта. Нового поля ещё нет — оно встаёт по порядку order (известные ключи формата),
// а не в конец: файлы остаются привычного вида. Ключа нет в order — в конец.
void setOrdered(JsonDocument& object, std::string_view key, JsonDocument value,
                std::span<const std::string_view> order);

// Значение по указателю или nullptr (указатель не разрешается).
[[nodiscard]] const JsonDocument* resolve(const JsonDocument& root, const JsonPointer& pointer);
[[nodiscard]] JsonDocument* resolve(JsonDocument& root, const JsonPointer& pointer);

// Части указателя: "/events/2/then" → ["events", "2", "then"].
[[nodiscard]] std::vector<std::string> pointerTokens(const JsonPointer& pointer);
[[nodiscard]] JsonPointer pointerFromTokens(std::span<const std::string> tokens);
// a начинается с b (b — тот же узел или его предок).
[[nodiscard]] bool pointerStartsWith(const JsonPointer& a, const JsonPointer& b);

// Путь движка в сообщениях об ошибках: "/events/2/pages/0/commands/3" → "events[2].pages[0].commands[3]".
[[nodiscard]] std::string enginePath(const JsonPointer& pointer);
// Обратно; nullopt — путь не разбирается.
[[nodiscard]] std::optional<JsonPointer> pointerFromEnginePath(std::string_view path);
// Путь поля из сообщения разборщика («файл: поле «events[2].x»: …») — "events[2].x"; нет — пусто.
[[nodiscard]] std::string errorFieldPath(std::string_view message);

} // namespace rccfrg::editor
