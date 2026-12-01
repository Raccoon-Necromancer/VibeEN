#pragma once

// API плагинов редактора (план M6f, решение 3): импорты модуля "rccfrg", которые видит модуль
// WebAssembly плагина, — одной таблицей с уровнем API и разрешением, как plugin_api.hpp у плагинов игры.
// При загрузке каждый импорт плагина сверяется с таблицей на уровне "api" его манифеста и с объявленными
// разрешениями: плагин без нужного права не загружается. Объявления для плагинов — SDK
// (editor/plugin-sdk/include/rccfrg/editor_plugin_abi.h); тест сверяет его с таблицей.
//
// Соглашения ABI. Все аргументы и результаты — i32. Строка — два аргумента: адрес в памяти плагина и
// длина (UTF-8). Функция с данными в ответ возвращает длину ответа (≥ 0; ответ — текст или JSON, плагин
// забирает его reply_read в свой буфер), -1 — «нет» (файла, записи), -2 — ошибка (ответ — её текст).
// Функции правки возвращают 0 или -2. Обработчики (пункты меню, проверки, ответы форм) — целые ID
// плагина: движок вызывает экспорт rccfrg_invoke(id, длина аргумента), аргумент (JSON) лежит в ответе;
// результат обработчика (предупреждения проверки) плагин отдаёт result_set.
//
// Экспорты плагина: memory, rccfrg_start() — регистрация пунктов меню и проверок, rccfrg_invoke(i32, i32).

#include <rccfrg/editor/wasm_runtime.hpp>

#include <cstdint>
#include <span>
#include <string_view>

namespace rccfrg::editor {

inline constexpr std::string_view kEditorPluginModule = "rccfrg";

struct EditorPluginApiEntry {
    std::string_view name;       // имя импорта
    std::string_view permission; // "" — всегда
    int since = 3;               // уровень API, с которого функция есть
    int until = 0;               // уровень, с которого её нет; 0 — есть
    std::uint8_t params = 0;     // число аргументов i32
    bool result = false;         // возвращает i32
    std::string_view summary;

    [[nodiscard]] bool availableAt(int level) const noexcept { return level >= since && (until == 0 || level < until); }
    [[nodiscard]] wasm::FuncType type() const;
};

// Коды ответа функций с данными.
inline constexpr std::int32_t kEditorReplyNone = -1;
inline constexpr std::int32_t kEditorReplyError = -2;

[[nodiscard]] std::span<const EditorPluginApiEntry> editorPluginApi();
[[nodiscard]] const EditorPluginApiEntry* findEditorPluginApi(std::string_view name);
// Экспорты, которые должен дать модуль плагина.
[[nodiscard]] std::span<const std::string_view> editorPluginExports();

} // namespace rccfrg::editor
