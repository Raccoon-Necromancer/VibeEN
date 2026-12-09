#pragma once

// Ресурсы игры поверх реестра (core::Resources, шаг M12c): текстуры проекта с его фильтром, листы персонажей,
// атласы тайлов карт и документы карт. Каждый файл грузится один раз; ресурс живёт, пока его держит хэндл, а без
// ссылок — среди неиспользуемых, пока память укладывается в бюджет реестра (возврат на прежнюю карту не читает
// диск).
//
//   "texture" — изображение проекта в GPU (render/resources.hpp), вариант — фильтр проекта;
//   "image"   — изображение мастер-файла в памяти: из них собираются атласы;
//   "sheet"   — лист персонажа (составной): метаданные assets/characters/<имя>.meta.json и хэндл текстуры;
//   "atlas"   — атлас тайлов карты (составной): страницы в GPU по таблице тайлов карты (M11a);
//   "map"     — документ карты: файл разобран и проверен по тайлмапам (только с данными игры).
//
// Горячая перезагрузка (решение 6): изменённая картинка встаёт в текстуру на место прежней (номер текстуры тот же —
// лист персонажа и меши видят новую сразу); изменённый мастер-файл пересобирает атласы карт, которые его держат
// (версия атласа растёт — сцена карты перестраивает меши слоёв).
//
// Реестр и рендерер живут дольше кэша; типы Рендера (render::registerResourceTypes) зарегистрированы до него.
// Сборка в реестре кэш не держит: её колбэки обращаются только к реестру и рендереру.

