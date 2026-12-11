#pragma once

// JSON по описанию типа (шаг M12e): запись и чтение описанной структуры (core/reflect.hpp) без кода на каждое поле.
//
//   nlohmann::json json = data::toJson(settings);
//   data::LoadResult<Settings> parsed = data::fromJson<Settings>(json, "settings.json");
//
// Поле лежит под своим именем или по пути атрибута core::key ("volume.master" — во вложенном объекте). Чтение:
//   * поля нет — остаётся значение по умолчанию (атрибут core::absent — его значение); лишние поля не мешают;
//   * не тот вид, число вне core::range — ошибка с путём до поля, как у остального разбора данных:
//     «settings.json: поле «volume.music»: число вне допустимого диапазона 0…100»;
//   * дробное — в пределах с допуском на округление и зажимается в них; core::special — строка особого значения;
//   * перечисление — по имени значения; std::array с core::keys — объект с этими ключами;
//   * после чтения структуры — её проверка rccfrgValidate(const T&) → текст ошибки (пусто — всё верно), если она
//     объявлена рядом с описанием.
// Запись: дробное округляется до core::step; значение core::absent, пустая строка, пустой список (M16d), структура T{}
// и элемент массива T{} с core::omitDefault, логическое с core::omitDefault, равное значению поля по умолчанию (у
// структуры T{}: false или true — выключатели возможностей, M14b), и пустой std::optional не пишутся.

#include <rccfrg/core/reflect.hpp>
#include <rccfrg/data/load_result.hpp>

#include <nlohmann/json.hpp>

#include <cmath>
#include <cstdint>
#include <functional>
#include <limits>
#include <span>
#include <string>
#include <string_view>

