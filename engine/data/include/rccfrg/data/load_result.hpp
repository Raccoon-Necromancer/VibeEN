#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace rccfrg::data {

// Ошибка в данных: сообщение для автора игры целиком («файл: поле «путь»: что не так», на языке
// таблицы сообщений — core/message.hpp) и путь до поля отдельно — по нему редактор открывает место
// ошибки (решение 5 плана M7: текст сообщения не разбирается).
struct DataIssue {
    std::string message;
    std::string field; // путь до поля в записи движка ("items[2].effects[0].state"); пусто — файл целиком
    std::string file; // файл ошибки, если известен (fieldIssue); у LoadResult файл — тот, что разбирался

    [[nodiscard]] bool empty() const noexcept { return message.empty(); }
};

// «file: поле «field»: what»; field пусто — «file: what»; file пусто — без него. Файл и путь — и в
// полях ошибки.
[[nodiscard]] DataIssue fieldIssue(std::string_view file, std::string_view field, std::string_view what);

// Результат загрузки данных: значение или ошибка (с файлом и полем), которую можно показать
// пользователю как есть.
template <typename T> struct LoadResult {
    std::optional<T> value;
    std::string error;
    std::string field; // путь до поля ошибки в файле; пусто — файл целиком или не известен

    [[nodiscard]] bool ok() const noexcept { return value.has_value(); }
    [[nodiscard]] explicit operator bool() const noexcept { return ok(); }
    // Ошибка вместе с путём до поля.
    [[nodiscard]] DataIssue issue() const { return {error, field, {}}; }

    [[nodiscard]] static LoadResult success(T result) { return {std::move(result), {}, {}}; }
    [[nodiscard]] static LoadResult failure(std::string message, std::string field = {}) {
        return {std::nullopt, std::move(message), std::move(field)};
    }
    [[nodiscard]] static LoadResult failure(DataIssue issue) {
        return {std::nullopt, std::move(issue.message), std::move(issue.field)};
    }
};

// Версия форматов данных этого движка. Файл с большей версией создан более новой версией
// движка или редактора, и загрузчик от него отказывается.
inline constexpr int kFormatVersion = 1;

} // namespace rccfrg::data
