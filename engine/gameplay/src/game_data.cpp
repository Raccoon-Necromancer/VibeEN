#include <rccfrg/gameplay/game_data.hpp>

#include <rccfrg/core/file.hpp>
#include <rccfrg/core/log.hpp>

#include <algorithm>
#include <span>
#include <utility>

namespace rccfrg::gameplay {

data::LoadResult<GameData> loadGameData(const std::string& projectFile) {
    using Result = data::LoadResult<GameData>;
    GameData game;

    auto project = data::loadFile(projectFile, data::parseProject);
    if (!project) {
        return Result::failure(project.error);
    }
    game.project = std::move(*project.value);
    game.paths = data::ProjectPaths::fromProjectFile(projectFile);

    auto strings = data::loadFile(game.paths.strings(game.project.language), data::parseStrings);
    if (!strings) {
        return Result::failure(strings.error);
    }
    game.strings = std::move(*strings.value);

    auto tilesets = data::loadFile(game.paths.tilesets(), data::parseTilesets);
    if (!tilesets) {
        return Result::failure(tilesets.error);
    }
    game.tilesets = std::move(*tilesets.value);

    auto database = data::loadDatabase(game.paths);
    if (!database) {
        return Result::failure(database.error);
    }
    game.database = std::move(*database.value);
    RCCFRG_LOG_INFO("game", "База данных: персонажей %zu, классов %zu, предметов %zu, снаряжения %zu",
                    game.database.actors.size(), game.database.classes.size(), game.database.items.size(),
                    game.database.equipment.size());

    auto maps = data::loadFile(game.paths.mapIndex(), data::parseMapIndex);
    if (!maps) {
        return Result::failure(maps.error);
    }
    game.maps = std::move(*maps.value);

    if (const std::string indexPath = game.paths.commonEventIndex(); core::fileExists(indexPath)) {
        auto ids = data::loadFile(indexPath, data::parseCommonEventIndex);
        if (!ids) {
            return Result::failure(ids.error);
        }
        for (const int id : *ids.value) {
            const std::string path = game.paths.commonEvent(id);
            auto event = data::loadFile(path, [&game](std::span<const std::uint8_t> bytes, const std::string& source) {
                return data::parseCommonEvent(bytes, source, &game.database);
            });
            if (!event) {
                return Result::failure(event.error);
            }
            if (event.value->id != id) {
                return Result::failure(path + ": поле «id»: " + std::to_string(event.value->id) +
                                       ", а в списке общих событий — " + std::to_string(id));
            }
            game.commonEvents.emplace(id, std::move(*event.value));
        }
        RCCFRG_LOG_INFO("game", "Общих событий: %zu", game.commonEvents.size());
    }

    // Эффект предмета «вызвать общее событие» ссылается на существующее событие.
    for (std::size_t i = 0; i < game.database.items.size(); ++i) {
        const data::ItemDef& item = game.database.items[i];
        for (std::size_t e = 0; e < item.effects.size(); ++e) {
            const data::ItemEffect& effect = item.effects[e];
            if (effect.type == data::EffectType::CommonEvent && !game.commonEvents.contains(effect.commonEvent)) {
                return Result::failure(game.paths.database("items.json") + ": поле «items[" + std::to_string(i) +
                                       "].effects[" + std::to_string(e) + "].id»: общего события " +
                                       std::to_string(effect.commonEvent) + " нет в data/common-events");
            }
        }
    }

    if (game.maps.find(game.project.startMap) == nullptr) {
        return Result::failure(projectFile + ": поле «start.map»: карты \"" + game.project.startMap +
                               "\" нет в data/maps/index.json");
    }
    return Result::success(std::move(game));
}

data::LoadResult<data::MapDef> loadMap(const GameData& game, std::string_view mapId) {
    using Result = data::LoadResult<data::MapDef>;
    const data::MapIndexEntry* entry = game.maps.find(mapId);
    if (entry == nullptr) {
        return Result::failure("Карты \"" + std::string(mapId) + "\" нет в data/maps/index.json");
    }
    const std::string path = game.paths.map(entry->file);
    auto map = data::loadFile(path, [&game](std::span<const std::uint8_t> bytes, const std::string& source) {
        return data::parseMap(bytes, source, &game.database);
    });
    if (!map) {
        return map;
    }
    if (map.value->id != entry->id) {
        return Result::failure(path + ": поле «id»: \"" + map.value->id + "\", а в дереве карт — \"" + entry->id +
                               "\"");
    }
    const data::TilesetDef* tileset = game.tilesets.find(map.value->tileset);
    if (tileset == nullptr) {
        return Result::failure(path + ": поле «tileset»: тайлсета \"" + map.value->tileset +
                               "\" нет в data/database/tilesets.json");
    }
    if (std::string error = data::validateMapTiles(*map.value, *tileset); !error.empty()) {
        return Result::failure(path + ": " + error);
    }
    if (map.value->width * tileset->tileSize > (1 << 16) || map.value->height * tileset->tileSize > (1 << 16)) {
        return Result::failure(path + ": карта слишком большая");
    }
    return map;
}

ResourceCache::ResourceCache(render::Renderer& renderer, data::ProjectPaths paths, render::TextureFilter filter)
    : m_renderer(renderer), m_paths(std::move(paths)), m_filter(filter) {}

ResourceCache::~ResourceCache() {
    m_sheets.clear();
    for (auto& [path, texture] : m_textures) {
        m_renderer.destroyTexture(texture);
    }
}

data::LoadResult<render::Texture> ResourceCache::texture(const std::string& relativePath) {
    using Result = data::LoadResult<render::Texture>;
    if (const auto it = m_textures.find(relativePath); it != m_textures.end()) {
        return Result::success(it->second);
    }
    const std::string path = m_paths.resolve(relativePath);
    std::vector<std::uint8_t> bytes;
    std::string error;
    if (!data::readDataFile(path, bytes, error)) {
        return Result::failure(error);
    }
    std::optional<render::Image> image = render::decodePng(bytes);
    if (!image) {
        return Result::failure(path + ": не удалось декодировать PNG");
    }
    const render::Texture created = m_renderer.createTexture(*image, m_filter);
    if (!created.valid()) {
        return Result::failure(path + ": не удалось создать текстуру");
    }
    m_textures.emplace(relativePath, created);
    RCCFRG_LOG_DEBUG("game", "Текстура %s: %d×%d", relativePath.c_str(), created.width, created.height);
    return Result::success(created);
}

data::LoadResult<const CharacterSheet*> ResourceCache::characterSheet(const std::string& name) {
    using Result = data::LoadResult<const CharacterSheet*>;
    if (const auto it = m_sheets.find(name); it != m_sheets.end()) {
        return Result::success(it->second.get());
    }
    const std::string metaPath = m_paths.characterMeta(name);
    auto meta = data::loadFile(metaPath, data::parseCharacterSheet);
    if (!meta) {
        return Result::failure(meta.error);
    }
    if (meta.value->clip("idle") == nullptr) {
        return Result::failure(metaPath + ": поле «clips»: нужен клип \"idle\"");
    }
    auto image = texture("assets/characters/" + name + ".png");
    if (!image) {
        return Result::failure(image.error);
    }

    // Все кадры клипов и все направления должны помещаться в изображение.
    int maxColumn = 0;
    for (const auto& entry : meta.value->clips) {
        const data::ClipDef& clip = entry.second;
        maxColumn = std::max(maxColumn, *std::max_element(clip.frames.begin(), clip.frames.end()));
    }
    const int needWidth = (maxColumn + 1) * meta.value->frameWidth;
    const int needHeight = static_cast<int>(meta.value->directions.size()) * meta.value->frameHeight;
    if (image.value->width < needWidth || image.value->height < needHeight) {
        return Result::failure(metaPath + ": кадры не помещаются в изображение: нужно не меньше " +
                               std::to_string(needWidth) + "×" + std::to_string(needHeight) + ", а оно " +
                               std::to_string(image.value->width) + "×" + std::to_string(image.value->height));
    }

    auto sheet = std::make_unique<CharacterSheet>(CharacterSheet{std::move(*meta.value), *image.value});
    const CharacterSheet* result = sheet.get();
    m_sheets.emplace(name, std::move(sheet));
    return Result::success(result);
}

} // namespace rccfrg::gameplay
