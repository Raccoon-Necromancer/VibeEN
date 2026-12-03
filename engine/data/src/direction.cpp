#include <rccfrg/data/direction.hpp>

#include <rccfrg/core/message.hpp>

#include "json_reader.hpp"

#include <array>

namespace rccfrg::data {

namespace {

constexpr std::array<const char*, kDirectionCount> kDirectionNames{"down", "left", "right", "up"};

} // namespace

std::optional<Direction> parseDirection(std::string_view name) noexcept {
    for (std::size_t i = 0; i < kDirectionNames.size(); ++i) {
        if (name == kDirectionNames[i]) {
            return static_cast<Direction>(i);
        }
    }
    return std::nullopt;
}

const char* directionName(Direction direction) noexcept {
    return kDirectionNames[static_cast<std::size_t>(direction)];
}

namespace detail {

Direction asDirection(const Json& value, const std::string& path) {
    const std::optional<Direction> direction = parseDirection(asString(value, path));
    if (!direction) {
        fail(path, core::msg("data.direction", "ожидалось одно из: \"down\", \"left\", \"right\", \"up\""));
    }
    return *direction;
}

Direction directionField(const Json& object, std::string_view key, const std::string& path, Direction fallback) {
    const Json* value = optionalField(object, key);
    return value == nullptr ? fallback : asDirection(*value, child(path, key));
}

} // namespace detail

} // namespace rccfrg::data
