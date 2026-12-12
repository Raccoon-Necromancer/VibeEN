#include <rccfrg/data/json_writer.hpp>

#include <rccfrg/core/message.hpp>

#include "json_reader.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <vector>

namespace rccfrg::data {

namespace {

// Стиль Compact: объект глубиной не больше 2 (значения и контейнеры из значений) или список из одних
// значений пишется в строку, если строка (с отступом, ключом и запятой) не длиннее этого.
constexpr std::size_t kCompactLineLimit = 120;

// Поля заголовка карты в порядке записи (как в tools/make_demo_assets.py, write_map).
constexpr std::array<std::string_view, 9> kMapHeader = {
    "format", "version", "id", "name", "width", "height", "tilemaps", "music", "battleBackground"};

// Назначения слоя (M11a, тенетайлы — доработка M13d) — каждое на своей строке слоя.
bool isLayerSlots(std::string_view name) {
    return name == "tilesets" || name == "autotiles" || name == "anitiles" || name == "shadowtiles";
}

bool isContainer(const JsonDocument& value) {
    return value.is_object() || value.is_array();
}

std::string scalar(const JsonDocument& value) {
    return value.dump(-1, ' ', false, nlohmann::detail::error_handler_t::replace);
}

std::string key(const std::string& name) {
    return scalar(JsonDocument(name));
}

void indent(std::string& out, std::size_t spaces) {
    out.append(spaces, ' ');
}

void writeLine(std::string& out, const JsonDocument& value) {
    if (value.is_object()) {
        out += '{';
        bool first = true;
        for (const auto& [name, item] : value.items()) {
            out += first ? "" : ", ";
            first = false;
            out += key(name);
            out += ": ";
            writeLine(out, item);
        }
        out += '}';
    } else if (value.is_array()) {
        out += '[';
        bool first = true;
        for (const JsonDocument& item : value) {
            out += first ? "" : ", ";
            first = false;
            writeLine(out, item);
        }
        out += ']';
    } else {
        out += scalar(value);
    }
}

// Как json.dumps(indent=2): вложенные строки — с отступом depth + 2.
void writeExpanded(std::string& out, const JsonDocument& value, std::size_t depth) {
    if (value.is_object() && !value.empty()) {
        out += "{\n";
        bool first = true;
        for (const auto& [name, item] : value.items()) {
            out += first ? "" : ",\n";
            first = false;
            indent(out, depth + 2);
            out += key(name);
            out += ": ";
            writeExpanded(out, item, depth + 2);
        }
        out += '\n';
        indent(out, depth);
        out += '}';
    } else if (value.is_array() && !value.empty()) {
        out += "[\n";
        bool first = true;
        for (const JsonDocument& item : value) {
            out += first ? "" : ",\n";
            first = false;
            indent(out, depth + 2);
            writeExpanded(out, item, depth + 2);
        }
        out += '\n';
        indent(out, depth);
        out += ']';
    } else {
        writeLine(out, value);
    }
}

// Глубина вложенности контейнеров: значение — 0, контейнер из значений — 1.
int depth(const JsonDocument& value) {
    if (!isContainer(value)) {
        return 0;
    }
    int deepest = 0;
    for (const JsonDocument& item : value) {
        deepest = std::max(deepest, depth(item));
    }
    return deepest + 1;
}

// Объекты — { "a": 1 }, списки — [1, 2], вложенные — так же.
void writeInline(std::string& out, const JsonDocument& value) {
    if (value.is_object() && !value.empty()) {
        out += "{ ";
        bool first = true;
        for (const auto& [name, item] : value.items()) {
            out += first ? "" : ", ";
            first = false;
            out += key(name) + ": ";
            writeInline(out, item);
        }
        out += " }";
    } else if (value.is_array() && !value.empty()) {
        out += '[';
        bool first = true;
        for (const JsonDocument& item : value) {
            out += first ? "" : ", ";
            first = false;
            writeInline(out, item);
        }
        out += ']';
    } else {
        writeLine(out, value);
    }
}

// Строка для стиля Compact; контейнер, который в строку не пишется, — пустая строка.
std::string inlineForm(const JsonDocument& value) {
    const int levels = depth(value);
    if ((value.is_object() && levels > 2) || (value.is_array() && levels > 1)) {
        return {};
    }
    std::string out;
    writeInline(out, value);
    return out;
}

// prefix — сколько символов в строке перед значением (отступ и ключ).
void writeCompact(std::string& out, const JsonDocument& value, std::size_t depth, std::size_t prefix) {
    if (!isContainer(value) || value.empty()) {
        writeLine(out, value);
        return;
    }
    if (const std::string line = inlineForm(value); !line.empty() && prefix + line.size() + 1 <= kCompactLineLimit) {
        out += line;
        return;
    }
    const bool object = value.is_object();
    out += object ? "{\n" : "[\n";
    bool first = true;
    for (const auto& [name, item] : value.items()) {
        out += first ? "" : ",\n";
        first = false;
        indent(out, depth + 2);
        std::size_t itemPrefix = depth + 2;
        if (object) {
            const std::string quoted = key(name) + ": ";
            out += quoted;
            itemPrefix += quoted.size();
        }
        writeCompact(out, item, depth + 2, itemPrefix);
    }
    out += '\n';
    indent(out, depth);
    out += object ? '}' : ']';
}

bool allIntegers(const JsonDocument& array) {
    for (const JsonDocument& item : array) {
        if (!item.is_number_integer()) {
            return false;
        }
    }
    return true;
}

// Числа построчно по width штук: rowIndent — отступ строки, width2 — числа шириной не меньше 2.
void writeGrid(std::string& out, const JsonDocument& numbers, std::size_t width, std::size_t rowIndent, bool width2) {
    const std::size_t count = numbers.size();
    for (std::size_t start = 0; start < count; start += width) {
        indent(out, rowIndent);
        const std::size_t end = std::min(count, start + width);
        for (std::size_t i = start; i < end; ++i) {
            if (i > start) {
                out += ", ";
            }
            const auto number = numbers[i].get<long long>();
            if (width2) {
                char text[32];
                std::snprintf(text, sizeof(text), "%2lld", number);
                out += text;
            } else {
                out += std::to_string(number);
            }
        }
        out += end < count ? ",\n" : "\n";
    }
}

bool isMapHeader(std::string_view name) {
    for (const std::string_view header : kMapHeader) {
        if (header == name) {
            return true;
        }
    }
    return false;
}

// Карта: см. описание в json_writer.hpp. Не похоже на карту — Expanded.
std::string writeMapDocument(const JsonDocument& document) {
    const JsonDocument* layers = document.is_object() && document.contains("layers") ? &document["layers"] : nullptr;
    const JsonDocument* width = document.is_object() && document.contains("width") ? &document["width"] : nullptr;
    if (layers == nullptr || !layers->is_array() || width == nullptr || !width->is_number_integer() ||
        width->get<long long>() <= 0) {
        std::string out;
        writeExpanded(out, document, 0);
        return out + '\n';
    }
    const auto columns = static_cast<std::size_t>(width->get<long long>());
    std::vector<std::string> entries;

    for (const std::string_view name : kMapHeader) {
        if (const auto it = document.find(name); it != document.end()) {
            std::string entry = "  " + key(std::string(name)) + ": ";
            writeLine(entry, *it);
            entries.push_back(std::move(entry));
        }
    }
    // Поля, которых движок не знает (плагины, пометки автора), — сразу после заголовка.
    for (const auto& [name, value] : document.items()) {
        if (isMapHeader(name) || name == "layers" || name == "regions" || name == "encounters" || name == "events") {
            continue;
        }
        std::string entry = "  " + key(name) + ": ";
        writeExpanded(entry, value, 2);
        entries.push_back(std::move(entry));
    }

    std::string layerText = "  \"layers\": [";
    bool firstLayer = true;
    for (const JsonDocument& layer : *layers) {
        layerText += firstLayer ? "\n" : ",\n";
        firstLayer = false;
        const auto tiles = layer.is_object() ? layer.find("tiles") : layer.end();
        if (!layer.is_object() || tiles == layer.end() || !tiles->is_array() || !allIntegers(*tiles)) {
            layerText += "    ";
            writeLine(layerText, layer);
            continue;
        }
        layerText += "    {";
        bool firstField = true;
        if (const auto name = layer.find("name"); name != layer.end()) {
            layerText += " \"name\": ";
            writeLine(layerText, *name);
            firstField = false;
        }
        for (const auto& [name, value] : layer.items()) {
            if (name == "name" || name == "tiles") {
                continue;
            }
            if (isLayerSlots(name)) {
                layerText += firstField ? " " : ",\n      ";
            } else {
                layerText += firstField ? " " : ", ";
            }
            firstField = false;
            layerText += key(name) + ": ";
            writeLine(layerText, value);
        }
        layerText += firstField ? " \"tiles\": [\n" : ", \"tiles\": [\n";
        writeGrid(layerText, *tiles, columns, 6, true);
        layerText += "    ] }";
    }
    layerText += layers->empty() ? "]" : "\n  ]";
    entries.push_back(std::move(layerText));

    if (const auto regions = document.find("regions"); regions != document.end()) {
        std::string entry = "  \"regions\": ";
        if (regions->is_array() && !regions->empty() && allIntegers(*regions)) {
            entry += "[\n";
            writeGrid(entry, *regions, columns, 4, false);
            entry += "  ]";
        } else {
            writeExpanded(entry, *regions, 2);
        }
        entries.push_back(std::move(entry));
    }
    if (const auto encounters = document.find("encounters"); encounters != document.end()) {
        std::string entry = "  \"encounters\": ";
        writeLine(entry, *encounters);
        entries.push_back(std::move(entry));
    }
    if (const auto events = document.find("events"); events != document.end()) {
        std::string entry = "  \"events\": ";
        writeExpanded(entry, *events, 2);
        entries.push_back(std::move(entry));
    }

    std::string out = "{\n";
    for (std::size_t i = 0; i < entries.size(); ++i) {
        out += entries[i];
        out += i + 1 < entries.size() ? ",\n" : "\n";
    }
    out += "}\n";
    return out;
}

} // namespace

std::optional<JsonDocument> parseJsonDocument(std::span<const std::uint8_t> bytes, std::string& error) {
    try {
        JsonDocument document = JsonDocument::parse(bytes.begin(), bytes.end());
        if (detail::deeperThan(document, detail::kMaxJsonDepth)) {
            error = core::msg("data.jsonDepth", "вложенность JSON больше {0} уровней", detail::kMaxJsonDepth);
            return std::nullopt;
        }
        return document;
    } catch (const nlohmann::json::exception& e) {
        error = e.what();
        return std::nullopt;
    }
}

JsonStyle jsonStyleForPath(std::string_view relativePath) {
    std::string path(relativePath);
    for (char& c : path) {
        if (c == '\\') {
            c = '/';
        }
    }
    const auto endsWith = [&path](std::string_view tail) { return path == tail.substr(1) || path.ends_with(tail); };
    // Файлы, которые пишут вручную: проект, дерево карт, тайлмапы, листы персонажей, метаданные звуков (M15b).
    const auto inAssets = [&path](std::string_view folder) {
        return path.starts_with(folder.substr(1)) || path.find(folder) != std::string::npos;
    };
    if (path.ends_with(".rccfrg") || endsWith("/data/maps/index.json") ||
        (inAssets("/assets/audio/") && path.ends_with(".meta.json")) ||
        ((path.starts_with("data/tilemaps/") || path.find("/data/tilemaps/") != std::string::npos) &&
         path.ends_with(".json")) ||
        ((path.starts_with("assets/characters/") || path.find("/assets/characters/") != std::string::npos) &&
         path.ends_with(".meta.json"))) {
        return JsonStyle::Compact;
    }
    if ((path.starts_with("data/maps/") || path.find("/data/maps/") != std::string::npos) && path.ends_with(".json")) {
        return JsonStyle::Map;
    }
    return JsonStyle::Expanded;
}

std::string writeJson(const JsonDocument& document, JsonStyle style) {
    std::string out;
    switch (style) {
    case JsonStyle::Expanded:
        writeExpanded(out, document, 0);
        break;
    case JsonStyle::Compact:
        writeCompact(out, document, 0, 0);
        break;
    case JsonStyle::Map:
        return writeMapDocument(document);
    }
    out += '\n';
    return out;
}

std::string writeJsonLine(const JsonDocument& value) {
    std::string out;
    writeLine(out, value);
    return out;
}

} // namespace rccfrg::data
