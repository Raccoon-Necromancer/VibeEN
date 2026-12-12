#include <rccfrg/data/reflect_json.hpp>

#include <rccfrg/core/message.hpp>

#include "json_reader.hpp"

#include <algorithm>

namespace rccfrg::data::reflect_detail {

void fail(const std::string& path, const std::string& what) {
    detail::fail(path, what);
}

std::string child(const std::string& path, std::string_view key) {
    return detail::child(path, key);
}

std::string element(const std::string& path, std::size_t index) {
    return detail::element(path, index);
}

void requireObject(const Json& value, const std::string& path) {
    detail::requireObject(value, path);
}

void requireArray(const Json& value, const std::string& path) {
    detail::requireArray(value, path);
}

bool readBool(const Json& value, const std::string& path) {
    return detail::asBool(value, path);
}

int readInt(const Json& value, const std::string& path, int min, int max) {
    return detail::asIntInRange(value, path, min, max);
}

namespace {

std::string number(double value) {
    return core::toText(core::Value{value});
}

[[noreturn]] void failNumber(const std::string& path, const core::Attributes& attributes) {
    if (attributes.hasSpecial && attributes.hasRange) {
        fail(path, core::msg("data.specialOrRange", "ожидалось «{0}» или число от {1} до {2}", attributes.specialName,
                             number(attributes.min), number(attributes.max)));
    }
    if (attributes.hasRange) {
        fail(path, core::msg("data.numberRange", "ожидалось число от {0} до {1}", number(attributes.min),
                             number(attributes.max)));
    }
    fail(path, core::msg("data.expectedNumber", "ожидалось число"));
}

} // namespace

double readNumber(const Json& value, const std::string& path, const core::Attributes& attributes) {
    if (attributes.hasSpecial && value.is_string() && value.get_ref<const std::string&>() == attributes.specialName) {
        return attributes.specialValue;
    }
    if (!value.is_number()) {
        failNumber(path, attributes);
    }
    const double result = value.get<double>();
    if (!attributes.hasRange) {
        return result;
    }
    // С допуском на округление при записи — и зажимается в пределы.
    if (result < attributes.min - 1e-9 || result > attributes.max + 1e-9) {
        failNumber(path, attributes);
    }
    return std::clamp(result, attributes.min, attributes.max);
}

std::string readString(const Json& value, const std::string& path) {
    return detail::asString(value, path);
}

void failEnum(const std::string& path, std::span<const std::string_view> names) {
    std::string list;
    for (const std::string_view name : names) {
        list += (list.empty() ? "" : ", ") + std::string(name);
    }
    fail(path, core::msg("data.expectedEnum", "ожидалось одно из: {0}", list));
}

const Json* findPath(const Json& object, std::string_view key, const std::string& path) {
    const Json* current = &object;
    std::string currentPath = path;
    while (true) {
        const std::size_t dot = key.find('.');
        const std::string_view part = key.substr(0, dot);
        const Json* next = detail::optionalField(*current, part);
        if (next == nullptr || dot == std::string_view::npos) {
            return next;
        }
        currentPath = child(currentPath, part);
        detail::requireObject(*next, currentPath);
        current = next;
        key = key.substr(dot + 1);
    }
}

Json& makePath(Json& object, std::string_view key) {
    Json* current = &object;
    while (true) {
        const std::size_t dot = key.find('.');
        Json& next = (*current)[std::string(key.substr(0, dot))];
        if (dot == std::string_view::npos) {
            return next;
        }
        if (!next.is_object()) {
            next = Json::object();
        }
        current = &next;
        key = key.substr(dot + 1);
    }
}

DataIssue guarded(std::string_view sourceName, const std::function<void()>& body) {
    try {
        body();
    } catch (const detail::DataError& error) {
        return fieldIssue(sourceName, error.field, error.what);
    }
    return {};
}

} // namespace rccfrg::data::reflect_detail
