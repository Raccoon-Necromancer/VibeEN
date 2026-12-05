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
#include <rccfrg/gameplay/map_world.hpp>
#include <rccfrg/gameplay/tile_atlas.hpp>
#include <rccfrg/render/renderer.hpp>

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

// Текстуры и листы персонажей проекта. Каждый файл загружается один раз. Текстуры удаляются вместе
// с кэшем (редактор открывает другой проект), поэтому рендерер должен жить дольше кэша.
class ResourceCache {
public:
    ResourceCache(render::Renderer& renderer, data::ProjectPaths paths, render::TextureFilter filter);
    ~ResourceCache();

    ResourceCache(const ResourceCache&) = delete;
    ResourceCache& operator=(const ResourceCache&) = delete;

    [[nodiscard]] render::Renderer& renderer() const noexcept { return m_renderer; }

    // Изображение по пути от корня проекта.
    [[nodiscard]] data::LoadResult<render::Texture> texture(const std::string& relativePath);
    // Лист персонажа: assets/characters/<name>.png и <name>.meta.json.
    [[nodiscard]] data::LoadResult<const CharacterSheet*> characterSheet(const std::string& name);
    // Атлас тайлов карты map (M11a) по её таблице тайлов: собирается при первом входе на карту и хранится
    // по ID карты. Мастер-файлы читаются только для сборки и в кэше не остаются.
    [[nodiscard]] data::LoadResult<const TileAtlas*> tileAtlas(const data::MapDef& map,
                                                               const data::MapTileTable& table);
    // Подготовить в фоне (переход на карту, шаг M12b) листы персонажей names и атлас тайлов карты mapId по её таблице
    // table: файлы читает поток ввода-вывода, метаданные и PNG разбираются и атлас собирается на фоновых потоках,
    // текстуры создаёт главный поток в колбэке. Готово — всё в кэше, и characterSheet и tileAtlas уже не читают
    // диск; что уже в кэше, пропускается. Ошибка — текст первой, как у characterSheet и tileAtlas. Колбэки
    // обращаются к кэшу: он должен жить, пока обещание не готово или не брошено.
    [[nodiscard]] core::Future<core::Done> preloadSheets(const std::vector<std::string>& names);
    [[nodiscard]] core::Future<core::Done> preloadTileAtlas(const std::string& mapId,
                                                            const std::shared_ptr<const data::MapTileTable>& table);
    // Атлас по таблице table без кэша — для окна карты редактора: он строится заново после правки тайлмапов,
    // удаляет его вызывающий (destroyTileAtlas). Изображения, которые не прочитаны, и ячейки за их краем не
    // мешают: такие ячейки прозрачны, тексты ошибок — в warnings.
    [[nodiscard]] TileAtlas buildTileAtlas(const data::MapTileTable& table, std::vector<std::string>& warnings);
    // То же в фоне (карта, которую открывает редактор, шаг M12b): мастер-файлы читает поток ввода-вывода, декодирование
    // и сборка — на фоновых потоках. Ошибок у обещания нет: непрочитанные изображения — в errors изображения атласа.
    // В GPU его отдаёт uploadAtlas.
    [[nodiscard]] core::Future<TileAtlasImage> buildTileAtlasAsync(std::shared_ptr<const data::MapTileTable> table);
    [[nodiscard]] TileAtlas uploadAtlas(const TileAtlasImage& built);

    // Картинка без ожидания диска (окна редактора, шаг M12b): в кэше — она; нет — чтение и декодирование идут в фоне,
    // а пока — nullopt (на её месте окно рисует рамку-заглушку). Ошибка запоминается до refresh. Колбэки фонового
    // чтения обращаются к кэшу: брошенные вместе с ним, они не вызываются.
    [[nodiscard]] std::optional<data::LoadResult<render::Texture>> textureAsync(const std::string& relativePath);
    // Лист персонажа так же: в кэше — он, нет — метаданные и изображение читаются в фоне (preloadSheets), а пока
    // nullopt.
    [[nodiscard]] std::optional<data::LoadResult<const CharacterSheet*>> characterSheetAsync(const std::string& name);
    // Картинки и листы ещё читаются в фоне (textureAsync, characterSheetAsync). Редактор не считает такие кадры для
    // --frames: снимок — с прочитанными картинками.
    [[nodiscard]] bool loading();

    // Горячая перезагрузка (решение 4 плана M6e): удалить текстуры, файлы которых изменились или пропали
    // с тех пор, как их прочитали (следующее обращение читает их заново), все листы персонажей
    // (метаданные разбираются заново) и все атласы тайлов карт. Сцены, которые держат текстуры и листы, должны быть уже
    // удалены. Сколько текстур удалено.
    int refresh();

private:
    struct CachedTexture {
        render::Texture texture;
        std::optional<std::int64_t> modified; // время изменения файла при чтении
    };

    // Текстура из декодированного изображения — в кэш под relativePath (если её там ещё нет).
    data::LoadResult<render::Texture> addTexture(const std::string& relativePath, const render::Image& image,
                                                 std::optional<std::int64_t> modified);
    // Лист персонажа из метаданных и текстуры — проверка размера и в кэш.
    data::LoadResult<const CharacterSheet*> addSheet(const std::string& name, data::CharacterSheetDef def,
                                                     render::Texture texture);
    // Атлас из собранного изображения — в GPU и в кэш.
    data::LoadResult<const TileAtlas*> addTileAtlas(const std::string& mapId, const TileAtlasImage& built,
                                                    std::size_t cells);

    render::Renderer& m_renderer;
    data::ProjectPaths m_paths;
    render::TextureFilter m_filter;
    std::map<std::string, CachedTexture, std::less<>> m_textures;
    std::map<std::string, std::unique_ptr<CharacterSheet>, std::less<>> m_sheets;
    std::map<std::string, TileAtlas, std::less<>> m_atlases; // по ID карты
    // Чтение в фоне (textureAsync, characterSheetAsync): результат колбэк кладёт в кэш или в ошибки, готовые обещания
    // убирает следующее обращение. Ключ листа — "sheet:<имя>".
    std::map<std::string, core::Future<core::Done>, std::less<>> m_pending;
    std::map<std::string, std::string, std::less<>> m_failed;
};

} // namespace rccfrg::gameplay
