#include <rccfrg/gameplay/project_check.hpp>

#include <rccfrg/core/file.hpp>
#include <rccfrg/core/log.hpp>

#include <span>
#include <utility>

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

template <typename T>
const T* member(const GameData* previous, T GameData::*field) {
    return previous != nullptr ? &(previous->*field) : nullptr;
}

template <typename T>
const T* dbMember(const GameData* previous, T data::Database::*field) {
    return previous != nullptr ? &(previous->database.*field) : nullptr;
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
                                &sources.accessories, &sources.sets, &sources.system, &sources.skills,
                                &sources.enemies, &sources.troops, &sources.states, &sources.animations}) {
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
        issues.add("data/database/equipment.json",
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
    section(files, issues, commonIndex, data::parseCommonEventIndex, commonIds, static_cast<const std::vector<int>*>(nullptr), false);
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
    }
}

ProjectData checkProject(const std::string& projectFile, const ProjectFiles& files, const FormulaCheck& formulas,
                         const GameData* previous) {
    ProjectData result = loadProjectData(projectFile, files, previous);
    checkMaps(result.game, files, result.issues);
    if (formulas) {
        if (std::string error = formulas(result.game.database); !error.empty()) {
            Issues(result.issues).add(std::move(error));
        }
    }
    return result;
}

} // namespace rccfrg::gameplay
