#include <rccfrg/gameplay/project_check.hpp>

#include <rccfrg/gameplay/asset_refs.hpp>

#include <rccfrg/core/file.hpp>
#include <rccfrg/core/log.hpp>
#include <rccfrg/core/version.hpp>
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

constexpr std::string_view kFieldPrefix = "поле «";
constexpr std::string_view kFieldEnd = "»";

std::string fileName(const std::string& path) {
    const std::size_t slash = path.find_last_of("/\\");
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

// Сбор ошибок: файл и сообщение разборщика.
class Issues {
public:
    explicit Issues(std::vector<ProjectIssue>& issues) : m_issues(issues) {}

    void add(std::string file, std::string message) {
        ProjectIssue issue;
        issue.file = std::move(file);
        issue.field = issueField(message);
        issue.message = std::move(message);
        m_issues.push_back(std::move(issue));
    }
    // Файл — из начала сообщения («файл: …»).
    void add(std::string message) {
        const std::size_t colon = message.find(": ");
        std::string file = colon == std::string::npos ? std::string() : message.substr(0, colon);
        add(std::move(file), std::move(message));
    }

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
            issues.add(path, path + ": файла нет");
            if (fallback != nullptr) {
                target = *fallback;
            }
        }
        return !required;
    }
    auto parsed = parse(std::span<const std::uint8_t>(*bytes), path);
    if (!parsed) {
        issues.add(path, std::move(parsed.error));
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
        return "«" + id + "»";
    }
    return "«" + plugin->name + "» (" + id + ")";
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
        return "записи " + std::to_string(value.get<int>()) + " нет в разделе «" +
               std::string(data::pluginRecordKey(field.record)) + "»";
    }
    if (field.type == data::PluginValueType::File && !value.get<std::string>().empty() &&
        !files(value.get<std::string>())) {
        return "файла " + value.get<std::string>() + " нет в проекте";
    }
    return {};
}

// Путь к полю — как у разборщиков данных: "events[2].pages[0].commands[3]".
std::string childPath(const std::string& path, std::string_view key) {
    return path.empty() ? std::string(key) : path + "." + std::string(key);
}

// Команды "plugin" документа с путями до них.
void findPluginCommands(const data::JsonDocument& value, const std::string& path,
                        std::vector<std::pair<std::string, const data::JsonDocument*>>& found) {
    if (value.is_object()) {
        const auto cmd = value.find("cmd");
        if (cmd != value.end() && cmd->is_string() && cmd->get<std::string>() == "plugin") {
            found.emplace_back(path, &value);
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
        return owner.empty() ? "команду \"" + id + "\" не объявляет ни один плагин проекта"
                             : "плагина «" + owner + "» нет в списке плагинов проекта";
    }
    if (!entry->enabled) {
        return "плагин " + pluginName(game, owner) + " выключен";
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
            return "аргумент «" + def->arg(key)->title() + "»: " + error;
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
            issues.add(file, file + ": " + where + ": команда call-common — общего события " +
                                 std::to_string(call->id) + " нет в data/common-events");
        }
    });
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