#include <rccfrg/core/async.hpp>
#include <rccfrg/core/event_bus.hpp>
#include <rccfrg/core/resources.hpp>
#include <rccfrg/data/load_result.hpp>
#include <rccfrg/data/map.hpp>
#include <rccfrg/data/particles.hpp>
#include <rccfrg/data/project.hpp>
#include <rccfrg/data/tile_table.hpp>
#include <rccfrg/gameplay/map_world.hpp>
#include <rccfrg/gameplay/tile_atlas.hpp>
#include <rccfrg/render/canvas.hpp>
#include <rccfrg/render/renderer.hpp>
#include <rccfrg/render/resources.hpp>

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace rccfrg::gameplay {

struct GameData;

// Документ карты в реестре (тип "map"). Общий указатель: мир карты строится из него в фоне, без хэндлов.
struct MapDocument {
    std::shared_ptr<const data::MapDef> def;
};

// Атлас тайлов карты в реестре (тип "atlas"): страницы, таблица, по которой он собран, и — когда опрос файлов
// включён — изображения его мастер-файлов: изменённый мастер-файл пересобирает атлас.
struct MapAtlas {
    TileAtlas atlas;
    std::shared_ptr<const data::MapTileTable> table;
    std::vector<core::Handle<render::ImageData>> masters;
};

// Атлас без кэша (окно карты редактора: таблица — по правке, которая ещё не сохранена) и изображения мастер-файлов,
// из которых он собран: их перезагрузку редактор слушает, чтобы собрать атлас заново.
struct BuiltAtlas {
    TileAtlasImage image;
    std::vector<core::Handle<render::ImageData>> masters;
};

class ResourceCache {
public:
    // Без данных игры (редактор): документов карт нет.
    ResourceCache(core::Resources& resources, render::Renderer& renderer, data::ProjectPaths paths,
                  render::TextureFilter filter);
    // С данными игры (плеер, тесты): ещё документы карт. game живёт дольше реестра (разбор карт в фоне читает
    // базу данных и тайлмапы).
    ResourceCache(core::Resources& resources, render::Renderer& renderer, const GameData& game,
                  render::TextureFilter filter);
    ~ResourceCache();

    ResourceCache(const ResourceCache&) = delete;
    ResourceCache& operator=(const ResourceCache&) = delete;

    [[nodiscard]] core::Resources& registry() const noexcept { return m_registry; }
    [[nodiscard]] render::Renderer& renderer() const noexcept { return m_renderer; }
    [[nodiscard]] const data::ProjectPaths& paths() const noexcept { return m_paths; }

    // Изображение по пути от корня проекта: в фоне / сейчас.
    [[nodiscard]] core::Handle<render::Texture> texture(const std::string& relativePath,
                                                        core::ReadPriority priority = core::ReadPriority::Now);
    // Изображение с повтором за краями (слои параллакса, M13c): своя текстура с фильтром проекта и адресацией REPEAT.
    [[nodiscard]] core::Handle<render::Texture> repeatingTexture(const std::string& relativePath,
                                                                 core::ReadPriority priority = core::ReadPriority::Now);
    [[nodiscard]] core::Handle<render::Texture> textureNow(const std::string& relativePath);
    // Текстура частицы эмиттера (M13a): текстура по умолчанию (рисует Canvas при первой нужде) или картинка проекта
    // (кэш держит её до refresh). Картинка не читается — мягкая точка.
    [[nodiscard]] render::Texture particleTexture(const data::ParticleEmitter& emitter);
    // Текстура по умолчанию Canvas (частицы, пятна света и теней M13d): рисуется при первой нужде.
    [[nodiscard]] render::Texture defaultTexture(render::DefaultTexture kind);
    // Лист персонажа: метаданные и изображение читаются и разбираются в фоне / сейчас. Ошибка — текст ресурса.
    [[nodiscard]] core::Handle<CharacterSheet> sheet(const std::string& name);
    [[nodiscard]] core::Handle<CharacterSheet> sheetNow(const std::string& name);
    // Атлас тайлов карты mapId по её таблице table: мастер-файлы — из реестра, сборка — в фоне, страницы в GPU —
    // в главном потоке / всё сейчас. Ячейка за краем мастер-файла или непрочитанный файл — ошибка.
    [[nodiscard]] core::Handle<MapAtlas> tileAtlas(const std::string& mapId,
                                                   std::shared_ptr<const data::MapTileTable> table);
    [[nodiscard]] core::Handle<MapAtlas> tileAtlasNow(const std::string& mapId, const data::MapTileTable& table);
    // Документ карты entry (только с данными игры): чтение и разбор — в фоне / сейчас. ID в файле, не как в дереве
    // карт, — ошибка документа (mapDocumentError).
    [[nodiscard]] core::Handle<MapDocument> map(const data::MapIndexEntry& entry);
    [[nodiscard]] core::Handle<MapDocument> mapNow(const data::MapIndexEntry& entry);
    // Ошибка документа: не прочитан, не разобран или ID не тот. Пусто — документ годится.
    [[nodiscard]] std::string mapDocumentError(const core::Handle<MapDocument>& document,
                                               const data::MapIndexEntry& entry) const;

    // Атлас по таблице без кэша — для окна карты редактора (удаляет его вызывающий: destroyTileAtlas). Непрочитанные
    // изображения и ячейки за их краем не мешают: такие ячейки прозрачны, тексты — в errors изображения или в
    // warnings. masters — изображения мастер-файлов (их перезагрузку слушает редактор).
    [[nodiscard]] core::Future<BuiltAtlas> buildTileAtlasAsync(std::shared_ptr<const data::MapTileTable> table);
    [[nodiscard]] TileAtlas buildTileAtlas(const data::MapTileTable& table, std::vector<std::string>& warnings,
                                           std::vector<core::Handle<render::ImageData>>* masters = nullptr);
    [[nodiscard]] TileAtlas uploadAtlas(const TileAtlasImage& built);

    // Окна редактора (без ожидания диска, шаг M12b): картинка или лист, которые окно рисует каждый кадр. Кэш держит
    // их хэндлы до refresh: готово — значение, грузится — nullopt (на месте — рамка-заглушка), ошибка — текст.
    [[nodiscard]] std::optional<data::LoadResult<render::Texture>> textureAsync(const std::string& relativePath);
    [[nodiscard]] std::optional<data::LoadResult<const CharacterSheet*>> characterSheetAsync(const std::string& name);
    // Лист сейчас (держит кэш).
    [[nodiscard]] data::LoadResult<const CharacterSheet*> characterSheet(const std::string& name);
    // Листы names в фоне (держит кэш). Ошибка — текст первой.
    [[nodiscard]] core::Future<core::Done> preloadSheets(const std::vector<std::string>& names);
    // Картинки и листы, которые держит кэш, ещё грузятся: редактор не считает такие кадры для --frames.
    [[nodiscard]] bool loading() const;

    // Перезагрузка по команде (плейтест после «Сохранить», «Ресурсы → Перечитать изображения»): изменённые файлы
    // перечитываются сейчас (Resources::reloadChanged), хэндлы окон редактора отпускаются, листы, атласы и документы
    // карт без ссылок забываются (метаданные и данные игры могли измениться). Сцены, которые их держат, должны быть
    // уже удалены. Сколько файлов перечитано.
    int refresh();

private:
    [[nodiscard]] std::uint32_t variant() const noexcept { return render::textureVariant(m_filter); }
    // Изображение мастер-файла в памяти (атласы).
    [[nodiscard]] core::Handle<render::ImageData> masterImage(const std::string& relativePath);
    void onReload(const core::ResourceReloaded& reload);

    core::Resources& m_registry;
    render::Renderer& m_renderer;
    data::ProjectPaths m_paths;
    render::TextureFilter m_filter;
    const GameData* m_game = nullptr;
    core::Subscription m_listener; // перезагрузка ресурсов реестра — событие шины (M12e)
    std::set<std::string, std::less<>> m_atlases; // ID карт с атласами в реестре (пересборка при перезагрузке)
    // Окна редактора: хэндлы до refresh.
    std::map<std::string, core::Handle<render::Texture>, std::less<>> m_heldTextures;
    std::map<std::string, core::Handle<CharacterSheet>, std::less<>> m_heldSheets;
    // Частицы: текстуры по умолчанию и картинки эффектов (держатся до refresh).
    std::unique_ptr<render::DefaultTextures> m_particleDefaults;
    std::map<std::string, core::Handle<render::Texture>, std::less<>> m_particleImages;
};

// Ресурсы реестра по группам — строка «Ресурсы» панели отладки (F3) и профайлера редактора: текстуры — текстуры
// и атласы карт (память GPU), звуки, данные — остальное (картинки в памяти, листы персонажей, карты, скрипты).
struct ResourceOverview {
    std::size_t count = 0;
    std::size_t unused = 0; // без ссылок
    std::size_t textures = 0;
    std::uint64_t textureBytes = 0;
    std::size_t sounds = 0;
    std::uint64_t soundBytes = 0;
    std::size_t data = 0;
    std::uint64_t dataBytes = 0;
    std::uint64_t loads = 0; // загрузок с запуска, всех типов
    std::uint64_t textureLoads = 0; // из них текстур (шаг CI: после перехода в дом и обратно не растёт)
    std::uint64_t reloads = 0;
};

[[nodiscard]] ResourceOverview resourceOverview(const core::ResourceStats& stats);

} // namespace rccfrg::gameplay
