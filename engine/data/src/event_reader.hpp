#pragma once

// Разбор страниц событий и команд (формат — в rccfrg/data/event.hpp).

#include <rccfrg/data/event.hpp>

#include "json_reader.hpp"

#include <string>

namespace rccfrg::data::detail {

// database может быть nullptr (см. parseMap).
[[nodiscard]] EventPage parseEventPage(const Json& object, const std::string& path, const Database* database);
[[nodiscard]] CommandList parseCommandList(const Json& array, const std::string& path, const Database* database);
[[nodiscard]] Condition parseCondition(const Json& object, const std::string& path, const Database* database);
// Переключатель: числовой ID или имя из names.json (имя — только с базой данных).
[[nodiscard]] int parseSwitchId(const Json& value, const std::string& path, const Database* database);
[[nodiscard]] EventPriority parsePriority(const Json& value, const std::string& path);

} // namespace rccfrg::data::detail
