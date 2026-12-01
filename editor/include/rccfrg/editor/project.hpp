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
#include <functional>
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
    // projectFile — путь к файлу *.rccfrg. Проект открывается и с ошибками в данных (решение 4 плана
    // M5c): каждый файл разбирается отдельно, разобравшееся используется, ошибки — issues(). Не
    // открывается, только если файла проекта нет или в нём не JSON.
    [[nodiscard]] static data::LoadResult<std::unique_ptr<EditorProject>> open(const std::string& projectFile);

    [[nodiscard]] const std::string& projectFile() const noexcept { return m_projectFile; }
    // Путь файла проекта от корня ("game.rccfrg").
    [[nodiscard]] const std::string& projectFileName() const noexcept { return m_projectFileName; }
    [[nodiscard]] const data::ProjectPaths& paths() const noexcept { return m_game.paths; }
    // Данные игры из документов (с несохранёнными правками) на момент последней проверки: тайлсеты,
    // база данных, строки. Раздел с ошибкой — последний исправный (или пустой).
    [[nodiscard]] const gameplay::GameData& game() const noexcept { return m_game; }
    // Ошибки проекта на момент последней проверки (решение 5 плана M5c): по одной на файл; за ними —
    // предупреждения (решение 9 плана M6f: проверки плагинов редактора).
    [[nodiscard]] const std::vector<gameplay::ProjectIssue>& issues() const noexcept { return m_issues; }
    [[nodiscard]] std::size_t errorCount() const noexcept;
    [[nodiscard]] std::size_t warningCount() const noexcept { return m_issues.size() - errorCount(); }
    // Проверить проект заново по документам: данные игры и ошибки. Редактор вызывает её после правок
    // (с задержкой), при сохранении и кнопкой.
    void refresh();
    // Откуда refresh() берёт предупреждения (проверки плагинов редактора); пусто — ниоткуда.
    using WarningSource = std::function<std::vector<gameplay::ProjectIssue>()>;
    void setWarningSource(WarningSource source) { m_warningSource = std::move(source); }
    // Ошибки движка по документам сейчас, без замены game() и issues() (правка плагина редактора
    // сверяет ошибки до и после — решение 8 плана M6f).
    [[nodiscard]] std::vector<gameplay::ProjectIssue> checkErrors();
    // Сколько раз проект проверялся: данные игры (game()) сменились — карты разбираются заново.
    [[nodiscard]] std::uint64_t checkCount() const noexcept { return m_checkCount; }
    // Номер правки, по которому сделана последняя проверка (сравнивать с editCount()).
    [[nodiscard]] std::uint64_t checkedEdit() const noexcept { return m_checkedEdit; }
    // Число правок документов (edit, setDocument) — растёт только от правок, не от чтения файлов.
    [[nodiscard]] std::uint64_t editCount() const noexcept { return m_editCount; }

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
    // Изменён ли файл (не записан). markClean — снять отметку: содержимое вернули к записанному
    // (отмена транзакции — Transaction::cancel).
    [[nodiscard]] bool fileDirty(std::string_view path) const;
    void markClean(std::string_view path);
    // Записать изменённые файлы, удалить удалённые; затем проверить проект заново (ошибки в данных
    // сохранению не мешают — они в issues()). false — файл не записался (текст в error), записанное
    // до ошибки остаётся записанным.
    bool save(std::string& error);
    // Записать (или удалить) только эти файлы, если они изменены; проверка проекта — не сразу (по
    // обычной задержке после правок). Для шагов с файловыми операциями (переименование ресурса).
    bool saveFiles(const std::vector<std::string>& paths, std::string& error);
    // Отметить изменёнными все файлы JSON проекта (проверка «загрузить → сохранить → те же файлы»).
    void markAllDirty();
    // Забыть неизменённые в редакторе документы с путём от prefix ("plugins/"): следующее чтение — с
    // диска. Манифесты плагинов правят во внешнем редакторе кода, пока открыт редактор игры (M6c).
    void forgetClean(std::string_view prefix);

    // Дерево карт из data/maps/index.json (каким оно сейчас в редакторе).
    [[nodiscard]] data::MapIndex mapIndex();
    // Путь файла карты от корня; пусто — карты нет в дереве.
    [[nodiscard]] std::string mapPath(std::string_view mapId);
    // Разобрать карту движком (с базой данных — для имён переменных и ссылок) и проверить по тайлсету.
    [[nodiscard]] data::LoadResult<data::MapDef> parseMap(std::string_view mapId);

    // Тайлсеты, какими они сейчас в редакторе: файл разбирается заново после каждой правки (карта
    // сразу показывает новую проходимость); файл с ошибкой — последние разобранные.
    [[nodiscard]] const data::TilesetDatabase& tilesets();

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
    std::vector<gameplay::ProjectIssue> m_issues;
    WarningSource m_warningSource;
    data::TilesetDatabase m_tilesets;
    std::uint64_t m_tilesetsRevision = 0;
    std::uint64_t m_editCount = 0;
    std::uint64_t m_checkedEdit = 0;
    std::uint64_t m_checkCount = 0;
    std::map<std::string, File, std::less<>> m_files;
    std::uint64_t m_nextRevision = 1;
};

} // namespace rccfrg::editor
