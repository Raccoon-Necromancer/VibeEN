#pragma once

// Проект в редакторе (решение 2 плана M5): файлы JSON проекта — документы, которые редактор правит
// как дерево JSON (порядок ключей и незнакомые поля сохраняются) и проверяет разборщиками движка.
// Сохраняются только изменённые файлы, в стабильном виде (data/json_writer.hpp).

#include <rccfrg/data/json_writer.hpp>
#include <rccfrg/data/load_result.hpp>
#include <rccfrg/data/map.hpp>
#include <rccfrg/data/project.hpp>
#include <rccfrg/gameplay/game_data.hpp>
#include <rccfrg/gameplay/project_check.hpp>

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace rccfrg::editor {

using data::JsonDocument;

// Пути файлов проекта (от корня).
inline constexpr std::string_view kMapIndexPath = "data/maps/index.json";
inline constexpr std::string_view kMapsDir = "data/maps/";

class EditorProject {
public:
    // projectFile — путь к файлу *.rccfrg. Проект грузится целиком, как в игре (loadGameData):
    // ошибка в данных — понятное сообщение, проект не открывается.
    [[nodiscard]] static data::LoadResult<std::unique_ptr<EditorProject>> open(const std::string& projectFile);

    [[nodiscard]] const std::string& projectFile() const noexcept { return m_projectFile; }
    // Путь файла проекта от корня ("game.rccfrg").
    [[nodiscard]] const std::string& projectFileName() const noexcept { return m_projectFileName; }
    [[nodiscard]] const data::ProjectPaths& paths() const noexcept { return m_game.paths; }
    // Данные, загруженные при открытии (и после сохранения): тайлсеты, база данных, строки.
    [[nodiscard]] const gameplay::GameData& game() const noexcept { return m_game; }

    // Документ файла path (от корня). Нет в памяти — читается с диска. nullptr — файла нет или
    // в нём ошибка JSON (текст — в error).
    [[nodiscard]] const JsonDocument* document(std::string_view path, std::string* error = nullptr);
    // Документ для правки: отмечается изменённым, номер правки растёт. nullptr — как у document().
    [[nodiscard]] JsonDocument* edit(std::string_view path);
    // Новый файл или замена содержимого; nullopt — удалить файл (при сохранении).
    void setDocument(std::string_view path, std::optional<JsonDocument> document);
    // Копия содержимого для истории правок; nullopt — файла нет.
    [[nodiscard]] std::optional<JsonDocument> snapshot(std::string_view path);
    // Номер правки файла: растёт при каждом изменении (кэши карт сверяются с ним).
    [[nodiscard]] std::uint64_t revision(std::string_view path) const;
    // Файлы проекта для проверки и загрузки данных (gameplay/project_check.hpp): документы в памяти —
    // с несохранёнными правками, в стабильном виде; остальное — с диска.
    [[nodiscard]] gameplay::ProjectFiles files();
    // Номер последней правки любого файла проекта (кэши по всему проекту сверяются с ним).
    [[nodiscard]] std::uint64_t changeCount() const noexcept { return m_nextRevision; }
    // Файлы JSON проекта — на диске и созданные в редакторе, без удалённых; пути от корня.
    [[nodiscard]] std::vector<std::string> jsonFiles();
    // Сколько раз каждый ключ "str:…" встречается в данных проекта (все файлы JSON, кроме таблиц
    // строк) — решение 7 плана M5b: правка текста по общему ключу меняет его во всех местах.
    [[nodiscard]] std::map<std::string, int, std::less<>> stringKeyUses();

    [[nodiscard]] bool dirty() const;
    [[nodiscard]] std::vector<std::string> dirtyFiles() const;
    // Записать изменённые файлы, удалить удалённые; затем перечитать данные игры. false — ошибка
    // (текст в error), записанное до ошибки остаётся записанным.
    bool save(std::string& error);
    // Отметить изменёнными все файлы JSON проекта (проверка «загрузить → сохранить → те же файлы»).
    void markAllDirty();

    // Дерево карт из data/maps/index.json (каким оно сейчас в редакторе).
    [[nodiscard]] data::MapIndex mapIndex();
    // Путь файла карты от корня; пусто — карты нет в дереве.
    [[nodiscard]] std::string mapPath(std::string_view mapId);
    // Разобрать карту движком (с базой данных — для имён переменных и ссылок) и проверить по тайлсету.
    [[nodiscard]] data::LoadResult<data::MapDef> parseMap(std::string_view mapId);

    // Путь таблицы строк языка проекта ("data/strings/ru.json").
    [[nodiscard]] std::string stringsPath() const;
    // Текст: ключ "str:…" — из таблицы строк (как она сейчас в редакторе), иначе сам текст.
    [[nodiscard]] std::string text(std::string_view keyOrText);
    // Задать текст: для ключа "str:…" меняется строка в таблице (решение 3), иначе возвращается сам
    // текст — его кладут прямо в данные. Возвращает значение для поля данных.
    std::string setText(std::string_view currentValue, const std::string& text);

private:
    struct File {
        std::optional<JsonDocument> document; // nullopt — файла нет (удалён или не создан)
        data::JsonStyle style = data::JsonStyle::Expanded;
        bool onDisk = false; // файл есть на диске (на момент чтения или последнего сохранения)
        bool dirty = false;
        std::uint64_t revision = 1;
    };

    EditorProject() = default;
    File* load(std::string_view path, std::string* error);

    std::string m_projectFile;
    std::string m_projectFileName;
    gameplay::GameData m_game;
    std::map<std::string, File, std::less<>> m_files;
    std::uint64_t m_nextRevision = 1;
};

} // namespace rccfrg::editor