std::string issueField(std::string_view message) {
    const std::size_t start = message.find(kFieldPrefix);
    if (start == std::string_view::npos) {
        return {};
    }
    const std::size_t from = start + kFieldPrefix.size();
    const std::size_t end = message.find(kFieldEnd, from);
    return end == std::string_view::npos ? std::string() : std::string(message.substr(from, end - from));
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
    section(files, issues, "data/database/tilesets.json", data::parseTilesets, game.tilesets,
            member(previous, &GameData::tilesets), true);

    // База данных — по разделам, в том же порядке, что loadDatabase: враги и группы — последними
    // (в них имена переключателей и ссылки на персонажей, предметы и состояния).
    data::Database& db = game.database;
    db.system.battle.params = data::defaultFormulaParams(); // system.json может не быть
    data::DatabaseSources sources;
    for (std::string* source : {&sources.actors, &sources.classes, &sources.items, &sources.weapons, &sources.armors,
                                &sources.accessories, &sources.sets, &sources.system, &sources.skills, &sources.enemies,
                                &sources.troops, &sources.states, &sources.animations}) {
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
        issues.add(
            "data/database/equipment.json",
            "data/database/equipment.json: снаряжение разделено на weapons.json, armors.json и accessories.json "
            "(свои ID у каждого вида; ссылки — \"weapon\", \"armor\", \"accessory\" вместо \"equipment\"); "
            "редактор переводит проект сам: «Проект → Перевести снаряжение по видам…» или rccfrg-editor --migrate");
    }
    databaseParsed &= section(files, issues, sources.skills, data::parseSkills, db.skills,
                              dbMember(previous, &data::Database::skills), false);
    databaseParsed &= section(files, issues, sources.states, data::parseStates, db.states,
                              dbMember(previous, &data::Database::states), false);
    databaseParsed &= section(files, issues, sources.animations, data::parseAnimations, db.animations,
                              dbMember(previous, &data::Database::animations), false);
    databaseParsed &= section(files, issues, sources.system, data::parseSystem, db.system,
                              dbMember(previous, &data::Database::system), false);
    databaseParsed &= section(files, issues, sources.enemies, withDatabase(data::parseEnemies), db.enemies,
                              dbMember(previous, &data::Database::enemies), false);
    databaseParsed &= section(files, issues, sources.troops, withDatabase(data::parseTroops), db.troops,
                              dbMember(previous, &data::Database::troops), false);
    // Ссылки между разделами — когда все разделы разобрались: иначе ошибка раздела потянула бы за
    // собой ошибки ссылок на него.
    if (databaseParsed) {
        if (std::string problem = data::validateDatabase(db, sources); !problem.empty()) {
            issues.add(problem);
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
            issues.add(path, path + ": поле «id»: " + std::to_string(event.id) + ", а в списке общих событий — " +
                                 std::to_string(id));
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
                issues.add(sources.items, sources.items + ": поле «items[" + std::to_string(i) + "].effects[" +
                                              std::to_string(e) + "].id»: общего события " +
                                              std::to_string(effect.commonEvent) + " нет в data/common-events");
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
                issues.add(sources.skills, sources.skills + ": поле «skills[" + std::to_string(i) + "].effects[" +
                                               std::to_string(e) + "].id»: общего события " +
                                               std::to_string(effect.commonEvent) + " нет в data/common-events");
                break;
            }
        }
    }
    for (const auto& [id, event] : game.commonEvents) {
        checkCommonCalls(event.commands, game, "data/common-events/" + std::to_string(id) + ".json", "команды", issues);
    }
    for (const data::TroopDef& troop : db.troops) {
        for (std::size_t p = 0; p < troop.pages.size(); ++p) {
            checkCommonCalls(troop.pages[p].commands, game, sources.troops,
                             "группа " + std::to_string(troop.id) + ", страница " + std::to_string(p + 1), issues);
        }
    }

    loadPluginManifests(game, files);

    if (indexParsed && game.maps.find(game.project.startMap) == nullptr) {
        issues.add(projectName, projectName + ": поле «start.map»: карты \"" + game.project.startMap +
                                    "\" нет в data/maps/index.json");
    }
    return result;
}

