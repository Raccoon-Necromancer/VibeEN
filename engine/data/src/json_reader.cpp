#include "json_reader.hpp"

#include <charconv>

#include <cstdint>
#include <limits>
#include <utility>
#include <vector>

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

namespace {

// Аргумент заголовка элемента CBOR: info < 24 — само число, 24…27 — 1, 2, 4 или 8 байт следом.
bool cborArgument(std::span<const std::uint8_t> bytes, std::size_t& pos, std::uint8_t info, std::uint64_t& value) {
    if (info < 24) {
        value = info;
        return true;
    }
    if (info > 27) {
        return false;
    }
    const std::size_t size = std::size_t{1} << (info - 24);
    if (size > bytes.size() - pos) {
        return false;
    }
    value = 0;
    for (std::size_t i = 0; i < size; ++i) {
        value = (value << 8) | bytes[pos++];
    }
    return true;
}

} // namespace

bool cborDeeperThan(std::span<const std::uint8_t> bytes, std::size_t limit) {
    // Обход без рекурсии: SAX-разбор CBOR в nlohmann рекурсивный, и даже до предела в 256 уровней его
    // кадры в отладочной сборке MSVC (стек 1 МБ) не помещались. Проверяется только строение:
    // остальные ошибки найдёт from_cbor.
    struct Level {
        std::uint64_t left = 0; // сколько элементов ещё впереди (у словаря — ключи и значения)
        bool indefinite = false; // длина не задана: до 0xFF
    };
    std::vector<Level> levels{{1, false}}; // корень — один элемент
    std::size_t pos = 0;
    while (!levels.empty()) {
        if (!levels.back().indefinite && levels.back().left == 0) {
            levels.pop_back();
            continue;
        }
        if (pos >= bytes.size()) {
            return true; // оборван
        }
        const std::uint8_t head = bytes[pos++];
        if (head == 0xFF) {
            if (!levels.back().indefinite) {
                return true;
            }
            levels.pop_back();
            continue;
        }
        const int major = head >> 5;
        const auto info = static_cast<std::uint8_t>(head & 0x1F);
        const bool indefinite = info == 31;
        std::uint64_t argument = 0;
        if (indefinite ? major < 2 || major > 5 : !cborArgument(bytes, pos, info, argument)) {
            return true;
        }
        if (major == 6) {
            continue; // метка относится к следующему элементу
        }
        if (!levels.back().indefinite) {
            --levels.back().left;
        }
        if (indefinite || major == 4 || major == 5) {
            if (levels.size() > limit) {
                return true;
            }
            if (major == 5 && argument > std::numeric_limits<std::uint64_t>::max() / 2) {
                return true;
            }
            levels.push_back({major == 5 ? argument * 2 : argument, indefinite});
        } else if (major == 2 || major == 3) {
            if (argument > bytes.size() - pos) {
                return true;
            }
            pos += static_cast<std::size_t>(argument);
        }
    }
    return pos != bytes.size();
}

std::optional<int> numberKey(std::string_view key) {
    int value = 0;
    const auto [end, error] = std::from_chars(key.data(), key.data() + key.size(), value);
    if (error != std::errc{} || end != key.data() + key.size() || std::to_string(value) != key) {
        return std::nullopt;
    }
    return value;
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
        } catch (const Json::out_of_range&) {
            // Число вне диапазона double (1e999, целое из сотен цифр) — out_of_range, а не parse_error.
            fail({}, "не удалось разобрать JSON: число вне допустимого диапазона");
        } catch (const Json::exception& error) {
            // Прочие ошибки nlohmann не должны уронить загрузку: файл просто не разобран.
            fail({}, std::string("не удалось разобрать JSON: ") + error.what());
        }
        fail({}, "не удалось разобрать JSON");
    }
    if (deeperThan(document, kMaxJsonDepth)) {
        fail({}, "вложенность JSON больше " + std::to_string(kMaxJsonDepth) + " уровней");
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

namespace {

// Целое в [min, max] — или пусто (не целое, вне диапазона).
std::optional<int> intInRange(const Json& value, int min, int max) noexcept {
    // get_ptr не бросает исключений (в отличие от get) и пуст для другого типа значения.
    std::int64_t number = 0;
    if (const auto* signedNumber = value.get_ptr<const Json::number_integer_t*>()) {
        number = *signedNumber;
    } else if (const auto* unsignedNumber = value.get_ptr<const Json::number_unsigned_t*>()) {
        if (*unsignedNumber > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
            return std::nullopt;
        }
        number = static_cast<std::int64_t>(*unsignedNumber);
    } else {
        return std::nullopt;
    }
    if (number < min || number > max) {
        return std::nullopt;
    }
    return static_cast<int>(number);
}

} // namespace

int asIntInRange(const Json& value, const std::string& path, int min, int max) {
    if (const std::optional<int> number = intInRange(value, min, max)) {
        return *number;
    }
    if (!value.is_number_integer()) {
        fail(path, "ожидалось целое число");
    }
    fail(path, "число вне допустимого диапазона " + std::to_string(min) + "…" + std::to_string(max));
}

int asIntElementInRange(const Json& array, std::size_t index, const std::string& path, int min, int max) {
    const Json& value = array[index];
    if (const std::optional<int> number = intInRange(value, min, max)) {
        return *number;
    }
    return asIntInRange(value, element(path, index), min, max);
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

int intRange(const Json& object, std::string_view key, const std::string& path, int min, int max, int fallback) {
    const Json* value = optionalField(object, key);
    return value == nullptr ? fallback : asIntInRange(*value, child(path, key), min, max);
}

std::string stringField(const Json& object, std::string_view key, const std::string& path) {
    return asString(field(object, key, path), child(path, key));
}

std::string stringField(const Json& object, std::string_view key, const std::string& path, std::string fallback) {
    const Json* value = optionalField(object, key);
    return value == nullptr ? std::move(fallback) : asString(*value, child(path, key));
}

bool boolField(const Json& object, std::string_view key, const std::string& path, bool fallback) {
    const Json* value = optionalField(object, key);
    return value == nullptr ? fallback : asBool(*value, child(path, key));
}

} // namespace rccfrg::data::detail
