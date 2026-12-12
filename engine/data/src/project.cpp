#include <rccfrg/data/project.hpp>

#include <rccfrg/core/message.hpp>

#include <rccfrg/data/plugin.hpp>
#include <rccfrg/data/reflect_json.hpp>

#include <rccfrg/core/file.hpp>

#include "json_reader.hpp"

#include <algorithm>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace rccfrg::data {

using namespace detail;

namespace {

// "controls.letterPages": ID встроенной страницы или своя { "label", "columns", "letters" }.
std::vector<LetterPage> parseLetterPages(const Json& pages) {
    const std::string path = "controls.letterPages";
    requireArray(pages, path);
    if (pages.size() > kMaxLetterPages) {
        fail(path, core::msg("project.letterPagesCount", "страниц — не больше {0}", kMaxLetterPages));
    }
    std::vector<LetterPage> result;
    for (std::size_t i = 0; i < pages.size(); ++i) {
        const std::string entryPath = element(path, i);
        const Json& entry = pages[i];
        LetterPage page;
        if (entry.is_string()) {
            const LetterPage* builtin = findBuiltinLetterPage(asString(entry, entryPath));
            if (builtin == nullptr) {
                fail(entryPath, core::msg("project.letterPageId",
                                          "встроенной страницы \"{0}\" нет: есть cyrillic, latin, symbols, hiragana и "
                                          "katakana",
                                          asString(entry, entryPath)));
            }
            page = *builtin;
            if (std::any_of(result.begin(), result.end(),
                            [&](const LetterPage& other) { return other.id == page.id; })) {
                fail(entryPath, core::msg("project.letterPageTaken", "страница \"{0}\" уже есть", page.id));
            }
        } else if (entry.is_object()) {
            page.label = asNonEmptyString(field(entry, "label", entryPath), child(entryPath, "label"));
            page.letters = asNonEmptyString(field(entry, "letters", entryPath), child(entryPath, "letters"));
            if (page.letters.size() > kMaxLetterPageBytes) {
                fail(child(entryPath, "letters"),
                     core::msg("project.letterPageSize", "букв — не больше {0} байт UTF-8", kMaxLetterPageBytes));
            }
            if (const Json* columns = optionalField(entry, "columns")) {
                page.columns = asIntInRange(*columns, child(entryPath, "columns"), 1, kMaxLetterColumns);
            }
        } else {
            fail(entryPath, core::msg("project.letterPageEntry",
                                      "ожидался ID встроенной страницы или объект { \"label\", \"columns\", "
                                      "\"letters\" }"));
        }
        result.push_back(std::move(page));
    }
    return result;
}

// "controls.bindings": { "action", "keys"?, "button"? } — имена клавиш и кнопок проверяет «Проверка».
std::vector<ActionBinding> parseBindings(const Json& list, const std::string& path) {
    requireArray(list, path);
    if (list.size() > kMaxBindings) {
        fail(path, core::msg("project.bindingsCount", "привязок — не больше {0}", kMaxBindings));
    }
    std::vector<ActionBinding> result;
    for (std::size_t i = 0; i < list.size(); ++i) {
        const std::string entryPath = element(path, i);
        const Json& entry = list[i];
        requireObject(entry, entryPath);
        ActionBinding binding;
        binding.action = asNonEmptyString(field(entry, "action", entryPath), child(entryPath, "action"));
        if (std::any_of(result.begin(), result.end(),
                        [&](const ActionBinding& other) { return other.action == binding.action; })) {
            fail(child(entryPath, "action"),
                 core::msg("project.bindingTaken", "у действия \"{0}\" уже есть привязка", binding.action));
        }
        if (const Json* keys = optionalField(entry, "keys")) {
            const std::string keysPath = child(entryPath, "keys");
            requireArray(*keys, keysPath);
            if (keys->size() > 2) {
                fail(keysPath, core::msg("project.bindingKeys", "клавиш у действия — не больше двух"));
            }
            std::vector<std::string> names;
            for (std::size_t k = 0; k < keys->size(); ++k) {
                names.push_back(asNonEmptyString((*keys)[k], element(keysPath, k)));
            }
            binding.keys = std::move(names);
        }
        if (const Json* button = optionalField(entry, "button")) {
            binding.button = asString(*button, child(entryPath, "button"));
        }
        result.push_back(std::move(binding));
    }
    return result;
}

} // namespace

