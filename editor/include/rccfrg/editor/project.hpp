#pragma once

// Проект в редакторе (решение 2 плана M5): файлы JSON проекта — документы, которые редактор правит
// как дерево JSON (порядок ключей и незнакомые поля сохраняются) и проверяет разборщиками движка.
// Сохраняются только изменённые файлы, в стабильном виде (data/json_writer.hpp).

#include <rccfrg/core/async.hpp>
#include <rccfrg/core/jobs.hpp>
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
#include <utility>
#include <vector>

namespace rccfrg::editor {

using data::JsonDocument;

// Пути файлов проекта (от корня).
inline constexpr std::string_view kMapIndexPath = "data/maps/index.json";
inline constexpr std::string_view kMapsDir = "data/maps/";
inline constexpr std::string_view kDatabaseDir = "data/database/";

// Отметка файла (EditorProject::stamp): равные отметки — файл тот же, читать и разбирать его заново не нужно.
struct FileStamp {
    std::uint64_t revision = 0; // EditorProject::revision()
    // Файла нет в памяти: время изменения (нс от 1970 года) и размер на диске; nullopt — файл в памяти (его
    // меняют только правки в редакторе) или его нет на диске.
    std::optional<std::int64_t> modified;
    std::uintmax_t size = 0;
    friend bool operator==(const FileStamp&, const FileStamp&) = default;
};

// Ключ разбора карты (EditorProject::mapParseKey): по чему окно карты разобрало её. Ключ тот же — разбор тот же,
// разбирать карту заново не нужно.
struct MapParseKey {
    FileStamp file; // файл карты
    std::uint64_t tilemaps = 0; // номер последней правки файлов data/tilemaps/ (проходимость, графика, проверка)
    // Номер проверки, с которой база данных (ссылки и имена при разборе) такая, как сейчас: проверка без правок
    // базы данных его не меняет. Раньше здесь был номер любой проверки — и карта 256×256 разбиралась заново
    // (около 180 мс) после каждой проверки, то есть после каждой паузы в рисовании (M7b).
    std::uint64_t dataCheck = 0;
    friend bool operator==(const MapParseKey&, const MapParseKey&) = default;
};

class EditorProject {
public:
    // projectFile — путь к файлу *.rccfrg на диске. Проект открывается и с ошибками в данных (решение 4 плана
    // M5c): каждый файл разбирается отдельно, разобравшееся используется, ошибки — issues(). Не
    // открывается, только если файла проекта нет или в нём не JSON. Схему project:// (шаг M12b) open монтирует в
    // папку проекта, пути документов — "project://…" (paths()): открытый проект — один, следующий open
    // перемонтирует схему.
    [[nodiscard]] static data::LoadResult<std::unique_ptr<EditorProject>> open(const std::string& projectFile);
    // Ход открытия в фоне (openAsync): сколько файлов прочитано из скольких. Все прочитаны — идёт проверка.
    struct OpenProgress {
        std::size_t read = 0;
        std::size_t total = 0; // 0 — список файлов ещё собирается
    };
    // Открыть проект в фоне (шаг M12b) — как open, но главный поток не ждёт диска: список файлов данных и разбор с
    // проверкой — на фоновых потоках, чтение — в потоке ввода-вывода (progress меняется в колбэках главного потока).
    // Документы сразу в памяти, кроме карт, — карты, кроме стартовой, окно карты читает при выборе. Брошенное
    // обещание отменяет открытие. Схема project:// монтируется сразу.
    [[nodiscard]] static core::Future<std::unique_ptr<EditorProject>>
    openAsync(const std::string& projectFile, const std::shared_ptr<OpenProgress>& progress);
    ~EditorProject(); // дожидается фоновой проверки
    EditorProject(const EditorProject&) = delete;
    EditorProject& operator=(const EditorProject&) = delete;

