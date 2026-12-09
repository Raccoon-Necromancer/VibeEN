#include <rccfrg/gameplay/resource_cache.hpp>
#include <rccfrg/scene/particles.hpp>

#include <rccfrg/gameplay/game_data.hpp>

#include <rccfrg/core/file.hpp>
#include <rccfrg/core/log.hpp>
#include <rccfrg/core/message.hpp>

#include <algorithm>
#include <span>
#include <stdexcept>
#include <utility>

namespace rccfrg::gameplay {

namespace {

using core::Future;
using ImageHandle = core::Handle<render::ImageData>;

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

data::CharacterSheetDef parseSheetMetaOrThrow(std::span<const std::uint8_t> bytes, const std::string& metaPath) {
    auto meta = parseSheetMeta(bytes, metaPath);
    if (!meta) {
        throw std::runtime_error(meta.error);
    }
    return std::move(*meta.value);
}

// Лист из метаданных и текстуры: все кадры клипов и все направления должны помещаться в изображение.
CharacterSheet makeSheet(data::CharacterSheetDef def, core::Handle<render::Texture> texture,
                         const std::string& metaPath) {
    int maxColumn = 0;
    for (const auto& entry : def.clips) {
        const data::ClipDef& clip = entry.second;
        maxColumn = std::max(maxColumn, *std::max_element(clip.frames.begin(), clip.frames.end()));
    }
    const int needWidth = (maxColumn + 1) * def.frameWidth;
    const int needHeight = static_cast<int>(def.directions.size()) * def.frameHeight;
    const render::Texture& image = *texture;
    if (image.width < needWidth || image.height < needHeight) {
        throw std::runtime_error(core::msg(
            "game.sheetTooSmall", "{0}: кадры не помещаются в изображение: нужно не меньше {1}×{2}, а оно {3}×{4}",
            metaPath, needWidth, needHeight, image.width, image.height));
    }
    return CharacterSheet{std::move(def), std::move(texture)};
}

// Пиксели изображений по порядку (nullptr — не прочитано): для сборки атласа в фоне.
std::vector<std::shared_ptr<const render::Image>> pixelsOf(const std::vector<ImageHandle>& images) {
    std::vector<std::shared_ptr<const render::Image>> pixels;
    pixels.reserve(images.size());
    for (const ImageHandle& image : images) {
        pixels.push_back(image.ready() ? image->image : nullptr);
    }
    return pixels;
}

TileAtlasImage buildFromPixels(const data::MapTileTable& table,
                               const std::vector<std::shared_ptr<const render::Image>>& pixels) {
    std::vector<const render::Image*> pointers;
    pointers.reserve(pixels.size());
    for (const std::shared_ptr<const render::Image>& image : pixels) {
        pointers.push_back(image.get());
    }
    return buildTileAtlas(table, pointers);
}

// Атлас карты в GPU: ошибки сборки и непрочитанные мастер-файлы — ошибка атласа.
MapAtlas uploadMapAtlas(render::Renderer& renderer, render::TextureFilter filter, const std::string& mapId,
                        const TileAtlasImage& built, const std::vector<ImageHandle>& masters) {
    for (const ImageHandle& master : masters) {
        if (master.failed()) {
            throw std::runtime_error(core::msg("game.atlas", "карта \"{0}\": {1}", mapId, master.error()));
        }
    }
    if (!built.errors.empty()) {
        throw std::runtime_error(core::msg("game.atlas", "карта \"{0}\": {1}", mapId, built.errors.front()));
    }
    TileAtlas atlas = uploadTileAtlas(renderer, built, filter);
    for (const render::Texture& page : atlas.pages) {
        if (!page.valid()) {
            destroyTileAtlas(renderer, atlas);
            throw std::runtime_error(
                core::msg("game.atlasTexture", "карта \"{0}\": не удалось создать текстуру атласа", mapId));
        }
    }
    RCCFRG_LOG_DEBUG("game", "Атлас карты %s: ячеек %zu, страниц %zu", mapId.c_str(), built.slots.size(),
                     atlas.pages.size());
    return MapAtlas{std::move(atlas), nullptr, {}};
}

// Все изображения перестали грузиться (готовы или с ошибкой) — без ошибки: что не прочиталось, видно по хэндлам.
Future<core::Done> allSettled(core::Resources& registry, const std::vector<ImageHandle>& images) {
    std::vector<Future<core::Done>> settled;
    settled.reserve(images.size());
    for (const ImageHandle& image : images) {
        settled.push_back(registry.whenLoaded(image).then([](Future<ImageHandle>&) {}));
    }
    return core::whenAll(std::move(settled)).then([](Future<std::vector<core::Done>>&) {});
}

// Атлас карты из изображений мастер-файлов: ждать их, собрать в фоне (пиксели — общими указателями: фоновая сборка
// не трогает реестр), отдать страницы в GPU. Колбэки — без кэша: сборку держит реестр, кэш может быть уже удалён.
// keep — атлас держит изображения (опрос файлов: изменённый мастер-файл пересобирает его).
Future<MapAtlas> assembleAtlas(core::Resources& registry, render::Renderer* gpu, render::TextureFilter filter,
                               std::string mapId, std::shared_ptr<const data::MapTileTable> table,
                               std::vector<ImageHandle> masters, bool keep) {
    return allSettled(registry, masters)
        .then([table, masters](Future<core::Done>&) {
            return core::runInBackground(
                [table, pixels = pixelsOf(masters)] { return buildFromPixels(*table, pixels); });
        })
        .then([gpu, filter, mapId = std::move(mapId), table, masters, keep](Future<TileAtlasImage>& built) mutable {
            if (built.failed()) {
                throw std::runtime_error(built.error());
            }
            MapAtlas atlas = uploadMapAtlas(*gpu, filter, mapId, built.get(), masters);
            atlas.table = std::move(table);
            if (keep) {
                atlas.masters = std::move(masters);
            }
            return atlas;
        });
}

std::size_t atlasBytes(const TileAtlas& atlas) {
    std::size_t bytes = 0;
    for (const render::Texture& page : atlas.pages) {
        bytes += static_cast<std::size_t>(page.width) * static_cast<std::size_t>(page.height) * 4u;
    }
    return bytes;
}

std::size_t mapBytes(const data::MapDef& map) {
    std::size_t bytes = sizeof(data::MapDef) + map.regions.size() + map.events.size() * 256u;
    for (const data::TileLayerDef& layer : map.layers) {
        bytes += layer.tiles.size() * sizeof(int);
    }
    return bytes;
}

std::string atlasName(std::string_view mapId) {
    return "atlas:" + std::string(mapId);
}

} // namespace

ResourceCache::ResourceCache(core::Resources& resources, render::Renderer& renderer, data::ProjectPaths paths,
                             render::TextureFilter filter)
    : m_registry(resources), m_renderer(renderer), m_paths(std::move(paths)), m_filter(filter) {
    render::Renderer* gpu = &renderer;
    m_registry.registerType(core::ComposedType<CharacterSheet>{.name = "sheet", .destroy = {}, .memory = {}});
    m_registry.registerType(
        core::ComposedType<MapAtlas>{.name = "atlas",
                                     .destroy = [gpu](MapAtlas& atlas) { destroyTileAtlas(*gpu, atlas.atlas); },
                                     .memory = [](const MapAtlas& atlas) { return atlasBytes(atlas.atlas); }});
    m_listener = core::events().subscribe<core::ResourceReloaded>([this](const core::ResourceReloaded& reload) {
        if (reload.registry == m_registry.id()) {
            onReload(reload);
        }
    });
}

ResourceCache::ResourceCache(core::Resources& resources, render::Renderer& renderer, const GameData& game,
                             render::TextureFilter filter)
    : ResourceCache(resources, renderer, game.paths, filter) {
    m_game = &game;
    const GameData* gameData = &game;
    m_registry.registerType(core::ResourceLoader<MapDocument>{
        .name = "map",
        .decode =
            [gameData](core::Bytes&& bytes, const core::ResourceKey& key) {
                // Данные игры только читаются: горячая перезагрузка ждёт конца перехода (M12b).
                auto map = data::parseMap(bytes, key.path, &gameData->database);
                if (!map) {
                    throw std::runtime_error(map.error);
                }
                if (std::string error = data::validateMapTiles(*map.value, gameData->tilemaps); !error.empty()) {
                    throw std::runtime_error(data::fieldIssue(key.path, {}, error).message);
                }
                return MapDocument{std::make_shared<const data::MapDef>(std::move(*map.value))};
            },
        .create = {},
        .destroy = {},
        .memory = [](const MapDocument& document) { return mapBytes(*document.def); },
        .replace = {},
        // Данные перечитываются целиком по списку файлов от редактора (refresh).
        .watch = false});
}

ResourceCache::~ResourceCache() = default;

core::Handle<render::Texture> ResourceCache::texture(const std::string& relativePath, core::ReadPriority priority) {
    return m_registry.load<render::Texture>(m_paths.resolve(relativePath), variant(), priority);
}

core::Handle<render::Texture> ResourceCache::repeatingTexture(const std::string& relativePath,
                                                              core::ReadPriority priority) {
    return m_registry.load<render::Texture>(m_paths.resolve(relativePath),
                                            render::textureVariant(render::repeating(m_filter)), priority);
}

core::Handle<render::Texture> ResourceCache::textureNow(const std::string& relativePath) {
    return m_registry.loadNow<render::Texture>(m_paths.resolve(relativePath), variant());
}

core::Handle<render::ImageData> ResourceCache::masterImage(const std::string& relativePath) {
    return m_registry.load<render::ImageData>(m_paths.resolve(relativePath));
}

core::Handle<CharacterSheet> ResourceCache::sheet(const std::string& name) {
    const std::string metaPath = m_paths.characterMeta(name);
    return m_registry.compose<CharacterSheet>(
        metaPath,
        [&]() -> Future<CharacterSheet> {
            // Метаданные и изображение — параллельно: текстура — из реестра (она могла остаться без листа).
            core::Handle<render::Texture> image = texture("assets/characters/" + name + ".png");
            core::Resources* registry = &m_registry; // реестр живёт дольше сборки, кэш — не обязательно
            return core::readFileAsync(metaPath)
                .then([metaPath](Future<core::Bytes>& done) {
                    if (done.failed()) {
                        return Future<data::CharacterSheetDef>::failure(done.error());
                    }
                    return core::runInBackground(
                        [metaPath, bytes = done.take()] { return parseSheetMetaOrThrow(bytes, metaPath); });
                })
                .then([registry, image, metaPath](Future<data::CharacterSheetDef>& meta) {
                    if (meta.failed()) {
                        return Future<CharacterSheet>::failure(meta.error());
                    }
                    return registry->whenLoaded(image).then(
                        [def = meta.take(), metaPath](Future<core::Handle<render::Texture>>& loaded) {
                            if (loaded.failed()) {
                                throw std::runtime_error(loaded.error());
                            }
                            return makeSheet(def, loaded.take(), metaPath);
                        });
                });
        },
        variant());
}

core::Handle<CharacterSheet> ResourceCache::sheetNow(const std::string& name) {
    const std::string metaPath = m_paths.characterMeta(name);
    return m_registry.composeNow<CharacterSheet>(
        metaPath,
        [&]() {
            std::vector<std::uint8_t> bytes;
            std::string error;
            if (!data::readDataFile(metaPath, bytes, error)) {
                throw std::runtime_error(error);
            }
            data::CharacterSheetDef def = parseSheetMetaOrThrow(bytes, metaPath);
            core::Handle<render::Texture> image = textureNow("assets/characters/" + name + ".png");
            if (!image.ready()) {
                throw std::runtime_error(image.error());
            }
            return makeSheet(std::move(def), std::move(image), metaPath);
        },
        variant());
}

core::Handle<MapAtlas> ResourceCache::tileAtlas(const std::string& mapId,
                                                std::shared_ptr<const data::MapTileTable> table) {
    m_atlases.insert(mapId);
    return m_registry.compose<MapAtlas>(
        atlasName(mapId),
        [&]() -> Future<MapAtlas> {
            std::vector<ImageHandle> masters;
            masters.reserve(table->images().size());
            for (const data::MasterImage& image : table->images()) {
                masters.push_back(masterImage(image.path));
            }
            return assembleAtlas(m_registry, &m_renderer, m_filter, mapId, table, std::move(masters),
                                 m_registry.hotReload());
        },
        variant());
}

core::Handle<MapAtlas> ResourceCache::tileAtlasNow(const std::string& mapId, const data::MapTileTable& table) {
    m_atlases.insert(mapId);
    return m_registry.composeNow<MapAtlas>(
        atlasName(mapId),
        [&]() {
            std::vector<ImageHandle> masters;
            masters.reserve(table.images().size());
            for (const data::MasterImage& image : table.images()) {
                masters.push_back(m_registry.loadNow<render::ImageData>(m_paths.resolve(image.path)));
            }
            MapAtlas atlas =
                uploadMapAtlas(m_renderer, m_filter, mapId, buildFromPixels(table, pixelsOf(masters)), masters);
            atlas.table = std::make_shared<const data::MapTileTable>(table);
            if (m_registry.hotReload()) {
                atlas.masters = std::move(masters);
            }
            return atlas;
        },
        variant());
}

core::Handle<MapDocument> ResourceCache::map(const data::MapIndexEntry& entry) {
    return m_registry.load<MapDocument>(m_paths.map(entry.file));
}

core::Handle<MapDocument> ResourceCache::mapNow(const data::MapIndexEntry& entry) {
    return m_registry.loadNow<MapDocument>(m_paths.map(entry.file));
}

std::string ResourceCache::mapDocumentError(const core::Handle<MapDocument>& document,
                                            const data::MapIndexEntry& entry) const {
    if (!document.ready()) {
        return document.failed() ? document.error() : std::string("документ карты не загружен");
    }
    if (document->def->id != entry.id) {
        return data::fieldIssue(m_paths.map(entry.file), "id", mapIdMismatch(document->def->id, entry.id)).message;
    }
    return {};
}

core::Future<BuiltAtlas> ResourceCache::buildTileAtlasAsync(std::shared_ptr<const data::MapTileTable> table) {
    std::vector<ImageHandle> masters;
    masters.reserve(table->images().size());
    for (const data::MasterImage& image : table->images()) {
        masters.push_back(masterImage(image.path));
    }
    // Изображение, которое не прочиталось или не декодировалось, — пустое: его ячейки прозрачны.
    return allSettled(m_registry, masters)
        .then([table = std::move(table), masters](Future<core::Done>&) {
            return core::runInBackground(
                [table, pixels = pixelsOf(masters)] { return buildFromPixels(*table, pixels); });
        })
        .then([masters](Future<TileAtlasImage>& built) mutable {
            if (built.failed()) {
                throw std::runtime_error(built.error());
            }
            return BuiltAtlas{built.take(), std::move(masters)};
        });
}

TileAtlas ResourceCache::buildTileAtlas(const data::MapTileTable& table, std::vector<std::string>& warnings,
                                        std::vector<core::Handle<render::ImageData>>* masters) {
    std::vector<ImageHandle> images;
    images.reserve(table.images().size());
    for (const data::MasterImage& image : table.images()) {
        // Прочитанное реестром — без диска (правка тайлмапа собирает атлас заново).
        images.push_back(m_registry.loadNow<render::ImageData>(m_paths.resolve(image.path)));
    }
    TileAtlasImage built = buildFromPixels(table, pixelsOf(images));
    warnings = std::move(built.errors);
    if (masters != nullptr) {
        *masters = std::move(images);
    }
    return uploadTileAtlas(m_renderer, built, m_filter);
}

TileAtlas ResourceCache::uploadAtlas(const TileAtlasImage& built) {
    return uploadTileAtlas(m_renderer, built, m_filter);
}

std::optional<data::LoadResult<render::Texture>> ResourceCache::textureAsync(const std::string& relativePath) {
    using Result = data::LoadResult<render::Texture>;
    auto it = m_heldTextures.find(relativePath);
    if (it == m_heldTextures.end()) {
        it = m_heldTextures.emplace(relativePath, texture(relativePath, core::ReadPriority::Prefetch)).first;
    }
    const core::Handle<render::Texture>& handle = it->second;
    if (handle.loading()) {
        return std::nullopt;
    }
    return handle.ready() ? Result::success(*handle) : Result::failure(handle.error());
}

std::optional<data::LoadResult<const CharacterSheet*>> ResourceCache::characterSheetAsync(const std::string& name) {
    using Result = data::LoadResult<const CharacterSheet*>;
    auto it = m_heldSheets.find(name);
    if (it == m_heldSheets.end()) {
        it = m_heldSheets.emplace(name, sheet(name)).first;
    }
    const core::Handle<CharacterSheet>& handle = it->second;
    if (handle.loading()) {
        return std::nullopt;
    }
    return handle.ready() ? Result::success(handle.get()) : Result::failure(handle.error());
}

data::LoadResult<const CharacterSheet*> ResourceCache::characterSheet(const std::string& name) {
    using Result = data::LoadResult<const CharacterSheet*>;
    core::Handle<CharacterSheet> handle = sheetNow(name);
    if (!handle.ready()) {
        return Result::failure(handle.error());
    }
    const CharacterSheet* result = handle.get();
    m_heldSheets.insert_or_assign(name, std::move(handle));
    return Result::success(result);
}

core::Future<core::Done> ResourceCache::preloadSheets(const std::vector<std::string>& names) {
    std::vector<Future<core::Handle<CharacterSheet>>> parts;
    for (const std::string& name : names) {
        if (name.empty()) {
            continue;
        }
        auto it = m_heldSheets.find(name);
        if (it == m_heldSheets.end()) {
            it = m_heldSheets.emplace(name, sheet(name)).first;
        }
        parts.push_back(m_registry.whenLoaded(it->second));
    }
    return core::whenAll(std::move(parts)).then([](Future<std::vector<core::Handle<CharacterSheet>>>& done) {
        if (done.failed()) {
            throw std::runtime_error(done.error());
        }
    });
}

bool ResourceCache::loading() const {
    const auto busy = [](const auto& entry) { return entry.second.loading(); };
    return std::any_of(m_heldTextures.begin(), m_heldTextures.end(), busy) ||
           std::any_of(m_heldSheets.begin(), m_heldSheets.end(), busy);
}

render::Texture ResourceCache::particleTexture(const data::ParticleEmitter& emitter) {
    if (emitter.texture == data::ParticleTexture::Image && !emitter.image.empty()) {
        auto found = m_particleImages.find(emitter.image);
        if (found == m_particleImages.end()) {
            found = m_particleImages.emplace(emitter.image, textureNow(emitter.image)).first;
        }
        if (found->second.ready()) {
            return *found->second;
        }
        RCCFRG_LOG_WARN("resources", "Картинка частиц \"%s\" не загружена: %s", emitter.image.c_str(),
                        found->second.error().c_str());
    }
    return defaultTexture(scene::defaultTextureFor(emitter.texture));
}

render::Texture ResourceCache::defaultTexture(render::DefaultTexture kind) {
    if (!m_particleDefaults) {
        m_particleDefaults = std::make_unique<render::DefaultTextures>(m_renderer);
    }
    return m_particleDefaults->get(kind);
}

int ResourceCache::refresh() {
    m_heldTextures.clear();
    m_heldSheets.clear();
    m_particleImages.clear();
    const std::size_t reloaded = m_registry.reloadChanged();
    // Метаданные листов, таблицы тайлов и данные игры могли измениться: без ссылок — собираются заново.
    (void)m_registry.collect("sheet");
    (void)m_registry.collect("atlas");
    (void)m_registry.collect("map");
    return static_cast<int>(reloaded);
}

void ResourceCache::onReload(const core::ResourceReloaded& reload) {
    if (reload.type != "image") {
        return;
    }
    // Изменился мастер-файл: атласы карт, собранные из него, пересобираются на месте (версия растёт — сцена
    // карты перестраивает меши слоёв).
    for (auto it = m_atlases.begin(); it != m_atlases.end();) {
        const core::Handle<MapAtlas> atlas = m_registry.find<MapAtlas>(atlasName(*it), variant());
        if (!atlas.valid()) {
            it = m_atlases.erase(it);
            continue;
        }
        const bool uses =
            atlas.ready() && std::any_of(atlas->masters.begin(), atlas->masters.end(),
                                         [&](const ImageHandle& master) { return master.path() == reload.path; });
        if (uses) {
            RCCFRG_LOG_INFO("game", "Мастер-файл %s изменился — атлас карты %s собирается заново", reload.path.c_str(),
                            it->c_str());
            m_registry.recompose(
                atlas, assembleAtlas(m_registry, &m_renderer, m_filter, *it, atlas->table, atlas->masters, true));
        }
        ++it;
    }
}

ResourceOverview resourceOverview(const core::ResourceStats& stats) {
    ResourceOverview overview;
    overview.count = stats.count;
    overview.unused = stats.unused;
    for (const core::ResourceTypeStats& type : stats.types) {
        overview.loads += type.loads;
        overview.reloads += type.reloads;
        if (type.name == "texture" || type.name == "atlas") {
            overview.textures += type.count;
            overview.textureBytes += type.bytes;
            if (type.name == "texture") {
                overview.textureLoads += type.loads;
            }
        } else if (type.name == "sound") {
            overview.sounds += type.count;
            overview.soundBytes += type.bytes;
        } else {
            overview.data += type.count;
            overview.dataBytes += type.bytes;
        }
    }
    return overview;
}

} // namespace rccfrg::gameplay
