#pragma once

// Ссылки между файлами проекта (M5c): где используется запись базы данных (решение 3 плана M5c —
// список мест перед удалением), переименование имён переменных и переключателей с обновлением
// ссылок по имени (решение 7) и ключей строк "str:…" (строки проекта).
//
// Ссылки ищутся по устройству форматов: события карт (условия страниц, команды и их ветви, встречи),
// общие события, разделы базы данных (класс персонажа, снаряжение, навыки, особенности, эффекты,
// добыча и действия врагов, враги групп и команды боевых событий, вещи наборов, система). Поля команд — по таблице
// команд (command_table.hpp).

#include <rccfrg/editor/database_documents.hpp>
#include <rccfrg/editor/history.hpp>

#include <cstddef>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace rccfrg::editor {

enum class RefKind : std::uint8_t {
    Actor,
    Class,
    Item,
    Weapon,
    Armor,
    Accessory,
    Skill,
    Enemy,
    Troop,
    State,
    Animation,
    CommonEvent,
    Switch, // ID или имя
    Variable, // ID или имя
    Map, // ID карты (строка)
    Particle, // эффект частиц (M13a)
};

// Вид ссылки на записи раздела; nullopt — у раздела нет ссылок по ID (наборы, система, имена).
[[nodiscard]] std::optional<RefKind> refKindOf(DbSection section);
// Вид ссылки на вещь вида kind (предмет, оружие, экипировка, аксессуар).
[[nodiscard]] RefKind refKindOf(data::ItemKind kind) noexcept;

// Обойти ссылки документа файла path (путь от корня определяет формат). visit получает вид ссылки,
// узел со значением (ID числом, имя строкой) и указатель на него в документе; значение можно менять.
using RefVisitor = std::function<void(RefKind kind, JsonDocument& value, const JsonPointer& at)>;
using ConstRefVisitor = std::function<void(RefKind kind, const JsonDocument& value, const JsonPointer& at)>;
// Вид слота снаряжения по ID (начальное снаряжение персонажа: вид вещи — вид слота из system.json);
// пусто — вид по ID слота (data::defaultSlotKind).
using SlotKindOf = std::function<data::ItemKind(std::string_view slot)>;
void forEachRef(std::string_view path, JsonDocument& document, const RefVisitor& visit,
                const SlotKindOf& slotKind = {});
void forEachRef(std::string_view path, const JsonDocument& document, const ConstRefVisitor& visit,
                const SlotKindOf& slotKind = {});

// Место в данных: файл и указатель на узел.
struct DataSite {
    std::string file;
    JsonPointer pointer;
};

// Где используется запись раздела section с ID id (все файлы JSON проекта).
[[nodiscard]] std::vector<DataSite> recordUses(EditorProject& project, DbSection section, int id);

// --- имена переменных и переключателей (data/database/names.json)
inline constexpr std::string_view kNamesPath = "data/database/names.json";
enum class NameKind : std::uint8_t { Variable, Switch };

// Ссылки по имени name (и {var:name} в текстах — для переменных).
[[nodiscard]] std::vector<DataSite> nameUses(EditorProject& project, NameKind kind, std::string_view name);
// Число мест у каждого имени — nameUses(…).size() для всех имён сразу, за один обход проекта (раздел
// «Имена» показывает его у каждого имени; по nameUses на имя тысяча имён считалась десятки секунд).
using NameUseCounts = std::map<std::string, std::size_t, std::less<>>;
[[nodiscard]] NameUseCounts nameUseCounts(EditorProject& project, NameKind kind);
// Задать имя номеру id (пусто — убрать имя). Ссылки по старому имени получают новое (пустое — номер),
// {var:старое} в текстах — {var:новое}. Файлы добавляются в транзакцию edit. false — имя не подходит
// или занято другим номером (текст — в error).
bool setName(EditorProject& project, Transaction& edit, NameKind kind, int id, const std::string& name,
             std::string& error);

// --- ключи строк
// Таблицы строк проекта (data/strings/*.json).
[[nodiscard]] std::vector<std::string> stringTablePaths(EditorProject& project);
// Где используется ключ key (без "str:"): значения "str:key" и {t:key} в текстах.
[[nodiscard]] std::vector<DataSite> stringKeyUses(EditorProject& project, std::string_view key);
// Ключ — термин интерфейса игры: движок берёт его из таблицы строк сам (ScreenScene::term и т.п. —
// пространства battle., menu., options., save., shop., term., title., param.), в данных ссылок нет.
[[nodiscard]] bool engineTermKey(std::string_view key);
// Ключи "str:…", которые упоминают плагины JavaScript проекта (plugins/**/*.js).
[[nodiscard]] std::set<std::string, std::less<>> pluginStringKeys(EditorProject& project);
// Ключ строки: латинские буквы, цифры, «.», «-» и «_».
[[nodiscard]] bool validStringKey(std::string_view key);
// Переименовать ключ во всех таблицах строк и во всех ссылках. false — ключ не подходит или занят.
bool renameStringKey(EditorProject& project, Transaction& edit, const std::string& from, const std::string& to,
                     std::string& error);

} // namespace rccfrg::editor