    // Смонтировать схему project:// в папку проекта снова (другой проект не открылся, а этот остаётся).
    void mount() const;
    // Файл проекта на диске — для других программ (плейтест, сборка).
    [[nodiscard]] const std::string& projectFile() const noexcept { return m_projectFile; }
    // Путь файла проекта от корня ("game.rccfrg").
    [[nodiscard]] const std::string& projectFileName() const noexcept { return m_projectFileName; }
    [[nodiscard]] const data::ProjectPaths& paths() const noexcept { return m_game.paths; }
    // Данные игры из документов (с несохранёнными правками) на момент последней проверки: тайлмапы,
    // база данных, строки. Раздел с ошибкой — последний исправный (или пустой).
    [[nodiscard]] const gameplay::GameData& game() const noexcept { return m_game; }
    // Ошибки проекта на момент последней проверки (решение 5 плана M5c): по одной на файл.
    [[nodiscard]] const std::vector<gameplay::ProjectIssue>& issues() const noexcept { return m_issues; }
    // Предупреждения последней проверки (M14b: выключенные возможности): не ошибки — сборку и плейтест не держат.
    [[nodiscard]] const std::vector<gameplay::ProjectIssue>& warnings() const noexcept { return m_warnings; }
    // Проверить проект заново по документам: данные игры и ошибки. Редактор вызывает её при сохранении и
    // кнопкой; идущая в фоне проверка (startCheck) при этом отменяется.
    void refresh();
    // Проверка в фоновом потоке (M7b) — после правок, с задержкой: на большом проекте проверка идёт сотни
    // миллисекунд, и редактор замирал после каждой паузы в рисовании. Главный поток берёт только тексты
    // документов (кэш по номеру правки), разбор и проверки — в своём потоке. false — проверка уже идёт.
    bool startCheck();
    // Фоновая проверка закончилась — её данные игры и ошибки становятся текущими (true). Вызывать в начале
    // кадра: game() и issues() меняются.
    bool finishCheck();
    [[nodiscard]] bool checking() const noexcept { return m_pendingCheck.has_value(); }
    // Сколько раз проект проверялся: данные игры (game()) сменились — карты разбираются заново.
    [[nodiscard]] std::uint64_t checkCount() const noexcept { return m_checkCount; }
    // Номер правки, по которому сделана последняя проверка (сравнивать с editCount()).
    [[nodiscard]] std::uint64_t checkedEdit() const noexcept { return m_checkedEdit; }
    // Число правок документов (edit, setDocument) — растёт только от правок, не от чтения файлов.
    [[nodiscard]] std::uint64_t editCount() const noexcept { return m_editCount; }

