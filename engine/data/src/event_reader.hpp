#pragma once

// Разбор страниц событий и команд (формат — в rccfrg/data/event.hpp).

#include <rccfrg/data/event.hpp>

#include "json_reader.hpp"

#include <string>

namespace rccfrg::data::detail {

// database может быть nullptr (см. parseMap).
[[nodiscard]] EventPage parseEventPage(const Json& object, const std::string& path, const Database* database);
// troopsKnown == false — группы врагов ещё не прочитаны: команды боевых страниц самих групп. Ссылка
// команды battle на группу тогда не проверяется — в бою эта команда всё равно пропускается.
[[nodiscard]] CommandList parseCommandList(const Json& array, const std::string& path, const Database* database,
                                           bool troopsKnown = true);
[[nodiscard]] Condition parseCondition(const Json& object, const std::string& path, const Database* database);
// Переключатель: числовой ID или имя из names.json (имя — только с базой данных).
[[nodiscard]] int parseSwitchId(const Json& value, const std::string& path, const Database* database);
[[nodiscard]] EventPriority parsePriority(const Json& value, const std::string& path);
// Погода из полей объекта: "kind", "power", "effect" (команда "weather", погода карты). С базой данных эффект
// проверяется: есть и с флажком «на весь экран».
[[nodiscard]] WeatherSetting readWeatherSetting(const Json& object, const std::string& path, const Database* database);
// Звук из полей объекта (M15a, data/sound.hpp): "file", "volume", "pitch", "pan". needFile — "file" обязателен и не
// пуст (джингл, фон карты); иначе пустой — тишина (фон команды).
[[nodiscard]] SoundSetting readSoundSetting(const Json& object, const std::string& path, bool needFile);

} // namespace rccfrg::data::detail
