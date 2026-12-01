#include <rccfrg/editor/json_utils.hpp>

#include <charconv>

namespace rccfrg::editor {

namespace {

std::optional<std::size_t> parseIndex(std::string_view token) {
    if (token.empty() || (token.size() > 1 && token[0] == '0')) {
        return std::nullopt;
    }
    std::size_t value = 0;
    const auto [end, error] = std::from_chars(token.data(), token.data() + token.size(), value);
    if (error != std::errc{} || end != token.data() + token.size()) {
        return std::nullopt;
    }
    return value;
}

template <typename Json> Json* walk(Json& root, const JsonPointer& pointer) {
    Json* node = &root;
    for (const std::string& token : pointerTokens(pointer)) {
        if (node->is_object()) {
            const auto it = node->find(token);
            if (it == node->end()) {
                return nullptr;
            }
            node = &*it;
        } else if (node->is_array()) {
            const std::optional<std::size_t> index = parseIndex(token);
            if (!index || *index >= node->size()) {
                return nullptr;
            }
            node = &(*node)[*index];
        } else {
            return nullptr;
        }
    }
    return node;
}

} // namespace

JsonDocument valueOr(const JsonDocument& object, std::string_view key, JsonDocument fallback) {
    if (const JsonDocument* field = fieldOf(object, key)) {
        return *field;
    }
    return fallback;
}

const JsonDocument* fieldOf(const JsonDocument& object, std::string_view key) {
    if (!object.is_object()) {
        return nullptr;
    }
    const auto it = object.find(key);
    return it == object.end() ? nullptr : &*it;
}

int intOr(const JsonDocument& object, std::string_view key, int fallback) {
    const JsonDocument* value = fieldOf(object, key);
    return value != nullptr && value->is_number_integer() ? value->get<int>() : fallback;
}

bool boolOr(const JsonDocument& object, std::string_view key, bool fallback) {
    const JsonDocument* value = fieldOf(object, key);
    return value != nullptr && value->is_boolean() ? value->get<bool>() : fallback;
}

std::string stringOr(const JsonDocument& object, std::string_view key, std::string_view fallback) {
    const JsonDocument* value = fieldOf(object, key);
    return value != nullptr && value->is_string() ? value->get<std::string>() : std::string(fallback);
}

void setOrdered(JsonDocument& object, std::string_view key, JsonDocument value,
                std::span<const std::string_view> order) {
    if (!object.is_object()) {
        object = JsonDocument::object();
    }
    if (const auto it = object.find(key); it != object.end()) {
        *it = std::move(value);
        return;
    }
    // Место нового ключа: перед первым существующим ключом, который в order идёт после него.
    std::size_t rank = order.size();
    for (std::size_t i = 0; i < order.size(); ++i) {
        if (order[i] == key) {
            rank = i;
        }
    }
    const auto rankOf = [&](std::string_view name) {
        for (std::size_t i = 0; i < order.size(); ++i) {
            if (order[i] == name) {
                return i;
            }
        }
        return order.size();
    };
    if (rank == order.size()) {
        object[std::string(key)] = std::move(value);
        return;
    }
    JsonDocument rebuilt = JsonDocument::object();
    std::optional<JsonDocument> pending(std::move(value)); // вставляется один раз — перед первым ключом старше
    for (auto it = object.begin(); it != object.end(); ++it) {
        if (pending && rankOf(it.key()) > rank && rankOf(it.key()) < order.size()) {
            rebuilt[std::string(key)] = std::move(*pending);
            pending.reset();
        }
        rebuilt[it.key()] = std::move(it.value());
    }
    if (pending) {
        rebuilt[std::string(key)] = std::move(*pending);
    }
    object = std::move(rebuilt);
}

const JsonDocument* resolve(const JsonDocument& root, const JsonPointer& pointer) {
    return walk(root, pointer);
}

JsonDocument* resolve(JsonDocument& root, const JsonPointer& pointer) {
    return walk(root, pointer);
}

std::vector<std::string> pointerTokens(const JsonPointer& pointer) {
    std::vector<std::string> tokens;
    const std::string text = pointer.to_string();
    std::size_t pos = 0;
    while (pos < text.size()) {
        const std::size_t start = pos + 1; // после '/'
        std::size_t end = text.find('/', start);
        if (end == std::string::npos) {
            end = text.size();
        }
        std::string token;
        for (std::size_t i = start; i < end; ++i) {
            if (text[i] == '~' && i + 1 < end) {
                token += text[i + 1] == '1' ? '/' : '~';
                ++i;
            } else {
                token += text[i];
            }
        }
        tokens.push_back(std::move(token));
        pos = end;
    }
    return tokens;
}

JsonPointer pointerFromTokens(std::span<const std::string> tokens) {
    JsonPointer pointer;
    for (const std::string& token : tokens) {
        pointer /= token;
    }
    return pointer;
}

bool pointerStartsWith(const JsonPointer& a, const JsonPointer& b) {
    const std::vector<std::string> left = pointerTokens(a);
    const std::vector<std::string> right = pointerTokens(b);
    if (right.size() > left.size()) {
        return false;
    }
    for (std::size_t i = 0; i < right.size(); ++i) {
        if (left[i] != right[i]) {
            return false;
        }
    }
    return true;
}

std::string enginePath(const JsonPointer& pointer) {
    std::string path;
    for (const std::string& token : pointerTokens(pointer)) {
        if (parseIndex(token)) {
            path += "[" + token + "]";
        } else {
            path += (path.empty() ? "" : ".") + token;
        }
    }
    return path;
}

std::optional<JsonPointer> pointerFromEnginePath(std::string_view path) {
    JsonPointer pointer;
    std::size_t pos = 0;
    while (pos < path.size()) {
        if (path[pos] == '.') {
            ++pos;
            continue;
        }
        if (path[pos] == '[') {
            const std::size_t close = path.find(']', pos);
            if (close == std::string_view::npos) {
                return std::nullopt;
            }
            const std::optional<std::size_t> index = parseIndex(path.substr(pos + 1, close - pos - 1));
            if (!index) {
                return std::nullopt;
            }
            pointer /= *index;
            pos = close + 1;
            continue;
        }
        const std::size_t end = path.find_first_of(".[", pos);
        const std::string_view key =
            path.substr(pos, end == std::string_view::npos ? std::string_view::npos : end - pos);
        pointer /= std::string(key);
        pos = end == std::string_view::npos ? path.size() : end;
    }
    return pointer;
}

std::string errorFieldPath(std::string_view message) {
    constexpr std::string_view kOpen = "поле «";
    constexpr std::string_view kClose = "»";
    const std::size_t start = message.find(kOpen);
    if (start == std::string_view::npos) {
        return {};
    }
    const std::size_t from = start + kOpen.size();
    const std::size_t end = message.find(kClose, from);
    return end == std::string_view::npos ? std::string() : std::string(message.substr(from, end - from));
}

} // namespace rccfrg::editor
