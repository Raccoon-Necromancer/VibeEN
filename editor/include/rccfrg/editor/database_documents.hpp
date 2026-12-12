#pragma once

// База данных в редакторе (M5c). Разделы — файлы data/database/*.json, записи — объекты массива
// с ID (решение 3 плана M5c: ID стабильны, новая запись — следующий за наибольшим, удаление оставляет
// «дыру»). Формы разделов строятся по описаниям полей (решение 2): ключ, вид поля, пределы, ссылка
// на раздел; сложные поля (кривые, эффекты, особенности…) — свои виджеты редактора. Навыки,
// состояния и враги — формами с M6a, группы врагов и анимации — с M6b (решение 3 плана M6). Флажок
// «JSON» у каждой формы показывает запись целиком с проверкой движком.
//
// Надписи — ключи терминов редактора: "db.section.<id>" — раздел, "dbfield.<label>" — поле,
// "dbvalue.<label>.<значение>" — значение поля-выбора.

#include <rccfrg/editor/json_utils.hpp>

#include <rccfrg/data/database.hpp>

#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace rccfrg::editor {

enum class DbSection : std::uint8_t {
    Actors,
    Classes,
    Items,
    Weapons, // оружие (weapons.json)
    Armors, // экипировка (armors.json)
    Accessories, // аксессуары (accessories.json)
    Sets, // наборы снаряжения (sets.json)
    Skills,
    Enemies,
    Troops,
    States,
    Animations,
    Particles, // эффекты частиц (M13a)
    System, // один объект, не список
    Names // имена переменных и переключателей — своя таблица
};

enum class DbFieldKind : std::uint8_t {
    Id, // ID записи — только показ
    Text, // строка в одну строку; ключ "str:…" правится в таблице строк
    Multiline, // описание
    Int, // целое в пределах [min, max]
    Bool, // флажок
    Choice, // одно из values
    Ref, // ID записи раздела ref
    RefList, // список ID записей раздела ref
    Icon, // номер иконки листа иконок (system.json "icons"), -1 — без иконки
    Image, // картинка проекта из папки folder (превью)
    Sheet, // лист персонажа (assets/characters/<имя>)
    Music, // музыка (assets/audio/music)
    Sound, // звук (assets/audio/sounds)
    Slot, // слот снаряжения из system.json — только слоты вида раздела
    Curve, // кривая { "base", "growth" } (опыт класса)
    ParamCurves, // кривые восьми параметров класса — с графиком по уровням
    Params, // прибавки к восьми параметрам (снаряжение)
    Effects, // эффекты предмета
    Traits, // особенности
    Learnings, // навыки класса по уровням
    StartEquipment, // начальное снаряжение персонажа по слотам
    SetItems, // вещи набора: { "armor": N } | { "accessory": N }
    Party, // начальная партия (system.json)
    EquipSlots, // слоты снаряжения (system.json)
    Elements, // стихии (system.json)
    FormulaParams, // имена характеристик в формулах (system.json "battle.params")
    Object, // вложенный объект с полями children
    // --- навыки, состояния, враги (M6a)
    Damage, // урон навыка: тип, формула с проверкой на бойцах проекта, разброс, крит, стихия
    SkillAnimation, // анимация навыка: нет (0), атака бойца (-1) или запись animations.json
    StateTurns, // ходы состояния { "min", "max" }; без поля — по ходам не снимается
    Slip, // урон или лечение «каждый ход» { "hp", "mp" } в % от максимума
    EnemyImage, // изображение врага (assets/enemies) — превью на фоне боя
    EnemyParams, // восемь параметров врага числами (все обязательны)
    Drops, // добыча: вещь любого вида с шансом
    EnemyActions, // действия врага: навык, вес, цель, условия — с шансом в положении боя
    // --- группы врагов и анимации (M6b)
    BattleBack, // фон боя группы (assets/battlebacks) — без превью: его показывает расстановка
    TroopMembers, // враги группы — расстановка перетаскиванием по фону боя
    TroopPages, // страницы боевых событий — сводка, правка в панели «Событие»
    CellSize, // ячейка листа анимации { "cellWidth", "cellHeight" } (без полей — по высоте листа)
    AnimationFrames, // таймлайн: кадры, ячейки, события кадров, кадр удара, предпросмотр
    // --- частицы (M13a)
    Emitter, // эмиттер частиц — инспектор по описанию data::ParticleEmitter и живой предпросмотр
    // --- время суток (M13d); с M14a блок поделён между двумя разделами окон
    DayClock, // блок "time" «Системы»: длина суток, начало, переменная часа («Геймплей → Время суток»)
    DayCurve, // блок "time" «Системы»: кривая суток с полосой («Графика → Освещение и сутки»)
    // --- поля файла проекта game.rccfrg (M14a, section_windows.hpp)
    ProjectId, // ID проекта: латинские буквы, цифры, «-» и «_» (по нему — папка сохранений)
    Language, // язык игры: таблица строк data/strings/<язык>.json
    StartPoint, // стартовая точка { "map", "x", "y", "direction" } — карта, клетка на мини-карте, направление
    Font, // шрифт интерфейса (assets/fonts: .ttf, .otf)
    WindowSkin, // скин окон — метаданные assets/system/*.meta.json
    GameIcon, // значок игры (PNG из assets/) — у окна, у .exe и APK
    Build, // настройки сборки "build" — те же поля, что в окне «Собрать игру…»
    // --- выключатели возможностей (M14b)
    Features, // объект "features" файла проекта: выключатели окна values ("gameplay", "technology", "graphics")
    // --- звук (M15b)
    Footsteps, // звуки шагов по тегу местности (system.json "footsteps")
    // --- эффекты звука (M15c)
    SoundEffects, // пресеты эффектов "audio.effects": стандартные с правками и свои, прослушивание
    Acoustics, // акустика по умолчанию "audio.acoustics": пресет и доля
    // --- MIDI (M15d)
    SoundFont, // SoundFont мелодий MIDI "audio.soundFont": файл .sf2, сводка, прослушивание мелодий проекта
    // --- управление (M16b)
    LetterPages, // объект "controls" файла проекта: страницы сетки букв "letterPages" — по языку или свои, предпросмотр
    // --- раскладка (M16d)
    KeyBindings, // объект "controls" файла проекта: раскладка по умолчанию "bindings" и порог долгого нажатия
    // --- подсказки кнопок (M16e)
    ButtonPrompts, // объект "buttonPrompts" файла проекта: свой лист значков (картинка, клетка), предпросмотр всех
                   // видов
};