    // Документ файла path (от корня). Нет в памяти — читается с диска. nullptr — файла нет или
    // в нём ошибка JSON (текст — в error). Файл с ошибкой JSON в памяти не остаётся, но его ошибка запоминается
    // вместе с временем изменения и размером файла: пока они те же, файл не читается и не разбирается заново
    // (раньше — при каждом обращении, а «Свойства карты» и дерево карт обращаются к карте каждый кадр).
    [[nodiscard]] const JsonDocument* document(std::string_view path, std::string* error = nullptr);
    // Файл есть на диске, но не читается или не разбирается как JSON (или отмена вернула ему такие
    // байты — restoreBytes): document() — nullptr, но это не «файла нет». Новый документ вместо него затёр
    // бы файл при сохранении.
    [[nodiscard]] bool broken(std::string_view path);
    // Байты файла, который не разбирается как JSON (broken()), — для истории правок: шаг хранит их, а не
    // «файла нет». nullopt — файл не такой (или не читается).
    [[nodiscard]] std::optional<std::string> brokenBytes(std::string_view path);
    // Вернуть файлу байты, которые не разбираются как JSON (отмена шага): они заменяют документ в памяти и
    // при сохранении пишутся как есть. На диске уже они — в памяти не остаётся ничего, файл читается с
    // диска.
    void restoreBytes(std::string_view path, std::string bytes);
    // Документ для правки: отмечается изменённым, номер правки растёт. nullptr — как у document().
    [[nodiscard]] JsonDocument* edit(std::string_view path);
    // Новый файл или замена содержимого; nullopt — удалить файл (при сохранении).
    void setDocument(std::string_view path, std::optional<JsonDocument> document);
    // Файл есть: документ (и созданный в редакторе, ещё не сохранённый) или файл, который не разбирается
    // как JSON (broken()). Удалённый в редакторе — нет.
    [[nodiscard]] bool exists(std::string_view path);
    // В памяти — несохранённое содержимое файла: документ (созданный или изменённый в редакторе) или байты,
    // которые вернула отмена. Удаление в памяти — не оно. Файл не читается.
    [[nodiscard]] bool unsaved(std::string_view path) const;
    // Новый файл там, где файла нет (exists() — false). false — файл есть (текст в error): новый документ
    // затёр бы его при сохранении. Файл с ошибкой JSON — тоже есть: раньше кнопки «Создать» принимали его за
    // «файла нет» и заменяли новым (а отмена — удаляла). Заменить содержимое целиком — setDocument().
    bool createDocument(std::string_view path, JsonDocument document, std::string& error);
    // Копия содержимого для истории правок; nullopt — файла нет (или он не JSON — brokenBytes()).
    [[nodiscard]] std::optional<JsonDocument> snapshot(std::string_view path);
    // Запасные копии для истории правок (M7b): после шага копия документа «до», доведённая изменениями шага
    // до документа, остаётся здесь (прежние запасы заменяются); snapshot() того же файла берёт её, если она всё
    // ещё равна документу, — без новой копии. У карты 256×256 копия и её удаление — 12 мс на мазок.
    void keepSpareCopies(std::vector<std::pair<std::string, JsonDocument>> copies);
    // Номер правки файла: растёт при каждом изменении (кэши карт сверяются с ним). Перенос файла (moveFile)
    // меняет его под обоими путями и у файла без документа в памяти — с ошибкой JSON (раньше у такого
    // файла номер оставался 0, и окно «JSON файла» не видело, что файл ушёл или вернулся).
    [[nodiscard]] std::uint64_t revision(std::string_view path) const;
    // Отметка файла для кэшей разбора (окно карты, дерево карт): номер правки, а у файла, которого в памяти нет,
    // — ещё время изменения и размер на диске. Такой файл не разбирается как JSON (или не читается): документа у
    // него нет, и номер правки у него не растёт. По одному номеру кэш не видел исправления такого файла вне
    // редактора — и окно карты разбирало карту с ошибкой заново каждый кадр (с предупреждением в консоли каждый
    // раз). Файл отметка не читает.
    [[nodiscard]] FileStamp stamp(std::string_view path) const;
    // Текст файла для правки целиком (окно «JSON файла»): документ — в стабильном виде (parsed — true), файл,
    // который не разбирается как JSON, — его байты (parsed — false). nullopt — файла нет.
    [[nodiscard]] std::optional<std::string> jsonText(std::string_view path, bool& parsed);
    // Файлы проекта для проверки и загрузки данных (gameplay/project_check.hpp): документы в памяти —
    // с несохранёнными правками, в стабильном виде; остальное — с диска. Снимок на момент вызова: его можно
    // читать из другого потока.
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
    // Записать изменённые файлы, удалить удалённые; затем проверить проект заново, если документы правили после
    // последней проверки (ошибки в данных сохранению не мешают — они в issues()). false — файл не записался (текст в
    // error), записанное до ошибки остаётся записанным.
    bool save(std::string& error);
    // Записать (или удалить) только эти файлы, если они изменены; проверка проекта — не сразу (по
    // обычной задержке после правок). Для шагов с файловыми операциями (переименование ресурса).
    bool saveFiles(const std::vector<std::string>& paths, std::string& error);
    // Отметить изменёнными все файлы JSON проекта (проверка «загрузить → сохранить → те же файлы»).
    void markAllDirty();
    // Забыть неизменённые в редакторе документы с путём от prefix ("plugins/"): следующее чтение — с
    // диска. Манифесты плагинов правят во внешнем редакторе кода, пока открыт редактор игры (M6c).
    void forgetClean(std::string_view prefix);
    // Перенести файл проекта на диске (пути от корня; папки создаются). Документ с несохранёнными
    // правками идёт за файлом, неизменённые забываются — следующее чтение с диска (раньше документ
    // оставался под старым путём, а под новым — запомненное «файла нет»). Файл, который есть только в
    // памяти (несохранённые документ или байты: отмена после сохранения, которое его удалило), переносится
    // в памяти — раньше отмена переименования на нём застревала: «файла нет». false — не вышло (текст в
    // error): файла нет или место занято — файлом на диске или несохранённым содержимым.
    bool moveFile(std::string_view from, std::string_view to, std::string& error);

