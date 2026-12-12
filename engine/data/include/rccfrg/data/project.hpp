#pragma once

#include <rccfrg/data/controls.hpp>
#include <rccfrg/data/direction.hpp>
#include <rccfrg/data/features.hpp>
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
//     "plugins": ["chatter", { "id": "battle-reward", "enabled": true, "params": { "bonus": 20 } }],
//     "buttonPrompts": { "image": "assets/system/prompts.png", "cell": 64 },
//     "features": { "weather": false },
//     "controls": { "letterPages": ["cyrillic", "latin", "symbols"] },
//     "icon": "assets/system/icon.png",
//     "build": { "version": "1.0.0", "author": "…", "appId": "dev.raccoonforge.game.meadow_demo",
//                "versionCode": 1, "files": "used", "include": ["assets/extra/"] } }
//
// Строки, начинающиеся с "str:", — ключи таблицы строк (см. strings.hpp).
// "font" необязателен: без него текст интерфейса не рисуется.
// "windowSkin" необязателен: без него окна рисуются простыми прямоугольниками.
// "sounds" необязателен: звуки окон сообщений и выбора.
// "plugins" необязателен: плагины JavaScript в порядке загрузки (решение 4 плана M6) — строка ID
// (включён, параметры по умолчанию) или объект { "id", "enabled", "params" }.
// "features" необязателен: выключенные возможности движка (features.hpp, шаг M14b); незнакомые ключи не мешают —
// о них предупреждает «Проверка».
// "controls" необязателен: управление (controls.hpp) — страницы сетки букв (M16b).
// "buttonPrompts" необязателен: свой лист значков подсказок кнопок (M16e) — PNG и размер клетки в пикселях (16–256, по
// умолчанию 64); раскладка клеток — ui/button_prompts.hpp, пустая клетка — значок движка.
// "icon" необязателен: значок игры (PNG, квадратный, лучше 512×512) — у окна, у .exe и APK собранной
// игры; без него — значок плеера. "build" необязателен: настройки сборки игры (план M6d, BuildSettings).

// Плагин в списке проекта. Манифест и описание параметров — plugins/<id>/plugin.json (plugin.hpp).
struct ProjectPlugin {
    std::string id;
    bool enabled = true;
    std::string paramsJson = "{}"; // значения параметров — объект JSON; "{}" — все по умолчанию
};

// Настройки сборки игры (решения 1 и 6 плана M6d).
struct BuildSettings {
    std::string version = "1.0.0"; // версия игры: validGameVersion ("versionName" APK, VERSIONINFO .exe)
    std::string author; // автор — в «Свойствах» .exe
    // ID программы: пакет Android и ID окна и ярлыка на Linux ("dev.raccoonforge.game.meadow_demo").
    // Пусто — defaultAppId(ID проекта).
    std::string appId;
    int versionCode = 1; // номер версии APK: у обновления должен быть больше
    // "files": "used" — в архив только нужные файлы (по ссылкам данных), "all" — весь проект.
    bool allFiles = false;
    // Файлы и папки (с "/" на конце), которые идут в архив всегда (плагины берут их по имени в коде).
    std::vector<std::string> include;
};

// Часть версии игры — не больше: Windows хранит части версии программы в 16 битах.
inline constexpr int kMaxGameVersionPart = 65535;
// Подходит ли версия игры: одно–три числа через точку (parseVersion), каждое — до kMaxGameVersionPart.
// Одно правило для файла проекта и окна «Собрать игру…»: иначе окно записало бы версию, с которой
// файл проекта уже не разбирается.
[[nodiscard]] bool validGameVersion(std::string_view version);

// ID программы по умолчанию: "dev.raccoonforge.game.<ID проекта>" («-» → «_»).
[[nodiscard]] std::string defaultAppId(std::string_view projectId);
// Подходит ли ID программы: две и больше частей через точку, часть — латинская буква, затем буквы,
// цифры и «_» (так требует Android).
[[nodiscard]] bool validAppId(std::string_view appId) noexcept;

// Клетка листа значков подсказок кнопок (M16e), пикселей.
inline constexpr int kMinPromptCell = 16;
inline constexpr int kMaxPromptCell = 256;
inline constexpr int kDefaultPromptCell = 64;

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
        std::string ok; // выбор варианта
        std::string cancel; // отмена
    } sounds;

    // Титул: фон (изображение от корня проекта) и музыка; пусто — тёмный фон, без музыки.
    struct TitleScreen {
        std::string image;
        std::string music;
    } titleScreen;

    // Свой лист значков подсказок кнопок (M16e, «Графика → Подсказки кнопок»): PNG от корня проекта (пусто — только
    // значки движка) и клетка в пикселях. Прозрачная клетка листа — значок движка.
    struct ButtonPromptSheet {
        std::string image;
        int cell = kDefaultPromptCell;
    } buttonPrompts;

    // Плагины JavaScript: папки plugins/<id>/ (plugin.json и main.js), в порядке загрузки.
    std::vector<ProjectPlugin> plugins;

    // Выключатели возможностей (M14b): по умолчанию всё включено.
    Features features;

    // Управление (M16b): страницы сетки букв.
    ControlsDef controls;

    // Значок игры (PNG от корня проекта); пусто — значок плеера.
    std::string icon;
    BuildSettings build;

    // ID программы: build.appId или defaultAppId(id).
    [[nodiscard]] std::string appId() const;

    // ID включённых плагинов по порядку загрузки; с выключенной возможностью «Плагины» — пусто.
    [[nodiscard]] std::vector<std::string> enabledPlugins() const;
};

// sourceName — имя файла для сообщений об ошибках.
[[nodiscard]] LoadResult<ProjectDef> parseProject(std::span<const std::uint8_t> bytes, std::string_view sourceName);

// Пути внутри проекта. Корень — папка с файлом *.rccfrg: у игры и редактора — схема "project://" (шаг M12b, папка
// проекта, архив игры или ресурсы APK — core/vfs.hpp), у сборщика и тестов — и путь диска.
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
    [[nodiscard]] std::string tilemapIndex() const { return resolve("data/tilemaps/index.json"); }
    [[nodiscard]] std::string tilemap(std::string_view id) const {
        return resolve("data/tilemaps/" + std::string(id) + ".json");
    }
    // Тайлсеты до M11 — признак проекта старого формата.
    [[nodiscard]] std::string legacyTilesets() const { return resolve("data/database/tilesets.json"); }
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
//   loadFile(paths.tilemapIndex(), parseTilemapIndex)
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
