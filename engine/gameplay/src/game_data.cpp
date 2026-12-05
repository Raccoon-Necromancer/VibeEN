#include <rccfrg/gameplay/game_data.hpp>

#include <rccfrg/gameplay/project_check.hpp>

#include <rccfrg/core/file.hpp>
#include <rccfrg/core/log.hpp>
#include <rccfrg/core/message.hpp>

#include <algorithm>
#include <set>
#include <span>
#include <stdexcept>
#include <utility>

namespace rccfrg::gameplay {

data::LoadResult<GameData> loadGameData(const std::string& projectFile) {
    using Result = data::LoadResult<GameData>;
    // Те же разборщики и тот же порядок, что у проверки проекта в редакторе; игра отказывается
    // загружаться с первой ошибкой.
    ProjectData loaded = loadProjectData(projectFile, prefetchedFiles(projectFile));
    if (!loaded.issues.empty()) {
        ProjectIssue& first = loaded.issues.front();
        return Result::failure(std::move(first.message), std::move(first.field));
    }
    GameData& game = loaded.game;
    RCCFRG_LOG_INFO("game",
                    "База данных: персонажей %zu, классов %zu, предметов %zu, оружия %zu, экипировки %zu, "
                    "аксессуаров %zu, наборов %zu",
                    game.database.actors.size(), game.database.classes.size(), game.database.items.size(),
                    game.database.weapons.size(), game.database.armors.size(), game.database.accessories.size(),
                    game.database.sets.size());
    if (!game.commonEvents.empty()) {
        RCCFRG_LOG_INFO("game", "Общих событий: %zu", game.commonEvents.size());
    }
    return Result::success(std::move(game));
}

std::string mapIdMismatch(const std::string& fileId, const std::string& indexId) {
    return core::msg("check.mapId", "\"{0}\", а в дереве карт — \"{1}\"", fileId, indexId);
}

std::string noCommonEvent(int id) {
    return core::msg("check.noCommonEvent", "общего события {0} нет в data/common-events", id);
}

std::string noMap(std::string_view mapId) {
    return core::msg("game.noMap", "Карты \"{0}\" нет в data/maps/index.json", mapId);
}

data::LoadResult<data::MapDef> loadMap(const GameData& game, std::string_view mapId) {
    using Result = data::LoadResult<data::MapDef>;
    const data::MapIndexEntry* entry = game.maps.find(mapId);
    if (entry == nullptr) {
        return Result::failure(noMap(mapId));
    }
    std::vector<std::uint8_t> bytes;
    std::string error;
    if (!data::readDataFile(game.paths.map(entry->file), bytes, error)) {
        return Result::failure(std::move(error));
    }
    return parseMapFile(game, *entry, bytes);
}

data::LoadResult<data::MapDef> parseMapFile(const GameData& game, const data::MapIndexEntry& entry,
                                            std::span<const std::uint8_t> bytes) {
    using Result = data::LoadResult<data::MapDef>;
    const std::string path = game.paths.map(entry.file);
    auto map = data::parseMap(bytes, path, &game.database);
    if (!map) {
        return map;
    }
    if (map.value->id != entry.id) {
        return Result::failure(data::fieldIssue(path, "id", mapIdMismatch(map.value->id, entry.id)));
    }
    if (std::string error = data::validateMapTiles(*map.value, game.tilemaps); !error.empty()) {
        return Result::failure(data::fieldIssue(path, {}, error));
    }
    return map;
}

} // namespace rccfrg::gameplay