LoadResult<ProjectDef> parseProject(std::span<const std::uint8_t> bytes, std::string_view sourceName) {
    return guard<ProjectDef>(sourceName, [&] {
        const Json document = parseDocument(bytes, "rccfrg.project");
        ProjectDef project;
        project.id = stringField(document, "id", {}, {});
        for (const char c : project.id) {
            const bool ok =
                (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_';
            if (!ok) {
                fail("id", core::msg("project.id",
                                     "ID проекта — латинские буквы, цифры, «-» и «_» (по нему — папка сохранений)"));
            }
        }
        project.title = stringField(document, "title", {});
        project.language = stringField(document, "language", {}, "ru");
        project.tileSize = asIntInRange(field(document, "tileSize", {}), "tileSize", 8, 256);

        const std::string filter = stringField(document, "filter", {}, "pixel-art");
        if (filter == "pixel-art") {
            project.filter = FilterMode::PixelArt;
        } else if (filter == "smooth") {
            project.filter = FilterMode::Smooth;
        } else {
            fail("filter", core::msg("project.filter", "ожидалось \"pixel-art\" или \"smooth\""));
        }

        const Json& start = requireObject(field(document, "start", {}), "start");
        project.startMap = asNonEmptyString(field(start, "map", "start"), "start.map");
        project.startX = asIntInRange(field(start, "x", "start"), "start.x", 0, 1 << 16);
        project.startY = asIntInRange(field(start, "y", "start"), "start.y", 0, 1 << 16);
        project.startDirection = directionField(start, "direction", "start", Direction::Down);

        const Json& player = requireObject(field(document, "player", {}), "player");
        project.playerSheet = asNonEmptyString(field(player, "sheet", "player"), "player.sheet");

        if (const Json* sounds = optionalField(document, "sounds")) {
            requireObject(*sounds, "sounds");
            project.sounds.cursor = stringField(*sounds, "cursor", "sounds", {});
            project.sounds.ok = stringField(*sounds, "ok", "sounds", {});
            project.sounds.cancel = stringField(*sounds, "cancel", "sounds", {});
        }
        if (const Json* title = optionalField(document, "titleScreen")) {
            requireObject(*title, "titleScreen");
            project.titleScreen.image = stringField(*title, "image", "titleScreen", {});
            project.titleScreen.music = stringField(*title, "music", "titleScreen", {});
        }
        if (const Json* prompts = optionalField(document, "buttonPrompts")) {
            requireObject(*prompts, "buttonPrompts");
            project.buttonPrompts.image =
                asNonEmptyString(field(*prompts, "image", "buttonPrompts"), "buttonPrompts.image");
            if (const Json* cell = optionalField(*prompts, "cell")) {
                project.buttonPrompts.cell = asIntInRange(*cell, "buttonPrompts.cell", kMinPromptCell, kMaxPromptCell);
            }
        }
        if (const Json* plugins = optionalField(document, "plugins")) {
            // Строка — включённый плагин с параметрами по умолчанию; объект — { "id", "enabled", "params" }.
            requireArray(*plugins, "plugins");
            for (std::size_t i = 0; i < plugins->size(); ++i) {
                const std::string path = element("plugins", i);
                const Json& entry = (*plugins)[i];
                ProjectPlugin plugin;
                if (entry.is_object()) {
                    plugin.id = asNonEmptyString(field(entry, "id", path), child(path, "id"));
                    plugin.enabled = boolField(entry, "enabled", path, true);
                    if (const Json* params = optionalField(entry, "params")) {
                        requireObject(*params, child(path, "params"));
                        plugin.paramsJson = params->dump();
                    }
                } else if (entry.is_string()) {
                    plugin.id = asNonEmptyString(entry, path);
                } else {
                    fail(path, core::msg("project.pluginEntry",
                                         "ожидался ID плагина или объект { \"id\", \"enabled\", \"params\" }"));
                }
                if (!validPluginId(plugin.id)) {
                    fail(path, plugin.id == "script"
                                   ? core::msg("project.pluginScriptId",
                                               "ID «script» занят: так называется код команды script")
                                   : core::msg("project.pluginId", "ID плагина — латинские буквы, цифры, «-» и «_»"));
                }
                if (std::any_of(project.plugins.begin(), project.plugins.end(),
                                [&](const ProjectPlugin& other) { return other.id == plugin.id; })) {
                    fail(path, core::msg("project.pluginTaken", "плагин \"{0}\" уже есть", plugin.id));
                }
                project.plugins.push_back(std::move(plugin));
            }
        }
        if (const Json* features = optionalField(document, "features")) {
            // Флажки по описанию типа: не логическое значение — ошибка у поля, незнакомый ключ не мешает.
            readJson(*features, project.features, "features");
        }
        if (const Json* controls = optionalField(document, "controls")) {
            requireObject(*controls, "controls");
            if (const Json* pages = optionalField(*controls, "letterPages")) {
                project.controls.letterPages = parseLetterPages(*pages);
            }
            if (const Json* bindings = optionalField(*controls, "bindings")) {
                project.controls.bindings = parseBindings(*bindings, "controls.bindings");
            }
            if (const Json* longPress = optionalField(*controls, "longPress")) {
                project.controls.longPress = asNumber(*longPress, "controls.longPress");
                if (project.controls.longPress < kMinLongPress || project.controls.longPress > kMaxLongPress) {
                    fail("controls.longPress",
                         core::msg("project.longPress", "долгое нажатие — от {0} до {1} с", "0.2", "2"));
                }
            }
        }
        if (const Json* icon = optionalField(document, "icon")) {
            project.icon = asString(*icon, "icon");
        }
        if (const Json* build = optionalField(document, "build")) {
            requireObject(*build, "build");
            BuildSettings& settings = project.build;
            settings.version = stringField(*build, "version", "build", settings.version);
            // Правило — validGameVersion: им же проверяет версию окно «Собрать игру…».
            if (!parseVersion(settings.version)) {
                fail("build.version",
                     core::msg("project.version", "версия — одно–три числа через точку, например \"1.0.0\""));
            }
            if (!validGameVersion(settings.version)) {
                fail("build.version", core::msg("project.versionPart", "части версии — до {0} (так их хранит Windows)",
                                                kMaxGameVersionPart));
            }
            settings.author = stringField(*build, "author", "build", {});
            settings.appId = stringField(*build, "appId", "build", {});
            if (!settings.appId.empty() && !validAppId(settings.appId)) {
                fail("build.appId",
                     core::msg("project.appId",
                               "ID программы — части через точку (не меньше двух), часть начинается с латинской буквы, "
                               "дальше буквы, цифры и «_», например \"com.example.game\""));
            }
            if (const Json* code = optionalField(*build, "versionCode")) {
                settings.versionCode = asIntInRange(*code, "build.versionCode", 1, 2100000000);
            }
            const std::string files = stringField(*build, "files", "build", "used");
            if (files == "all") {
                settings.allFiles = true;
            } else if (files != "used") {
                fail("build.files", core::msg("project.buildFiles",
                                              "ожидалось \"used\" (только нужные файлы) или \"all\" (весь проект)"));
            }
            if (const Json* include = optionalField(*build, "include")) {
                requireArray(*include, "build.include");
                for (std::size_t i = 0; i < include->size(); ++i) {
                    const std::string path = element("build.include", i);
                    std::string entry = asNonEmptyString((*include)[i], path);
                    if (entry.starts_with('/') || entry.find('\\') != std::string::npos ||
                        entry.find("..") != std::string::npos || entry.find(':') != std::string::npos) {
                        fail(path, core::msg("project.includePath",
                                             "путь от корня проекта через «/» (папка — с «/» на конце)"));
                    }
                    settings.include.push_back(std::move(entry));
                }
            }
        }
        if (const Json* skin = optionalField(document, "windowSkin")) {
            project.windowSkin = asNonEmptyString(*skin, "windowSkin");
        }
        if (const Json* font = optionalField(document, "font")) {
            project.font = asNonEmptyString(*font, "font");
        }
        return project;
    });
}

std::vector<std::string> ProjectDef::enabledPlugins() const {
    std::vector<std::string> ids;
    if (!features.plugins) {
        return ids;
    }
    for (const ProjectPlugin& plugin : plugins) {
        if (plugin.enabled) {
            ids.push_back(plugin.id);
        }
    }
    return ids;
}

std::string defaultAppId(std::string_view projectId) {
    std::string tail;
    for (const char c : projectId) {
        const bool letter = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
        const bool digit = c >= '0' && c <= '9';
        tail += letter || digit ? static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c) : '_';
    }
    if (tail.empty()) {
        tail = "game";
    } else if (!(tail[0] >= 'a' && tail[0] <= 'z')) {
        tail.insert(tail.begin(), 'g');
    }
    return "dev.raccoonforge.game." + tail;
}

