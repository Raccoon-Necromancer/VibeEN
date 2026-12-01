#pragma once

// Проверка проекта по файлам (решения 4 и 5 плана M5c). Каждый файл разбирается отдельно теми же
// разборщиками, что и в игре: что разобралось — используется, файл с ошибкой даёт одну запись
// «файл, путь до поля, текст» (первую ошибку разборщика), а его раздел остаётся пустым или
// последним исправным. Так редактор открывает проект и с ошибками в данных и показывает их списком,
// а игра (loadGameData) отказывается загружаться с первой из них.
//
// Файлы берутся через ProjectFiles: игра и проверка из командной строки читают диск, редактор —
// свои документы с несохранёнными правками. Пути в сообщениях — от корня проекта
// ("data/database/items.json: поле «items[2].effects[0].state»: состояния 9 нет в states.json").

#include <rccfrg/gameplay/game_data.hpp>

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace rccfrg::gameplay {

// Путь от корня проекта → содержимое файла; nullopt — файла нет.
using ProjectFiles = std::function<std::optional<std::vector<std::uint8_t>>(const std::string& path)>;

// Файлы проекта на диске (корень — paths.root()).
[[nodiscard]] ProjectFiles diskFiles(const data::ProjectPaths& paths);

// Важность (решение 9 плана M6f): ошибки находит движок — с ними плейтест спрашивает, а сборка не
// идёт; предупреждения — проверки плагинов редактора, ничему не мешают.
enum class IssueSeverity : std::uint8_t { Error, Warning };

struct ProjectIssue {
    std::string file;    // путь от корня проекта
    std::string field;   // путь до поля в записи движка ("events[2].pages[0].commands[3]"); пусто — файл целиком
    std::string message; // сообщение разборщика целиком («файл: поле «…»: что не так»)
    IssueSeverity severity = IssueSeverity::Error;
};

// Путь до поля из сообщения разборщика («файл: поле «events[2].x»: …» → "events[2].x"); нет — пусто.
[[nodiscard]] std::string issueField(std::string_view message);

struct ProjectData {
    GameData game;
    std::vector<ProjectIssue> issues;
};

// Проверка формул навыков (выражения JavaScript компилирует модуль script): ошибка — текст
// «файл: поле «skills[2].damage.formula»: …», всё в порядке — пустая строка.
using FormulaCheck = std::function<std::string(const data::Database& database)>;

// Загрузить данные проекта, не обрываясь на первой ошибке: файл проекта, строки, тайлсеты, разделы
// базы данных (и ссылки между ними — validateDatabase), дерево карт, общие события, ссылки эффектов
// предметов на общие события, стартовая карта; манифесты плагинов, которые разбираются, — в
// game.plugins (их ошибки — checkPlugins: игра с ними загружается, плагин с ошибкой пропускается). projectFile — путь к *.rccfrg (корень — его папка).
// previous — данные прошлой загрузки: раздел с ошибкой берётся оттуда (последний исправный).
[[nodiscard]] ProjectData loadProjectData(const std::string& projectFile, const ProjectFiles& files,
                                          const GameData* previous = nullptr);

// Карты дерева: разбор с базой данных, ID как в дереве, тайлсет, тайлы, размер. Ошибки — в issues.
void checkMaps(const GameData& game, const ProjectFiles& files, std::vector<ProjectIssue>& issues);

// Плагины (план M6c): манифесты из списка проекта (ошибка разбора — у файла манифеста), модуль "main",
// совместимость с движком и зависимости включённых (порядок, версии — у «plugins[N]» файла проекта),
// значения параметров («plugins[N].params»: тип, пределы, есть ли запись БД и файл), команды "plugin"
// в картах, общих событиях и группах врагов — плагин есть и включён, аргументы — по описанию в
// манифесте (у файла — первая такая ошибка, с местом команды). Манифесты — в game.plugins.
// projectFile — путь к *.rccfrg (имя файла — в сообщениях о списке плагинов).
void checkPlugins(GameData& game, const std::string& projectFile, const ProjectFiles& files,
                  std::vector<ProjectIssue>& issues);

// Весь проект: loadProjectData, карты, плагины, ссылки на файлы ресурсов (asset_refs.hpp — по файлам на
// диске в корне проекта) и формулы (если formulas задана).
[[nodiscard]] ProjectData checkProject(const std::string& projectFile, const ProjectFiles& files,
                                       const FormulaCheck& formulas = {}, const GameData* previous = nullptr);

} // namespace rccfrg::gameplay
