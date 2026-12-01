#include <rccfrg/editor/editor_plugin_api.hpp>

#include <algorithm>

namespace rccfrg::editor {

namespace {

// Порядок — как в editor_plugin_abi.h. Уровень 3 — M6f.
constexpr EditorPluginApiEntry kApi[] = {
    // Обмен данными и служебное — всегда.
    {"reply_read", "", 3, 0, 1, false, "скопировать последний ответ движка в память плагина"},
    {"reply_size", "", 3, 0, 0, true, "длина последнего ответа движка (после -2 — длина текста ошибки)"},
    {"result_set", "", 3, 0, 2, false, "результат обработчика (JSON)"},
    {"log", "", 3, 0, 3, false, "строка в лог: уровень 0 — сведения, 1 — предупреждение, 2 — ошибка"},
    {"params", "", 3, 0, 0, true, "параметры плагина (JSON): значения из проекта или по умолчанию"},
    {"engine_info", "", 3, 0, 0, true, "уровень API и версия движка (JSON)"},
    // Чтение проекта (project.read).
    {"project_files", "project.read", 3, 0, 2, true, "файлы данных проекта с путём от prefix (JSON-массив)"},
    {"project_read", "project.read", 3, 0, 2, true, "документ JSON проекта — с несохранёнными правками"},
    {"project_maps", "project.read", 3, 0, 0, true, "дерево карт: id, file, parent, path (JSON-массив)"},
    {"project_records", "project.read", 3, 0, 2, true, "записи раздела базы данных (JSON-массив)"},
    {"project_record", "project.read", 3, 0, 3, true, "запись раздела базы данных по ID (JSON)"},
    {"project_text", "project.read", 3, 0, 2, true, "текст строки \"str:…\" (или сам текст)"},
    {"project_issues", "project.read", 3, 0, 0, true, "ошибки и предупреждения последней проверки (JSON-массив)"},
    {"editor_selection", "project.read", 3, 0, 0, true, "что выбрано в редакторе: карта, событие и страница, запись БД"},
    {"check_add", "project.read", 3, 0, 5, false, "своя проверка проекта — предупреждения в «Проверке»"},
    // Правка (project.write): всё между edit_begin и edit_end — один шаг истории с проверкой движком.
    {"edit_begin", "project.write", 3, 0, 2, true, "начать правку с подписью шага истории"},
    {"edit_write", "project.write", 3, 0, 4, true, "заменить документ данных (JSON)"},
    {"edit_set_text", "project.write", 3, 0, 4, true, "задать текст строки \"str:…\" в таблице строк"},
    {"edit_remove", "project.write", 3, 0, 2, true, "удалить файл данных"},
    {"edit_end", "project.write", 3, 0, 1, true, "закончить правку: 1 — проверить и записать в историю, 0 — отменить"},
    // Интерфейс (ui).
    {"menu_add", "ui", 3, 0, 5, false, "пункт в меню «Плагины» (подменю плагина)"},
    {"ui_form", "ui", 3, 0, 7, true, "окно-форма: поля как у параметров манифеста, ответ — обработчику"},
    {"ui_message", "ui", 3, 0, 2, false, "окно с сообщением"},
    {"ui_status", "ui", 3, 0, 2, false, "строка состояния плагина в меню"},
};

constexpr std::string_view kExports[] = {"memory", "rccfrg_start", "rccfrg_invoke"};

} // namespace

wasm::FuncType EditorPluginApiEntry::type() const {
    wasm::FuncType type;
    type.params.assign(params, wasm::ValType::I32);
    if (result) {
        type.results.push_back(wasm::ValType::I32);
    }
    return type;
}

std::span<const EditorPluginApiEntry> editorPluginApi() {
    return kApi;
}

const EditorPluginApiEntry* findEditorPluginApi(std::string_view name) {
    const auto it = std::find_if(std::begin(kApi), std::end(kApi), [&](const EditorPluginApiEntry& e) { return e.name == name; });
    return it != std::end(kApi) ? &*it : nullptr;
}

std::span<const std::string_view> editorPluginExports() {
    return kExports;
}

} // namespace rccfrg::editor