bool validGameVersion(std::string_view version) {
    // Windows хранит части версии программы в 16 битах: 20241201 показалось бы как 20081.
    const std::optional<Version> parsed = parseVersion(version);
    return parsed && parsed->major <= kMaxGameVersionPart && parsed->minor <= kMaxGameVersionPart &&
           parsed->patch <= kMaxGameVersionPart;
}

bool validAppId(std::string_view appId) noexcept {
    if (appId.size() > 200) {
        return false;
    }
    int parts = 0;
    std::size_t start = 0;
    while (start <= appId.size()) {
        const std::size_t dot = appId.find('.', start);
        const std::string_view part =
            appId.substr(start, dot == std::string_view::npos ? std::string_view::npos : dot - start);
        if (part.empty()) {
            return false;
        }
        const char first = part[0];
        if (!((first >= 'a' && first <= 'z') || (first >= 'A' && first <= 'Z'))) {
            return false;
        }
        for (const char c : part) {
            if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_')) {
                return false;
            }
        }
        ++parts;
        if (dot == std::string_view::npos) {
            break;
        }
        start = dot + 1;
    }
    return parts >= 2;
}

std::string ProjectDef::appId() const {
    return build.appId.empty() ? defaultAppId(id) : build.appId;
}

ProjectPaths::ProjectPaths(std::string root) : m_root(std::move(root)) {
    if (!m_root.empty() && m_root.back() != '/' && m_root.back() != '\\') {
        m_root += '/';
    }
}