    // Дерево карт из data/maps/index.json (каким оно сейчас в редакторе).
    [[nodiscard]] data::MapIndex mapIndex();
    // Путь файла карты от корня; пусто — карты нет в дереве.
    [[nodiscard]] std::string mapPath(std::string_view mapId);
    // Разобрать карту движком (с базой данных — для имён переменных и ссылок) и проверить по тайлмапам.
    [[nodiscard]] data::LoadResult<data::MapDef> parseMap(std::string_view mapId);
    // Карта, разобранная в фоне (parseMapAsync), и ключ разбора (mapParseKey), по которому она разобрана.
    struct ParsedMap {
        data::LoadResult<data::MapDef> map;
        MapParseKey key;
    };
    // То же в фоне (окно карты открывает другую карту, шаг M12b): файл, которого нет в памяти, читает поток
    // ввода-вывода, JSON и карта разбираются на фоновом потоке (с копией базы данных), проверка по тайлмапам — в
    // главном потоке. После него документ карты в памяти, как после parseMap. Файл с ошибкой JSON или без файла —
    // сразу, как parseMap. Колбэки обращаются к проекту: обещание бросают до его удаления.
    [[nodiscard]] core::Future<ParsedMap> parseMapAsync(std::string_view mapId);
    // Ключ разбора карты с файлом path (от корня) сейчас: окно карты разбирает карту заново, только когда он
    // сменился — правка карты или тайлмапов, проверка проекта, правка файла карты вне редактора. Файл карты с
    // ошибкой JSON — по времени изменения и размеру (stamp): его номер правки не растёт, и окно, которое
    // сверялось с номером, разбирало такую карту заново дважды за кадр (M7a). Файл не читается.
    [[nodiscard]] MapParseKey mapParseKey(std::string_view path) const;

    // Тайлмапы, какими они сейчас в редакторе (M11a): файлы разбираются заново после каждой их правки (карта
    // сразу показывает новую графику и проходимость); файл с ошибкой — последний разобранный.
    [[nodiscard]] const data::TilemapDatabase& tilemaps();
    // Номер последней правки файлов data/tilemaps/ (сравнивать между кадрами: сменился — тайлмапы другие).
    [[nodiscard]] std::uint64_t tilemapsRevision() const;

    // Путь таблицы строк языка проекта ("data/strings/ru.json").
    [[nodiscard]] std::string stringsPath() const;
    // Текст: ключ "str:…" — из таблицы строк (как она сейчас в редакторе), иначе сам текст.
    [[nodiscard]] std::string text(std::string_view keyOrText);
    // Задать текст: для ключа "str:…" меняется строка в таблице (решение 3), иначе возвращается сам
    // текст — его кладут прямо в данные. Возвращает значение для поля данных.
    std::string setText(std::string_view currentValue, const std::string& text);

private:
    struct File {
        std::optional<JsonDocument> document; // nullopt — файла нет (удалён или не создан) или он не JSON
        std::optional<std::string> bytes; // файл не разбирается как JSON: его байты (вернула отмена)
        data::JsonStyle style = data::JsonStyle::Expanded;
        bool onDisk = false; // файл есть на диске (на момент чтения или последнего сохранения)
        bool dirty = false;
        std::uint64_t revision = 1;
        // Текст документа в стабильном виде (files(), parseMap) для номера правки textRevision: проверка брала
        // текст каждого документа заново, и не раз за проверку (M7b).
        std::shared_ptr<const std::string> text;
        std::uint64_t textRevision = 0;
    };

    // Файлы базы данных в памяти и их номера правки: другие — база данных могла смениться.
    using DatabaseRevision = std::vector<std::pair<std::string, std::uint64_t>>;
    // Текст файла в снимке (files): готовый — text; документ, чей текст устарел, — его копия document, текст из
    // неё пишет тот, кто читает снимок (фоновая проверка), и он возвращается в кэш файла (applyCheck).
    struct SnapshotText {
        std::shared_ptr<const std::string> text; // nullptr и нет document — файла нет
        std::shared_ptr<const JsonDocument> document;
        data::JsonStyle style = data::JsonStyle::Expanded;
        std::uint64_t revision = 0; // номер правки документа на момент снимка
    };
    using SnapshotTexts = std::map<std::string, SnapshotText, std::less<>>;
    // Итог проверки и то, по какому состоянию документов она сделана.
    struct CheckResult {
        gameplay::ProjectData data;
        std::uint64_t edit = 0; // editCount() на момент снимка
        DatabaseRevision database; // databaseRevision() на момент снимка
        std::shared_ptr<SnapshotTexts> texts; // тексты, записанные проверкой, — в кэш
    };

