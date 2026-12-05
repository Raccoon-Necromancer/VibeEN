#pragma once

// Внутренние помощники для разбора JSON с понятными сообщениями об ошибках.
// Ошибка разбора бросается как DataError и превращается в LoadResult::failure в guard().

#include <rccfrg/data/direction.hpp>
#include <rccfrg/data/load_result.hpp>

#include <nlohmann/json.hpp>

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// GCC 13+ ложно предупреждает о «висячей ссылке», когда функция, возвращающая ссылку на часть
// документа, получает временную строку пути. Ссылки здесь всегда указывают внутрь документа.
#if defined(__GNUC__) && !defined(__clang__) && __GNUC__ >= 13
#pragma GCC diagnostic ignored "-Wdangling-reference"
#endif

namespace rccfrg::data::detail {

using Json = nlohmann::json;

// Ошибка разбора: путь до поля (пусто — документ целиком) и что не так (core::msg).
struct DataError {
    std::string field;
    std::string what;
};

[[noreturn]] void fail(const std::string& path, const std::string& what);

// Путь к полю для сообщений: "layers[2].tiles".
[[nodiscard]] std::string child(const std::string& path, std::string_view key);
[[nodiscard]] std::string element(const std::string& path, std::size_t index);

// Предел вложенности документов JSON и CBOR. Самые глубокие файлы демо — карты (события →
// страницы → команды с ветвями) — 12 уровней; предел — с большим запасом. Дальше разборщики команд,
// запись документов и dump() рекурсивны: повреждённый или нарочно собранный документ в тысячи
// уровней переполнил бы стек.
inline constexpr std::size_t kMaxJsonDepth = 256;

// true — вложенность документа больше limit (обход без рекурсии).
template <class Document> [[nodiscard]] bool deeperThan(const Document& document, std::size_t limit) {
    std::vector<std::pair<const Document*, std::size_t>> pending{{&document, 1}};
    while (!pending.empty()) {
        const auto [value, depth] = pending.back();
        pending.pop_back();
        if (!value->is_structured()) {
            continue;
        }
        if (depth > limit) {
            return true;
        }
        for (const Document& item : *value) {
            if (item.is_structured()) {
                pending.emplace_back(&item, depth + 1);
            }
        }
    }
    return false;
}

// То же для CBOR — до from_cbor: разбор CBOR в nlohmann рекурсивный, глубокий файл уронил бы его сам.
// Повреждённый CBOR — тоже true.
[[nodiscard]] bool cborDeeperThan(std::span<const std::uint8_t> bytes, std::size_t limit);

// Ключ объекта — номер без нулей впереди и знака: "12", "0". nullopt — не номер или "012", "+1", "-0":
// иначе "1" и "01" стали бы одним номером, и одно из значений молча пропало бы.
[[nodiscard]] std::optional<int> numberKey(std::string_view key);

// Разобрать документ, проверить, что это объект с "format" == format и "version" от 1 до maxVersion.
[[nodiscard]] Json parseDocument(std::span<const std::uint8_t> bytes, std::string_view format,
                                 int maxVersion = kFormatVersion);

const Json& requireObject(const Json& value, const std::string& path);
const Json& requireArray(const Json& value, const std::string& path);
[[nodiscard]] const Json& field(const Json& object, std::string_view key, const std::string& path);
[[nodiscard]] const Json* optionalField(const Json& object, std::string_view key);

[[nodiscard]] int asInt(const Json& value, const std::string& path);
[[nodiscard]] int asIntInRange(const Json& value, const std::string& path, int min, int max);
// Элемент index массива array — целое в [min, max]. Путь элемента (path[index]) строится только для ошибки:
// у карты 256×256 в трёх слоях — четверть миллиона клеток, и строка пути на каждую была дороже разбора (M7b).
[[nodiscard]] int asIntElementInRange(const Json& array, std::size_t index, const std::string& path, int min, int max);
[[nodiscard]] bool asBool(const Json& value, const std::string& path);
// Любое число (целое или дробное).
[[nodiscard]] double asNumber(const Json& value, const std::string& path);
[[nodiscard]] std::string asString(const Json& value, const std::string& path);
[[nodiscard]] std::string asNonEmptyString(const Json& value, const std::string& path);

// Обязательные и необязательные поля объекта.
[[nodiscard]] int intField(const Json& object, std::string_view key, const std::string& path);
[[nodiscard]] int intField(const Json& object, std::string_view key, const std::string& path, int fallback);
// Необязательное поле — целое в [min, max]; нет поля — fallback.
[[nodiscard]] int intRange(const Json& object, std::string_view key, const std::string& path, int min, int max,
                           int fallback);
[[nodiscard]] std::string stringField(const Json& object, std::string_view key, const std::string& path);
[[nodiscard]] std::string stringField(const Json& object, std::string_view key, const std::string& path,
                                      std::string fallback);
[[nodiscard]] bool boolField(const Json& object, std::string_view key, const std::string& path, bool fallback);

[[nodiscard]] Direction asDirection(const Json& value, const std::string& path);
[[nodiscard]] Direction directionField(const Json& object, std::string_view key, const std::string& path,
                                       Direction fallback);

template <typename T, typename Body> [[nodiscard]] LoadResult<T> guard(std::string_view sourceName, Body body) {
    try {
        return LoadResult<T>::success(body());
    } catch (const DataError& error) {
        return LoadResult<T>::failure(fieldIssue(sourceName, error.field, error.what));
    }
}

} // namespace rccfrg::data::detail
