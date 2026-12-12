#pragma once

#include <rccfrg/core/async.hpp>
#include <rccfrg/data/database.hpp>
#include <rccfrg/data/event.hpp>
#include <rccfrg/data/load_result.hpp>
#include <rccfrg/data/map.hpp>
#include <rccfrg/data/project.hpp>
#include <rccfrg/data/strings.hpp>
#include <rccfrg/data/tile_table.hpp>
#include <rccfrg/data/tilemap.hpp>
#include <rccfrg/gameplay/resource_cache.hpp>

#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace rccfrg::data {
struct PluginDef;
}

namespace rccfrg::gameplay {

// Данные игры, которые загружаются один раз при старте: проект, строки, тайлмапы, база данных,
// дерево карт, общие события.
// Карты грузятся по требованию.
struct GameData {
    data::ProjectDef project;
    data::ProjectPaths paths;
    data::StringTable strings;
    data::TilemapDatabase tilemaps; // data/tilemaps/ по порядку index.json
    data::Database database; // персонажи, классы, предметы, снаряжение, система, имена
    data::MapIndex maps;
    // Общие события (data/common-events), по ID. Списка нет — общих событий нет.
    std::map<int, data::CommonEventDef> commonEvents;
    // Манифесты плагинов списка проекта (plugins/<id>/plugin.json, data/plugin.hpp), которые
    // разобрались; по ID. Ошибки манифестов, зависимостей и параметров — checkPlugins (project_check.hpp).
    std::map<std::string, std::shared_ptr<const data::PluginDef>, std::less<>> plugins;

    [[nodiscard]] std::string text(std::string_view keyOrText) const { return strings.text(keyOrText); }
    // Манифест плагина; nullptr — нет в списке проекта или не разобрался.
    [[nodiscard]] const data::PluginDef* plugin(std::string_view id) const {
        const auto it = plugins.find(id);
        return it == plugins.end() ? nullptr : it->second.get();
    }
};

// projectFile — путь к файлу *.rccfrg.
[[nodiscard]] data::LoadResult<GameData> loadGameData(const std::string& projectFile);

// Сообщения проверки (core::msg): ID в файле карты не как в дереве карт («"a", а в дереве карт — "b"»),
// общего события нет.
[[nodiscard]] std::string mapIdMismatch(const std::string& fileId, const std::string& indexId);
[[nodiscard]] std::string noCommonEvent(int id);

// Загрузить карту по ID из дерева карт и проверить её по тайлмапам.
[[nodiscard]] data::LoadResult<data::MapDef> loadMap(const GameData& game, std::string_view mapId);
// Карты mapId нет в дереве карт — текст ошибки.
[[nodiscard]] std::string noMap(std::string_view mapId);
// Разобрать уже прочитанный файл карты entry и проверить его, как loadMap. game только читается — можно в фоновом
// потоке (переход на карту, шаг M12b).
[[nodiscard]] data::LoadResult<data::MapDef> parseMapFile(const GameData& game, const data::MapIndexEntry& entry,
                                                          std::span<const std::uint8_t> bytes);

} // namespace rccfrg::gameplay