struct DbField {
    std::string_view key;
    DbFieldKind kind = DbFieldKind::Text;
    std::string_view label; // термин "dbfield.<label>"
    int min = 0; // Int
    int max = 0;
    int fallback = 0; // значение, когда поля нет (Int, Bool, Ref)
    std::string_view values; // Choice: значения через '|'
    DbSection ref = DbSection::Actors; // Ref, RefList
    std::string_view folder; // Image; у Music и Sound — своя папка (пусто — assets/audio/music или sounds)
    bool optional = false; // пусто или «нет» — поле убирается из записи
    std::span<const DbField> children; // Object
    std::span<const std::string_view> childOrder; // Object: ключи в привычном порядке
};

struct DbSectionDesc {
    DbSection section = DbSection::Actors;
    std::string_view id; // "actors": файл data/database/actors.json, термин "db.section.actors"
    std::string_view format; // "rccfrg.actors"
    std::string_view listKey; // "actors"; пусто — раздел из одного объекта (system, names)
    std::span<const DbField> fields; // пусто — правка JSON записи
    std::span<const std::string_view> keyOrder; // ключи записи (или документа) в привычном порядке

    [[nodiscard]] bool isList() const noexcept { return !listKey.empty(); }
    [[nodiscard]] bool hasForm() const noexcept { return !fields.empty(); }
};

[[nodiscard]] std::span<const DbSectionDesc> databaseSections();
[[nodiscard]] const DbSectionDesc& sectionDesc(DbSection section);
// Путь файла раздела от корня проекта ("data/database/actors.json").
[[nodiscard]] std::string sectionPath(DbSection section);
// Раздел по пути файла; nullopt — это не файл раздела.
[[nodiscard]] std::optional<DbSection> sectionByPath(std::string_view path);
// Ключи восьми параметров по порядку ("maxHp", …).
[[nodiscard]] std::span<const std::string_view> paramKeys();
// Порядок ключей вложенных объектов форм боя (M6a): урон навыка, добыча, действие врага, условие
// действия, ход условия, диапазон HP/MP условия, ходы и «каждый ход» состояния.
[[nodiscard]] std::span<const std::string_view> damageKeyOrder();
[[nodiscard]] std::span<const std::string_view> dropKeyOrder();
[[nodiscard]] std::span<const std::string_view> actionKeyOrder();
[[nodiscard]] std::span<const std::string_view> conditionKeyOrder();
[[nodiscard]] std::span<const std::string_view> turnKeyOrder();
[[nodiscard]] std::span<const std::string_view> rangeKeyOrder();
[[nodiscard]] std::span<const std::string_view> slipKeyOrder();
// Группы и анимации (M6b): условия страницы боевого события, страница, событие кадра анимации.
[[nodiscard]] std::span<const std::string_view> troopConditionKeyOrder();
[[nodiscard]] std::span<const std::string_view> troopPageKeyOrder();
[[nodiscard]] std::span<const std::string_view> animationEventKeyOrder();
[[nodiscard]] std::vector<std::string_view> dbChoiceValues(const DbField& field);
// Вид снаряжения раздела (оружие, экипировка, аксессуары); nullopt — раздел не снаряжения.
[[nodiscard]] std::optional<data::ItemKind> sectionItemKind(DbSection section) noexcept;
// Раздел вида вещи: предметы, оружие, экипировка, аксессуары.
[[nodiscard]] DbSection itemKindSection(data::ItemKind kind) noexcept;

