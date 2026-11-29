#include "json_reader.hpp"

#include <limits>

namespace rccfrg::data::detail {

void fail(const std::string& path, const std::string& what) {
    if (path.empty()) {
        throw DataError{what};
    }
    throw DataError{"поле «" + path + "»: " + what};
}

std::string child(const std::string& path, std::string_view key) {
    if (path.empty()) {
        return std::string(key);
    }
    std::string result = path;
    result += '.';
    result += key;
    return result;
}

std::string element(const std::string& path, std::size_t index) {
    return path + "[" + std::to_string(index) + "]";
}

Json parseDocument(std::span<const std::uint8_t> bytes, std::string_view format, int maxVersion) {
    Json document = Json::parse(bytes.begin(), bytes.end(), nullptr, /*allow_exceptions=*/false,
                                /*ignore_comments=*/false);
    if (document.is_discarded()) {
        // Повторный разбор с исключениями — ради сообщения с позицией ошибки.
        try {
            const Json ignored = Json::parse(bytes.begin(), bytes.end());
            (void)ignored;
        } catch (const Json::parse_error& error) {
            fail({}, std::string("не удалось разобрать JSON (байт ") + std::to_string(error.byte) + ")");
        }
        fail({}, "не удалось разобрать JSON");
    }
    if (!document.is_object()) {
        fail({}, "ожидался объект JSON");
    }
    const std::string actualFormat = stringField(document, "format", {});
    if (actualFormat != format) {
        fail("format", "ожидалось \"" + std::string(format) + "\", а в файле \"" + actualFormat + "\"");
    }
    const int version = intField(document, "version", {});
    if (version < 1) {
        fail("version", "версия должна быть не меньше 1");
    }
    if (version > maxVersion) {
        fail("version", "файл версии " + std::to_string(version) + " создан более новой версией движка (" +
                            "поддерживается до " + std::to_string(maxVersion) + ")");
    }
    return document;
}

const Json& requireObject(const Json& value, const std::string& path) {
    if (!value.is_object()) {
        fail(path, "ожидался объект");
    }
    return value;
}

const Json& requireArray(const Json& value, const std::string& path) {
    if (!value.is_array()) {
        fail(path, "ожидался массив");
    }
    return value;
}

const Json& field(const Json& object, std::string_view key, const std::string& path) {
    const Json* value = optionalField(object, key);
    if (value == nullptr) {
        fail(child(path, key), "обязательное поле отсутствует");
    }
    return *value;
}

const Json* optionalField(const Json& object, std::string_view key) {
    const auto it = object.find(key);
    return it == object.end() ? nullptr : &*it;
}

int asInt(const Json& value, const std::string& path) {
    return asIntInRange(value, path, std::numeric_limits<int>::min(), std::numeric_limits<int>::max());
}

int asIntInRange(const Json& value, const std::string& path, int min, int max) {
    if (!value.is_number_integer()) { // is_number_integer() истинно и для беззнаковых
        fail(path, "ожидалось целое число");
    }
    bool inRange = false;
    std::int64_t number = 0;
    if (value.is_number_unsigned()) {
        const auto unsignedNumber = value.get<std::uint64_t>();
        inRange = unsignedNumber <= static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max());
        number = static_cast<std::int64_t>(unsignedNumber);
    } else {
        inRange = true;
        number = value.get<std::int64_t>();
    }
    if (!inRange || number < min || number > max) {
        fail(path, "число вне допустимого диапазона " + std::to_string(min) + "…" + std::to_string(max));
    }
    return static_cast<int>(number);
}

bool asBool(const Json& value, const std::string& path) {
    if (!value.is_boolean()) {
        fail(path, "ожидалось true или false");
    }
    return value.get<bool>();
}

double asNumber(const Json& value, const std::string& path) {
    if (!value.is_number()) {
        fail(path, "ожидалось число");
    }
    return value.get<double>();
}

std::string asString(const Json& value, const std::string& path) {
    if (!value.is_string()) {
        fail(path, "ожидалась строка");
    }
    return value.get<std::string>();
}

std::string asNonEmptyString(const Json& value, const std::string& path) {
    std::string text = asString(value, path);
    if (text.empty()) {
        fail(path, "строка не должна быть пустой");
    }
    return text;
}

int intField(const Json& object, std::string_view key, const std::string& path) {
    return asInt(field(object, key, path), child(path, key));
}

int intField(const Json& object, std::string_view key, const std::string& path, int fallback) {
    const Json* value = optionalField(object, key);
    return value == nullptr ? fallback : asInt(*value, child(path, key));
}

std::string stringField(const Json& object, std::string_view key, const std::string& path) {
    return asString(field(object, key, path), child(path, key));
}

std::string stringField(const Json& object, std::string_view key, const std::string& path, std::string fallback) {
    const Json* value = optionalField(object, key);
    return value == nullptr ? fallback : asString(*value, child(path, key));
}

bool boolField(const Json& object, std::string_view key, const std::string& path, bool fallback) {
    const Json* value = optionalField(object, key);
    return value == nullptr ? fallback : asBool(*value, child(path, key));
}

} // namespace rccfrg::data::detail
