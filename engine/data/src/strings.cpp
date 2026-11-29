#include <rccfrg/data/strings.hpp>

#include "json_reader.hpp"

namespace rccfrg::data {

using namespace detail;

std::string StringTable::text(std::string_view keyOrText) const {
    if (!keyOrText.starts_with(kStringKeyPrefix)) {
        return std::string(keyOrText);
    }
    const auto it = m_strings.find(std::string(keyOrText.substr(kStringKeyPrefix.size())));
    return it == m_strings.end() ? std::string(keyOrText) : it->second;
}

bool StringTable::has(std::string_view key) const {
    if (key.starts_with(kStringKeyPrefix)) {
        key.remove_prefix(kStringKeyPrefix.size());
    }
    return m_strings.contains(std::string(key));
}

void StringTable::set(std::string key, std::string value) {
    m_strings[std::move(key)] = std::move(value);
}

LoadResult<StringTable> parseStrings(std::span<const std::uint8_t> bytes, std::string_view sourceName) {
    return guard<StringTable>(sourceName, [&] {
        const Json document = parseDocument(bytes, "rccfrg.strings");
        StringTable table;
        table.m_language = asNonEmptyString(field(document, "language", {}), "language");
        const Json& strings = requireObject(field(document, "strings", {}), "strings");
        for (const auto& [key, value] : strings.items()) {
            table.m_strings.emplace(key, asString(value, child("strings", key)));
        }
        return table;
    });
}

} // namespace rccfrg::data