// Документ system.json до M15a: фанфары победы "battle.victoryMusic" — в джингл победы "audio.jingles.victory" (если
// его ещё нет; старое поле убирается). Редактор переводит его при чтении, как карты. true — документ изменился.
bool upgradeSystemDocument(JsonDocument& system);

// --- записи раздела-списка

// Новый файл раздела без записей.
[[nodiscard]] JsonDocument newSectionDocument(DbSection section);
// Номер записи в массиве по ID; -1 — нет такой.
[[nodiscard]] int recordIndex(const JsonDocument& document, DbSection section, int id);
// ID записей по порядку файла.
[[nodiscard]] std::vector<int> recordIds(const JsonDocument& document, DbSection section);
// Следующий свободный ID: на 1 больше наибольшего (дыры после удаления не занимаются); наибольший уже
// 9999 — первый свободный; 0 — заняты все.
[[nodiscard]] int nextRecordId(const JsonDocument& document, DbSection section);

// Что нужно новой записи, чтобы она разбиралась и проходила проверку ссылок.
struct RecordDefaults {
    std::string name = "?"; // имя новой записи (текстом прямо в данных — решение 3 плана M5)
    int classId = 1; // персонаж — первый класс
    std::string weaponSlot = "weapon"; // оружие — первый слот вида «оружие» из system.json
    std::string armorSlot = "body"; // экипировка — первый слот вида «экипировка»
    std::string accessorySlot = "accessory"; // аксессуар — первый слот вида «аксессуар»
    int enemy = 1; // группа — первый враг
};
[[nodiscard]] RecordDefaults recordDefaults(const data::Database& database, std::string name);
[[nodiscard]] JsonDocument newRecord(DbSection section, int id, const RecordDefaults& defaults);
// Копия записи для вставки: тексты по ключам "str:…" — текстом прямо в данных (иначе правка копии
// меняла бы оригинал), ID — новый.
[[nodiscard]] JsonDocument copyRecord(const JsonDocument& record, int id,
                                      const std::function<std::string(std::string_view)>& text);
// Добавить запись в конец списка (документ — файл раздела). Возвращает её номер.
std::size_t appendRecord(JsonDocument& document, DbSection section, JsonDocument record);
bool removeRecord(JsonDocument& document, DbSection section, int id);

// Поле записи на своё место по порядку ключей раздела (json_utils.hpp: setOrdered).
void setRecordField(JsonDocument& record, DbSection section, std::string_view key, JsonDocument value);

// Расшифровка формулы урона для примера под таблицей имён (решение 1б плана M5d):
// «user.atk * 4 - target.def * 2» → «Атака бьющего × 4 − Защита цели × 2». words — ключ и название
// характеристики; user и target — шаблоны с {0} («{0} бьющего», «{0} цели»), unknown — для ключа,
// которого нет в таблице («{0} — нет в таблице»).
struct FormulaWord {
    std::string key;
    std::string name;
};
[[nodiscard]] std::string explainFormula(std::string_view formula, std::span<const FormulaWord> words,
                                         std::string_view user, std::string_view target, std::string_view unknown);

// Строка списка записей: «#3 Морковка».
[[nodiscard]] std::string recordLabel(const JsonDocument& record,
                                      const std::function<std::string(std::string_view)>& text);

// Разобрать файл раздела движком. Пусто — разбирается; иначе сообщение и путь до поля.
// database — для разделов, которым она нужна (враги, группы: имена переключателей, ссылки команд).
[[nodiscard]] data::DataIssue checkSection(DbSection section, const JsonDocument& document, std::string_view path,
                                           const data::Database* database);

} // namespace rccfrg::editor
