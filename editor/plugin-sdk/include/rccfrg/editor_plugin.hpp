// Raccoon RPG Forge — SDK плагинов редактора на C++20 (WebAssembly, уровень API 3).
//
// Плагин — функция регистрации и обработчики:
//
//     #include <rccfrg/editor_plugin.hpp>
//     namespace ed = rccfrg::editor;
//
//     void start() {
//         ed::menu::add("prices", "Цены…", [] { ... });
//         ed::checks::add("long-lines", "Длинные строки", [](std::vector<ed::checks::Issue>& out) { ... });
//     }
//     RCCFRG_EDITOR_PLUGIN(start)
//
// Проект читается и меняется только через движок: правка —
//
//     ed::Result result = ed::project::edit("Цены +10 %", [&](ed::Edit& e) { e.write(path, document); });
//
// — один шаг истории редактора (Ctrl+Z); если после неё движок находит в данных новую ошибку, правка
// отменяется целиком, а result — её текст и место (файл, поле). Исключения C++ в плагинах выключены
// (-fno-exceptions): ошибки — значением Result. JSON — nlohmann::ordered_json (порядок ключей сохраняется).

#pragma once

#include "editor_plugin_abi.h"

#include <nlohmann/json.hpp>

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace rccfrg::editor {

using Json = nlohmann::ordered_json;

// Итог правки или запроса: ok — получилось; иначе текст ошибки и место (файл, поле движка).
struct Result {
    bool ok = true;
    std::string message;
    std::string file;
    std::string field;

    explicit operator bool() const noexcept { return ok; }
    static Result failure(std::string message, std::string file = {}, std::string field = {}) {
        return {false, std::move(message), std::move(file), std::move(field)};
    }
};

namespace detail {

inline std::int32_t len(std::string_view text) {
    return static_cast<std::int32_t>(text.size());
}

// Последний ответ движка (текст или JSON).
inline std::string reply() {
    const std::int32_t size = rccfrg_reply_size();
    std::string text(size > 0 ? static_cast<std::size_t>(size) : 0, '\0');
    if (size > 0) {
        rccfrg_reply_read(text.data());
    }
    return text;
}

inline Json parse(std::string_view text) {
    Json value = Json::parse(text, nullptr, false);
    return value.is_discarded() ? Json() : value;
}

inline std::string dump(const Json& value) {
    return value.dump(-1, ' ', false, Json::error_handler_t::replace);
}

// Ответ функции с данными: JSON; -1 («нет») и -2 (ошибка) — nullopt, текст ошибки — в error.
inline std::optional<Json> json(std::int32_t code, std::string* error = nullptr) {
    if (code < 0) {
        if (error != nullptr) {
            *error = code == RCCFRG_REPLY_ERROR ? reply() : std::string();
        }
        return std::nullopt;
    }
    return parse(reply());
}

inline Result result(std::int32_t code) {
    if (code >= 0) {
        return {};
    }
    const std::string text = reply();
    const Json details = parse(text);
    if (details.is_object() && details.contains("message")) {
        return Result::failure(details.value("message", std::string()), details.value("file", std::string()),
                               details.value("field", std::string()));
    }
    return Result::failure(text);
}

// Обработчики плагина: ID — индекс в списке.
inline std::vector<std::function<void(const Json&)>>& handlers() {
    static std::vector<std::function<void(const Json&)>> list;
    return list;
}

inline std::int32_t addHandler(std::function<void(const Json&)> handler) {
    handlers().push_back(std::move(handler));
    return static_cast<std::int32_t>(handlers().size() - 1);
}

inline void invoke(std::int32_t handler) {
    const Json argument = parse(reply());
    if (handler >= 0 && static_cast<std::size_t>(handler) < handlers().size()) {
        handlers()[static_cast<std::size_t>(handler)](argument);
    }
}

} // namespace detail

// --- лог, параметры, движок ---

inline void log(std::string_view text) {
    rccfrg_log(0, text.data(), detail::len(text));
}
inline void warn(std::string_view text) {
    rccfrg_log(1, text.data(), detail::len(text));
}
inline void error(std::string_view text) {
    rccfrg_log(2, text.data(), detail::len(text));
}

// Параметры плагина (объект): значения из проекта (панель «Плагины»), остальное — по умолчанию.
inline Json params() {
    return detail::json(rccfrg_params()).value_or(Json::object());
}

// {"api": уровень API движка, "version": версия движка}.
inline Json engineInfo() {
    return detail::json(rccfrg_engine_info()).value_or(Json::object());
}

// --- проект (разрешение project.read; правка — project.write) ---

// Правка внутри project::edit: каждая функция — Result; первая ошибка отменяет правку целиком.
class Edit {
public:
    // Заменить документ данных: файл проекта, файлы JSON в data/, метаданные листов assets/characters/.
    Result write(std::string_view path, const Json& document) {
        const std::string text = detail::dump(document);
        return remember(detail::result(rccfrg_edit_write(path.data(), detail::len(path), text.data(), detail::len(text))));
    }
    // Текст строки "str:…" в таблице строк языка проекта.
    Result setText(std::string_view key, std::string_view text) {
        return remember(detail::result(rccfrg_edit_set_text(key.data(), detail::len(key), text.data(), detail::len(text))));
    }
    Result remove(std::string_view path) { return remember(detail::result(rccfrg_edit_remove(path.data(), detail::len(path)))); }

    [[nodiscard]] const std::optional<Result>& failed() const noexcept { return m_failed; }

private:
    Result remember(Result result) {
        if (!result.ok && !m_failed) {
            m_failed = result;
        }
        return result;
    }
    std::optional<Result> m_failed;
};

namespace project {

// Файлы JSON проекта с путём от prefix ("data/maps/").
inline std::vector<std::string> files(std::string_view prefix = {}) {
    std::vector<std::string> list;
    const std::optional<Json> reply = detail::json(rccfrg_project_files(prefix.data(), detail::len(prefix)));
    if (reply && reply->is_array()) {
        for (const Json& item : *reply) {
            if (item.is_string()) {
                list.push_back(item.get<std::string>());
            }
        }
    }
    return list;
}

// Документ JSON по пути от корня — с несохранёнными правками; nullopt — файла нет или он не JSON.
inline std::optional<Json> read(std::string_view path, std::string* error = nullptr) {
    return detail::json(rccfrg_project_read(path.data(), detail::len(path)), error);
}

// Дерево карт: [{"id", "file", "parent", "path"}].
inline Json maps() {
    return detail::json(rccfrg_project_maps()).value_or(Json::array());
}

// Записи раздела базы данных: "items", "weapons", "armors", "accessories", "skills", "enemies", …
inline Json records(std::string_view section) {
    return detail::json(rccfrg_project_records(section.data(), detail::len(section))).value_or(Json::array());
}

inline std::optional<Json> record(std::string_view section, int id) {
    return detail::json(rccfrg_project_record(section.data(), detail::len(section), id));
}

// Текст строки "str:…" (или сам текст).
inline std::string text(std::string_view keyOrText) {
    const std::int32_t code = rccfrg_project_text(keyOrText.data(), detail::len(keyOrText));
    return code >= 0 ? detail::reply() : std::string(keyOrText);
}

// Ошибки и предупреждения последней проверки: [{"file", "field", "message", "severity"}].
inline Json issues() {
    return detail::json(rccfrg_project_issues()).value_or(Json::array());
}

// Правка одним шагом истории: label — подпись шага (в меню «Правка → Отменить»).
inline Result edit(std::string_view label, const std::function<void(Edit&)>& change) {
    Result begin = detail::result(rccfrg_edit_begin(label.data(), detail::len(label)));
    if (!begin) {
        return begin;
    }
    Edit edit;
    change(edit);
    if (edit.failed()) {
        rccfrg_edit_end(0);
        return *edit.failed();
    }
    return detail::result(rccfrg_edit_end(1));
}

} // namespace project

// Что выбрано в редакторе: {"map", "event", "page", "section", "record"} (чего нет — нет ключа).
inline Json selection() {
    return detail::json(rccfrg_editor_selection()).value_or(Json::object());
}

// --- интерфейс (разрешение ui) ---

namespace menu {

// Пункт «Плагины → <плагин> → label».
inline void add(std::string_view id, std::string_view label, std::function<void()> action) {
    const std::int32_t handler = detail::addHandler([action = std::move(action)](const Json&) { action(); });
    rccfrg_menu_add(id.data(), detail::len(id), label.data(), detail::len(label), handler);
}

} // namespace menu

namespace ui {

// Окно-форма: fields — массив полей в формате параметров манифеста ({"id", "type", "label", "default", …};
// типы int, number, bool, text, string-key, choice, switch, variable, record, file, color), values —
// начальные значения. done получает значения (объект) или nullopt — «Отмена».
inline Result form(std::string_view title, const Json& fields, const Json& values,
                   std::function<void(const std::optional<Json>&)> done) {
    const std::int32_t handler = detail::addHandler([done = std::move(done)](const Json& answer) {
        done(answer.is_object() ? std::optional<Json>(answer) : std::nullopt);
    });
    const std::string fieldsText = detail::dump(fields);
    const std::string valuesText = detail::dump(values.is_object() ? values : Json::object());
    return detail::result(rccfrg_ui_form(title.data(), detail::len(title), fieldsText.data(), detail::len(fieldsText),
                                         valuesText.data(), detail::len(valuesText), handler));
}

inline void message(std::string_view text) {
    rccfrg_ui_message(text.data(), detail::len(text));
}

// Строка состояния в меню; пусто — убрать.
inline void status(std::string_view text) {
    rccfrg_ui_status(text.data(), detail::len(text));
}

} // namespace ui

// --- проверки (разрешение project.read) ---

namespace checks {

// Предупреждение «Проверки»: файл от корня, место — путь движка ("events[2].pages[0].commands[3]"), текст.
struct Issue {
    std::string file;
    std::string field;
    std::string message;
};

inline void add(std::string_view id, std::string_view label, std::function<void(std::vector<Issue>&)> check) {
    const std::int32_t handler = detail::addHandler([check = std::move(check)](const Json&) {
        std::vector<Issue> issues;
        check(issues);
        Json list = Json::array();
        for (const Issue& issue : issues) {
            list.push_back(Json{{"file", issue.file}, {"field", issue.field}, {"message", issue.message}});
        }
        const std::string text = detail::dump(list);
        rccfrg_result_set(text.data(), detail::len(text));
    });
    rccfrg_check_add(id.data(), detail::len(id), label.data(), detail::len(label), handler);
}

} // namespace checks

} // namespace rccfrg::editor

// Экспорты плагина: регистрация (start) и вызов обработчиков движком.
#define RCCFRG_EDITOR_PLUGIN(start)                                                                                 \
    extern "C" RCCFRG_EXPORT(rccfrg_start) void rccfrg_start(void) { start(); }                                    \
    extern "C" RCCFRG_EXPORT(rccfrg_invoke) void rccfrg_invoke(int32_t handler, int32_t size) {                    \
        (void)size;                                                                                                 \
        ::rccfrg::editor::detail::invoke(handler);                                                                  \
    }