void checkMaps(const GameData& game, const ProjectFiles& files, std::vector<ProjectIssue>& list) {
    Issues issues(list);
    for (const data::MapIndexEntry& entry : game.maps.maps) {
        const std::string path = "data/maps/" + entry.file;
        const std::optional<std::vector<std::uint8_t>> bytes = files(path);
        if (!bytes) {
            issues.add(path, path + ": файла нет (карта \"" + entry.id + "\" в дереве карт)");
            continue;
        }
        const data::LoadResult<data::MapDef> map = data::parseMap(*bytes, path, &game.database);
        if (!map) {
            issues.add(path, map.error);
            continue;
        }
        if (map.value->id != entry.id) {
            issues.add(path, path + ": поле «id»: \"" + map.value->id + "\", а в дереве карт — \"" + entry.id + "\"");
            continue;
        }
        const data::TilesetDef* tileset = game.tilesets.find(map.value->tileset);
        if (tileset == nullptr) {
            issues.add(path, path + ": поле «tileset»: тайлсета \"" + map.value->tileset +
                                 "\" нет в data/database/tilesets.json");
            continue;
        }
        if (std::string error = data::validateMapTiles(*map.value, *tileset); !error.empty()) {
            issues.add(path, path + ": " + error);
            continue;
        }
        if (map.value->width * tileset->tileSize > (1 << 16) || map.value->height * tileset->tileSize > (1 << 16)) {
            issues.add(path, path + ": карта слишком большая");
        }
        for (const data::MapEventDef& event : map.value->events) {
            for (std::size_t p = 0; p < event.pages.size(); ++p) {
                checkCommonCalls(event.pages[p].commands, game, path,
                                 "событие " + std::to_string(event.id) + ", страница " + std::to_string(p + 1), issues);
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
        const std::string at = projectName + ": поле «plugins[" + std::to_string(i) + "]»: ";
        const std::string path = manifestPath(entry.id);
        const data::PluginDef* plugin = game.plugin(entry.id);
        if (plugin == nullptr) {
            const std::optional<std::vector<std::uint8_t>> bytes = files(path);
            if (!bytes) {
                if (entry.enabled) {
                    issues.add(projectName, at + "плагина «" + entry.id + "» нет: нет файла " + path);
                }
                continue;
            }
            data::LoadResult<data::PluginDef> parsed = data::parsePlugin(*bytes, path);
            if (!parsed) {
                issues.add(path, std::move(parsed.error));
            } else {
                issues.add(path,
                           path + ": поле «id»: \"" + parsed.value->id + "\", а папка плагина — \"" + entry.id + "\"");
            }
            continue;
        }
        if (!entry.enabled) {
            continue;
        }
        if (!plugin->tooNew() && !files("plugins/" + entry.id + "/" + plugin->main)) {
            issues.add(path, path + ": поле «main»: файла plugins/" + entry.id + "/" + plugin->main + " нет");
            continue;
        }
        if (const data::PluginListProblem problem =
                data::pluginListProblem(plugins, i, manifests, core::versionString());
            problem.kind != data::PluginProblem::None) {
            issues.add(projectName, at + "плагин " + pluginName(game, entry.id) + ": " + problem.message);
            continue;
        }
        // Значения параметров: формат (resolvePluginParams), записи БД и файлы.
        const data::JsonDocument values = data::JsonDocument::parse(entry.paramsJson, nullptr, false);
        std::vector<std::string> errors;
        (void)data::resolvePluginParams(*plugin, values, &errors);
        if (errors.empty() && values.is_object()) {
            for (const auto& [key, value] : values.items()) {
                if (std::string error = checkPluginValueIn(game, files, *plugin->param(key), value); !error.empty()) {
                    errors.push_back("параметр «" + key + "»: " + error);
                    break;
                }
            }
        }
        if (!errors.empty()) {
            issues.add(projectName, projectName + ": поле «plugins[" + std::to_string(i) + "].params»: плагин " +
                                        pluginName(game, entry.id) + ": " + errors.front());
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
        if (text.find("\"plugin\"") == std::string_view::npos && text.find("\\u") == std::string_view::npos) {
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
            if (std::string problem = pluginCommandProblem(game, files, *command); !problem.empty()) {
                issues.add(path, path + ": поле «" + commandPath + "»: команда плагина «" +
                                     command->value("id", std::string()) + "»: " + problem);
                break;
            }
        }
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
    checkPlugins(result.game, projectFile, files, result.issues);
    checkAssetRefs(result.game, collectAssetRefs(result.game, files, fileName(projectFile)), result.issues);
    if (formulas) {
        if (std::string error = formulas(result.game.database); !error.empty()) {
            Issues(result.issues).add(std::move(error));
        }
    }
    return result;
}

} // namespace rccfrg::gameplay
