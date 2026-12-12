#include <rccfrg/core/reflect.hpp>

#include <rccfrg/core/log.hpp>
#include <rccfrg/core/message.hpp>

#include <cctype>
#include <cstdio>
#include <cstring>
#include <mutex>

namespace rccfrg::core {

const FieldInfo* TypeInfo::field(std::string_view fieldName) const noexcept {
    for (const FieldInfo& each : fields) {
        if (each.name == fieldName || each.publicName() == fieldName) {
            return &each;
        }
    }
    return nullptr;
}

const MethodInfo* TypeInfo::method(std::string_view methodName) const noexcept {
    for (const MethodInfo& each : methods) {
        if (each.name == methodName) {
            return &each;
        }
    }
    return nullptr;
}

std::string TypeInfo::eventName() const {
    if (!attributes.name.empty()) {
        return std::string(attributes.name);
    }
    std::string result(name);
    if (!result.empty()) {
        result[0] = static_cast<char>(std::tolower(static_cast<unsigned char>(result[0])));
    }
    return result;
}

std::size_t formatValue(const Value& value, char* buffer, std::size_t size) noexcept {
    if (size == 0) {
        return 0;
    }
    int written = 0;
    if (std::holds_alternative<std::monostate>(value)) {
        written = std::snprintf(buffer, size, "—");
    } else if (const bool* flag = std::get_if<bool>(&value)) {
        written = std::snprintf(buffer, size, "%s", *flag ? "true" : "false");
    } else if (const std::int64_t* integer = std::get_if<std::int64_t>(&value)) {
        written = std::snprintf(buffer, size, "%lld", static_cast<long long>(*integer));
    } else if (const double* real = std::get_if<double>(&value)) {
        written = std::snprintf(buffer, size, "%g", *real);
    } else if (const std::string* text = std::get_if<std::string>(&value)) {
        written = std::snprintf(buffer, size, "%s", text->c_str());
    }
    if (written < 0) {
        buffer[0] = '\0';
        return 0;
    }
    return std::min(static_cast<std::size_t>(written), size - 1);
}

std::string toText(const Value& value) {
    if (const std::string* text = std::get_if<std::string>(&value)) {
        return *text;
    }
    char buffer[64];
    const std::size_t length = formatValue(value, buffer, sizeof(buffer));
    return {buffer, length};
}

namespace detail {

std::string wrongKind(ValueKind kind) {
    switch (kind) {
    case ValueKind::Bool:
        return core::msg("reflect.expectedBool", "ожидалось true или false");
    case ValueKind::Int:
        return core::msg("reflect.expectedInt", "ожидалось целое число");
    case ValueKind::Double:
        return core::msg("reflect.expectedNumber", "ожидалось число");
    case ValueKind::String:
        return core::msg("reflect.expectedString", "ожидалась строка");
    case ValueKind::Enum:
        return core::msg("reflect.expectedEnum", "ожидалось имя значения");
    default:
        return core::msg("reflect.notWritable", "поле не записывается");
    }
}

std::string outOfRange(double min, double max) {
    return core::msg("reflect.range", "ожидалось число от {0} до {1}", toText(min), toText(max));
}

} // namespace detail

namespace {

std::mutex& registryMutex() {
    static std::mutex mutex;
    return mutex;
}

} // namespace

void TypeRegistry::add(const TypeInfo& type) {
    const std::scoped_lock lock(registryMutex());
    for (const TypeInfo* known : m_types) {
        if (known->name == type.name) {
            if (known != &type) {
                RCCFRG_LOG_ERROR("core", "Описание типа %.*s уже есть — второе не добавлено",
                                 static_cast<int>(type.name.size()), type.name.data());
            }
            return;
        }
    }
    m_types.push_back(&type);
}

const TypeInfo* TypeRegistry::find(std::string_view name) const noexcept {
    const std::scoped_lock lock(registryMutex());
    for (const TypeInfo* known : m_types) {
        if (known->name == name) {
            return known;
        }
    }
    return nullptr;
}

std::vector<const TypeInfo*> TypeRegistry::all() const {
    const std::scoped_lock lock(registryMutex());
    return m_types;
}

TypeRegistry& types() {
    static TypeRegistry registry;
    return registry;
}

} // namespace rccfrg::core
