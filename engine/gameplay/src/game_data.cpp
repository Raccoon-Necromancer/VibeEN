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

namespace {

std::string pngDecodeFailed(const std::string& path) {
    return core::msg("game.pngDecode", "{0}: не удалось декодировать PNG", path);
}

// Метаданные листа персонажа: разбор и обязательный клип "idle".
data::LoadResult<data::CharacterSheetDef> parseSheetMeta(std::span<const std::uint8_t> bytes,
                                                         const std::string& metaPath) {
    auto meta = data::parseCharacterSheet(bytes, metaPath);
    if (meta && meta.value->clip("idle") == nullptr) {
        return data::LoadResult<data::CharacterSheetDef>::failure(
            data::fieldIssue(metaPath, "clips", core::msg("game.noIdleClip", "нужен клип \"idle\"")));
    }
    return meta;
}

// Лист персонажа, прочитанный и разобранный в фоне: текстуру создаёт главный поток.
struct LoadedSheet {
    data::CharacterSheetDef def;
    std::optional<render::Image> image; // нет — текстура уже в кэше
    std::optional<std::int64_t> modified;
};

// Все части готовы — готово; первая ошибка — ошибка.
core::Future<core::Done> allDone(std::vector<core::Future<core::Done>> parts) {
    return core::whenAll(std::move(parts)).then([](core::Future<std::vector<core::Done>>& done) {
        if (done.failed()) {
            return core::Future<core::Done>::failure(done.error());
        }
        return core::Future<core::Done>::resolved({});
    });
}

} // namespace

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
    m_failed.clear(); // файлы могли появиться или исправиться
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
        return Result::failure(pngDecodeFailed(path));
    }
    return addTexture(relativePath, *image, modified);
}

data::LoadResult<render::Texture> ResourceCache::addTexture(const std::string& relativePath, const render::Image& image,
                                                            std::optional<std::int64_t> modified) {
    using Result = data::LoadResult<render::Texture>;
    if (const auto it = m_textures.find(relativePath); it != m_textures.end()) {
        return Result::success(it->second.texture);
    }
    const render::Texture created = m_renderer.createTexture(image, m_filter);
    if (!created.valid()) {
        return Result::failure(
            core::msg("game.textureCreate", "{0}: не удалось создать текстуру", m_paths.resolve(relativePath)));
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
            return Result::failure(pngDecodeFailed(path));
        }
        decoded.push_back(std::move(*png));
    }
    std::vector<const render::Image*> images;
    images.reserve(decoded.size());
    for (const render::Image& image : decoded) {
        images.push_back(&image);
    }
    const TileAtlasImage built = gameplay::buildTileAtlas(table, images);
    decoded.clear();
    return addTileAtlas(map.id, built, table.cells().size());
}

data::LoadResult<const TileAtlas*> ResourceCache::addTileAtlas(const std::string& mapId, const TileAtlasImage& built,
                                                               std::size_t cells) {
    using Result = data::LoadResult<const TileAtlas*>;
    if (const auto it = m_atlases.find(mapId); it != m_atlases.end()) {
        return Result::success(&it->second);
    }
    if (!built.errors.empty()) {
        return Result::failure(core::msg("game.atlas", "карта \"{0}\": {1}", mapId, built.errors.front()));
    }
    TileAtlas atlas = uploadTileAtlas(m_renderer, built, m_filter);
    for (const render::Texture& page : atlas.pages) {
        if (!page.valid()) {
            destroyTileAtlas(m_renderer, atlas);
            return Result::failure(
                core::msg("game.atlasTexture", "карта \"{0}\": не удалось создать текстуру атласа", mapId));
        }
    }
    RCCFRG_LOG_DEBUG("game", "Атлас карты %s: ячеек %zu, страниц %zu", mapId.c_str(), cells, atlas.pages.size());
    const auto [it, added] = m_atlases.emplace(mapId, std::move(atlas));
    return Result::success(&it->second);
}

