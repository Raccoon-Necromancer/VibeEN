#include <rccfrg/gameplay/project_check.hpp>

#include <rccfrg/gameplay/asset_refs.hpp>
#include <rccfrg/gameplay/controls.hpp>

#include <rccfrg/core/file.hpp>
#include <rccfrg/core/log.hpp>
#include <rccfrg/core/message.hpp>
#include <rccfrg/core/version.hpp>
#include <rccfrg/data/features.hpp>
#include <rccfrg/data/plugin.hpp>

#include <algorithm>
#include <map>
#include <memory>
#include <span>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>

namespace rccfrg::gameplay {

namespace {

std::string fileName(const std::string& path) {
    const std::size_t slash = path.find_last_of("/\\");
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

// Сбор ошибок: файл, путь до поля и сообщение (путь — отдельно от текста, решение 5 плана M7).
class Issues {
public:
    explicit Issues(std::vector<ProjectIssue>& issues) : m_issues(issues) {}

    // Ошибка разборщика или проверки: сообщение и путь до поля — как есть.
    void add(std::string file, data::DataIssue issue) {
        m_issues.push_back({std::move(file), std::move(issue.field), std::move(issue.message)});
    }
    // Ошибка в поле field файла file: «file: поле «field»: what».
    void field(const std::string& file, const std::string& field, const std::string& what) {
        add(file, data::fieldIssue(file, field, what));
    }
    // Ошибка файла целиком: «file: what».
    void file(const std::string& file, const std::string& what) { add(file, data::fieldIssue(file, {}, what)); }

private:
    std::vector<ProjectIssue>& m_issues;
};

// Разобрать файл path функцией parse(bytes, path). Нет файла: required — ошибка, иначе раздел пустой
// (target не меняется). Ошибка разбора — в issues, target — fallback (последний исправный) или пустой.
template <typename T, typename Parse>
bool section(const ProjectFiles& files, Issues& issues, const std::string& path, Parse parse, T& target,
             const T* fallback, bool required) {
    const std::optional<std::vector<std::uint8_t>> bytes = files(path);
    if (!bytes) {
        if (required) {
            issues.file(path, core::msg("check.noFile", "файла нет"));
            if (fallback != nullptr) {
                target = *fallback;
            }
        }
        return !required;
    }
    auto parsed = parse(std::span<const std::uint8_t>(*bytes), path);
    if (!parsed) {
        issues.add(path, parsed.issue());
        if (fallback != nullptr) {
            target = *fallback;
        }
        return false;
    }
    target = std::move(*parsed.value);
    return true;
}

template <typename T> const T* member(const GameData* previous, T GameData::*field) {
    return previous != nullptr ? &(previous->*field) : nullptr;
}

template <typename T> const T* dbMember(const GameData* previous, T data::Database::*field) {
    return previous != nullptr ? &(previous->database.*field) : nullptr;
}

std::string manifestPath(const std::string& id) {
    return "plugins/" + id + "/plugin.json";
}

// Манифесты плагинов списка проекта, которые разбираются и чей ID совпадает с папкой.
void loadPluginManifests(GameData& game, const ProjectFiles& files) {
    game.plugins.clear();
    for (const data::ProjectPlugin& entry : game.project.plugins) {
        const std::string path = manifestPath(entry.id);
        const std::optional<std::vector<std::uint8_t>> bytes = files(path);
        if (!bytes) {
            continue;
        }
        data::LoadResult<data::PluginDef> parsed = data::parsePlugin(*bytes, path);
        if (parsed && parsed.value->id == entry.id) {
            game.plugins[entry.id] = std::make_shared<const data::PluginDef>(std::move(*parsed.value));
        }
    }
}

std::string pluginName(const GameData& game, const std::string& id) {
    const data::PluginDef* plugin = game.plugin(id);
    if (plugin == nullptr || plugin->name.empty() || plugin->name == id) {
        return core::msg("plugin.quoted", "«{0}»", id);
    }
    return core::msg("check.pluginNamed", "«{0}» ({1})", plugin->name, id);
}

bool recordExists(const GameData& game, data::PluginRecord record, int id) {
    const data::Database& db = game.database;
    switch (record) {
    case data::PluginRecord::Actor:
        return db.actor(id) != nullptr;
    case data::PluginRecord::Item:
        return db.item(id) != nullptr;
    case data::PluginRecord::Weapon:
        return db.equipmentDef(data::ItemKind::Weapon, id) != nullptr;
    case data::PluginRecord::Armor:
        return db.equipmentDef(data::ItemKind::Armor, id) != nullptr;
    case data::PluginRecord::Accessory:
        return db.equipmentDef(data::ItemKind::Accessory, id) != nullptr;
    case data::PluginRecord::Skill:
        return db.skill(id) != nullptr;
    case data::PluginRecord::State:
        return db.state(id) != nullptr;
    case data::PluginRecord::Enemy:
        return db.enemy(id) != nullptr;
    case data::PluginRecord::Troop:
        return db.troop(id) != nullptr;
    case data::PluginRecord::CommonEvent:
        return game.commonEvents.contains(id);
    }
    return false;
}

// Значение подходит полю (data::checkPluginValue) и его запись БД или файл есть в проекте.
std::string checkPluginValueIn(const GameData& game, const ProjectFiles& files, const data::PluginField& field,
                               const data::JsonDocument& value) {
    if (std::string error = data::checkPluginValue(field, value); !error.empty()) {
        return error;
    }
    if (field.type == data::PluginValueType::Record && !recordExists(game, field.record, value.get<int>())) {
        return core::msg("check.noRecord", "записи {0} нет в разделе «{1}»", value.get<int>(),
                         data::pluginRecordKey(field.record));
    }
    if (field.type == data::PluginValueType::File && !value.get<std::string>().empty() &&
        !files(value.get<std::string>())) {
        return core::msg("check.noProjectFile", "файла {0} нет в проекте", value.get<std::string>());
    }
    return {};
}

// Путь к полю — как у разборщиков данных: "events[2].pages[0].commands[3]".
std::string childPath(const std::string& path, std::string_view key) {
    return path.empty() ? std::string(key) : path + "." + std::string(key);
}

// Команды "plugin" и "screen-filter" и материалы страниц ("material", M13e) документа с путями до них.
void findPluginCommands(const data::JsonDocument& value, const std::string& path,
                        std::vector<std::pair<std::string, const data::JsonDocument*>>& found) {
    if (value.is_object()) {
        const auto cmd = value.find("cmd");
        if (cmd != value.end() && cmd->is_string() &&
            (cmd->get<std::string>() == "plugin" || cmd->get<std::string>() == "screen-filter")) {
            found.emplace_back(path, &value);
        }
        // Материал — только у страницы события ("…pages[2]"): поле с тем же именем в аргументах команд — не он.
        const std::size_t dot = path.rfind('.');
        const std::string_view last =
            dot == std::string::npos ? std::string_view(path) : std::string_view(path).substr(dot + 1);
        if (const auto material = value.find("material");
            last.starts_with("pages[") && material != value.end() && material->is_object()) {
            found.emplace_back(childPath(path, "material"), &*material);
        }
        for (const auto& [key, member] : value.items()) {
            if (member.is_structured()) {
                findPluginCommands(member, childPath(path, key), found);
            }
        }
    } else if (value.is_array()) {
        for (std::size_t i = 0; i < value.size(); ++i) {
            if (value[i].is_structured()) {
                findPluginCommands(value[i], path + "[" + std::to_string(i) + "]", found);
            }
        }
    }
}

// Что не так со ссылкой на шейдер плагина (команда "screen-filter" или материал страницы, M13e): шейдер есть у
// включённого плагина, вид тот, параметры — из манифеста и подходят. Пусто — всё в порядке.
std::string shaderReferenceProblem(const GameData& game, const data::JsonDocument& reference, bool material) {
    const auto idIt = reference.find("shader");
    if (idIt == reference.end() || !idIt->is_string()) {
        return {}; // формат проверил разборщик
    }
    const std::string id = idIt->get<std::string>();
    const std::string owner = data::pluginOfShader(id);
    const auto& list = game.project.plugins;
    const auto entry =
        std::find_if(list.begin(), list.end(), [&](const data::ProjectPlugin& p) { return p.id == owner; });
    if (owner.empty() || entry == list.end()) {
        return owner.empty()
                   ? core::msg("check.shaderNoPlugin", "шейдер \"{0}\" не объявляет ни один плагин проекта", id)
                   : core::msg("check.commandPluginNotListed", "плагина «{0}» нет в списке плагинов проекта", owner);
    }
    if (!entry->enabled) {
        return core::msg("check.pluginDisabled", "плагин {0} выключен", pluginName(game, owner));
    }
    const data::PluginDef* plugin = game.plugin(owner);
    if (plugin == nullptr) {
        return {}; // манифеста нет — ошибка у списка плагинов
    }
    const data::PluginShaderDef* def = plugin->shader(id);
    if (def == nullptr) {
        return core::msg("check.shaderMissing", "шейдера \"{0}\" нет в манифесте плагина {1}", id,
                         pluginName(game, owner));
    }
    if ((def->kind == data::PluginShaderKind::Material) != material) {
        return material ? core::msg("check.shaderNotMaterial", "шейдер \"{0}\" — не материал", id)
                        : core::msg("check.shaderNotFilter", "шейдер \"{0}\" — не фильтр", id);
    }
    const auto paramsIt = reference.find("params");
    if (paramsIt == reference.end() || !paramsIt->is_object()) {
        return {};
    }
    for (const auto& [key, value] : paramsIt->items()) {
        const data::PluginField* field = def->param(key);
        if (field == nullptr) {
            return core::msg("check.shaderParamMissing", "параметра «{0}» нет у шейдера \"{1}\"", key, id);
        }
        if (std::string error = data::checkPluginValue(*field, value); !error.empty()) {
            return core::msg("plugin.paramError", "параметр {0}: {1}", core::msg("plugin.quoted", "«{0}»", key), error);
        }
    }
    return {};
}

// Что не так с командой "plugin"; пусто — всё в порядке.
std::string pluginCommandProblem(const GameData& game, const ProjectFiles& files, const data::JsonDocument& command) {
    const auto idIt = command.find("id");
    if (idIt == command.end() || !idIt->is_string()) {
        return {}; // формат команды проверил разборщик
    }
    const std::string id = idIt->get<std::string>();
    const std::string owner = data::pluginOfCommand(id);
    const auto& list = game.project.plugins;
    const auto entry =
        std::find_if(list.begin(), list.end(), [&](const data::ProjectPlugin& p) { return p.id == owner; });
    if (owner.empty() || entry == list.end()) {
        // Плагин манифеста версии 1 регистрирует команды с любыми ID: такую команду не проверить.
        const bool legacy = std::any_of(list.begin(), list.end(), [&](const data::ProjectPlugin& p) {
            const data::PluginDef* def = game.plugin(p.id);
            return p.enabled && def != nullptr && def->manifestVersion < 2;
        });
        if (legacy) {
            return {};
        }
        return owner.empty()
                   ? core::msg("check.commandNoPlugin", "команду \"{0}\" не объявляет ни один плагин проекта", id)
                   : core::msg("check.commandPluginNotListed", "плагина «{0}» нет в списке плагинов проекта", owner);
    }
    if (!entry->enabled) {
        return core::msg("check.pluginDisabled", "плагин {0} выключен", pluginName(game, owner));
    }
    const data::PluginDef* plugin = game.plugin(owner);
    if (plugin == nullptr) {
        return {}; // манифеста нет — ошибка у списка плагинов
    }
    const data::PluginCommandDef* def = plugin->command(id);
    if (def == nullptr) {
        return {}; // команда не описана в манифесте — аргументы не проверить (в редакторе — форма JSON)
    }
    const auto argsIt = command.find("args");
    if (argsIt == command.end() || argsIt->is_null()) {
        return {};
    }
    if (std::string error = data::checkPluginArgs(*def, *argsIt); !error.empty()) {
        return error;
    }
    for (const auto& [key, value] : argsIt->items()) {
        if (std::string error = checkPluginValueIn(game, files, *def->arg(key), value); !error.empty()) {
            return core::msg("plugin.argError", "аргумент {0}: {1}",
                             core::msg("plugin.quoted", "«{0}»", def->arg(key)->title()), error);
        }
    }
    return {};
}

// Обойти команды списка и вложенных веток (выбор, условие, цикл, ветви боя).
template <class Visit> void forEachCommand(const data::CommandList& list, const Visit& visit) {
    for (const data::EventCommand& command : list) {
        visit(command);
        std::visit(
            [&](const auto& cmd) {
                using T = std::decay_t<decltype(cmd)>;
                if constexpr (std::is_same_v<T, data::ChoiceCommand>) {
                    for (const data::CommandList& branch : cmd.branches) {
                        forEachCommand(branch, visit);
                    }
                } else if constexpr (std::is_same_v<T, data::IfCommand>) {
                    forEachCommand(cmd.thenBranch, visit);
                    forEachCommand(cmd.elseBranch, visit);
                } else if constexpr (std::is_same_v<T, data::LoopCommand>) {
                    forEachCommand(cmd.body, visit);
                } else if constexpr (std::is_same_v<T, data::BattleCommand>) {
                    forEachCommand(cmd.win, visit);
                    forEachCommand(cmd.escape, visit);
                    forEachCommand(cmd.lose, visit);
                }
            },
            command.body);
    }
}

// Команды call-common ссылаются на существующие общие события (в игре такая команда только пишет
// предупреждение в лог и пропускается — проверка показывает её раньше).
void checkCommonCalls(const data::CommandList& list, const GameData& game, const std::string& file,
                      const std::string& where, Issues& issues) {
    forEachCommand(list, [&](const data::EventCommand& command) {
        if (const auto* call = std::get_if<data::CallCommonCommand>(&command.body);
            call != nullptr && !game.commonEvents.contains(call->id)) {
            issues.file(file, core::msg("check.callCommon",
                                        "{0}: команда call-common — общего события {1} нет в "
                                        "data/common-events",
                                        where, call->id));
        }
    });
}

// Тайлмапы (M11a): список data/tilemaps/index.json и файл каждого. Проект старого формата (есть
// data/database/tilesets.json) — одна ошибка: «откройте его в редакторе».
void loadTilemaps(GameData& game, const ProjectFiles& files, Issues& issues, const GameData* previous) {
    const std::string legacy = "data/database/tilesets.json";
    if (files(legacy)) {
        issues.file(legacy, data::legacyProjectMessage());
        return;
    }
    data::TilemapIndex index;
    const data::TilemapIndex* fallbackIndex = nullptr;
    data::TilemapIndex previousIndex;
    if (previous != nullptr) {
        for (const data::TilemapDef& tilemap : previous->tilemaps.tilemaps) {
            previousIndex.tilemaps.push_back(tilemap.id);
        }
        fallbackIndex = &previousIndex;
    }
    section(files, issues, "data/tilemaps/index.json", data::parseTilemapIndex, index, fallbackIndex, true);
    for (const std::string& id : index.tilemaps) {
        const std::string path = "data/tilemaps/" + id + ".json";
        const data::TilemapDef* fallback = previous != nullptr ? previous->tilemaps.find(id) : nullptr;
        data::TilemapDef tilemap;
        if (!section(files, issues, path, data::parseTilemap, tilemap, fallback, true)) {
            if (fallback != nullptr) {
                game.tilemaps.tilemaps.push_back(*fallback);
            }
            continue;
        }
        if (tilemap.id != id) {
            issues.field(path, "id",
                         core::msg("check.tilemapId", "\"{0}\", а в списке тайлмапов — \"{1}\"", tilemap.id, id));
            continue;
        }
        game.tilemaps.tilemaps.push_back(std::move(tilemap));
    }
}

// Ширина и высота PNG по заголовку (IHDR); nullopt — не PNG.
std::optional<std::pair<int, int>> pngSize(const std::vector<std::uint8_t>& bytes) {
    constexpr std::uint8_t kSignature[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n'};
    if (bytes.size() < 24 || !std::equal(std::begin(kSignature), std::end(kSignature), bytes.begin()) ||
        std::string_view(reinterpret_cast<const char*>(&bytes[12]), 4) != "IHDR") {
        return std::nullopt;
    }
    const auto be32 = [&bytes](std::size_t at) {
        return static_cast<int>(
            (static_cast<std::uint32_t>(bytes[at]) << 24U) | (static_cast<std::uint32_t>(bytes[at + 1]) << 16U) |
            (static_cast<std::uint32_t>(bytes[at + 2]) << 8U) | static_cast<std::uint32_t>(bytes[at + 3]));
    };
    return std::pair{be32(16), be32(20)};
}

// Ячейки мастер-файлов тайлмапов — внутри изображений (сетка 48×48 с полем и промежутком).
void checkTilemapImages(const GameData& game, const ProjectFiles& files, Issues& issues) {
    for (const data::TilemapDef& tilemap : game.tilemaps.tilemaps) {
        const std::string path = "data/tilemaps/" + tilemap.id + ".json";
        std::vector<std::pair<int, int>> grids; // столбцов и строк сетки; -1 — изображение не прочитано
        for (std::size_t i = 0; i < tilemap.images.size(); ++i) {
            const data::MasterImage& image = tilemap.images[i];
            const std::optional<std::vector<std::uint8_t>> bytes = files(image.path);
            const std::optional<std::pair<int, int>> size = bytes ? pngSize(*bytes) : std::nullopt;
            if (!size) {
                grids.emplace_back(-1, -1); // нет файла — ошибку покажет проверка ссылок на ресурсы
                continue;
            }
            grids.emplace_back(data::masterColumns(image, size->first), data::masterRows(image, size->second));
            if (grids.back().first == 0 || grids.back().second == 0) {
                issues.field(path, "images[" + std::to_string(i) + "]",
                             core::msg("check.masterTooSmall", "{0}: в изображении {1}×{2} нет ни одной ячейки {3}×{3}",
                                       image.path, size->first, size->second, data::kTileSize));
            }
        }
        const auto outside = [&](const data::ImageCell& cell) {
            const auto image = static_cast<std::size_t>(cell.image);
            return image < grids.size() && grids[image].first >= 0 &&
                   (cell.column >= grids[image].first || cell.row >= grids[image].second);
        };
        const auto report = [&](const std::string& field, const data::ImageCell& cell) {
            const data::MasterImage& image = tilemap.images[static_cast<std::size_t>(cell.image)];
            const std::pair<int, int>& grid = grids[static_cast<std::size_t>(cell.image)];
            issues.field(path, field,
                         core::msg("check.masterCell", "ячейки ({0}, {1}) нет в {2}: в нём {3}×{4} ячеек", cell.column,
                                   cell.row, image.path, grid.first, grid.second));
        };
        for (std::size_t t = 0; t < tilemap.tilesets.size(); ++t) {
            const data::TilesetDef& tileset = tilemap.tilesets[t];
            for (const data::PaletteCell& cell : tileset.cells) {
                if (cell.filled && outside(cell.src)) {
                    report("tilesets[" + std::to_string(t) + "]", cell.src);
                    break;
                }
            }
        }
        for (std::size_t a = 0; a < tilemap.autotiles.size(); ++a) {
            const data::AutotileDef& autotile = tilemap.autotiles[a];
            const data::ImageCell last =
                autotile.blockCell(autotile.frames - 1, data::kAutotileBlockColumns - 1, data::kAutotileBlockRows - 1);
            if (outside(last)) {
                report("autotiles.items[" + std::to_string(a) + "]", last);
            }
        }
        for (std::size_t a = 0; a < tilemap.anitiles.size(); ++a) {
            for (const data::ImageCell& frame : tilemap.anitiles[a].frames) {
                if (outside(frame)) {
                    report("anitiles.items[" + std::to_string(a) + "].frames", frame);
                    break;
                }
            }
        }
        for (const data::PaletteCell& cell : tilemap.shadowtilePalette.cells) {
            if (cell.filled && outside(cell.src)) {
                report("shadowtiles", cell.src);
                break;
            }
        }
    }
}

} // namespace

ProjectFiles diskFiles(const data::ProjectPaths& paths) {
    return [paths](const std::string& path) -> std::optional<std::vector<std::uint8_t>> {
        const std::string full = paths.resolve(path);
        if (!core::fileExists(full)) {
            return std::nullopt;
        }
        return core::readFile(full);
    };
}

ProjectFiles prefetchedFiles(const std::string& projectFile) {
    const data::ProjectPaths paths = data::ProjectPaths::fromProjectFile(projectFile);
    // Обещание на каждый файл; взятое — забывается (второе обращение читает диск).
    using Reads = std::map<std::string, core::Future<core::Bytes>, std::less<>>;
    auto reads = std::make_shared<Reads>();
    const auto prefetch = [&paths, &reads](const std::string& relative) {
        reads->emplace(relative, core::readFileAsync(paths.resolve(relative)));
    };
    prefetch(fileName(projectFile));
    for (const char* folder : {"data/strings/", "data/tilemaps/", "data/database/", "data/common-events/"}) {
        for (const std::string& file : core::listFiles(paths.resolve(folder))) {
            if (file.ends_with(".json") && file.find('/') == std::string::npos) {
                prefetch(folder + file);
            }
        }
    }
    prefetch("data/maps/index.json");
    return [reads, disk = diskFiles(paths)](const std::string& path) -> std::optional<std::vector<std::uint8_t>> {
        const auto it = reads->find(path);
        if (it == reads->end()) {
            return disk(path);
        }
        core::Future<core::Bytes> read = std::move(it->second);
        reads->erase(it);
        read.wait();
        if (read.failed()) {
            return std::nullopt; // файла нет — как у diskFiles
        }
        return read.take();
    };
}

ProjectData loadProjectData(const std::string& projectFile, const ProjectFiles& files, const GameData* previous) {
    ProjectData result;
    GameData& game = result.game;
    Issues issues(result.issues);
    game.paths = data::ProjectPaths::fromProjectFile(projectFile);
    const std::string projectName = fileName(projectFile);

    section(files, issues, projectName, data::parseProject, game.project, member(previous, &GameData::project), true);
    section(files, issues, "data/strings/" + game.project.language + ".json", data::parseStrings, game.strings,
            member(previous, &GameData::strings), true);
    loadTilemaps(game, files, issues, previous);

    // База данных — по разделам, в том же порядке, что loadDatabase: враги и группы — последними
    // (в них имена переключателей и ссылки на персонажей, предметы и состояния).
    data::Database& db = game.database;
    db.system.battle.params = data::defaultFormulaParams(); // system.json может не быть
    data::DatabaseSources sources;
    for (std::string* source : {&sources.actors, &sources.classes, &sources.items, &sources.weapons, &sources.armors,
                                &sources.accessories, &sources.sets, &sources.system, &sources.skills, &sources.enemies,
                                &sources.troops, &sources.states, &sources.animations, &sources.particles}) {
        *source = "data/database/" + *source;
    }
    const auto withDatabase = [&db](auto parse) {
        return [&db, parse](std::span<const std::uint8_t> bytes, std::string_view sourceName) {
            return parse(bytes, sourceName, &db);
        };
    };
    bool databaseParsed = true;
    databaseParsed &= section(files, issues, "data/database/names.json", data::parseNames, db.names,
                              dbMember(previous, &data::Database::names), false);
    databaseParsed &= section(files, issues, sources.classes, data::parseClasses, db.classes,
                              dbMember(previous, &data::Database::classes), false);
    databaseParsed &= section(files, issues, sources.actors, data::parseActors, db.actors,
                              dbMember(previous, &data::Database::actors), false);
    databaseParsed &= section(files, issues, sources.items, data::parseItems, db.items,
                              dbMember(previous, &data::Database::items), false);
    databaseParsed &= section(files, issues, sources.weapons, data::parseWeapons, db.weapons,
                              dbMember(previous, &data::Database::weapons), false);
    databaseParsed &= section(files, issues, sources.armors, data::parseArmors, db.armors,
                              dbMember(previous, &data::Database::armors), false);
    databaseParsed &= section(files, issues, sources.accessories, data::parseAccessories, db.accessories,
                              dbMember(previous, &data::Database::accessories), false);
    databaseParsed &= section(files, issues, sources.sets, data::parseSets, db.sets,
                              dbMember(previous, &data::Database::sets), false);
    // Снаряжение до M5d — один файл: его разделили на три вида (решение 2 плана M5d).
    if (files("data/database/equipment.json")) {
        issues.file("data/database/equipment.json",
                    core::msg("check.equipmentSplit",
                              "снаряжение разделено на weapons.json, armors.json и accessories.json (свои ID у "
                              "каждого вида; ссылки — \"weapon\", \"armor\", \"accessory\" вместо \"equipment\"); "
                              "редактор переводит проект сам: «Проект → Перевести снаряжение по видам…» или "
                              "rccfrg-editor --migrate"));
    }
    databaseParsed &= section(files, issues, sources.skills, data::parseSkills, db.skills,
                              dbMember(previous, &data::Database::skills), false);
    databaseParsed &= section(files, issues, sources.states, data::parseStates, db.states,
                              dbMember(previous, &data::Database::states), false);
    databaseParsed &= section(files, issues, sources.animations, data::parseAnimations, db.animations,
                              dbMember(previous, &data::Database::animations), false);
    databaseParsed &= section(files, issues, sources.particles, data::parseParticles, db.particles,
                              dbMember(previous, &data::Database::particles), false);
    databaseParsed &= section(files, issues, sources.system, data::parseSystem, db.system,
                              dbMember(previous, &data::Database::system), false);
    databaseParsed &= section(files, issues, sources.enemies, withDatabase(data::parseEnemies), db.enemies,
                              dbMember(previous, &data::Database::enemies), false);
    databaseParsed &= section(files, issues, sources.troops, withDatabase(data::parseTroops), db.troops,
                              dbMember(previous, &data::Database::troops), false);
    // Ссылки между разделами — когда все разделы разобрались: иначе ошибка раздела потянула бы за
    // собой ошибки ссылок на него.
    if (databaseParsed) {
        if (data::DataIssue problem = data::validateDatabase(db, sources); !problem.empty()) {
            std::string file = problem.file;
            issues.add(std::move(file), std::move(problem));
        }
    }

    const bool indexParsed = section(files, issues, "data/maps/index.json", data::parseMapIndex, game.maps,
                                     member(previous, &GameData::maps), true);

    const std::string commonIndex = "data/common-events/index.json";
    std::vector<int> commonIds;
    section(files, issues, commonIndex, data::parseCommonEventIndex, commonIds,
            static_cast<const std::vector<int>*>(nullptr), false);
    for (const int id : commonIds) {
        const std::string path = "data/common-events/" + std::to_string(id) + ".json";
        const auto parse = [&db](std::span<const std::uint8_t> bytes, std::string_view source) {
            return data::parseCommonEvent(bytes, source, &db);
        };
        data::CommonEventDef event;
        const data::CommonEventDef* fallback = nullptr;
        if (previous != nullptr) {
            if (const auto it = previous->commonEvents.find(id); it != previous->commonEvents.end()) {
                fallback = &it->second;
            }
        }
        if (!section(files, issues, path, parse, event, fallback, true)) {
            if (fallback != nullptr) {
                game.commonEvents.emplace(id, *fallback);
            }
            continue;
        }
        if (event.id != id) {
            issues.field(path, "id",
                         core::msg("check.commonEventId", "{0}, а в списке общих событий — {1}", event.id, id));
            continue;
        }
        game.commonEvents.emplace(id, std::move(event));
    }

    // Эффект предмета «вызвать общее событие» ссылается на существующее событие.
    for (std::size_t i = 0; i < db.items.size(); ++i) {
        const data::ItemDef& item = db.items[i];
        for (std::size_t e = 0; e < item.effects.size(); ++e) {
            const data::ItemEffect& effect = item.effects[e];
            if (effect.type == data::EffectType::CommonEvent && !game.commonEvents.contains(effect.commonEvent)) {
                issues.field(sources.items, "items[" + std::to_string(i) + "].effects[" + std::to_string(e) + "].id",
                             noCommonEvent(effect.commonEvent));
                break;
            }
        }
    }

    // То же у навыков; команды call-common общих событий и боевых страниц групп.
    for (std::size_t i = 0; i < db.skills.size(); ++i) {
        const data::SkillDef& skill = db.skills[i];
        for (std::size_t e = 0; e < skill.effects.size(); ++e) {
            const data::ItemEffect& effect = skill.effects[e];
            if (effect.type == data::EffectType::CommonEvent && !game.commonEvents.contains(effect.commonEvent)) {
                issues.field(sources.skills, "skills[" + std::to_string(i) + "].effects[" + std::to_string(e) + "].id",
                             noCommonEvent(effect.commonEvent));
                break;
            }
        }
    }
    for (const auto& [id, event] : game.commonEvents) {
        checkCommonCalls(event.commands, game, "data/common-events/" + std::to_string(id) + ".json",
                         core::msg("check.whereCommands", "команды"), issues);
    }
    for (const data::TroopDef& troop : db.troops) {
        for (std::size_t p = 0; p < troop.pages.size(); ++p) {
            checkCommonCalls(troop.pages[p].commands, game, sources.troops,
                             core::msg("check.whereTroopPage", "группа {0}, страница {1}", troop.id, p + 1), issues);
        }
    }

    loadPluginManifests(game, files);

    if (indexParsed && game.maps.find(game.project.startMap) == nullptr) {
        issues.field(projectName, "start.map",
                     core::msg("check.noStartMap", "карты \"{0}\" нет в data/maps/index.json", game.project.startMap));
    }
    return result;
}

void checkMaps(const GameData& game, const ProjectFiles& files, std::vector<ProjectIssue>& list) {
    Issues issues(list);
    for (const data::MapIndexEntry& entry : game.maps.maps) {
        const std::string path = "data/maps/" + entry.file;
        const std::optional<std::vector<std::uint8_t>> bytes = files(path);
        if (!bytes) {
            issues.file(path, core::msg("check.noMapFile", "файла нет (карта \"{0}\" в дереве карт)", entry.id));
            continue;
        }
        const data::LoadResult<data::MapDef> map = data::parseMap(*bytes, path, &game.database);
        if (!map) {
            issues.add(path, map.issue());
            continue;
        }
        if (map.value->id != entry.id) {
            issues.field(path, "id", mapIdMismatch(map.value->id, entry.id));
            continue;
        }
        if (std::string error = data::validateMapTiles(*map.value, game.tilemaps); !error.empty()) {
            issues.file(path, error);
            continue;
        }
        for (const data::MapEventDef& event : map.value->events) {
            for (std::size_t p = 0; p < event.pages.size(); ++p) {
                checkCommonCalls(event.pages[p].commands, game, path,
                                 core::msg("check.whereEventPage", "событие {0}, страница {1}", event.id, p + 1),
                                 issues);
            }
        }
    }
}

void checkPlugins(GameData& game, const std::string& projectFile, const ProjectFiles& files,
                  std::vector<ProjectIssue>& list) {
    Issues issues(list);
    const std::string projectName = fileName(projectFile);
    loadPluginManifests(game, files);
    const std::vector<data::ProjectPlugin>& plugins = game.project.plugins;
    const data::PluginManifests manifests = [&game](std::string_view id) { return game.plugin(id); };
    for (std::size_t i = 0; i < plugins.size(); ++i) {
        const data::ProjectPlugin& entry = plugins[i];
        const std::string at = "plugins[" + std::to_string(i) + "]";
        const std::string path = manifestPath(entry.id);
        const data::PluginDef* plugin = game.plugin(entry.id);
        if (plugin == nullptr) {
            const std::optional<std::vector<std::uint8_t>> bytes = files(path);
            if (!bytes) {
                if (entry.enabled) {
                    issues.field(projectName, at,
                                 core::msg("check.noPlugin", "плагина «{0}» нет: нет файла {1}", entry.id, path));
                }
                continue;
            }
            data::LoadResult<data::PluginDef> parsed = data::parsePlugin(*bytes, path);
            if (!parsed) {
                issues.add(path, parsed.issue());
            } else {
                issues.field(
                    path, "id",
                    core::msg("check.pluginFolder", "\"{0}\", а папка плагина — \"{1}\"", parsed.value->id, entry.id));
            }
            continue;
        }
        if (!entry.enabled) {
            continue;
        }
        if (!plugin->tooNew() && !files("plugins/" + entry.id + "/" + plugin->main)) {
            issues.field(path, "main",
                         core::msg("check.noPluginMain", "файла plugins/{0}/{1} нет", entry.id, plugin->main));
            continue;
        }
        if (const data::PluginListProblem problem =
                data::pluginListProblem(plugins, i, manifests, core::versionString());
            problem.kind != data::PluginProblem::None) {
            issues.field(
                projectName, at,
                core::msg("check.pluginProblem", "плагин {0}: {1}", pluginName(game, entry.id), problem.message));
            continue;
        }
        // Значения параметров: формат (resolvePluginParams), записи БД и файлы.
        const data::JsonDocument values = data::JsonDocument::parse(entry.paramsJson, nullptr, false);
        std::vector<std::string> errors;
        (void)data::resolvePluginParams(*plugin, values, &errors);
        if (errors.empty() && values.is_object()) {
            for (const auto& [key, value] : values.items()) {
                if (std::string error = checkPluginValueIn(game, files, *plugin->param(key), value); !error.empty()) {
                    errors.push_back(core::msg("plugin.paramError", "параметр {0}: {1}",
                                               core::msg("plugin.quoted", "«{0}»", key), error));
                    break;
                }
            }
        }
        if (!errors.empty()) {
            issues.field(
                projectName, at + ".params",
                core::msg("check.pluginProblem", "плагин {0}: {1}", pluginName(game, entry.id), errors.front()));
        }
    }

    // Команды "plugin": карты, общие события, страницы групп врагов — первая ошибка в файле.
    std::vector<std::string> paths;
    paths.reserve(game.maps.maps.size());
    for (const data::MapIndexEntry& entry : game.maps.maps) {
        paths.push_back("data/maps/" + entry.file);
    }
    for (const auto& [id, event] : game.commonEvents) {
        paths.push_back("data/common-events/" + std::to_string(id) + ".json");
    }
    paths.emplace_back("data/database/troops.json");
    for (const std::string& path : paths) {
        const std::optional<std::vector<std::uint8_t>> bytes = files(path);
        if (!bytes) {
            continue;
        }
        // Без строки "plugin" в тексте (и без \u-экранирования, которым её можно записать) команд плагинов в
        // файле нет — он не разбирается: раньше каждая карта разбиралась здесь заново (M7b).
        const std::string_view text(reinterpret_cast<const char*>(bytes->data()), bytes->size());
        if (text.find("\"plugin\"") == std::string_view::npos &&
            text.find("\"screen-filter\"") == std::string_view::npos &&
            text.find("\"material\"") == std::string_view::npos && text.find("\\u") == std::string_view::npos) {
            continue;
        }
        std::string error;
        const std::optional<data::JsonDocument> document = data::parseJsonDocument(*bytes, error);
        if (!document) {
            continue; // ошибку JSON уже показал разборщик файла
        }
        std::vector<std::pair<std::string, const data::JsonDocument*>> found;
        findPluginCommands(*document, {}, found);
        for (const auto& [commandPath, command] : found) {
            const auto cmd = command->find("cmd");
            const bool pluginCommand = cmd != command->end() && cmd->is_string() && cmd->get<std::string>() == "plugin";
            if (!pluginCommand) {
                // Фильтр экрана или материал страницы (M13e).
                const bool material = cmd == command->end();
                if (std::string problem = shaderReferenceProblem(game, *command, material); !problem.empty()) {
                    issues.field(path, commandPath,
                                 material ? core::msg("check.material", "материал: {0}", problem)
                                          : core::msg("check.screenFilter", "фильтр экрана: {0}", problem));
                    break;
                }
                continue;
            }
            if (std::string problem = pluginCommandProblem(game, files, *command); !problem.empty()) {
                issues.field(path, commandPath,
                             core::msg("check.pluginCommand", "команда плагина «{0}»: {1}",
                                       command->value("id", std::string()), problem));
                break;
            }
        }
    }
}

namespace {

// Где выключенное используется в документе событий (карта, общее событие, группы врагов): команды выключенных
// возможностей; у страниц — частицы, свет, материал и источник звука; у «Звука» — позиция; у карты (верхний уровень) —
// погода, параллакс, освещение, акустика и встречи. Предупреждение — у каждого места.
class FeatureUses {
public:
    FeatureUses(const data::Features& features, Issues& warnings) : m_features(features), m_warnings(warnings) {}

    void map(const data::JsonDocument& document, const std::string& file) {
        if (!document.is_object()) {
            return;
        }
        const auto has = [&](std::string_view key) {
            const auto it = document.find(key);
            return it != document.end() ? &*it : nullptr;
        };
        if (const data::JsonDocument* weather = has("weather");
            weather != nullptr && weather->is_object() && weather->value("kind", std::string("none")) != "none") {
            use(file, "weather", "weather");
        }
        if (const data::JsonDocument* parallax = has("parallax");
            parallax != nullptr && parallax->is_array() && !parallax->empty()) {
            use(file, "parallax", "parallax");
        }
        if (const data::JsonDocument* lighting = has("lighting");
            lighting != nullptr && lighting->is_object() && lighting->value("mode", std::string("none")) != "none") {
            use(file, "lighting", "lighting");
        }
        if (const data::JsonDocument* acoustics = has("acoustics");
            acoustics != nullptr && acoustics->is_object() && !acoustics->value("preset", std::string()).empty()) {
            use(file, "acoustics", "soundEffects"); // акустика (M15c)
        }
        if (const data::JsonDocument* encounters = has("encounters");
            encounters != nullptr && encounters->is_object()) {
            const auto troops = encounters->find("troops");
            if (troops != encounters->end() && troops->is_array() && !troops->empty()) {
                use(file, "encounters", "encounters");
            }
        }
        events(document, {}, file);
    }

    void events(const data::JsonDocument& value, const std::string& path, const std::string& file) {
        if (value.is_object()) {
            if (const auto cmd = value.find("cmd"); cmd != value.end() && cmd->is_string()) {
                if (const data::FeatureInfo* feature = data::commandFeature(cmd->get<std::string>())) {
                    use(file, path, feature->id, cmd->get<std::string>());
                }
            }
            // Поля страницы события ("…pages[2]"): с тем же именем в аргументах команд — не они.
            const std::size_t dot = path.rfind('.');
            const std::string_view last =
                dot == std::string::npos ? std::string_view(path) : std::string_view(path).substr(dot + 1);
            if (last.starts_with("pages[")) {
                if (const auto particles = value.find("particles");
                    particles != value.end() && particles->is_number_integer() && particles->get<int>() != 0) {
                    use(file, childPath(path, "particles"), "particles");
                }
                if (const auto light = value.find("light"); light != value.end() && light->is_object()) {
                    use(file, childPath(path, "light"), "lighting");
                }
                if (const auto material = value.find("material"); material != value.end() && material->is_object()) {
                    use(file, childPath(path, "material"), "pluginShaders");
                }
                if (const auto sound = value.find("sound"); sound != value.end() && sound->is_object()) {
                    use(file, childPath(path, "sound"), "positionalSound"); // источник звука (M15b)
                }
            }
            // «Звук» с позицией (M15b): без позиционного звука играет без неё.
            if (const auto cmd = value.find("cmd");
                cmd != value.end() && cmd->is_string() && *cmd == "play-sound" && value.contains("target")) {
                use(file, childPath(path, "target"), "positionalSound");
            }
            for (const auto& [key, member] : value.items()) {
                if (member.is_structured()) {
                    events(member, childPath(path, key), file);
                }
            }
        } else if (value.is_array()) {
            for (std::size_t i = 0; i < value.size(); ++i) {
                if (value[i].is_structured()) {
                    events(value[i], path + "[" + std::to_string(i) + "]", file);
                }
            }
        }
    }

private:
    // Место path файла file использует возможность id (command — команда события, пусто — поле).
    void use(const std::string& file, const std::string& path, std::string_view id, const std::string& command = {}) {
        const data::FeatureInfo* feature = data::findFeature(id);
        if (feature == nullptr || data::featureEnabled(m_features, *feature)) {
            return;
        }
        // Свой выключатель включён — выключена та, без которой она не работает (встречи без боя): её и называем.
        const data::FeatureInfo* off =
            data::featureFlag(m_features, *feature) ? data::findFeature(feature->needs) : feature;
        const std::string title = data::featureTitle(*off);
        const std::string area = data::featureAreaTitle(off->area);
        m_warnings.field(
            file, path,
            command.empty() ? core::msg("check.featureField",
                                        "использует выключенную возможность «{0}» ({1} → Возможности)", title, area)
                            : core::msg("check.featureCommand",
                                        "команда \"{0}\" пропускается: выключена возможность «{1}» ({2} → Возможности)",
                                        command, title, area));
    }

    const data::Features& m_features;
    Issues& m_warnings;
};

} // namespace

void checkControls(const GameData& game, const std::string& projectFile, std::vector<ProjectIssue>& list,
                   std::vector<ProjectIssue>& warnings) {
    const std::string projectName = fileName(projectFile);
    Issues errors(list);
    Issues notes(warnings);
    std::vector<std::string> tooMany;
    const std::vector<GameAction> actions = gameActions(game, &tooMany);
    for (const std::string& message : tooMany) {
        errors.field(projectName, "plugins", message);
    }
    // Клавиши и кнопки по умолчанию действий плагинов.
    for (const std::string& pluginId : game.project.enabledPlugins()) {
        const data::PluginDef* plugin = game.plugin(pluginId);
        if (plugin == nullptr || plugin->tooNew()) {
            continue;
        }
        const std::string manifest = "plugins/" + pluginId + "/plugin.json";
        for (std::size_t i = 0; i < plugin->actions.size(); ++i) {
            const data::PluginActionDef& def = plugin->actions[i];
            const std::string at = "actions[" + std::to_string(i) + "]";
            for (const std::string& name : def.keys) {
                const SDL_Scancode key = input::keyFromName(name);
                if (key == SDL_SCANCODE_UNKNOWN || input::systemKey(key)) {
                    errors.field(manifest, at + ".keys",
                                 key == SDL_SCANCODE_UNKNOWN
                                     ? core::msg("controls.unknownKey", "клавиши \"{0}\" нет", name)
                                     : core::msg("controls.systemKey",
                                                 "клавиша \"{0}\" — системная, её не переназначить", name));
                }
            }
            if (!def.button.empty()) {
                const input::PadButton button = input::buttonFromName(def.button);
                if (button == input::kNoButton || input::systemButton(button)) {
                    errors.field(manifest, at + ".button",
                                 button == input::kNoButton
                                     ? core::msg("controls.unknownButton", "кнопки геймпада \"{0}\" нет", def.button)
                                     : core::msg("controls.systemButton",
                                                 "кнопка \"{0}\" — системная, её не переназначить", def.button));
                }
            }
        }
    }
    // Раскладка проекта.
    const std::vector<data::ActionBinding>& layer = game.project.controls.bindings;
    std::vector<LayerProblem> problems;
    const input::Bindings bindings = projectBindings(actions, layer, &problems);
    for (const LayerProblem& problem : problems) {
        errors.field(projectName, "controls.bindings[" + std::to_string(problem.index) + "]", problem.message);
    }
    // Занятые клавиши и кнопки по умолчанию действий плагинов, если проект их действию ничего не назначил.
    for (const GameAction& action : actions) {
        if (action.plugin.empty() || std::any_of(layer.begin(), layer.end(),
                                                 [&](const data::ActionBinding& b) { return b.action == action.id; })) {
            continue;
        }
        std::vector<std::string> taken;
        for (const std::string& name : action.keys) {
            const SDL_Scancode key = input::keyFromName(name);
            const auto& keys = bindings.keys(action.index);
            if (key != SDL_SCANCODE_UNKNOWN && !input::systemKey(key) &&
                std::find(keys.begin(), keys.end(), key) == keys.end()) {
                taken.push_back(name);
            }
        }
        const input::PadButton button = action.button.empty() ? input::kNoButton : input::buttonFromName(action.button);
        if (button != input::kNoButton && !input::systemButton(button) && bindings.button(action.index) != button) {
            taken.push_back(action.button);
        }
        for (const std::string& name : taken) {
            notes.field("plugins/" + action.plugin + "/plugin.json", "actions",
                        core::msg("check.actionKeyTaken",
                                  "у действия «{0}» нет «{1}»: занято другим действием — назначьте в «Технологии → "
                                  "Управление»",
                                  action.id, name));
        }
    }
}

void checkFeatures(const GameData& game, const std::string& projectFile, const ProjectFiles& files,
                   std::vector<ProjectIssue>& warnings) {
    Issues issues(warnings);
    const std::string projectName = fileName(projectFile);
    const data::Features& features = game.project.features;
    // Незнакомые ключи "features": выключатель возможности, которой у движка нет (опечатка или движок новее).
    if (const std::optional<std::vector<std::uint8_t>> bytes = files(projectName)) {
        std::string error;
        if (const std::optional<data::JsonDocument> document = data::parseJsonDocument(*bytes, error);
            document && document->is_object()) {
            const auto object = document->find("features");
            if (object != document->end() && object->is_object()) {
                for (const auto& [key, value] : object->items()) {
                    if (data::findFeature(key) == nullptr) {
                        issues.field(projectName, "features." + key,
                                     core::msg("check.unknownFeature",
                                               "неизвестная возможность «{0}»: её выключатель не действует", key));
                    }
                }
            }
        }
    }
    if (features.allEnabled()) {
        return;
    }
    // Плагины проекта при выключенных плагинах и нужные включённым плагинам выключенные возможности.
    const std::vector<data::ProjectPlugin>& plugins = game.project.plugins;
    for (std::size_t i = 0; i < plugins.size(); ++i) {
        const data::ProjectPlugin& entry = plugins[i];
        if (!entry.enabled) {
            continue;
        }
        const std::string at = "plugins[" + std::to_string(i) + "]";
        if (!features.plugins) {
            issues.field(projectName, at,
                         core::msg("check.pluginsOff", "плагин {0} не загружается: выключена возможность «{1}»",
                                   pluginName(game, entry.id), data::featureTitle(*data::findFeature("plugins"))));
            continue;
        }
        if (const data::PluginDef* plugin = game.plugin(entry.id); plugin != nullptr && !plugin->tooNew()) {
            for (const std::string& id : data::disabledPluginFeatures(*plugin, features)) {
                issues.field(projectName, at,
                             core::msg("check.pluginFeature", "плагину {0} нужна выключенная возможность «{1}»",
                                       pluginName(game, entry.id), data::featureTitle(*data::findFeature(id))));
            }
        }
    }
    // События: карты, общие события, боевые страницы групп.
    FeatureUses uses(features, issues);
    const auto document = [&files](const std::string& path) -> std::optional<data::JsonDocument> {
        const std::optional<std::vector<std::uint8_t>> bytes = files(path);
        if (!bytes) {
            return std::nullopt;
        }
        std::string error;
        return data::parseJsonDocument(*bytes, error); // ошибку JSON уже показал разборщик файла
    };
    for (const data::MapIndexEntry& entry : game.maps.maps) {
        const std::string path = "data/maps/" + entry.file;
        if (const std::optional<data::JsonDocument> map = document(path)) {
            uses.map(*map, path);
        }
    }
    for (const auto& [id, event] : game.commonEvents) {
        const std::string path = "data/common-events/" + std::to_string(id) + ".json";
        if (const std::optional<data::JsonDocument> common = document(path)) {
            uses.events(*common, {}, path);
        }
    }
    if (const std::optional<data::JsonDocument> troops = document("data/database/troops.json")) {
        uses.events(*troops, {}, "data/database/troops.json");
    }
}

ProjectData checkProject(const std::string& projectFile, const ProjectFiles& projectFiles, const FormulaCheck& formulas,
                         const GameData* previous) {
    // Каждый файл — одно чтение на проверку: карты и разделы базы данных читают несколько проходов (раньше
    // редактор каждый раз заново переводил документ в текст, а файл с диска читался заново).
    auto cache = std::make_shared<std::map<std::string, std::optional<std::vector<std::uint8_t>>, std::less<>>>();
    const ProjectFiles files = [&projectFiles, cache](const std::string& path) {
        auto it = cache->find(path);
        if (it == cache->end()) {
            it = cache->emplace(path, projectFiles(path)).first;
        }
        return it->second;
    };
    ProjectData result = loadProjectData(projectFile, files, previous);
    checkMaps(result.game, files, result.issues);
    {
        Issues issues(result.issues);
        checkTilemapImages(result.game, files, issues);
    }
    checkPlugins(result.game, projectFile, files, result.issues);
    const std::vector<AssetRef> refs = collectAssetRefs(result.game, files, fileName(projectFile));
    checkAssetRefs(result.game, refs, result.issues);
    checkMidi(result.game, refs, result.issues, result.warnings); // M15d
    checkWav(result.game, refs, result.issues, result.warnings); // M15e
    if (formulas) {
        if (data::DataIssue error = formulas(result.game.database); !error.empty()) {
            std::string file = error.file;
            Issues(result.issues).add(std::move(file), std::move(error));
        }
    }
    checkControls(result.game, projectFile, result.issues, result.warnings);
    checkFeatures(result.game, projectFile, files, result.warnings);
    return result;
}

} // namespace rccfrg::gameplay
