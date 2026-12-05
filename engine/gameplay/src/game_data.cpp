#include <rccfrg/gameplay/game_data.hpp>

#include <rccfrg/gameplay/project_check.hpp>

#include <rccfrg/core/file.hpp>
#include <rccfrg/core/log.hpp>
#include <rccfrg/core/message.hpp>

#include <algorithm>
#include <span>
#include <utility>

namespace rccfrg::gameplay {

data::LoadResult<GameData> loadGameData(const std::string& projectFile) {
    using Result = data::LoadResult<GameData>;
    // Те же разборщики и тот же порядок, что у проверки проекта в редакторе; игра отказывается
    // загружаться с первой ошибкой.
    ProjectData loaded = loadProjectData(projectFile, diskFiles(data::ProjectPaths::fromProjectFile(projectFile)));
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

data::LoadResult<data::MapDef> loadMap(const GameData& game, std::string_view mapId) {
    using Result = data::LoadResult<data::MapDef>;
    const data::MapIndexEntry* entry = game.maps.find(mapId);
    if (entry == nullptr) {
        return Result::failure(core::msg("game.noMap", "Карты \"{0}\" нет в data/maps/index.json", mapId));
    }
    const std::string path = game.paths.map(entry->file);
    auto map = data::loadFile(path, [&game](std::span<const std::uint8_t> bytes, const std::string& source) {
        return data::parseMap(bytes, source, &game.database);
    });
    if (!map) {
        return map;
    }
    if (map.value->id != entry->id) {
        return Result::failure(data::fieldIssue(path, "id", mapIdMismatch(map.value->id, entry->id)));
    }
    if (std::string error = data::validateMapTiles(*map.value, game.tilemaps); !error.empty()) {
        return Result::failure(data::fieldIssue(path, {}, error));
    }
    return map;
}

ResourceCache::ResourceCache(render::Renderer& renderer, data::ProjectPaths paths, render::TextureFilter filter)
    : m_renderer(renderer), m_paths(std::move(paths)), m_filter(filter) {}

ResourceCache::~ResourceCache() {
    m_sheets.clear();
    for (auto& [id, atlas] : m_atlases) {
        destroyTileAtlas(m_renderer, atlas);
    }
    for (auto& [path, cached] : m_textures) {
        m_renderer.destroyTexture(cached.texture);
    }
}

int ResourceCache::refresh() {
    m_sheets.clear();
    for (auto& [id, atlas] : m_atlases) {
        destroyTileAtlas(m_renderer, atlas);
    }
    m_atlases.clear();
    int removed = 0;
    for (auto it = m_textures.begin(); it != m_textures.end();) {
        if (core::fileModifiedTime(m_paths.resolve(it->first)) == it->second.modified && it->second.modified) {
            ++it;
            continue;
        }
        RCCFRG_LOG_INFO("game", "Изображение изменилось: %s — перечитывается", it->first.c_str());
        m_renderer.destroyTexture(it->second.texture);
        it = m_textures.erase(it);
        ++removed;
    }
    return removed;
}

data::LoadResult<render::Texture> ResourceCache::texture(const std::string& relativePath) {
    using Result = data::LoadResult<render::Texture>;
    if (const auto it = m_textures.find(relativePath); it != m_textures.end()) {
        return Result::success(it->second.texture);
    }
    const std::string path = m_paths.resolve(relativePath);
    const std::optional<std::int64_t> modified = core::fileModifiedTime(path);
    std::vector<std::uint8_t> bytes;
    std::string error;
    if (!data::readDataFile(path, bytes, error)) {
        return Result::failure(error);
    }
    std::optional<render::Image> image = render::decodePng(bytes);
    if (!image) {
        return Result::failure(core::msg("game.pngDecode", "{0}: не удалось декодировать PNG", path));
    }
    const render::Texture created = m_renderer.createTexture(*image, m_filter);
    if (!created.valid()) {
        return Result::failure(core::msg("game.textureCreate", "{0}: не удалось создать текстуру", path));
    }
    m_textures.emplace(relativePath, CachedTexture{created, modified});
    RCCFRG_LOG_DEBUG("game", "Текстура %s: %d×%d", relativePath.c_str(), created.width, created.height);
    return Result::success(created);
}

data::LoadResult<const TileAtlas*> ResourceCache::tileAtlas(const data::MapDef& map, const data::MapTileTable& table) {
    using Result = data::LoadResult<const TileAtlas*>;
    if (const auto it = m_atlases.find(map.id); it != m_atlases.end()) {
        return Result::success(&it->second);
    }
    std::vector<render::Image> decoded;
    decoded.reserve(table.images().size());
    for (const data::MasterImage& image : table.images()) {
        const std::string path = m_paths.resolve(image.path);
        std::vector<std::uint8_t> bytes;
        std::string error;
        if (!data::readDataFile(path, bytes, error)) {
            return Result::failure(error);
        }
        std::optional<render::Image> png = render::decodePng(bytes);
        if (!png) {
            return Result::failure(core::msg("game.pngDecode", "{0}: не удалось декодировать PNG", path));
        }
        decoded.push_back(std::move(*png));
    }
    std::vector<const render::Image*> images;
    images.reserve(decoded.size());
    for (const render::Image& image : decoded) {
        images.push_back(&image);
    }
    TileAtlasImage built = gameplay::buildTileAtlas(table, images);
    if (!built.errors.empty()) {
        return Result::failure(core::msg("game.atlas", "карта \"{0}\": {1}", map.id, built.errors.front()));
    }
    decoded.clear();
    TileAtlas atlas = uploadTileAtlas(m_renderer, built, m_filter);
    for (const render::Texture& page : atlas.pages) {
        if (!page.valid()) {
            destroyTileAtlas(m_renderer, atlas);
            return Result::failure(
                core::msg("game.atlasTexture", "карта \"{0}\": не удалось создать текстуру атласа", map.id));
        }
    }
    RCCFRG_LOG_DEBUG("game", "Атлас карты %s: ячеек %zu, страниц %zu", map.id.c_str(), table.cells().size(),
                     atlas.pages.size());
    const auto [it, added] = m_atlases.emplace(map.id, std::move(atlas));
    return Result::success(&it->second);
}

TileAtlas ResourceCache::buildTileAtlas(const data::MapTileTable& table, std::vector<std::string>& warnings) {
    std::vector<std::optional<render::Image>> decoded;
    decoded.reserve(table.images().size());
    for (const data::MasterImage& image : table.images()) {
        const std::string path = m_paths.resolve(image.path);
        std::vector<std::uint8_t> bytes;
        std::string error;
        if (!data::readDataFile(path, bytes, error)) {
            decoded.emplace_back();
            continue; // о пропущенном изображении скажет атлас (atlas.noImage)
        }
        decoded.push_back(render::decodePng(bytes));
    }
    std::vector<const render::Image*> images;
    images.reserve(decoded.size());
    for (const std::optional<render::Image>& image : decoded) {
        images.push_back(image ? &*image : nullptr);
    }
    TileAtlasImage built = gameplay::buildTileAtlas(table, images);
    warnings = std::move(built.errors);
    decoded.clear();
    return uploadTileAtlas(m_renderer, built, m_filter);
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
        return Result::failure(
            data::fieldIssue(metaPath, "clips", core::msg("game.noIdleClip", "нужен клип \"idle\"")));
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
        return Result::failure(core::msg(
            "game.sheetTooSmall", "{0}: кадры не помещаются в изображение: нужно не меньше {1}×{2}, а оно {3}×{4}",
            metaPath, needWidth, needHeight, image.value->width, image.value->height));
    }

    auto sheet = std::make_unique<CharacterSheet>(CharacterSheet{std::move(*meta.value), *image.value});
    const CharacterSheet* result = sheet.get();
    m_sheets.emplace(name, std::move(sheet));
    return Result::success(result);
}

} // namespace rccfrg::gameplay