namespace rccfrg::data {

namespace reflect_detail {

using Json = nlohmann::json;

// Помощники разбора (json_reader.cpp): ошибка — исключение разбора данных с путём до поля.
[[noreturn]] void fail(const std::string& path, const std::string& what);
[[nodiscard]] std::string child(const std::string& path, std::string_view key);
[[nodiscard]] std::string element(const std::string& path, std::size_t index);
void requireObject(const Json& value, const std::string& path);
void requireArray(const Json& value, const std::string& path);
[[nodiscard]] bool readBool(const Json& value, const std::string& path);
[[nodiscard]] int readInt(const Json& value, const std::string& path, int min, int max);
[[nodiscard]] double readNumber(const Json& value, const std::string& path, const core::Attributes& attributes);
[[nodiscard]] std::string readString(const Json& value, const std::string& path);
[[noreturn]] void failEnum(const std::string& path, std::span<const std::string_view> names);
// Значение по пути "a.b" в объекте (nullptr — нет); промежуточное значение не объект — ошибка.
[[nodiscard]] const Json* findPath(const Json& object, std::string_view key, const std::string& path);
// Место для значения по пути "a.b" (вложенные объекты создаются).
[[nodiscard]] Json& makePath(Json& object, std::string_view key);
// Выполнить разбор: ошибка разбора — в результат (пусто — без ошибок).
[[nodiscard]] DataIssue guarded(std::string_view sourceName, const std::function<void()>& body);

[[nodiscard]] inline double roundToStep(double value, double step) {
    if (step <= 0.0) {
        return value;
    }
    // Деление на целое, а не умножение на долю: 0.9 пишется как 0.9, а не 0.9000000000000001.
    const double perUnit = std::round(1.0 / step);
    return perUnit >= 1.0 ? std::round(value * perUnit) / perUnit : std::round(value / step) * step;
}

template <class M> struct ArrayOf : std::false_type {};
template <class E, std::size_t N> struct ArrayOf<std::array<E, N>> : std::true_type {
    using Element = E;
    static constexpr std::size_t size = N;
};
template <class M> struct VectorOf : std::false_type {};
template <class E, class A> struct VectorOf<std::vector<E, A>> : std::true_type {
    using Element = E;
};
template <class M> struct OptionalOf : std::false_type {};
template <class E> struct OptionalOf<std::optional<E>> : std::true_type {
    using Element = E;
};

template <class T>
concept Validated = requires(const T& object) {
    { rccfrgValidate(object) } -> std::convertible_to<std::string>;
};

template <class M> Json valueToJson(const M& value, const core::Attributes& attributes);
template <class M>
void readValue(const Json& json, M& value, const std::string& path, const core::Attributes& attributes);

// fallback — значение поля у структуры по умолчанию (T{}).
template <class M> bool omitted(const M& value, const M& fallback, const core::Attributes& attributes) {
    if constexpr (std::is_arithmetic_v<M> && !std::is_same_v<M, bool>) {
        return attributes.hasAbsent && static_cast<double>(value) == attributes.absentValue;
    } else if constexpr (std::is_same_v<M, bool>) {
        return attributes.omitDefault && value == fallback;
    } else if constexpr (std::is_same_v<M, std::string>) {
        return attributes.omitDefault && value.empty();
    } else if constexpr (OptionalOf<M>::value) {
        return !value.has_value();
    } else if constexpr (VectorOf<M>::value) {
        return attributes.omitDefault && value.empty();
    } else if constexpr (std::is_enum_v<M> || (core::Reflected<M> && std::equality_comparable<M>)) {
        return attributes.omitDefault && value == M{};
    } else {
        return false;
    }
}

template <core::Reflected T> Json objectToJson(const T& object) {
    [[maybe_unused]] static const T defaults{}; // у структуры без полей не нужно
    Json result = Json::object();
    core::forEachField(object, [&](const auto& field, const auto& value) {
        if (omitted(value, defaults.*(field.member), field.attributes)) {
            return;
        }
        const std::string_view key = field.attributes.key.empty() ? field.name : field.attributes.key;
        makePath(result, key) = valueToJson(value, field.attributes);
    });
    return result;
}

template <class M> Json valueToJson(const M& value, const core::Attributes& attributes) {
    if constexpr (std::is_same_v<M, bool> || std::is_integral_v<M> || std::is_same_v<M, std::string>) {
        return value;
    } else if constexpr (std::is_floating_point_v<M>) {
        const auto number = static_cast<double>(value);
        if (attributes.hasSpecial && number == attributes.specialValue) {
            return std::string(attributes.specialName);
        }
        return roundToStep(number, attributes.step);
    } else if constexpr (core::ReflectedEnum<M>) {
        return std::string(core::enumName(value));
    } else if constexpr (core::Reflected<M>) {
        return objectToJson(value);
    } else if constexpr (OptionalOf<M>::value) {
        return valueToJson(*value, attributes);
    } else if constexpr (ArrayOf<M>::value) {
        using E = typename ArrayOf<M>::Element;
        if (!attributes.keys.empty()) {
            Json result = Json::object();
            for (std::size_t i = 0; i < value.size() && i < attributes.keys.size(); ++i) {
                if constexpr (std::equality_comparable<E>) {
                    if (attributes.omitDefault && value[i] == E{}) {
                        continue;
                    }
                }
                result[std::string(attributes.keys[i])] = valueToJson(value[i], attributes);
            }
            return result;
        }
        Json result = Json::array();
        for (const E& item : value) {
            result.push_back(valueToJson(item, attributes));
        }
        return result;
    } else if constexpr (VectorOf<M>::value) {
        Json result = Json::array();
        for (const auto& item : value) {
            result.push_back(valueToJson(item, attributes));
        }
        return result;
    } else {
        static_assert(sizeof(M) == 0, "toJson: вид поля не поддерживается");
    }
}

template <core::Reflected T> void readObject(const Json& json, T& object, const std::string& path) {
    requireObject(json, path);
    core::forEachField(object, [&](const auto& field, auto& value) {
        using M = std::remove_cvref_t<decltype(value)>;
        const core::Attributes& attributes = field.attributes;
        const std::string_view key = attributes.key.empty() ? field.name : attributes.key;
        const Json* found = findPath(json, key, path);
        if (found == nullptr) {
            if constexpr (std::is_arithmetic_v<M> && !std::is_same_v<M, bool>) {
                if (attributes.hasAbsent) {
                    value = static_cast<M>(attributes.absentValue);
                }
            }
            return;
        }
        readValue(*found, value, child(path, key), attributes);
    });
    if constexpr (Validated<T>) {
        const std::string error = rccfrgValidate(std::as_const(object));
        if (!error.empty()) {
            fail(path, error);
        }
    }
}

template <class M>
void readValue(const Json& json, M& value, const std::string& path, const core::Attributes& attributes) {
    if constexpr (std::is_same_v<M, bool>) {
        value = readBool(json, path);
    } else if constexpr (std::is_integral_v<M>) {
        static_assert(sizeof(M) <= sizeof(int) || std::is_signed_v<M>, "fromJson: целые — не шире int");
        int min = std::numeric_limits<int>::min();
        int max = std::numeric_limits<int>::max();
        if constexpr (sizeof(M) < sizeof(int)) {
            min = static_cast<int>(std::numeric_limits<M>::min());
            max = static_cast<int>(std::numeric_limits<M>::max());
        }
        if (attributes.hasRange) {
            min = static_cast<int>(attributes.min);
            max = static_cast<int>(attributes.max);
        }
        value = static_cast<M>(readInt(json, path, min, max));
    } else if constexpr (std::is_floating_point_v<M>) {
        value = static_cast<M>(readNumber(json, path, attributes));
    } else if constexpr (std::is_same_v<M, std::string>) {
        value = readString(json, path);
    } else if constexpr (core::ReflectedEnum<M>) {
        const std::string name = readString(json, path);
        if (const std::optional<M> found = core::enumFromName<M>(name)) {
            value = *found;
        } else {
            constexpr auto values = core::enumValues<M>();
            std::array<std::string_view, values.size()> names{};
            for (std::size_t i = 0; i < values.size(); ++i) {
                names[i] = values[i].name;
            }
            failEnum(path, names);
        }
    } else if constexpr (core::Reflected<M>) {
        readObject(json, value, path);
    } else if constexpr (OptionalOf<M>::value) {
        value.emplace();
        readValue(json, *value, path, attributes);
    } else if constexpr (ArrayOf<M>::value) {
        if (!attributes.keys.empty()) {
            requireObject(json, path);
            for (std::size_t i = 0; i < value.size() && i < attributes.keys.size(); ++i) {
                const auto item = json.find(std::string(attributes.keys[i]));
                if (item != json.end()) {
                    readValue(*item, value[i], child(path, attributes.keys[i]), attributes);
                }
            }
            return;
        }
        requireArray(json, path);
        for (std::size_t i = 0; i < value.size() && i < json.size(); ++i) {
            readValue(json[i], value[i], element(path, i), attributes);
        }
    } else if constexpr (VectorOf<M>::value) {
        requireArray(json, path);
        value.clear();
        value.resize(json.size());
        for (std::size_t i = 0; i < json.size(); ++i) {
            readValue(json[i], value[i], element(path, i), attributes);
        }
    } else {
        static_assert(sizeof(M) == 0, "fromJson: вид поля не поддерживается");
    }
}

} // namespace reflect_detail

// Объект JSON по описанию T.
template <core::Reflected T> [[nodiscard]] nlohmann::json toJson(const T& object) {
    return reflect_detail::objectToJson(object);
}

// Прочитать поля объекта T из JSON (поверх значений, что в нём уже есть). path — путь объекта для сообщений
// (пусто — документ). Ошибка — исключение разбора данных: звать внутри разбора файла (json_reader.hpp, guard).
template <core::Reflected T> void readJson(const nlohmann::json& json, T& object, const std::string& path = {}) {
    reflect_detail::readObject(json, object, path);
}

// Объект T из JSON: поля, которых нет, — по умолчанию. Ошибка — с файлом sourceName и путём до поля.
template <core::Reflected T>
[[nodiscard]] LoadResult<T> fromJson(const nlohmann::json& json, std::string_view sourceName) {
    T object{};
    DataIssue issue = reflect_detail::guarded(sourceName, [&] { reflect_detail::readObject(json, object, {}); });
    if (!issue.empty()) {
        return LoadResult<T>::failure(std::move(issue));
    }
    return LoadResult<T>::success(std::move(object));
}

} // namespace rccfrg::data
