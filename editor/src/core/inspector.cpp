#include <rccfrg/editor/inspector.hpp>

#include <algorithm>
#include <cmath>
#include <vector>

namespace rccfrg::editor {

namespace {

const JsonDocument* findPath(const JsonDocument& document, std::string_view path) {
    const JsonDocument* current = &document;
    while (true) {
        if (!current->is_object()) {
            return nullptr;
        }
        const std::size_t dot = path.find('.');
        const auto it = current->find(std::string(path.substr(0, dot)));
        if (it == current->end()) {
            return nullptr;
        }
        if (dot == std::string_view::npos) {
            return &*it;
        }
        current = &*it;
        path = path.substr(dot + 1);
    }
}

// Значение JSON в Value по виду поля; не того вида — пусто.
core::Value fromJson(const JsonDocument& json, core::ValueKind kind) {
    switch (kind) {
    case core::ValueKind::Bool:
        return json.is_boolean() ? core::Value{json.get<bool>()} : core::Value{};
    case core::ValueKind::Int:
        return json.is_number_integer() ? core::Value{json.get<std::int64_t>()} : core::Value{};
    case core::ValueKind::Double:
        return json.is_number() ? core::Value{json.get<double>()} : core::Value{};
    case core::ValueKind::String:
    case core::ValueKind::Enum:
        return json.is_string() ? core::Value{json.get<std::string>()} : core::Value{};
    default:
        return {};
    }
}

} // namespace

core::Value documentValue(const JsonDocument& document, const core::FieldInfo& field, const void* defaults) {
    if (const JsonDocument* found = findPath(document, field.jsonKey())) {
        core::Value value = fromJson(*found, field.kind);
        if (!std::holds_alternative<std::monostate>(value)) {
            return value;
        }
    }
    return defaults != nullptr && field.get != nullptr ? field.get(defaults) : core::Value{};
}

const JsonDocument* documentObject(const JsonDocument& document, const core::FieldInfo& field) {
    const JsonDocument* found = findPath(document, field.jsonKey());
    return found != nullptr && found->is_object() ? found : nullptr;
}

bool setDocumentValue(JsonDocument& document, std::string_view path, const core::FieldInfo& field,
                      const core::Value& value) {
    const core::Attributes& attributes = field.attributes;
    JsonDocument json;
    bool erase = false;
    switch (field.kind) {
    case core::ValueKind::Bool:
        if (!std::holds_alternative<bool>(value)) {
            return false;
        }
        json = std::get<bool>(value);
        break;
    case core::ValueKind::Int:
    case core::ValueKind::Double: {
        double number = 0.0;
        if (const auto* integer = std::get_if<std::int64_t>(&value)) {
            number = static_cast<double>(*integer);
        } else if (const auto* real = std::get_if<double>(&value)) {
            number = *real;
        } else {
            return false;
        }
        if (attributes.hasRange) {
            number = std::clamp(number, attributes.min, attributes.max);
        }
        // Целое и у дробного поля пишется целым ("rate": 20, а не 20.0) — как пишут руками.
        if (field.kind == core::ValueKind::Int || (std::trunc(number) == number && std::abs(number) < 1e15)) {
            json = static_cast<std::int64_t>(std::trunc(number));
        } else {
            json = number;
        }
        break;
    }
    case core::ValueKind::String:
    case core::ValueKind::Enum:
        if (!std::holds_alternative<std::string>(value)) {
            return false;
        }
        erase = attributes.omitDefault && std::get<std::string>(value).empty();
        json = std::get<std::string>(value);
        break;
    default:
        return false;
    }

    // Путь: объекты по дороге создаются (при записи) или убираются опустевшие (при удалении).
    std::vector<std::string> parts;
    for (std::string_view rest = path;;) {
        const std::size_t dot = rest.find('.');
        parts.emplace_back(rest.substr(0, dot));
        if (dot == std::string_view::npos) {
            break;
        }
        rest = rest.substr(dot + 1);
    }
    if (erase) {
        std::vector<JsonDocument*> chain{&document};
        for (std::size_t i = 0; i + 1 < parts.size(); ++i) {
            JsonDocument& current = *chain.back();
            const auto it = current.find(parts[i]);
            if (it == current.end() || !it->is_object()) {
                return false;
            }
            chain.push_back(&*it);
        }
        if (chain.back()->erase(parts.back()) == 0) {
            return false;
        }
        for (std::size_t i = chain.size() - 1; i > 0 && chain[i]->empty(); --i) {
            chain[i - 1]->erase(parts[i - 1]);
        }
        return true;
    }
    JsonDocument* current = &document;
    for (std::size_t i = 0; i + 1 < parts.size(); ++i) {
        JsonDocument& next = (*current)[parts[i]];
        if (!next.is_object()) {
            next = JsonDocument::object();
        }
        current = &next;
    }
    JsonDocument& target = (*current)[parts.back()];
    if (target == json) {
        return false;
    }
    target = std::move(json);
    return true;
}

void wholeNumbers(JsonDocument& document) {
    if (document.is_number_float()) {
        const double number = document.get<double>();
        if (std::trunc(number) == number && std::abs(number) < 1e15) {
            document = static_cast<std::int64_t>(number);
        }
    } else if (document.is_structured()) {
        for (JsonDocument& child : document) {
            wholeNumbers(child);
        }
    }
}

void orderLike(JsonDocument& document, const core::TypeInfo& type) {
    if (!document.is_object()) {
        return;
    }
    JsonDocument ordered = JsonDocument::object();
    for (const core::FieldInfo& field : type.fields) {
        // Путь через точку ("encounters.steps") — по первой части.
        const std::string_view path = field.jsonKey();
        const std::string key(path.substr(0, path.find('.')));
        const auto it = document.find(key);
        if (it == document.end() || ordered.contains(key)) {
            continue;
        }
        JsonDocument value = std::move(*it);
        if (field.kind == core::ValueKind::Struct && field.type != nullptr && key == path) {
            orderLike(value, *field.type);
        }
        ordered[key] = std::move(value);
    }
    for (auto it = document.begin(); it != document.end(); ++it) {
        if (!ordered.contains(it.key())) {
            ordered[it.key()] = std::move(it.value());
        }
    }
    document = std::move(ordered);
}

} // namespace rccfrg::editor