    // Файл на диске, который не разбирается как JSON (load): его время изменения и размер, текст ошибки.
    struct Failure {
        std::optional<std::int64_t> modified;
        std::uintmax_t size = 0;
        std::string error;
    };

    EditorProject() = default;
    File* load(std::string_view path, std::string* error);
    // Текст документа файла (кэш по номеру правки); nullptr — документа нет.
    std::shared_ptr<const std::string> textOf(File& file);
    // Проверить разобранную карту path по тайлмапам (parseMap, parseMapAsync).
    [[nodiscard]] data::LoadResult<data::MapDef> checkMapTiles(data::LoadResult<data::MapDef> parsed,
                                                               const std::string& path);
    [[nodiscard]] DatabaseRevision databaseRevision() const;
    // Снимок файлов (files): deferText — устаревшие тексты документов не пишутся сейчас, в снимок идут копии
    // документов (M7b: текст карты 256×256 — 25 мс главного потока, копия — 5); texts — тексты снимка.
    [[nodiscard]] gameplay::ProjectFiles snapshotFiles(bool deferText, std::shared_ptr<SnapshotTexts>* texts);
    void applyCheck(CheckResult result);
    // Забыть запомненную ошибку JSON файла: следующее чтение — с диска (редактор сам меняет файл).
    void forgetFailure(std::string_view path);

    std::string m_projectFile;
    std::string m_projectFileName;
    std::string m_checkFile; // "project://<файл проекта>" — для проверки
    gameplay::GameData m_game;
    std::vector<gameplay::ProjectIssue> m_issues;
    std::vector<gameplay::ProjectIssue> m_warnings;
    data::TilemapDatabase m_tilemaps;
    std::uint64_t m_tilemapsRevision = 0;
    std::uint64_t m_editCount = 0;
    std::uint64_t m_checkedEdit = 0;
    std::uint64_t m_checkCount = 0;
    std::uint64_t m_databaseCheck = 0; // MapParseKey::dataCheck
    DatabaseRevision m_checkedDatabase;
    std::map<std::string, File, std::less<>> m_files;
    // Номер правки путей, которые менял перенос файла (moveFile), — для revision() пути без записи в m_files.
    std::map<std::string, std::uint64_t, std::less<>> m_moveRevisions;
    // Файлы с ошибкой JSON (load): документа в памяти у них нет, ошибка — запомненная, пока файл тот же.
    std::map<std::string, Failure, std::less<>> m_failures;
    std::uint64_t m_nextRevision = 1;
    std::vector<std::pair<std::string, JsonDocument>> m_spareCopies; // keepSpareCopies
    // Фоновая проверка (startCheck) — задача планировщика с приоритетом «фон» (M12d; до M12d — std::async): читает
    // m_game (прошлые данные — для разделов с ошибкой), поэтому m_game меняется только после неё.
    struct PendingCheck {
        core::TaskHandle task;
        std::shared_ptr<std::optional<CheckResult>> result; // заполняет задача
    };
    std::optional<PendingCheck> m_pendingCheck;
};

// Записать ли ошибку разбора карты в консоль (окно карты): да, если до разбора показывалась другая карта
// (shownMap) или эта же без этой ошибки (shownError). Ту же ошибку той же карты — при разборе заново после
// проверки проекта или правки тайлсета — окно карты показывает и так: раньше она шла в консоль при каждом разборе.
[[nodiscard]] bool reportMapError(std::string_view shownMap, std::string_view shownError, std::string_view map,
                                  std::string_view error);

// --- недавние проекты (настройки редактора, «Проект → Недавние проекты»; свежие — первыми)
// Запись файла проекта в списке: путь без «.» и «..», разделитель — «/» (так пишет редактор с M7a; до M7a на
// Windows — с «\», и такие записи не совпадали с новыми: проект попадал в список дважды).
[[nodiscard]] std::string recentProjectKey(std::string_view projectFile);
// Записи списка (из настроек) — в вид recentProjectKey, повторы и пустые убираются (остаётся первая, свежая).
void normalizeRecentProjects(std::vector<std::string>& recent);
// Проект — первым в списке (его прежняя запись, в любом виде пути, уходит); не больше max записей.
void addRecentProject(std::vector<std::string>& recent, std::string_view projectFile, std::size_t max);
// Убрать проект из списка (запись в любом виде пути).
void removeRecentProject(std::vector<std::string>& recent, std::string_view projectFile);

} // namespace rccfrg::editor
