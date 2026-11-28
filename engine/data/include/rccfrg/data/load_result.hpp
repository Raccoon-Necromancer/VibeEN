#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <utility>

namespace rccfrg::data {

// Результат загрузки данных: значение или текст ошибки на русском (с файлом и полем),
// который можно показать пользователю как есть.
template <typename T>
struct LoadResult {
    std::optional<T> value;
    std::string error;

    [[nodiscard]] bool ok() const noexcept { return value.has_value(); }
    [[nodiscard]] explicit operator bool() const noexcept { return ok(); }

    [[nodiscard]] static LoadResult success(T result) { return {std::move(result), {}}; }
    [[nodiscard]] static LoadResult failure(std::string message) { return {std::nullopt, std::move(message)}; }
};

// Версия форматов данных этого движка. Файл с большей версией создан более новой версией
// движка или редактора, и загрузчик от него отказывается.
inline constexpr int kFormatVersion = 1;

} // namespace rccfrg::data
