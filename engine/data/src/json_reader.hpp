#pragma once

// Внутренние помощники для разбора JSON с понятными сообщениями об ошибках.
// Ошибка разбора бросается как DataError и превращается в LoadResult::failure в guard().

#include <rccfrg/data/direction.hpp>
#include <rccfrg/data/load_result.hpp>

#include <nlohmann/json.hpp>

#include <cstdint>
#include <span>
#include <string>
#include <string_view>

// GCC 13+ ложно предупреждает о «висячей ссылке», когда функция, возвращающая ссылку на часть
// документа, получает временную строку пути. Ссылки здесь всегда указывают внутрь документа.
#if defined(__GNUC__) && !defined(__clang__) && __GNUC__ >= 13
#pragma GCC diagnostic ignored "-Wdangling-reference"
#endif

namespace rccfrg::data::detail {

using Json = nlohmann::json;

struct DataError {
    std::string message;
};

[[noreturn]] void fail(const std::string& path, const std::string& what);

// Путь к полю для сообщений: "layers[2].tiles".
[[nodiscard]] std::string child(const std::string& path, std::string_view key);
[[nodiscard]] std::string element(const std::string& path, std::size_t index);

// Разобрать документ, проверить, что это объект с "format" == format и "version" от 1 до maxVersion.
[[nodiscard]] Json parseDocument(std::span<const std::uint8_t> bytes, std::string_view format,
                                 int maxVersion = kFormatVersion);

const Json& requireObject(const Json& value, const std::string& path);
const Json& requireArray(const Json& value, const std::string& path);
[[nodiscard]] const Json& field(const Json& object, std::string_view key, const std::string& path);
[[nodiscard]] const Json* optionalField(const Json& object, std::string_view key);

[[nodiscard]] int asInt(const Json& value, const std::string& path);
[[nodiscard]] int asIntInRange(const Json& value, const std::string& path, int min, int max);
[[nodiscard]] bool asBool(const Json& value, const std::string& path);
// Любое число (целое или дробное).
[[nodiscard]] double asNumber(const Json& value, const std::string& path);
[[nodiscard]] std::string asString(const Json& value, const std::string& path);
[[nodiscard]] std::string asNonEmptyString(const Json& value, const std::string& path);

// Обязательные и необязательные поля объекта.
[[nodiscard]] int intField(const Json& object, std::string_view key, const std::string& path);
[[nodiscard]] int intField(const Json& object, std::string_view key, const std::string& path, int fallback);
[[nodiscard]] std::string stringField(const Json& object, std::string_view key, const std::string& path);
[[nodiscard]] std::string stringField(const Json& object, std::string_view key, const std::string& path,
                                      std::string fallback);
[[nodiscard]] bool boolField(const Json& object, std::string_view key, const std::string& path, bool fallback);

[[nodiscard]] Direction asDirection(const Json& value, const std::string& path);
[[nodiscard]] Direction directionField(const Json& object, std::string_view key, const std::string& path,
                                       Direction fallback);

template <typename T, typename Body>
[[nodiscard]] LoadResult<T> guard(std::string_view sourceName, Body body) {
    try {
        return LoadResult<T>::success(body());
    } catch (const DataError& error) {
        return LoadResult<T>::failure(std::string(sourceName) + ": " + error.message);
    }
}

} // namespace rccfrg::data::detail