ProjectPaths ProjectPaths::fromProjectFile(std::string_view projectFile) {
    const std::size_t slash = projectFile.find_last_of("/\\");
    if (slash == std::string_view::npos) {
        return ProjectPaths{};
    }
    return ProjectPaths{std::string(projectFile.substr(0, slash + 1))};
}

std::string ProjectPaths::resolve(std::string_view relative) const {
    std::string path = m_root;
    path += relative;
    return path;
}

std::string ProjectPaths::map(std::string_view file) const {
    std::string relative = "data/maps/";
    relative += file;
    return resolve(relative);
}

std::string ProjectPaths::strings(std::string_view language) const {
    std::string relative = "data/strings/";
    relative += language;
    relative += ".json";
    return resolve(relative);
}

std::string ProjectPaths::characterImage(std::string_view sheet) const {
    std::string relative = "assets/characters/";
    relative += sheet;
    relative += ".png";
    return resolve(relative);
}

std::string ProjectPaths::characterMeta(std::string_view sheet) const {
    std::string relative = "assets/characters/";
    relative += sheet;
    relative += ".meta.json";
    return resolve(relative);
}

bool readDataFile(const std::string& path, std::vector<std::uint8_t>& bytes, std::string& error) {
    std::optional<std::vector<std::uint8_t>> data = core::readFile(path);
    if (!data) {
        error = core::msg("data.readFailed", "{0}: не удалось прочитать файл", path);
        return false;
    }
    bytes = std::move(*data);
    return true;
}

} // namespace rccfrg::data
