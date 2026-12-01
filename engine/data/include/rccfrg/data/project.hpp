#pragma once

#include <rccfrg/data/direction.hpp>
#include <rccfrg/data/load_result.hpp>

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace rccfrg::data {

// Режим отрисовки мира, см. ADR-0002.
enum class FilterMode { PixelArt, Smooth };

// Файл проекта *.rccfrg (JSON):
//
//   { "format": "rccfrg.project", "version": 1,
//     "title": "str:game.title", "language": "ru", "tileSize": 48, "filter": "pixel-art",
//     "start": { "map": "meadow", "x": 10, "y": 7, "direction": "down" },
//     "player": { "sheet": "hero" },
//     "font": "assets/fonts/Inter-Regular.ttf",
//     "windowSkin": "assets/system/window.meta.json",
//     "sounds": { "cursor": "assets/audio/sounds/cursor.ogg", "ok": "…", "cancel": "…" },
//     "plugins": ["chatter", { "id": "battle-reward", "enabled": true, "params": { "bonus": 20 } }] }
//
// Строки, начинающиеся с "str:", — ключи таблицы строк (см. strings.hpp).
// "font" необязателен: без него текст интерфейса не рисуется.
// "windowSkin" необязателен: без него окна рисуются простыми прямоугольниками.
// "sounds" необязателен: звуки окон сообщений и выбора.
// "plugins" необязателен: плагины JavaScript в порядке загрузки (решение 4 плана M6) — строка ID
// (включён, параметры по умолчанию) или объект { "id", "enabled", "params" }.

// Плагин в списке проекта. Манифест и описание параметров — plugins/<id>/plugin.json (plugin.hpp).
struct ProjectPlugin {
    std::string id;
    bool enabled = true;
    std::string paramsJson = "{}"; // значения параметров — объект JSON; "{}" — все по умолчанию
};

struct ProjectDef {
    // Стабильный ID проекта: латинские буквы, цифры, «-» и «_». По нему — папка сохранений и
    // настроек (SDL_GetPrefPath("RaccoonRPGForge", id)). Пусто — "game".
    std::string id;
    std::string title;
    std::string language = "ru";
    int tileSize = 48;
    FilterMode filter = FilterMode::PixelArt;

    std::string startMap;
    int startX = 0;
    int startY = 0;
    Direction startDirection = Direction::Down;

    // Лист персонажа героя: assets/characters/<sheet>.png и <sheet>.meta.json.
    std::string playerSheet;

    // Основной шрифт интерфейса (TTF или OTF), путь от корня проекта. Пусто — шрифта нет.
    std::string font;

    // Метаданные скина окон (window_skin.hpp), путь от корня проекта. Пусто — скина нет.
    std::string windowSkin;

    // Звуки интерфейса, пути от корня проекта; пустой — без звука.
    struct UiSounds {
        std::string cursor; // курсор выбора, листание сообщения
        std::string ok;     // выбор варианта
        std::string cancel; // отмена
    } sounds;

    // Титул: фон (изображение от корня проекта) и музыка; пусто — тёмный фон, без музыки.
    struct TitleScreen {
        std::string image;
        std::string music;
    } titleScreen;

    // Плагины JavaScript: папки plugins/<id>/ (plugin.json и main.js), в порядке загрузки.
    std::vector<ProjectPlugin> plugins;

    // ID включённых плагинов по порядку загрузки.
    [[nodiscard]] std::vector<std::string> enabledPlugins() const;
};

// sourceName — имя файла для сообщений об ошибках.
[[nodiscard]] LoadResult<ProjectDef> parseProject(std::span<const std::uint8_t> bytes, std::string_view sourceName);

// Пути внутри проекта. Корень — папка с файлом *.rccfrg (на Android — путь внутри ресурсов APK).
class ProjectPaths {
public:
    ProjectPaths() = default;
    explicit ProjectPaths(std::string root);

    // Путь к файлу проекта → корень (папка, в которой он лежит).
    [[nodiscard]] static ProjectPaths fromProjectFile(std::string_view projectFile);

    [[nodiscard]] const std::string& root() const noexcept { return m_root; }
    // relative — путь от корня через "/", например "data/maps/index.json".
    [[nodiscard]] std::string resolve(std::string_view relative) const;

    [[nodiscard]] std::string mapIndex() const { return resolve("data/maps/index.json"); }
    [[nodiscard]] std::string map(std::string_view file) const;
    // Папка плагина: plugins/<id>/ (с "/" на конце).
    [[nodiscard]] std::string pluginDir(std::string_view id) const {
        return resolve("plugins/" + std::string(id) + "/");
    }
    [[nodiscard]] std::string commonEventIndex() const { return resolve("data/common-events/index.json"); }
    [[nodiscard]] std::string commonEvent(int id) const {
        return resolve("data/common-events/" + std::to_string(id) + ".json");
    }
    [[nodiscard]] std::string tilesets() const { return resolve("data/database/tilesets.json"); }
    // Раздел базы данных: data/database/<file>, например "actors.json".
    [[nodiscard]] std::string database(std::string_view file) const {
        return resolve("data/database/" + std::string(file));
    }
    [[nodiscard]] std::string strings(std::string_view language) const;
    [[nodiscard]] std::string characterImage(std::string_view sheet) const;
    [[nodiscard]] std::string characterMeta(std::string_view sheet) const;

private:
    std::string m_root; // пусто или оканчивается на "/"
};

// Прочитать файл целиком. При ошибке — false и текст в error.
[[nodiscard]] bool readDataFile(const std::string& path, std::vector<std::uint8_t>& bytes, std::string& error);

// Прочитать файл и разобрать его функцией parse(bytes, path), например:
//   loadFile(paths.tilesets(), parseTilesets)
template <typename Parse>
auto loadFile(const std::string& path, Parse parse) -> decltype(parse(std::span<const std::uint8_t>{}, path)) {
    using Result = decltype(parse(std::span<const std::uint8_t>{}, path));
    std::vector<std::uint8_t> bytes;
    std::string error;
    if (!readDataFile(path, bytes, error)) {
        return Result::failure(std::move(error));
    }
    return parse(std::span<const std::uint8_t>(bytes), path);
}

} // namespace rccfrg::data
