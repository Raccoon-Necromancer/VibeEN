#pragma once

// Плагины в редакторе (план M6c, решения 4, 5 и 7): список "plugins" файла проекта — порядок загрузки,
// включение, значения параметров; плагины папки plugins/, которых нет в списке, — выключенные;
// «Исправить порядок» по зависимостям; команды плагинов для палитры событий, их строки в списке и
// новая команда по манифесту; новый плагин из шаблона редактора (editor/plugin-template).

#include <rccfrg/editor/json_utils.hpp>

#include <rccfrg/data/plugin.hpp>

#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace rccfrg::editor {

// Плагин в списке проекта, как его правит панель «Плагины».
struct PluginEntry {
    std::string id;
    bool enabled = true;
    JsonDocument params = JsonDocument::object(); // только значения не по умолчанию
    bool listed = true; // есть в списке проекта (иначе — только папка plugins/<id>/, выключен)
};

// Список "plugins" документа проекта (строка — включён, параметры по умолчанию).
[[nodiscard]] std::vector<PluginEntry> pluginEntries(const JsonDocument& project);
// Записать список в документ проекта: включённый без параметров — строкой (как раньше), иначе —
// объект { "id", "enabled": false (только у выключенного), "params" (только непустые) }. Плагины не из
// списка (listed = false) не пишутся. Пустой список — поле убирается.
void writePluginEntries(JsonDocument& project, const std::vector<PluginEntry>& entries);
// Порядок панели: список проекта, затем папки plugins/ не из списка (по алфавиту, выключены).
[[nodiscard]] std::vector<PluginEntry> pluginPanelEntries(const JsonDocument& project,
                                                          const std::vector<std::string>& folders);
// Папки плагинов: plugins/<id>/plugin.json на диске (ID — имя папки), по алфавиту.
[[nodiscard]] std::vector<std::string> pluginFolders(const std::filesystem::path& projectRoot);

// Включить или выключить; плагин не из списка при включении встаёт в конец списка.
void setPluginEnabled(std::vector<PluginEntry>& entries, std::size_t index, bool enabled);
// Переставить (перетаскивание в панели): элемент from встаёт на место to.
void movePluginEntry(std::vector<PluginEntry>& entries, std::size_t from, std::size_t to);
// «Исправить порядок»: каждая зависимость — выше зависящего от неё плагина, остальной порядок прежний
// (при цикле зависимостей — как есть). false — порядок и так верный.
bool fixPluginOrder(std::vector<PluginEntry>& entries, const data::PluginManifests& manifests);
// Значение параметра: равное значению по умолчанию — убирается из проекта.
void setPluginParam(PluginEntry& entry, const data::PluginField& field, const JsonDocument& value);
// Список проекта для data::pluginListProblem.
[[nodiscard]] std::vector<data::ProjectPlugin> projectPlugins(const std::vector<PluginEntry>& entries);

// --- команды плагинов ---

// Команда плагина для палитры событий: включённые плагины по порядку загрузки, их команды из манифеста.
struct PluginCommandItem {
    const data::PluginDef* plugin = nullptr;
    const data::PluginCommandDef* command = nullptr;
};
[[nodiscard]] std::vector<PluginCommandItem> pluginPalette(const std::vector<data::ProjectPlugin>& plugins,
                                                           const data::PluginManifests& manifests);
// Новая команда события: { "cmd": "plugin", "id", "args": { все аргументы по умолчанию } }.
[[nodiscard]] JsonDocument newPluginCommand(const data::PluginCommandDef& command);
// Значение поля текстом для строк списка: выбор — подпись, флажок — «да»/«нет», запись БД и
// переключатель — через recordName (вид поля, ID → «#3 Морковка»); file — имя файла.
using PluginValueName = std::function<std::string(const data::PluginField& field, const JsonDocument& value)>;
[[nodiscard]] std::string pluginValueText(const data::PluginField& field, const JsonDocument& value,
                                          const PluginValueName& recordName = {});
// Строка команды в списке: «Болтовня: Фраза · Тема: пруд» (аргументы по порядку манифеста; по
// умолчанию — тоже).
[[nodiscard]] std::string pluginCommandSummary(const data::PluginDef& plugin, const data::PluginCommandDef& command,
                                               const JsonDocument& args, const PluginValueName& recordName = {});

// --- новый плагин ---

// ID нового плагина: латинские буквы, цифры, «-» и «_», не занят папкой. Пусто — подходит.
[[nodiscard]] std::string newPluginIdProblem(std::string_view id, const std::vector<std::string>& folders);
struct NewPluginFile {
    std::string path;    // от корня проекта: "plugins/<id>/plugin.json"
    std::string content; // текст файла
};
// Файлы нового плагина из шаблона редактора templateDir с подстановкой {{id}}, {{name}}, {{author}} и
// {{api}} (текущий уровень API). Плагин игры — plugin.json, main.js, jsconfig.json и описание API dtsPath
// (rccfrg.d.ts); плагин редактора (M6f) — plugin.json, src/main.cpp, .gitignore (dtsPath не нужен: SDK —
// рядом с редактором). JSON — в стабильном виде проекта (как при сохранении). Пусто и текст в error —
// шаблон не читается.
[[nodiscard]] std::vector<NewPluginFile> newPluginFiles(const std::filesystem::path& templateDir,
                                                        const std::filesystem::path& dtsPath, std::string_view id,
                                                        std::string_view name, std::string_view author,
                                                        std::string& error,
                                                        data::PluginKind kind = data::PluginKind::Game);

} // namespace rccfrg::editor
