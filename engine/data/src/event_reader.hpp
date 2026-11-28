#pragma once

// Разбор страниц событий и команд (формат — в rccfrg/data/event.hpp).

#include <rccfrg/data/event.hpp>

#include "json_reader.hpp"

#include <string>

namespace rccfrg::data::detail {

[[nodiscard]] EventPage parseEventPage(const Json& object, const std::string& path);
[[nodiscard]] CommandList parseCommandList(const Json& array, const std::string& path);
[[nodiscard]] Condition parseCondition(const Json& object, const std::string& path);
[[nodiscard]] EventPriority parsePriority(const Json& value, const std::string& path);

} // namespace rccfrg::data::detail
