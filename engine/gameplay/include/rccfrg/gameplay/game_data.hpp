#pragma once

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
#include <string>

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
    // Атлас по таблице table без кэша — для окна карты редактора: он строится заново после правки тайлмапов,
    // удаляет его вызывающий (destroyTileAtlas). Изображения, которые не прочитаны, и ячейки за их краем не
    // мешают: такие ячейки прозрачны, тексты ошибок — в warnings.
    [[nodiscard]] TileAtlas buildTileAtlas(const data::MapTileTable& table, std::vector<std::string>& warnings);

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

    render::Renderer& m_renderer;
    data::ProjectPaths m_paths;
    render::TextureFilter m_filter;
    std::map<std::string, CachedTexture, std::less<>> m_textures;
    std::map<std::string, std::unique_ptr<CharacterSheet>, std::less<>> m_sheets;
    std::map<std::string, TileAtlas, std::less<>> m_atlases; // по ID карты
};

} // namespace rccfrg::gameplay