core::Future<core::Done> ResourceCache::preloadTileAtlas(const std::string& mapId,
                                                         const std::shared_ptr<const data::MapTileTable>& table) {
    using core::Future;
    if (m_atlases.contains(mapId)) {
        return Future<core::Done>::resolved({});
    }
    // Мастер-файлы декодируются параллельно, по мере чтения; атлас собирается, когда готовы все.
    std::vector<Future<render::Image>> images;
    images.reserve(table->images().size());
    for (const data::MasterImage& image : table->images()) {
        std::string path = m_paths.resolve(image.path);
        images.push_back(core::readFileAsync(path).then([path](Future<core::Bytes>& done) {
            if (done.failed()) {
                return Future<render::Image>::failure(done.error());
            }
            return core::runInBackground([path, bytes = done.take()] {
                std::optional<render::Image> png = render::decodePng(bytes);
                if (!png) {
                    throw std::runtime_error(pngDecodeFailed(path));
                }
                return std::move(*png);
            });
        }));
    }
    return core::whenAll(std::move(images))
        .then([table](Future<std::vector<render::Image>>& done) {
            if (done.failed()) {
                return Future<TileAtlasImage>::failure(done.error());
            }
            return core::runInBackground([table, decoded = done.take()] {
                std::vector<const render::Image*> pointers;
                pointers.reserve(decoded.size());
                for (const render::Image& image : decoded) {
                    pointers.push_back(&image);
                }
                return gameplay::buildTileAtlas(*table, pointers);
            });
        })
        .then([this, mapId, cells = table->cells().size()](Future<TileAtlasImage>& done) {
            if (done.failed()) {
                return Future<core::Done>::failure(done.error());
            }
            auto added = addTileAtlas(mapId, done.get(), cells);
            return added ? Future<core::Done>::resolved({}) : Future<core::Done>::failure(added.error);
        });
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

core::Future<TileAtlasImage> ResourceCache::buildTileAtlasAsync(std::shared_ptr<const data::MapTileTable> table) {
    using core::Future;
    // Изображение, которое не прочиталось или не декодировалось, — пустое: его ячейки прозрачны, как у buildTileAtlas.
    std::vector<Future<std::optional<render::Image>>> images;
    images.reserve(table->images().size());
    for (const data::MasterImage& image : table->images()) {
        images.push_back(core::readFileAsync(m_paths.resolve(image.path)).then([](Future<core::Bytes>& done) {
            if (done.failed()) {
                return Future<std::optional<render::Image>>::resolved(std::nullopt);
            }
            return core::runInBackground([bytes = done.take()] { return render::decodePng(bytes); });
        }));
    }
    return core::whenAll(std::move(images)).then([table = std::move(table)](auto& done) {
        if (done.failed()) {
            return Future<TileAtlasImage>::failure(done.error());
        }
        return core::runInBackground([table, decoded = done.take()] {
            std::vector<const render::Image*> pointers;
            pointers.reserve(decoded.size());
            for (const std::optional<render::Image>& image : decoded) {
                pointers.push_back(image ? &*image : nullptr);
            }
            return gameplay::buildTileAtlas(*table, pointers);
        });
    });
}

TileAtlas ResourceCache::uploadAtlas(const TileAtlasImage& built) {
    return uploadTileAtlas(m_renderer, built, m_filter);
}

std::optional<data::LoadResult<render::Texture>> ResourceCache::textureAsync(const std::string& relativePath) {
    using Result = data::LoadResult<render::Texture>;
    using core::Future;
    if (const auto it = m_textures.find(relativePath); it != m_textures.end()) {
        return Result::success(it->second.texture);
    }
    if (const auto it = m_failed.find(relativePath); it != m_failed.end()) {
        return Result::failure(it->second);
    }
    if (const auto it = m_pending.find(relativePath); it != m_pending.end()) {
        if (!it->second.ready()) {
            return std::nullopt;
        }
        m_pending.erase(it); // колбэк уже положил текстуру в кэш или ошибку в m_failed
        return textureAsync(relativePath);
    }
    struct Decoded {
        render::Image image;
        std::optional<std::int64_t> modified;
    };
    std::string path = m_paths.resolve(relativePath);
    m_pending.emplace(relativePath, core::readFileAsync(path, core::ReadPriority::Prefetch)
                                        .then([path](Future<core::Bytes>& done) {
                                            if (done.failed()) {
                                                return Future<Decoded>::failure(done.error());
                                            }
                                            return core::runInBackground([path, bytes = done.take()] {
                                                std::optional<render::Image> png = render::decodePng(bytes);
                                                if (!png) {
                                                    throw std::runtime_error(pngDecodeFailed(path));
                                                }
                                                return Decoded{std::move(*png), core::fileModifiedTime(path)};
                                            });
                                        })
                                        .then([this, relativePath](Future<Decoded>& done) {
                                            if (done.failed()) {
                                                m_failed.insert_or_assign(relativePath, done.error());
                                                return;
                                            }
                                            const Result added =
                                                addTexture(relativePath, done.get().image, done.get().modified);
                                            if (!added) {
                                                m_failed.insert_or_assign(relativePath, added.error);
                                            }
                                        }));
    return std::nullopt;
}

std::optional<data::LoadResult<const CharacterSheet*>> ResourceCache::characterSheetAsync(const std::string& name) {
    using Result = data::LoadResult<const CharacterSheet*>;
    if (const auto it = m_sheets.find(name); it != m_sheets.end()) {
        return Result::success(it->second.get());
    }
    const std::string key = "sheet:" + name;
    if (const auto it = m_failed.find(key); it != m_failed.end()) {
        return Result::failure(it->second);
    }
    if (const auto it = m_pending.find(key); it != m_pending.end()) {
        if (!it->second.ready()) {
            return std::nullopt;
        }
        m_pending.erase(it);
        return characterSheetAsync(name);
    }
    m_pending.emplace(key, preloadSheets({name}).then([this, key](core::Future<core::Done>& done) {
        if (done.failed()) {
            m_failed.insert_or_assign(key, done.error());
        }
    }));
    return std::nullopt;
}

bool ResourceCache::loading() {
    std::erase_if(m_pending, [](const auto& entry) { return entry.second.ready(); });
    return !m_pending.empty();
}

data::LoadResult<const CharacterSheet*> ResourceCache::characterSheet(const std::string& name) {
    using Result = data::LoadResult<const CharacterSheet*>;
    if (const auto it = m_sheets.find(name); it != m_sheets.end()) {
        return Result::success(it->second.get());
    }
    const std::string metaPath = m_paths.characterMeta(name);
    std::vector<std::uint8_t> bytes;
    std::string error;
    if (!data::readDataFile(metaPath, bytes, error)) {
        return Result::failure(std::move(error));
    }
    auto meta = parseSheetMeta(bytes, metaPath);
    if (!meta) {
        return Result::failure(meta.issue());
    }
    auto image = texture("assets/characters/" + name + ".png");
    if (!image) {
        return Result::failure(image.error);
    }
    return addSheet(name, std::move(*meta.value), *image.value);
}

data::LoadResult<const CharacterSheet*> ResourceCache::addSheet(const std::string& name, data::CharacterSheetDef def,
                                                                render::Texture texture) {
    using Result = data::LoadResult<const CharacterSheet*>;
    if (const auto it = m_sheets.find(name); it != m_sheets.end()) {
        return Result::success(it->second.get());
    }
    // Все кадры клипов и все направления должны помещаться в изображение.
    int maxColumn = 0;
    for (const auto& entry : def.clips) {
        const data::ClipDef& clip = entry.second;
        maxColumn = std::max(maxColumn, *std::max_element(clip.frames.begin(), clip.frames.end()));
    }
    const int needWidth = (maxColumn + 1) * def.frameWidth;
    const int needHeight = static_cast<int>(def.directions.size()) * def.frameHeight;
    if (texture.width < needWidth || texture.height < needHeight) {
        return Result::failure(core::msg(
            "game.sheetTooSmall", "{0}: кадры не помещаются в изображение: нужно не меньше {1}×{2}, а оно {3}×{4}",
            m_paths.characterMeta(name), needWidth, needHeight, texture.width, texture.height));
    }

    auto sheet = std::make_unique<CharacterSheet>(CharacterSheet{std::move(def), texture});
    const CharacterSheet* result = sheet.get();
    m_sheets.emplace(name, std::move(sheet));
    return Result::success(result);
}

core::Future<core::Done> ResourceCache::preloadSheets(const std::vector<std::string>& names) {
    using core::Future;
    std::vector<Future<core::Done>> parts;
    std::set<std::string, std::less<>> requested;
    for (const std::string& name : names) {
        if (name.empty() || m_sheets.contains(name) || !requested.insert(name).second) {
            continue;
        }
        std::string metaPath = m_paths.characterMeta(name);
        std::string imageRelative = "assets/characters/" + name + ".png";
        std::string imagePath = m_paths.resolve(imageRelative);
        // Текстура могла остаться в кэше без листа (горячая перезагрузка разбирает метаданные заново).
        const bool needImage = !m_textures.contains(imageRelative);
        std::vector<Future<core::Bytes>> reads;
        reads.push_back(core::readFileAsync(metaPath));
        if (needImage) {
            reads.push_back(core::readFileAsync(imagePath));
        }
        parts.push_back(core::whenAll(std::move(reads))
                            .then([metaPath, imagePath](Future<std::vector<core::Bytes>>& done) {
                                if (done.failed()) {
                                    return Future<LoadedSheet>::failure(done.error());
                                }
                                return core::runInBackground([metaPath, imagePath, files = done.take()] {
                                    auto meta = parseSheetMeta(files[0], metaPath);
                                    if (!meta) {
                                        throw std::runtime_error(meta.error);
                                    }
                                    LoadedSheet loaded{std::move(*meta.value), std::nullopt, std::nullopt};
                                    if (files.size() > 1) {
                                        loaded.modified = core::fileModifiedTime(imagePath);
                                        loaded.image = render::decodePng(files[1]);
                                        if (!loaded.image) {
                                            throw std::runtime_error(pngDecodeFailed(imagePath));
                                        }
                                    }
                                    return loaded;
                                });
                            })
                            .then([this, name, imageRelative](Future<LoadedSheet>& done) {
                                if (done.failed()) {
                                    return Future<core::Done>::failure(done.error());
                                }
                                LoadedSheet& loaded = done.get();
                                auto image = loaded.image ? addTexture(imageRelative, *loaded.image, loaded.modified)
                                                          : texture(imageRelative);
                                if (!image) {
                                    return Future<core::Done>::failure(image.error);
                                }
                                auto sheet = addSheet(name, std::move(loaded.def), *image.value);
                                return sheet ? Future<core::Done>::resolved({})
                                             : Future<core::Done>::failure(sheet.error);
                            }));
    }
    return allDone(std::move(parts));
}

} // namespace rccfrg::gameplay
