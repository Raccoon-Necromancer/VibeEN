/*
 * Raccoon RPG Forge — ABI плагинов редактора (WebAssembly), уровень API 3.
 *
 * Плагин редактора — модуль WebAssembly (wasm32-wasip1), который собирает wasi-sdk. Он видит только эти
 * функции движка (модуль импорта "rccfrg") и отдаёт движку экспорты ниже. Обычно этот файл напрямую не
 * нужен: C++ обёртка — rccfrg/editor_plugin.hpp.
 *
 * Соглашения. Все аргументы и результаты — int32_t. Строка — адрес и длина (UTF-8). Функция с данными
 * возвращает длину ответа (>= 0; текст или JSON — забрать rccfrg_reply_read в свой буфер такой длины),
 * -1 — «нет» (файла, записи), -2 — ошибка (ответ — её текст). Функции правки возвращают 0 или -2.
 * Обработчики (пункты меню, проверки, ответы форм) — целые ID плагина: движок вызывает
 * rccfrg_invoke(id, длина аргумента), аргумент (JSON) лежит в ответе — забрать rccfrg_reply_read.
 *
 * Разрешения ("permissions" в plugin.json): project.read — чтение проекта и проверки; project.write —
 * правка данных; ui — меню, формы, сообщения. Плагин, который вызывает функцию без разрешения или новее
 * своего уровня "api", не загружается (движок объясняет почему).
 */
#ifndef RCCFRG_EDITOR_PLUGIN_ABI_H
#define RCCFRG_EDITOR_PLUGIN_ABI_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define RCCFRG_API_LEVEL 3
#define RCCFRG_REPLY_NONE (-1)
#define RCCFRG_REPLY_ERROR (-2)

#if defined(__wasm__)
#define RCCFRG_IMPORT(name) __attribute__((import_module("rccfrg"), import_name(#name)))
#define RCCFRG_EXPORT(name) __attribute__((export_name(#name)))
#else
#define RCCFRG_IMPORT(name)
#define RCCFRG_EXPORT(name)
#endif

/* --- обмен данными и служебное (всегда) --- */
/* Скопировать последний ответ движка по адресу dst (длину вернула функция с данными). */
RCCFRG_IMPORT(reply_read) void rccfrg_reply_read(void* dst);
/* Длина последнего ответа (после -2 — длина текста ошибки). */
RCCFRG_IMPORT(reply_size) int32_t rccfrg_reply_size(void);
/* Результат обработчика (JSON): предупреждения проверки. */
RCCFRG_IMPORT(result_set) void rccfrg_result_set(const char* json, int32_t len);
/* Строка в лог: level 0 — сведения, 1 — предупреждение, 2 — ошибка. */
RCCFRG_IMPORT(log) void rccfrg_log(int32_t level, const char* text, int32_t len);
/* Параметры плагина (JSON-объект): значения из проекта, остальное — по умолчанию из манифеста. */
RCCFRG_IMPORT(params) int32_t rccfrg_params(void);
/* {"api": уровень API движка, "version": версия движка}. */
RCCFRG_IMPORT(engine_info) int32_t rccfrg_engine_info(void);

/* --- чтение проекта (project.read) --- */
/* Файлы JSON проекта с путём от prefix (JSON-массив путей). */
RCCFRG_IMPORT(project_files) int32_t rccfrg_project_files(const char* prefix, int32_t len);
/* Документ JSON по пути от корня — каким он сейчас в редакторе (с несохранёнными правками). */
RCCFRG_IMPORT(project_read) int32_t rccfrg_project_read(const char* path, int32_t len);
/* Дерево карт: [{"id", "file", "parent", "path"}]. */
RCCFRG_IMPORT(project_maps) int32_t rccfrg_project_maps(void);
/* Записи раздела базы данных ("items", "weapons", …) — JSON-массив (system, names — объект). */
RCCFRG_IMPORT(project_records) int32_t rccfrg_project_records(const char* section, int32_t len);
/* Запись раздела по ID (JSON) или -1. */
RCCFRG_IMPORT(project_record) int32_t rccfrg_project_record(const char* section, int32_t len, int32_t id);
/* Текст строки "str:…" из таблицы строк (иначе — сам текст). */
RCCFRG_IMPORT(project_text) int32_t rccfrg_project_text(const char* key, int32_t len);
/* Ошибки и предупреждения последней проверки: [{"file", "field", "message", "severity"}]. */
RCCFRG_IMPORT(project_issues) int32_t rccfrg_project_issues(void);
/* Что выбрано в редакторе: {"map", "event", "page", "section", "record"} (чего нет — нет ключа). */
RCCFRG_IMPORT(editor_selection) int32_t rccfrg_editor_selection(void);
/* Своя проверка: обработчик отдаёт result_set [{"file", "field", "message"}] — предупреждения. */
RCCFRG_IMPORT(check_add)
void rccfrg_check_add(const char* id, int32_t id_len, const char* label, int32_t label_len, int32_t handler);

/* --- правка (project.write): всё между edit_begin и edit_end — один шаг истории --- */
RCCFRG_IMPORT(edit_begin) int32_t rccfrg_edit_begin(const char* label, int32_t len);
/* Заменить документ данных: файл проекта, файлы JSON в папке data, метаданные листов
 * assets/characters/<лист>.meta.json. */
RCCFRG_IMPORT(edit_write)
int32_t rccfrg_edit_write(const char* path, int32_t path_len, const char* json, int32_t json_len);
/* Текст строки "str:…" в таблице строк языка проекта. */
RCCFRG_IMPORT(edit_set_text)
int32_t rccfrg_edit_set_text(const char* key, int32_t key_len, const char* text, int32_t text_len);
RCCFRG_IMPORT(edit_remove) int32_t rccfrg_edit_remove(const char* path, int32_t len);
/* commit 1 — проверить движком и записать в историю; новая ошибка — правка отменяется целиком и -2
 * (ответ — {"message", "file", "field"}); commit 0 — отменить. */
RCCFRG_IMPORT(edit_end) int32_t rccfrg_edit_end(int32_t commit);

/* --- интерфейс (ui) --- */
/* Пункт меню «Плагины → <плагин> → label». */
RCCFRG_IMPORT(menu_add)
void rccfrg_menu_add(const char* id, int32_t id_len, const char* label, int32_t label_len, int32_t handler);
/* Окно-форма: fields — JSON-массив полей в формате параметров манифеста, values — объект значений.
 * Ответ — обработчику: значения (объект) или null (Отмена). */
RCCFRG_IMPORT(ui_form)
int32_t rccfrg_ui_form(const char* title, int32_t title_len, const char* fields, int32_t fields_len, const char* values,
                       int32_t values_len, int32_t handler);
RCCFRG_IMPORT(ui_message) void rccfrg_ui_message(const char* text, int32_t len);
/* Строка состояния (пусто — убрать). */
RCCFRG_IMPORT(ui_status) void rccfrg_ui_status(const char* text, int32_t len);

/* --- экспорты плагина --- */
/* rccfrg_start(): регистрация пунктов меню и проверок. rccfrg_invoke(handler, arg_len): обработчик.
 * Их определяет RCCFRG_EDITOR_PLUGIN из editor_plugin.hpp. */

#ifdef __cplusplus
}
#endif

#endif /* RCCFRG_EDITOR_PLUGIN_ABI_H */
