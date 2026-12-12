#pragma once

// Редактор: окно, панели с докингом, проект, редактор карт, плейтест.
// Реализация разнесена по файлам: editor_app.cpp — оболочка (меню, строка окон, проекты, диалоги, раскладка),
// panels.cpp — дерево карт, свойства, палитра тайлов, слои, map_view.cpp — окно карты и инструменты.
//
// Главное окно (решения плана M10): «Карты» слева, карта посередине, «Тайлы» и «Слои» справа — в доке.
// База данных, строки, ресурсы, плагины, свойства карты и событие — плавающие окна поверх него; «Консоль»,
// «Проверка» и «Профайлер» — плавающий док с тремя вкладками. Стыковка — с зажатым Shift.

#include "build_runner.hpp"
#include "console.hpp"
#include "imgui_backend.hpp"
#include "menu_icons.hpp"
#include "message_preview.hpp"
#include "playtest.hpp"
#include "settings.hpp"
#include "tile_images.hpp"

#include <rccfrg/anim/clip_player.hpp>
#include <rccfrg/anim/effect_player.hpp>
#include <rccfrg/audio/audio.hpp>
#include <rccfrg/audio/decode.hpp>
#include <rccfrg/audio/midi.hpp>
#include <rccfrg/build/android_tools.hpp>
#include <rccfrg/core/event_bus.hpp>
#include <rccfrg/core/platform.hpp>
#include <rccfrg/core/resources.hpp>
#include <rccfrg/data/sound_meta.hpp>
#include <rccfrg/editor/assets.hpp>
#include <rccfrg/editor/command_list.hpp>
#include <rccfrg/editor/command_table.hpp>
#include <rccfrg/editor/database_documents.hpp>
#include <rccfrg/editor/event_documents.hpp>
#include <rccfrg/editor/formula_check.hpp>
#include <rccfrg/editor/history.hpp>
#include <rccfrg/editor/inspector.hpp>
#include <rccfrg/editor/migrations.hpp>
#include <rccfrg/editor/plugin_documents.hpp>
#include <rccfrg/editor/project.hpp>
#include <rccfrg/editor/references.hpp>
#include <rccfrg/editor/section_windows.hpp>
#include <rccfrg/editor/tile_ops.hpp>
#include <rccfrg/editor/tilemap_documents.hpp>
#include <rccfrg/gameplay/game_data.hpp>
#include <rccfrg/gameplay/map_lighting.hpp>
#include <rccfrg/gameplay/map_tiles.hpp>
#include <rccfrg/gameplay/parallax.hpp>
#include <rccfrg/gameplay/plugin_shaders.hpp>
#include <rccfrg/gameplay/tile_atlas.hpp>
#include <rccfrg/gameplay/weather.hpp>
#include <rccfrg/physics/collision.hpp>
#include <rccfrg/render/renderer.hpp>
#include <rccfrg/scene/particles.hpp>
#include <rccfrg/shaders/compiler.hpp>
#include <rccfrg/transcode/transcode.hpp>

#include <imgui.h>

#include <array>
#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

union SDL_Event;
struct ImDrawList;
struct ImDrawCmd;

namespace rccfrg::editor {

struct EditorOptions {
    std::string project; // файл *.rccfrg или папка с game.rccfrg; пусто — последний проект
    std::string map; // открыть карту
    std::string newProject; // создать проект из шаблона в этой папке и открыть его
    std::string settingsDir; // папка настроек; пусто — папка данных пользователя
    std::string language; // язык на этот запуск (--lang); пусто — из настроек, при первом запуске — системы
    std::string switchLanguage; // сменить язык на 10-м кадре, как «Вид → Язык» (--switch-lang, проверка CI)
    std::string screenshot; // снимок окна последнего кадра
    int event = 0; // открыть событие текущей карты в окне «Событие»
    std::string newCommand; // с event: открыть форму новой команды этого вида в конце страницы (M16a)
    int command = -1; // с event: открыть форму команды страницы с этим номером (с 1; M16e, предпросмотр [key=…])
    bool mapProperties = false; // открыть окно «Свойства карты» (снимки проверок, M10)
    std::string database; // открыть раздел БД "items" или запись "items:3" — там, где раздел теперь лежит (M14a)
    std::string window; // открыть окно разделов "gameplay", раздел "gameplay:battle" или запись "graphics:particles:1"
    std::string tilemapper; // открыть окно «Тайлмаппер» с тайлмапом (ID; "*" — первый), M11a
    std::string asset; // открыть файл в окне «Ресурсы» (путь от корня проекта)
    std::string profileLog; // показать в окне «Профайлер» сводки из записанного лога плейтеста
    std::string plugins; // открыть окно «Плагины» ("*") и выбрать плагин (ID)
    std::string screenTone; // открыть окно «Тон экрана» с тоном "R,G,B,серость" (снимки проверок, M13a)
    std::string weather; // «Вид → Погода»: "map", "rain", "storm" или "snow", через ":" — сила (снимки проверок, M13b)
    bool parallax = false; // «Вид → Параллакс»: слои параллакса карты в окне карты (снимки проверок, M13c)
    std::string lighting; // «Вид → Освещение и тени» в час "Ч:ММ" (снимки проверок, M13d)
    std::string pluginFilters; // «Вид → Фильтры плагинов»: ID фильтров через запятую (снимки проверок, M13e)
    bool buildGame = false; // открыть окно «Собрать игру…» (снимки проверок)
    bool buildGameRun = false; // и начать сборку, как кнопкой «Собрать»; кадры до её конца не считаются (M12b)
    bool check = false; // проверить проект, вывести ошибки и закрыться (код 1 — ошибки есть)
    bool migrate = false; // перевести проект в новый формат (снаряжение, тайлмапы), сохранить и закрыться
    long frames = 0; // закрыться после N кадров
    bool resave = false; // открыть проект, записать все файлы JSON и закрыться
    bool profile = false; // сводки времени кадра ("##profile") и время долгих операций ("##time") в лог
    // Импорт файлов (M15e, проверки CI): как «Добавить файлы…» в «Ресурсах», в папку importFolder; AAC переводится в
    // Ogg.
    std::vector<std::string> importFiles;
    std::string importFolder = "assets/audio/music";
    std::string convertAsset; // «Перевести в Ogg» звука проекта (путь от корня; M15e, проверки CI)
};

// Папка настроек редактора (с «/» на конце): settingsDir или папка данных пользователя.
[[nodiscard]] std::string settingsDirectory(const std::string& settingsDir);
// Язык редактора на этот запуск: --lang, иначе выбранный в «Вид → Язык», иначе язык системы.
[[nodiscard]] std::string editorLanguage(const EditorOptions& options);

enum class Tool { Pencil, Rectangle, Fill, Eyedropper, Select };

// Слой событий в панели слоёв (как kRegionsLayer — регионы).
inline constexpr int kEventsLayer = -2;

// Место и размер плавающего окна по умолчанию — доли рабочей области главного окна (под меню и строкой окон):
// при первом показе окна и после «Вид → Раскладка по умолчанию». Вызывать перед ImGui::Begin окна.
void defaultWindowRect(float x, float y, float width, float height);
// Фокус окну с ID id (после «###») в течение frames кадров: окно, которое появляется впервые (консоль при
// запуске), забирает фокус себе. Вызывать перед ImGui::Begin окна.
void focusWindowFrames(int& frames, const char* id);

// Что открыто в окне «Событие»: событие карты, общее событие или боевые события группы.
struct EventTarget {
    enum class Kind { None, Map, Common, Troop };
    Kind kind = Kind::None;
    std::string mapId; // для события карты
    int id = 0; // ID события карты, общего события или группы врагов (её боевые события, M6b)
    int page = 0;

    [[nodiscard]] bool empty() const noexcept { return kind == Kind::None; }
};

// Выделение в списке команд: команды first…last одного списка; first == длине списка — строка вставки.
struct CommandSelection {
    JsonPointer list = JsonPointer();
    std::size_t first = 0;
    std::size_t last = 0;
    bool valid = false;
};

// Форма команды поверх окна: правка или вставка рабочей копии одним шагом истории.
struct CommandForm {
    bool open = false;
    bool insert = false;
    std::string path; // файл документа
    JsonPointer list = JsonPointer(); // список команд
    std::size_t index = 0; // номер команды (при вставке — куда)
    JsonDocument command; // рабочая копия
    // Тексты полей с ключом "str:…": указатель поля в команде → текст для таблицы строк.
    std::map<std::string, std::string> texts;
    std::map<std::string, std::string> jsonTexts; // поля JSON: текст, пока его правят
    int routeStep = -1; // выбранный шаг маршрута
    std::string transferMap; // карта мини-карты переноса (кэш)
};

// Записи базы данных в списках выбора.
enum class Record { Actor, Item, Weapon, Armor, Accessory, Troop, State, CommonEvent, Skill, Enemy, Particle };
// Записи вещей вида kind: предметы, оружие, экипировка, аксессуары.
[[nodiscard]] constexpr Record itemRecord(data::ItemKind kind) noexcept {
    switch (kind) {
    case data::ItemKind::Weapon:
        return Record::Weapon;
    case data::ItemKind::Armor:
        return Record::Armor;
    case data::ItemKind::Accessory:
        return Record::Accessory;
    case data::ItemKind::Item:
        break;
    }
    return Record::Item;
}

// Атлас тайлов окна (карта, мини-карта; M11a). Текстуры атласа не удаляются сразу: кадр ImGui мог уже
// сослаться на них. Они уходят в список retired и удаляются до следующего кадра (EditorApp::prepareFrame).
// Графика карты держит указатель на атлас — его не перемещают после построения графики.
class OwnedAtlas {
public:
    OwnedAtlas() = default;
    OwnedAtlas(gameplay::TileAtlas atlas, std::vector<render::Texture>* retired) noexcept
        : m_atlas(std::move(atlas)), m_retired(retired) {}
    OwnedAtlas(OwnedAtlas&& other) noexcept;
    OwnedAtlas& operator=(OwnedAtlas&& other) noexcept;
    OwnedAtlas(const OwnedAtlas&) = delete;
    OwnedAtlas& operator=(const OwnedAtlas&) = delete;
    ~OwnedAtlas() { retire(); }

    [[nodiscard]] const gameplay::TileAtlas& get() const noexcept { return m_atlas; }

private:
    void retire() noexcept;

    gameplay::TileAtlas m_atlas;
    std::vector<render::Texture>* m_retired = nullptr;
};

// Мини-карта в форме переноса: разобранная карта, её таблица тайлов и атлас.
struct MiniMap {
    std::string id;
    std::uint64_t revision = 0;
    std::uint64_t tilemaps = 0; // EditorProject::tilemapsRevision() при сборке
    std::optional<data::MapDef> def;
    data::MapTileTable table;
    OwnedAtlas atlas;
};

// Окно маршрута движения страницы ("movement" с типом "route").
struct RouteForm {
    bool open = false;
    std::string path;
    JsonPointer movement = JsonPointer(); // объект "movement" страницы
    JsonDocument value; // рабочая копия объекта
    int step = -1;
};

// Звук в «Ресурсах» (M15b): длина, волна и теги петли файла. ok — формат распознан.
struct SoundPreview {
    bool ok = false;
    audio::Waveform wave;
    std::optional<audio::LoopPoints> tags; // у MIDI — метка CC111 до конца мелодии, в тиках
    // Мелодия MIDI (M15d): петля в метаданных — в тиках, волна — синтез по SoundFont проекта (без него — пустая).
    std::shared_ptr<const audio::MidiSong> midi;
    bool silent = false; // MIDI без SoundFont: волны нет
    std::optional<audio::WavFormat> wav; // вид файла WAV (M15e): кодек и разрядность — в сводке
    bool aac = false; // звук AAC в assets/ (M15e): игра его не играет — «Перевести в Ogg»
    std::uint64_t bytes = 0; // размер файла: большой WAV — совет перевести в Ogg
};

// SoundFont в «Ресурсах» и в «Технологии → Звук» (M15d): файл разобран в фоне.
struct SoundFontSummary {
    bool ok = false;
    std::string error;
    int presets = 0;
    int drumKits = 0; // пресетов банка 128
    std::vector<std::string> names; // "банк:номер — название"
};

// Что добавить в проект диалогом файла: картинку, звук или SoundFont.
enum class AssetFilter : std::uint8_t { Image, Audio, SoundFont };

// Открытая карта: документ разобран движком, графика построена.
struct MapSession {
    std::string id;
    std::string path;
    // Ключ разбора (EditorProject::mapParseKey), по которому построено всё ниже: файл карты, тайлмапы (новая
    // графика и проходимость — сразу), проверка проекта (ссылки на БД). У карты, которая не разбирается как JSON, номер
    // правки не растёт (0): раньше окно сверялось с ним и разбирало такую карту заново при каждой сверке — дважды
    // за кадр, с предупреждением в консоли каждый раз.
    MapParseKey key;
    bool stale = false; // построить заново при следующей сверке (файлы ресурсов изменились на диске)
    std::optional<data::MapDef> def;
    std::string error; // карта не разбирается — текст ошибки
    std::string errorField; // путь до поля ошибки ("events[2].pages[0].commands[3]"); пусто — не известен
    // Таблица тайлов по назначениям слоёв (Scope::Assigned: рисование кистью её не перестраивает) и атлас из
    // неё (M11a). Графика tiles держит указатели на них — она строится, когда сессия уже на месте (reloadMap).
    data::MapTileTable table;
    OwnedAtlas atlas;
    // Изображения мастер-файлов атласа (реестр ресурсов): изменённый на диске — карта собирается заново.
    std::vector<core::Handle<render::ImageData>> masters;
    gameplay::MapTileGraphics tiles;
    std::optional<physics::PassabilityGrid> passability; // строится по запросу
    // «Вид → Параллакс» (M13c): слои карты и их текстуры; parallaxLayers — слои, по которым они собраны.
    gameplay::Parallax parallax;
    std::vector<data::ParallaxLayer> parallaxLayers;

    struct EventSprite {
        int id = 0;
        int x = 0;
        int y = 0;
        std::string name;
        const gameplay::CharacterSheet* sheet = nullptr; // nullptr — без листа
        int tile = -1; // тайл таблицы вместо листа
        data::Direction direction = data::Direction::Down;
        bool shadow = false; // флажок «тень» первой страницы (M13d)
        std::optional<data::LightSource> light; // свет первой страницы или её тайла
        int soundRadius = 0; // источник звука первой страницы (M15b): радиус в клетках, 0 — источника нет
    };
    std::vector<EventSprite> events;

    [[nodiscard]] static float tileSize() noexcept { return static_cast<float>(data::kTileSize); }
    // Слой тайлов с этим номером (nullptr — регионы, события или номера нет).
    [[nodiscard]] const data::TileLayerDef* layer(int index) const noexcept {
        return def && index >= 0 && static_cast<std::size_t>(index) < def->layers.size()
                   ? &def->layers[static_cast<std::size_t>(index)]
                   : nullptr;
    }
};

class EditorApp {
public:
    EditorApp(core::Window& window, render::Renderer& renderer, EditorOptions options);
    ~EditorApp();
    EditorApp(const EditorApp&) = delete;
    EditorApp& operator=(const EditorApp&) = delete;

    // Главный цикл. Код возврата программы.
    int run();

private:
    enum class Pending { None, Quit, Open, New, Close };
    enum class DialogKind { OpenProject, NewProjectFolder, AddAsset, ImportAssets, PlayRecording };
    // Вкладки палитры «Тайлы» (M11a): то, что назначено выбранному слою.
    enum class PaletteTab { Tilesets, Autotiles, Anitiles, Shadowtiles };
    // Кисти свойств в окне «Тайлмаппер».
    enum class TileBrush { Passage, Sides, Terrain, Select };

    struct DbJsonEdit {
        std::string key;
        std::string text;
        std::uint64_t revision = 0;
        bool dirty = false;
    };
    struct SectionWindowState {
        bool show = false;
        int focus = 0; // кадров, в которые окну ещё дать фокус
        std::string page; // ID раздела (section_windows.hpp); пусто или нет такого — первый раздел окна
        std::string pageSearch; // поиск по разделам: название раздела или надпись его поля
        int record = 0; // запись раздела записей
        std::string search; // поиск записей
        bool scrollToRecord = false; // запись выбрана снаружи — список прокручивается к ней
        std::string focusField; // поле из ошибки — подсветить (путь движка с «.» в начале)
        bool showJson = false;
        // Правка JSON — по записи или файлу ("<файл>#<указатель>"): в разделе бывает два файла (проект и «Система»).
        std::map<std::string, DbJsonEdit, std::less<>> json;
    };

    // --- оболочка (editor_app.cpp)
    void handleEvent(const SDL_Event& event);
    // До кадра ImGui: шрифты превью, перечитать изменённые файлы ресурсов (текстуры удаляются вне кадра).
    void prepareFrame();
    // Удалить текстуры атласов, которые ушли в m_retiredTextures (OwnedAtlas).
    void destroyRetiredTextures();
    // Сменить язык редактора (меню «Вид → Язык»): между кадрами — указатели tr() прежнего языка после
    // смены недействительны. Готовые сообщения на прежнем языке (проверка проекта, ошибка карты, манифесты
    // плагинов, разбор анимации) собираются заново.
    void applyLanguage(const std::string& language);
    void frame();
    void drawMenuBar();
    // Строка окон под меню (решение 6 плана M10, решение 1 плана M14): «База данных», «Геймплей», «Технологии»,
    // «Графика», «Тайлмаппер», «Строки», «Ресурсы», «Плагины».
    void drawWindowBar();
    void loadMenuIcons();
    void drawDockspace();
    void buildDefaultLayout(unsigned int dockspace);
    void drawWelcome();
    void drawModals();
    void handleShortcuts();
    void updateTitle();
    void processDialogResults();

    void requestOpenDialog();
    void requestNewProjectDialog();
    // «Игра → Записать ввод» (M16c): плейтест с записью в папку записей проекта; идёт — запись с этого места.
    void recordInput();
    // «Игра → Воспроизвести запись…»: выбор файла .rccrec и плейтест с ним.
    void requestRecordingDialog();
    // Папка записей ввода проекта: user://recordings/ плеера (папка данных пользователя по ID проекта).
    [[nodiscard]] std::string recordingsDirectory() const;
    // Действие, которое теряет несохранённые изменения: сначала вопрос «Сохранить?».
    void requestPending(Pending action, std::string path = {});
    void runPending();
    // Открыть проект в фоне (шаг M12b): текущий закрывается сразу, «Начало» показывает ход и «Отмена»; готовый
    // проект принимает finishOpen в начале кадра. startup — открытие при запуске: после него — окна из командной
    // строки (--map, --database…).
    void openProject(const std::string& path, bool startup = false);
    // Открыть и дождаться (новый проект из шаблона, --resave). false — не открылся (ошибка показана).
    bool openProjectNow(const std::string& path);
    // Открытие закончилось (или его ждут — wait): проект становится текущим или показывается ошибка.
    bool finishOpen(bool wait);
    void cancelOpen();
    // Окна и выбор из командной строки (проверки CI) — после открытия проекта при запуске.
    void applyStartupOptions();
    bool createProject(const std::string& folder);
    void closeProject();
    bool save();
    void resaveAll();
    void undo();
    void redo();
    void startPlaytest(const std::string& mapId, std::optional<std::pair<int, int>> cell);
    // Сохранить и запустить плеер; при ошибках в проекте — сначала вопрос (решение 4 плана M5c).
    void requestPlaytest(PlaytestStart start);
    void launchPlayer(const PlaytestStart& start);
    void showError(std::string message);

    // --- карта (map_view.cpp)
    void syncMap();
    struct MapLoad;
    // Разобрать карту и построить её сессию; prepared — карта, подготовленная в фоне (m_mapLoad): разбор, таблица и
    // атлас уже есть.
    void reloadMap(MapLoad* prepared = nullptr);
    // Следующая стадия фоновой загрузки карты: true — всё готово (reloadMap с ней).
    [[nodiscard]] bool advanceMapLoad();
    // Что-то читается в фоне: проект, карта, картинки. Такие кадры не считаются для --frames.
    [[nodiscard]] bool loadingInBackground();
    void drawMapWindow();
    void drawMapToolbar();
    void drawMapCanvas();
    void drawMapOverlay(ImDrawList& drawList, const ImVec2& origin);
    static void drawMapCallback(const ImDrawList* list, const ImDrawCmd* cmd);
    void renderMap(const ImDrawCmd& cmd);
    // Тайлы и события карты в текущем виде рендера (мировые пиксели); visible — что видно.
    void drawMapWorld(render::Renderer& renderer, const render::RectF& visible);
    void handleCanvasInput(const ImVec2& origin, bool hovered);
    void fitView(const ImVec2& canvasSize);
    [[nodiscard]] ImVec2 worldToScreen(const ImVec2& origin, float x, float y) const;
    [[nodiscard]] std::optional<std::pair<int, int>> cellAt(const ImVec2& origin, const ImVec2& screen) const;

    // Клетки текущего слоя (тайлы или регионы) как числа.
    [[nodiscard]] std::vector<int> layerCells() const;
    // Изменить клетки текущего слоя: op меняет копию и возвращает задетую область. Пишется в документ
    // и в графику; правка должна идти внутри транзакции m_stroke.
    template <typename Op> void paint(Op&& op);
    void beginStroke(const char* label);
    void endStroke();
    [[nodiscard]] TileBlock currentStamp() const;
    // Штамп мазка (карандаш, прямоугольник, заливка), вызывается внутри мазка (m_stroke): на слое регионов —
    // номер региона, на слое тайлов — кисть в кодах этого слоя. Кисть, собранную на другом слое или карте,
    // переводит по источнику (решение 8 плана M11): недостающие назначения добавляются слою тем же шагом
    // истории; клетки, которым места не хватило или источника нет в тайлмапах карты, пропускаются (в консоль).
    // nullopt — мазка нет.
    [[nodiscard]] std::optional<TileBlock> paintStamp();
    // Источник клетки ref есть в тайлмапах открытой карты (тайлмап в её списке, тайлсет и ячейка палитры,
    // автотайл или анитайл — на месте).
    [[nodiscard]] bool refAvailable(const TileRef& ref);
    // Кисть — блок кодов слоя со списками slots.
    void setStamp(TileBlock stamp, SlotLists slots);
    void pick(int x, int y);
    void copySelection(bool cut);
    void deleteSelection();
    // Буфер вставляется кистью слоя тайлов: тайлы (не регионы).
    [[nodiscard]] bool canPasteClipboard() const;
    void pasteClipboard();
    void setStart(int x, int y);
    void handleEventLayerInput(int x, int y, bool hovered);
    void drawCellEventMenu(int x, int y);

    // --- события на карте (map_events.cpp)
    void openMapEvent(int id);
    int createMapEvent(int x, int y);
    void copyMapEvent(int id);
    void pasteMapEvents(int x, int y);
    void deleteMapEvent(int id);
    void moveMapEvent(int id, int x, int y);
    [[nodiscard]] bool clipboardHas(ClipboardKind kind) const;

    // --- окно «Событие» (event_panel.cpp)
    void drawEventPanel();
    void drawMapEventHeader(const JsonDocument& event, int index);
    // Название, запуск и переключатель общего события id (форма раздела «Общие события» базы данных).
    void drawCommonEventHeader(int id, const JsonDocument& event);
    void drawPageTabs(const JsonDocument& event, const JsonPointer& eventPointer);
    void drawPageSettings(const JsonDocument& page, const JsonPointer& pagePointer);
    void drawPageGraphic(const JsonDocument& page, const JsonPointer& pagePointer);
    void drawPageMovement(const JsonDocument& page, const JsonPointer& pagePointer);
    // Документ и указатель того, что открыто в панели; false — открытого больше нет.
    bool eventTarget(std::string& path, JsonPointer& root);
    // Правка документа path одним шагом истории; change получает документ. Тексты "str:" меняются
    // через m_project->setText — файл строк добавляется в шаг сам.
    template <typename Change> bool editDocument(const std::string& path, const std::string& label, Change&& change);
    // --- сборка игры (build_window.cpp, план M6d)
    void openBuildWindow();
    void drawBuildWindow();
    void drawBuilderHeader(); // значок сборщика и строка о нём — шапка окна «Собрать игру…»
    void startBuild();
    void drawCreateKeyModal();
    [[nodiscard]] EditorSettings::BuildPrefs& buildPrefs();
    // --- плагины (plugins_panel.cpp, план M6c)
    void drawPluginsPanel();
    void drawPluginDetails(std::vector<PluginEntry>& entries, std::size_t index,
                           const data::PluginListProblem& problem);
    // Параметр или аргумент команды плагина: true — значение изменилось.
    bool drawPluginField(const data::PluginField& field, JsonDocument& value);
    void drawPluginCommandForm(const data::PluginDef& plugin, const data::PluginCommandDef& command);
    void drawNewPluginModal();
    bool createPlugin();
    void writePlugins(const std::vector<PluginEntry>& entries, const std::string& label);
    // Манифест плагина папки plugins/<id>/ — с диска, заново при изменении файла (nullptr — нет или
    // ошибка, текст — в error).
    const data::PluginDef* pluginManifest(const std::string& id, std::string* error = nullptr);
    // Команда события "plugin", описанная в манифесте плагина проекта; {nullptr, nullptr} — нет.
    [[nodiscard]] std::pair<const data::PluginDef*, const data::PluginCommandDef*>
    pluginCommandOf(const JsonDocument& command);
    // --- шейдеры плагинов (plugin_shaders.cpp, M13e)
    // Компиляция шейдеров плагинов папки plugins/: при открытии проекта (force) и раз в секунду — тех, чей исходник
    // или манифест изменился (сохранили во внешнем редакторе кода). Ошибки — в лог («Консоль») и в «Проверку».
    void pollPluginShaders(bool force);
    // Ошибки шейдеров строками «Проверки».
    [[nodiscard]] std::vector<gameplay::ProjectIssue> shaderIssues() const;
    // Состояние шейдера по ID (nullptr — ещё не компилировался или его нет в манифестах).
    [[nodiscard]] const shaders::PluginShaderStatus* shaderStatus(std::string_view shaderId) const;
    // Шейдеры плагинов проекта: включённые, с разрешением — ID → определение (для форм команд и страницы).
    [[nodiscard]] std::vector<std::pair<const data::PluginDef*, const data::PluginShaderDef*>>
    projectShaders(std::optional<data::PluginShaderKind> kind) const;
    // Шейдер включённого плагина по ID; nullptr — нет.
    [[nodiscard]] const data::PluginShaderDef* projectShader(std::string_view shaderId) const;
    // Выбор шейдера вида kind (форма «Фильтр экрана», материал страницы); allowNone — с пунктом «нет» (пустой ID).
    bool shaderCombo(const char* label, data::PluginShaderKind kind, std::string& shaderId, bool allowNone);
    // Параметры шейдера по манифесту: число — поле с пределами, цвет — выбор цвета; нет значения — по умолчанию.
    // params — объект (пустой — все по умолчанию). true — изменён.
    bool drawShaderParams(const data::PluginShaderDef& def, JsonDocument& params);
    // --- фокус клавиатуры у кадра (key_focus.cpp, решение 8 плана M6c)
    // Сразу после InvisibleButton кадра: щелчок по нему даёт фокус, Esc, щелчок вне, ввод текста —
    // забирают. Пока фокус у кадра, стрелки, Tab и Esc принадлежат ему. true — фокус у кадра.
    bool frameKeyFocus();
    // Нажатие (с повтором) клавиши кадра с фокусом.
    [[nodiscard]] bool frameKeyPressed(ImGuiKey key) const;
    static void drawFocusRing(ImDrawList& draw, ImVec2 min, ImVec2 max);
    // Ошибка разбора открытого: сообщение и путь поля (пусто — ошибки нет).
    [[nodiscard]] data::DataIssue eventError();
    [[nodiscard]] SummaryContext summaryContext();
    [[nodiscard]] CommandDefaults commandDefaults();

    // --- общие события: раздел базы данных (common_events.cpp, решение 3 плана M10)
    void drawCommonEventList();
    void drawCommonEventForm();
    void createCommonEvent();
    void deleteCommonEvent(int id);
    // Раздел «Общие события» базы данных с выбранным событием id.
    void openCommonEventRecord(int id);
    // Команды общего события id — в окне «Событие».
    void openCommonEvent(int id);

    // --- список команд и формы (command_editor.cpp)
    void drawCommandList(const std::string& path, const JsonPointer& root, const std::string& errorPath);
    void commandListKeys(const std::string& path, const std::vector<CommandRow>& rows);
    // Строки списка команд root документа path — из кэша, пока документ не изменился.
    const std::vector<CommandRow>& cachedCommandRows(const std::string& path, const JsonPointer& root,
                                                     const JsonDocument& document);
    void selectRow(const CommandRow& row, bool extend);
    [[nodiscard]] bool rowSelected(const CommandRow& row) const;
    void openPalette(const std::string& path);
    void drawPalette();
    void openCommandForm(std::string path, JsonPointer list, std::size_t index, JsonDocument command, bool insert);
    void insertCommand(const std::string& path, const JsonPointer& list, std::size_t index, JsonDocument command);
    void applyCommandForm();
    void drawCommandForm();
    void drawFields(const CommandDesc& desc, JsonDocument& command);
    bool drawField(const FieldDesc& field, JsonDocument& command, const JsonPointer& at);
    bool drawTextField(const char* label, JsonDocument& object, std::string_view key, const JsonPointer& at,
                       bool multiline, bool markup);
    void drawTextForm(JsonDocument& command);
    void drawChoiceForm(JsonDocument& command);
    void drawTransferForm(JsonDocument& command);
    void drawMoveRouteForm(JsonDocument& command);
    void drawShopForm(JsonDocument& command);
    bool drawConditionEditor(JsonDocument& condition, bool page);
    bool drawRouteEditor(JsonDocument& owner, int& selected, bool command);
    void drawRouteForm();
    void copyCommands(const std::string& path, bool cut);
    void pasteCommands(const std::string& path);
    void deleteCommands(const std::string& path);
    // Выбор записей: переключатель, переменная, запись БД, карта.
    bool switchCombo(const char* label, JsonDocument& value);
    bool variableCombo(const char* label, JsonDocument& value);
    bool recordCombo(const char* label, Record kind, int& id);
    [[nodiscard]] std::string recordName(Record kind, int id);
    bool mapCombo(const char* label, std::string& mapId);
    bool fileCombo(const char* label, const char* folder, std::string& file); // звук или музыка: «▶», «+»
    // Текст поля для показа в форме (ключ "str:" — текст из таблицы строк или из правок формы).
    [[nodiscard]] std::string formText(const JsonPointer& at, const std::string& value);
    void drawMiniMap(const std::string& mapId, int& x, int& y);
    void drawMessagePreview(const gameplay::MessageRequest& request);
    // Предпросмотр экрана «Ввод имени» (M16a) в форме команды "name-input": портрет, нынешнее имя, предел длины.
    void drawNameInputPreview(const JsonDocument& command);
    void refreshStringUses();

    // --- ресурсы: картинки, звук, листы, иконки (asset_widgets.cpp)
    // recursive — и из подпапок (значок игры: assets/system/icon.png).
    [[nodiscard]] std::vector<std::string> assetFiles(const std::string& folder, bool audio, bool recursive = false);
    void requestAddAsset(unsigned int widget, const std::string& folder, bool audio);
    void requestAddAsset(unsigned int widget, const std::string& folder, AssetFilter filter);
    void addAsset(const std::string& source);
    bool takeAddedAsset(unsigned int widget, std::string& file);
    void playAudio(const std::string& file, bool music, float volume = 1.0f, float pitch = 1.0f);
    // Звук редактора (поднимается по первому «▶»): петли и громкость звуков — из документов проекта, с
    // несохранёнными правками (M15b).
    audio::AudioSystem& editorAudio();
    // Метаданные звука file (путь от корня) из документа проекта; ошибка разбора — в error.
    data::SoundMeta soundMetaOf(const std::string& file, std::string* error = nullptr);
    // Записать метаданные звука шагом истории; по умолчанию — файла метаданных нет. series — ключ серии шагов.
    void setSoundMeta(const std::string& file, const data::SoundMeta& meta, std::string series = {});
    void drawSoundPreview(const std::string& path);
    // «Перевести в Ogg» (M15e): у WAV, FLAC и AAC — кнопка, во время перевода — его ход.
    void drawConvertToOgg(const std::string& path, const SoundPreview& preview);
    // SoundFont (M15d): сводка файла (nullptr — ещё читается), превью в «Ресурсах», поле «Технологии → Звук».
    [[nodiscard]] const SoundFontSummary* soundFontSummary(const std::string& path);
    void drawSoundFontPreview(const std::string& path);
    bool drawSoundFontField(const char* label, JsonDocument& audio, const std::string& key,
                            std::span<const std::string_view> order);
    bool drawSoundWave(const std::string& path, const SoundPreview& preview, data::SoundMeta& meta);
    bool audioCombo(const char* label, const std::string& folder, std::string& file, bool allowNone);
    // preview — картинка под списком (форма врага показывает свою — на фоне боя).
    bool imageCombo(const char* label, const std::string& folder, std::string& file, bool allowNone,
                    bool preview = true, bool recursive = false);
    [[nodiscard]] const std::vector<std::string>& sheetNames();
    void drawSheetFrame(const std::string& sheet, data::Direction direction, float side);
    bool sheetCombo(const char* label, std::string& sheet, bool allowNone);
    bool iconPicker(const char* label, int& icon);

    // --- панель «Профайлер» и горячая перезагрузка плейтеста (profiler_panel.cpp, план M6e)
    void drawProfilerPanel();
    void drawProfilerResources(const std::vector<core::ResourceInfo>& resources);
    // «Игра → Обновить запущенную игру» (F6): сохранить изменённое и отправить плееру команду перезагрузки.
    void reloadPlaytest();

    // --- панель «Ресурсы» и метаданные листов персонажей (assets_panel.cpp, план M6e)
    void drawAssetsPanel();
    void drawAssetTree();
    void drawAssetDetails(const std::string& path);
    void drawAssetPreview(const std::string& path);
    void drawAssetUses(const std::string& path);
    void drawAssetLicense(const std::string& path);
    void drawAssetActions(const std::string& path);
    void drawRenameAssetModal();
    void drawSheetMetaForm(const std::string& sheet);
    // Клипы листа: правка рабочей копии meta; true — изменилась.
    bool drawSheetClips(JsonDocument& meta, const data::CharacterSheetDef& def, const render::Texture& texture);
    // Опора перетаскиванием на кадре; true — изменилась (записано в meta).
    bool drawSheetAnchor(JsonDocument& meta, const data::CharacterSheetDef& def, const render::Texture& texture);
    // Проигрыватель клипов движка в четырёх направлениях на клетке тайлсета, в масштабе игры.
    void drawSheetPreview(const data::CharacterSheetDef& def, const render::Texture& texture);
    // Открыть файл в панели «Ресурсы».
    void openAsset(const std::string& path);
    // Перевод звука в Ogg Vorbis в фоне (M15e): импорт AAC (из «Ресурсов» или поля выбора файла) и «Перевести в Ogg».
    struct SoundConversion {
        bool import = true; // импорт AAC; иначе — «Перевести в Ogg» файла проекта
        std::string source; // импорт — путь на диске, перевод — путь от корня проекта
        std::string folder; // импорт — папка проекта
        unsigned int widget = 0; // импорт из поля выбора файла — виджет, которому отдать файл (0 — «Ресурсы»)
        std::string root; // корень проекта, для которого начат перевод: открыли другой — результат не нужен
        std::shared_ptr<std::atomic<float>> progress;
        core::Future<transcode::ConvertResult> result;
    };
    void requestImportAssets();
    void importAssets(const std::vector<std::string>& sources);
    // Перевод в Ogg в фоне (M15e): импорт AAC source в папку folder (widget — поле выбора файла, 0 — «Ресурсы») и
    // «Перевести в Ogg» звука проекта path. Готовые — в начале кадра; окно хода перевода — пока идут.
    void startSoundImport(const std::string& source, const std::string& folder, unsigned int widget);
    void startSoundConversion(const std::string& path);
    [[nodiscard]] const SoundConversion* soundConversion(const std::string& path) const;
    void updateSoundConversions();
    void drawSoundConversions();
    // Ссылки данных на файлы и неиспользуемые — по последней проверке проекта.
    void updateAssetRefs();
    // Файлы на диске изменились (импорт, переименование, сохранение метаданных): список заново, изменённые
    // текстуры — перечитать (перед следующим кадром), карта — заново.
    void assetsChanged();

    // --- база данных (database_panel.cpp, database_fields.cpp)
    // Записи раздела: ID и надпись «#ID имя». Список держится, пока проект не изменился (M7b: в большом
    // проекте собирать его каждый кадр для каждого поля-ссылки — заметная доля кадра).
    [[nodiscard]] const std::vector<std::pair<int, std::string>>& dbRecords(DbSection section);
    [[nodiscard]] std::string dbRecordName(DbSection section, int id);
    bool dbRecordCombo(const char* label, DbSection section, int& id, bool allowNone);
    // Открыть раздел page окна window (решение 8 плана M14): запись id раздела записей, поле field (путь движка) —
    // подсвечено. false — нет такого раздела.
    bool openSection(SectionWindow window, std::string_view page, int id = 0, std::string field = {});
    // Запись раздела базы данных — там, где раздел теперь лежит (анимации и частицы — «Графика»).
    void openRecord(DbSection section, int id, std::string field = {});
    // Поле файла (ключ верхнего уровня key, у блока "time" — и subkey) — раздел окна, который его правит.
    bool openField(FieldFile file, const std::string& key, const std::string& subkey, std::string field);
    [[nodiscard]] SectionWindowState& windowState(SectionWindow window) {
        return m_windows[static_cast<std::size_t>(window)];
    }
    // Раздел, открытый в окне (пустой ID или нет такого — первый).
    [[nodiscard]] const WindowPage& currentPage(SectionWindow window);
    // Раздел записей, который сейчас рисуется (формы снаряжения берут из него вид слотов); nullopt — не записей.
    [[nodiscard]] std::optional<DbSection> drawnRecordSection();
    // Окно разделов (section_window.cpp): слева поиск и разделы (у раздела записей — ещё список записей), справа форма.
    void drawSectionWindow(SectionWindow window);
    [[nodiscard]] bool pageMatches(const WindowPage& page, const std::string& search);
    void drawPageList(SectionWindow window, const WindowPage& current);
    void drawPageForm(const WindowPage& page);
    // Раздел полей: группы «Системы» и файла проекта — формы по описаниям полей, правка — шаг истории над файлом.
    void drawFieldsPage(const WindowPage& page);
    void drawFieldGroup(const WindowPage& page, const FieldGroup& group);
    [[nodiscard]] std::string fieldFilePath(FieldFile file) const;
    // «Графика → Шейдеры плагинов» (M13e): шейдеры включённых плагинов, состояние компиляции и ошибки.
    void drawPluginShadersPage();
    // Поля файла проекта (project_fields.cpp): ID, язык, стартовая точка, шрифт, скин окон, значок, сборка.
    bool drawProjectField(const DbField& field, const char* label, JsonDocument& object,
                          std::span<const std::string_view> order);
    // --- выключатели возможностей (features_page.cpp, M14b)
    // Выключатели проекта — из документа файла проекта (сразу после правки, без ожидания проверки).
    [[nodiscard]] const data::Features& projectFeatures();
    // Возможность работает (с той, без которой не работает); неизвестный ID — да.
    [[nodiscard]] bool featureOn(std::string_view id);
    // Включить или выключить возможность — шаг истории над файлом проекта.
    void setFeature(std::string_view id, bool enabled);
    // Выключатель в объекте "features" рабочей копии файла проекта: пишется только выключенное.
    static void writeFeature(JsonDocument& project, std::string_view id, bool enabled,
                             std::span<const std::string_view> order);
    // Блок выключенной возможности id: строка «… выключена» с кнопками «Включить» и «К выключателю», дальше — серое
    // до endFeatureBlock. true — выключена (endFeatureBlock(true) закрывает серое).
    bool beginFeatureBlock(std::string_view id);
    void endFeatureBlock(bool disabled);
    // Раздел «Возможности» окна: флажки области field.values с описаниями (поле "features" файла проекта).
    bool drawFeatures(const DbField& field, JsonDocument& object, std::span<const std::string_view> order);
    data::Features m_features;
    std::uint64_t m_featuresRevision = ~std::uint64_t{0};
    const EditorProject* m_featuresProject = nullptr;
    // «Технологии → Управление» (M16b): страницы сетки букв ("controls.letterPages" файла проекта) с предпросмотром
    // экрана «Ввод имени» (страница предпросмотра — m_letterPreviewPage).
    bool drawLetterPages(const char* label, JsonDocument& project, std::span<const std::string_view> order);
    void drawLetterGridPreview(const std::vector<data::LetterPage>& pages);
    int m_letterPreviewPage = 0;
    // «Технологии → Управление» (M16d): раскладка проекта ("controls.bindings" — разница со встроенной раскладкой) —
    // таблица действий (свои и плагинов) с клавишами и кнопками, порог долгого нажатия, «Сбросить к встроенной».
    bool drawKeyBindings(const char* label, JsonDocument& project, std::span<const std::string_view> order);
    // «Графика → Подсказки кнопок» (M16e): свой лист значков ("buttonPrompts" файла проекта) — картинка и клетка — и
    // предпросмотр всех видов значков.
    bool drawButtonPrompts(const char* label, JsonDocument& project, std::span<const std::string_view> order);
    // Стартовая точка: карта, клетка на мини-карте, направление.
    bool drawStartPoint(JsonDocument& object, const std::string& key, std::span<const std::string_view> order);
    // Значок игры (рабочая копия файла проекта); true — изменился.
    bool drawGameIcon(const char* label, JsonDocument& project, std::span<const std::string_view> order);
    // Поля "build" рабочей копии файла проекта — общие для окна «Собрать игру…» и «Технологии → Сборка»: версия,
    // автор и отбор файлов или (android) ID пакета и номер версии APK. true — изменились.
    bool drawBuildFields(JsonDocument& project, bool android);
    void drawRecordList(DbSection section);
    // Записи раздела с ошибкой по последней проверке: флаг по номеру записи в списке документа.
    [[nodiscard]] std::vector<bool> brokenRecords(const std::string& path, DbSection section, std::size_t count);
    void createRecord(DbSection section, bool copy);
    void drawDeleteRecordModal();
    void drawObjectIssues(const std::string& path, const std::string& prefix);
    // Записать рабочую копию value по указателю pointer документа path одним шагом истории (вместе с
    // текстами "str:" из m_dbTextWrites).
    void commitObject(const std::string& path, const JsonPointer& pointer, const JsonDocument& value,
                      const std::string& label);
    void drawRecordForm(DbSection section);
    // JSON записи или файла раздела (pointer пустой — весь файл): правка с проверкой разборщиком; section — для
    // проверки разделов базы данных, nullopt — файл проекта (проверка data::parseProject).
    void drawRecordJson(std::optional<DbSection> section, const std::string& path, const JsonPointer& pointer);
    void drawNamesTable();
    // Строки вкладки раздела «Имена» (ID, имя) и число мест у имени — из кэша до правки проекта.
    [[nodiscard]] const std::vector<std::pair<int, std::string>>& nameRows(NameKind kind);
    [[nodiscard]] std::size_t nameUseCount(NameKind kind, const std::string& name);
    void renameName(NameKind kind, int id, const std::string& name);
    bool textAreaField(const char* label, const std::string& current, std::string& result);
    bool doubleField(const char* label, double current, double& result);
    bool intInput(const char* label, JsonDocument& object, std::string_view key, int min, int max, int fallback,
                  std::span<const std::string_view> order, int step = 1);
    bool dbTextField(const char* label, JsonDocument& object, std::string_view key, bool multiline, bool optional,
                     std::span<const std::string_view> order);
    bool drawDbFields(std::span<const DbField> fields, std::span<const std::string_view> order, JsonDocument& object);
    bool drawDbField(const DbField& field, JsonDocument& object, std::span<const std::string_view> order);
    bool drawRefList(const char* label, JsonDocument& object, const std::string& key, DbSection section,
                     std::span<const std::string_view> order);
    // Слот снаряжения из system.json; kind — только слоты этого вида (оружие, экипировка, аксессуары).
    bool slotCombo(const char* label, std::string& slot, std::optional<data::ItemKind> kind = std::nullopt);
    // Вещи набора: экипировка и аксессуары.
    bool drawSetItems(JsonDocument& object, const std::string& key, std::span<const std::string_view> order);
    bool elementCombo(const char* label, std::string& element, bool attack);
    bool drawExpCurve(JsonDocument& object, const std::string& key, std::span<const std::string_view> order);
    bool drawParamCurves(JsonDocument& object, const std::string& key, std::span<const std::string_view> order);
    bool drawParamBonuses(JsonDocument& object, const std::string& key, std::span<const std::string_view> order);
    bool drawEffects(JsonDocument& object, const std::string& key, std::span<const std::string_view> order);
    bool drawTraits(JsonDocument& object, const std::string& key, std::span<const std::string_view> order);
    bool drawLearnings(JsonDocument& object, const std::string& key, std::span<const std::string_view> order);
    bool drawStartEquipment(JsonDocument& object, const std::string& key, std::span<const std::string_view> order);
    bool drawFootsteps(JsonDocument& object, const std::string& key, std::span<const std::string_view> order);
    // Эффекты звука (M15c, effects_panel.cpp): пресеты «Технологии → Звук» с прослушиванием, акустика проекта и карты,
    // выбор пресета (noneTerm — термин пункта «без пресета»; nullptr — такого пункта нет). Выбор — новый ID.
    bool drawSoundEffects(JsonDocument& audio, const std::string& key, std::span<const std::string_view> order);
    bool drawProjectAcoustics(const char* label, JsonDocument& audio, const std::string& key,
                              std::span<const std::string_view> order);
    void drawMapAcoustics(const JsonDocument& map);
    bool drawAcousticsBuses(data::AcousticsDef& acoustics);
    std::optional<std::string> effectPresetCombo(const char* label, const std::string& current, const char* noneTerm);
    // Прослушать файл через пресет (шина звуков мира редактора); preset == nullptr — без эффекта.
    void listenEffect(const std::string& file, const data::EffectPresetDef* preset);
    bool drawIdNameList(JsonDocument& object, const std::string& key, std::span<const std::string_view> order,
                        bool elements);
    bool drawFormulaParams(JsonDocument& object, const std::string& key, std::span<const std::string_view> order);
    // Имена в формулах (key → подпись) по таблице "battle.params" из документа system.json.
    [[nodiscard]] std::vector<FormulaWord> formulaWords();

    // --- формы боя: навыки, состояния, враги (battle_fields.cpp, M6a)
    bool drawDamage(JsonDocument& skill, const std::string& key, std::span<const std::string_view> order);
    // Поле формулы: правка — по окончании ввода; live — текст, пока его правят (для проверки на лету).
    bool formulaField(const char* label, const std::string& current, std::string& result, std::string& live);
    void drawFormulaError(const std::string& formula, const script::ExpressionError& error);
    // Боец «Проверки»: персонаж с уровнем или враг; true — выбор сменился.
    bool fighterPicker(const char* id, const char* label, bool& enemy, int& recordId, int& level);
    [[nodiscard]] std::optional<Fighter> checkFighter(bool enemy, int recordId, int level,
                                                      const std::map<std::string, int>& edits);
    void drawFormulaCheck(const data::SkillDamage& damage, const DamageEstimate& estimate,
                          const std::optional<Fighter>& user, const std::optional<Fighter>& target);
    [[nodiscard]] script::ExpressionEngine& formulaEngine();
    bool drawSkillAnimation(const char* label, JsonDocument& object, const std::string& key,
                            std::span<const std::string_view> order);
    bool drawStateTurns(JsonDocument& object, const std::string& key, std::span<const std::string_view> order);
    bool drawSlip(JsonDocument& object, const std::string& key, std::span<const std::string_view> order);
    bool drawEnemyImage(const char* label, JsonDocument& object, const std::string& key,
                        std::span<const std::string_view> order);
    // Враг на фоне боя (system.json "battle.background") в кадре 1280×720 — тем же размером, что в бою.
    void drawBattlePreview(const std::string& image);
    bool drawEnemyParams(JsonDocument& object, const std::string& key, std::span<const std::string_view> order);
    bool drawDrops(JsonDocument& object, const std::string& key, std::span<const std::string_view> order);
    bool drawEnemyActions(JsonDocument& enemy, const std::string& key, std::span<const std::string_view> order);
    // Условия действия врага — во всплывающей форме; true — изменились.
    bool drawActionCondition(JsonDocument& action);
    // «ход 2 + 3n, HP ≤ 50 %» — сводка условий действия врага.
    [[nodiscard]] std::string actionConditionSummary(const JsonDocument& condition);
    // Подпись параметра: из строк проекта ("param.attack"), иначе — термин редактора.
    [[nodiscard]] std::string paramName(std::string_view key);
    // Кнопка «Тестовый бой» формы врага: с первой группой, где он есть.
    void drawEnemyTestBattle(int enemyId);

    // --- группы врагов (troop_panel.cpp, M6b)
    bool drawBattleBack(const char* label, JsonDocument& object, const std::string& key,
                        std::span<const std::string_view> order);
    // Расстановка врагов по фону боя 1280×720 перетаскиванием и список врагов.
    bool drawTroopMembers(JsonDocument& troop, const std::string& key, std::span<const std::string_view> order);
    // Сводка страниц боевых событий; правка — в панели «Событие».
    bool drawTroopPages(JsonDocument& troop, const std::string& key, std::span<const std::string_view> order);
    [[nodiscard]] std::string troopConditionSummary(const JsonDocument& conditions, const JsonDocument& troop);
    [[nodiscard]] std::string enemyImageOf(int enemy);
    [[nodiscard]] std::string enemyNameOf(int enemy);
    void openTroopEvents(int troop, int page);
    void drawTroopEvents(const std::string& path, const JsonPointer& root, const JsonDocument& troop,
                         const std::string& errorPath);
    void drawTroopPageSettings(const std::string& path, const JsonDocument& troop, const JsonDocument& page,
                               const JsonPointer& pagePointer);
    // --- анимации (animation_panel.cpp, M6b)
    bool drawCellSize(const char* label, JsonDocument& animation, std::span<const std::string_view> order);
    bool drawAnimationFrames(JsonDocument& animation, std::span<const std::string_view> order);
    // Предпросмотр: кадр 1280×720 с целью и ячейками; true — ячейку перетащили (сдвиг записан в кадр).
    bool drawAnimationPreview(JsonDocument& animation);
    // Перейти к шагу step без звука (проигрыватель — с начала); один шаг — со звуком или без.
    void animationSeek(int step);
    void animationTick(bool sound);

    // --- частицы (particle_panel.cpp, M13a)
    // Эмиттер записи раздела «Частицы»: живой предпросмотр и инспектор; true — эмиттер изменился.
    bool drawParticleEmitter(JsonDocument& record, std::span<const std::string_view> order);
    // Частицы предпросмотра — шаги и рисование в цель (после beginFrame, до прохода интерфейса).
    void renderParticlePreview();

    // --- «Вид → Тон экрана» (tone_preview.cpp, M13a)
    // Окно тона: каналы, серость, готовые тона; пока оно открыто, окно карты показывает карту с этим тоном.
    void drawTonePanel();
    // Карта с тоном — в цель (после beginFrame, до прохода интерфейса): мир окна карты, затем матрица тона.
    void renderTonePreview();
    void destroyTonePreview();
    // «Вид → Погода» (M13b, weather_preview.cpp): шаги погоды — каждый кадр, частицы — в конце drawMapWorld.
    void setWeatherPreview(std::string_view option);
    [[nodiscard]] data::WeatherSetting wantedPreviewWeather() const;
    void updateWeatherPreview();
    void drawWeatherPreview(render::Renderer& renderer, const render::RectF& visible);
    void drawWeatherMenu();
    // Поля погоды: вид, сила (кроме «нет»), эффект «на весь экран» (для "effect"). true — изменилась.
    bool weatherFields(data::WeatherSetting& weather);
    // Время суток «Системы» (M13d): длина суток, начало, переменная часа (clock) или кривая суток — ключи и полоса
    // суток (с M14a — два раздела окон).
    bool drawDayTime(JsonDocument& object, const std::string& key, std::span<const std::string_view> order, bool clock);
    // Полоса суток: цвет окружения по часам, высота солнца линией, ключи метками; час предпросмотра — чертой.
    void drawDayStrip(std::span<const data::DayKey> curve);
    // Эффект частиц для погоды — только с флажком «на весь экран».
    bool weatherEffectCombo(const char* label, int& id);
    // Тон показывается: окно открыто, карта открыта и цель готова.
    [[nodiscard]] bool tonePreviewShown() const noexcept;

    // --- палитра «Тайлы» и «Заменить тайл…» (tile_palette.cpp, M11a)
    void drawTilesetTab(const data::TileLayerDef& layer);
    void drawItemTab(const data::TileLayerDef& layer, data::CellKind kind);
    // Вкладка «Тенетайлы» палитры (доработка M13d): тенетайлы слоя значками; щелчок — кисть мультитайла целиком.
    void drawShadowtileTab(const data::TileLayerDef& layer);
    // Кисть тенетайла назначения slot слоя: его части прямоугольником (пустые ячейки палитры — пустые клетки).
    [[nodiscard]] TileBlock shadowtileStamp(const data::TileLayerDef& layer, int slot) const;
    void openReplaceTile();
    // Значения окна «Заменить тайл…», которых нет в тайлмапах открытой карты, — заново (карта сменилась).
    void fitReplaceTile();
    void drawReplaceTileWindow();
    // Кнопка с источником клетки (тайл, автотайл, анитайл или пусто) и окно выбора из тайлмапов карты; anitiles —
    // и анитайлы, autotiles — и автотайлы. true — выбрали другое.
    bool tileRefPicker(const char* id, TileRef& value, bool autotiles, bool anitiles);
    // Подпись источника: «тайл «Луг» (3, 2)», «автотайл «Вода»», «анитайл «Цветы»», «пусто».
    [[nodiscard]] std::string tileRefLabel(const TileRef& ref);
    // Нарисовать источник ref (тайлмапы проекта, мастер-файлы — текстурами кэша) в квадрате [a, a + size).
    void drawTileRef(ImDrawList& list, const TileRef& ref, ImVec2 a, float size);
    // Мастер-файлы тайлмапа: текстуры из кэша ресурсов по порядку "images" (непрочитанные читаются в фоне).
    [[nodiscard]] MasterSet masterSet(const data::TilemapDef& tilemap);
    // Картинка и лист персонажа для окон без ожидания диска (шаг M12b): в кэше — они; нет — читаются в фоне, а пока —
    // ошибка «Чтение картинки…» и loading = true (окно рисует на их месте рамку-заглушку или ничего).
    [[nodiscard]] data::LoadResult<render::Texture> textureFor(const std::string& path, bool* loading = nullptr);
    [[nodiscard]] data::LoadResult<const gameplay::CharacterSheet*> sheetFor(const std::string& name,
                                                                             bool* loading = nullptr);

    // --- окно «Тайлмаппер» (tilemapper_panel.cpp, M11a)
    void openTilemapper(const std::string& id);
    void drawTilemapper();
    void drawTilemapperList();
    void drawTilemapperFields(const data::TilemapDef& tilemap);
    void drawTilemapperSection(const data::TilemapDef& tilemap);
    void drawTilesetSection(const data::TilemapDef& tilemap, const MasterSet& masters);
    void drawAutotileSection(const data::TilemapDef& tilemap, const MasterSet& masters);
    void drawAnitileSection(const data::TilemapDef& tilemap, const MasterSet& masters);
    void drawShadowtileSection(const data::TilemapDef& tilemap, const MasterSet& masters);
    // Мастер-файл с сеткой 48×48: щелчок (и рамка — rect) по ячейке; возвращает выбранную ячейку или nullopt.
    // highlight(column, row) — подсветка ячеек (занятые блоки автотайлов, кадры анитайла).
    struct MasterPick {
        data::ImageCell first;
        data::ImageCell last; // конец рамки (включительно)
        bool shift = false;
    };
    std::optional<MasterPick> drawMasterImage(const data::TilemapDef& tilemap, const MasterSet& masters, bool rect,
                                              const std::function<ImU32(int column, int row)>& highlight);
    // Кисти свойств и поля выбранного (режим «Свойства»): палитра columns × rows, props(column, row) — свойства
    // ячейки (nullptr — пусто), set(column, row, props) — записать.
    void drawPropsBrushes();
    // Записать тайлмап after одним шагом истории; если правка отнимает у карт нарисованное (решение 4 плана
    // M11) — сначала вопрос.
    void commitTilemap(const data::TilemapDef& after, const std::string& label);
    void drawTilemapLossModal();
    // Поля свойств тайла (проходимость, стороны, terrain-тег); true — изменились.
    bool drawTileProps(data::TileProps& props);

    // --- строки проекта (strings_panel.cpp)
    void openStrings(const std::string& key);
    void drawStringsPanel();

    // --- проверка проекта (check_panel.cpp)
    void checkAfterEdits();
    [[nodiscard]] std::string mapIdByFile(const std::string& file);
    // Место в данных для людей: «Карта «Луг» · событие 3 «Пчеловод» · стр. 1 · команда «Предметы»».
    [[nodiscard]] std::string siteLabel(const std::string& file, const JsonPointer& pointer);
    void openSite(const std::string& file, const JsonPointer& pointer);
    void openIssue(const gameplay::ProjectIssue& issue);
    void drawCheckPanel();
    void openJsonFile(const std::string& file);
    // Файл path есть, но не разбирается как JSON (EditorProject::broken): сообщение и кнопка окна «JSON
    // файла», где его исправляют. true — так и есть: формы и «Создать» на месте файла не показывать (новый
    // документ затёр бы файл при сохранении, а отмена — удалила).
    bool drawBrokenFile(const std::string& path);
    void drawJsonFileWindow();
    void drawPlaytestQuestion();

    // --- тестовый бой (test_battle.cpp)
    void openTestBattle(int troop);
    void drawTestBattle();
    // Перевод проекта в новый формат (тайлсеты в тайлмапы, M11a; снаряжение по видам, M5d).
    void openMigration();
    void drawMigrationModal();
    void drawTilesetMigrationModal();

    // --- панели (panels.cpp)
    void drawMapTree();
    void drawMapTreeNode(const data::MapIndex& index, const data::MapIndexEntry& entry);
    // Окно «Свойства карты» открытой карты (решение 6 плана M10).
    void openMapProperties();
    void drawMapProperties();
    void drawMapParallax(const JsonDocument& map);
    void drawMapAmbience(const JsonDocument& map); // фон карты по умолчанию (M15a)
    void drawMapLighting(const JsonDocument& map);
    void drawTilePalette();
    void drawLayers();
    // «Тайлмапы» окна «Свойства карты» и назначения выбранного слоя в окне «Слои» (M11a).
    void drawMapTilemaps(const JsonDocument& map);
    void drawLayerSlots(const data::TileLayerDef& layer);
    [[nodiscard]] std::string slotLabel(data::CellKind kind, const data::LayerSlot& slot);
    void createMap(const std::string& parent);
    void deleteMap(const std::string& id);
    void selectMap(const std::string& id);
    // Правка документа текущей карты одним шагом истории.
    template <typename Change> bool editMap(const char* label, Change&& change);
    // Поле ввода, правка которого применяется по окончании ввода (Enter, уход фокуса).
    bool textField(const char* label, const std::string& current, std::string& result);
    bool intField(const char* label, int current, int& result, int step = 1);
    // --- инспектор по описанию типа (inspector.cpp, шаг M12e)
    // Правка поля инспектора: путь JSON поля (у вложенного — с путём структуры) и новое значение.
    struct InspectorEdit {
        std::string path;
        const core::FieldInfo* field = nullptr;
        core::Value value;
    };
    // Виджет одного поля по виду и атрибутам; current — текущее значение. Правка — новое значение.
    std::optional<core::Value> inspectorField(const core::FieldInfo& field, const core::Value& current);
    // Все поля типа по документу (defaults — объект типа со значениями по умолчанию); вложенные структуры —
    // раскрывающимися узлами. Правка — одна за кадр.
    std::optional<InspectorEdit> drawInspector(const core::TypeInfo& type, const JsonDocument& document,
                                               const void* defaults, const std::string& prefix = {});
    // Поля объекта object типа type в памяти (скаляры и перечисления). true — какое-то изменилось.
    bool inspectObject(const core::TypeInfo& type, void* object);
    // Свет (M13d): флажок «Свет» (подсказка hint) и поля источника. true — изменился.
    // Источник звука страницы (M15b): флажок и поля; без файла источника нет.
    bool soundSourceFields(std::optional<data::SoundSource>& sound);
    bool lightFields(std::optional<data::LightSource>& light, const char* hint);
    [[nodiscard]] const data::MapIndex& mapIndex();
    [[nodiscard]] std::string mapDisplayName(const std::string& id);

    core::Window& m_window;
    render::Renderer& m_renderer;
    EditorOptions m_options;
    // Проект, который открывается в фоне (openProject).
    struct Opening {
        std::string path;
        core::Future<std::unique_ptr<EditorProject>> project;
        std::shared_ptr<EditorProject::OpenProgress> progress;
        bool startup = false;
        long frames = 0; // кадров нарисовано за время открытия
    };
    std::optional<Opening> m_opening;
    // Самый долгий кадр от начала открытия проекта до показа его карты (замеры M12b, "##time open-frame-max").
    struct OpenFrames {
        bool active = false;
        int frames = 0;
        double maxMs = 0.0;
        std::chrono::steady_clock::time_point last;
    };
    OpenFrames m_openFrames;
    void trackOpenFrames();
    std::unique_ptr<ImGuiRenderer> m_imguiRenderer;
    // Значки строк system и engineer (editor/icons/menu.png): загружаются при первом кадре; нет атласа — строки
    // меню текстом.
    MenuIcons m_menuIcons;
    bool m_menuIconsTried = false;
    Console m_console;
    Playtest m_playtest{m_console};
    BuildRunner m_buildRunner{m_console};
    bool m_buildRunReported = false; // --build-game run: итог сборки записан в лог
    struct CreateKeyDialog {
        bool open = false;
        std::string path;
        std::string alias;
        std::string name;
        std::string password;
        std::string repeat;
        std::string error;
    };
    struct BuildWindow {
        bool show = false;
        int focus = 0;
        bool toolsScanned = false;
        build::AndroidTools tools;
        std::string password; // пароль ключа подписи — только в памяти, не сохраняется
        std::string keyPassword; // пароль самого ключа, если другой
        std::string include; // ввод строки «Всегда включать»
        std::string outDir; // папка последней сборки
        std::string message;
        // Отклонённый ввод полей «Версия» и «ID пакета»: предупреждение под полем, пока не введут верное
        // (общее message внизу окна легко не заметить, и запуск сборки его стирал).
        std::string badVersion;
        std::string badAppId;
        bool scroll = false;
        CreateKeyDialog createKey;
        render::Texture icon; // значок сборщика в шапке окна (создаётся при первом показе)
        bool iconLoaded = false;
    } m_build;
    std::string m_settingsDir;
    std::string m_iniPath;
    std::string m_resourceDir; // "engine://" — папка editor/ рядом с программой (шаг M12b)
    EditorSettings m_settings;

    std::unique_ptr<EditorProject> m_project;
    History m_history;
    // Реестр ресурсов (шаг M12c) — на всё время работы редактора, раньше кэша проекта: тот удаляется первым.
    // Опрос файлов включён: изменённые картинки подхватывают «Тайлмаппер», «Ресурсы» и карта.
    std::unique_ptr<core::Resources> m_registry;
    core::Subscription m_reloadListener; // ResourceReloaded на шине (M12e)
    std::unique_ptr<gameplay::ResourceCache> m_resources;
    // Атласы окон, которые сменились, — удалить до следующего кадра (OwnedAtlas). Объявлен до карты и мини-карты:
    // их атласы уходят сюда при разрушении.
    std::vector<render::Texture> m_retiredTextures;
    // Дерево карт (mapIndex) и отметка data/maps/index.json, по которой оно разобрано; nullopt — не разобрано.
    std::optional<FileStamp> m_indexStamp;
    data::MapIndex m_indexCache;

    // Карта
    std::string m_currentMap;
    MapSession m_map;
    // Карта, которую окно открывает в фоне (шаг M12b): разбор, затем атлас тайлов и листы персонажей событий. Пока
    // она не готова, m_map пуст, а окно карты пишет «Загрузка карты…».
    struct MapLoad {
        std::string id;
        std::string path;
        core::Future<EditorProject::ParsedMap> parse;
        std::optional<EditorProject::ParsedMap> parsed;
        std::shared_ptr<const data::MapTileTable> table;
        core::Future<gameplay::BuiltAtlas> atlas;
        core::Future<core::Done> sheets;
    };
    std::optional<MapLoad> m_mapLoad;
    std::string m_atlasWarning; // первая ошибка атласа открытой карты (в консоль — один раз)
    Tool m_tool = Tool::Pencil;
    int m_layer = 0; // текущий слой; kRegionsLayer — регионы
    std::vector<bool> m_layerHidden;
    TileBlock m_stamp = TileBlock::single(data::kNoTile);
    SlotLists m_stampSlots; // назначения слоя, на котором собрана кисть (коды m_stamp — по ним)
    std::optional<CellRect> m_paletteSelection; // штамп выбран в палитре (вкладка тайлсета m_paletteSlot)
    PaletteTab m_paletteTab = PaletteTab::Tilesets;
    bool m_selectPaletteTab = false; // выбрать вкладку m_paletteTab (сменилась пипеткой, а не щелчком)
    int m_paletteSlot = 0; // назначение тайлсета на вкладке палитры
    std::optional<std::pair<int, int>> m_paletteDrag; // начало рамки по палитре
    int m_region = 1;
    float m_zoom = 1.0f;
    ImVec2 m_scroll{0.0f, 0.0f}; // мировые пиксели в левом верхнем углу окна карты
    ImVec2 m_canvasMin{0.0f, 0.0f};
    ImVec2 m_canvasSize{0.0f, 0.0f};
    bool m_fitPending = true;
    bool m_viewTouched = false; // масштаб или прокрутку меняли руками — при смене размера окна не вписывать
    ImVec2 m_fitSize{0.0f, 0.0f};
    bool m_showGrid = true;
    bool m_showPassability = false;
    bool m_showRegions = false;
    bool m_showSafeArea = false;
    int m_aspect = 0; // предпросмотр пропорций: 16:9, 16:10, 20:9, 4:3
    std::optional<std::pair<int, int>> m_hoverCell;
    std::uint64_t m_time = 0;

    // Мазок и выделение
    Transaction m_stroke;
    bool m_painting = false;
    std::pair<int, int> m_dragStart{0, 0};
    std::pair<int, int> m_lastCell{0, 0};
    bool m_panning = false;
    std::optional<CellRect> m_selection;
    bool m_selecting = false;
    bool m_moving = false;
    TileBlock m_moveBlock;
    TileBlock m_clipboard;
    SlotLists m_clipboardSlots; // назначения слоя, с которого снят буфер
    bool m_clipboardRegions = false; // буфер снят со слоя регионов
    std::pair<int, int> m_menuCell{0, 0};

    // События: выбранное на карте, перетаскивание, открытое в панели.
    int m_selectedEvent = 0;
    bool m_draggingEvent = false;
    EventTarget m_event;
    int m_focusEvent = 0; // кадров, в которые панели «Событие» ещё дать фокус
    bool m_selectPage = false; // выбрать вкладку m_event.page (страница сменилась не щелчком по вкладке)
    int m_commonSelected = 0;
    // Список команд, палитра, формы.
    std::string m_listPath;
    JsonPointer m_listRoot;
    // Строки списков команд по номеру правки документа (M7b: в событии из тысяч команд их сборка была основной
    // долей кадра). Ключ — путь и указатель списка.
    struct CommandRowsCache {
        std::uint64_t revision = 0;
        std::vector<CommandRow> rows;
    };
    std::map<std::string, CommandRowsCache> m_commandRowsCache;
    CommandSelection m_commandSelection;
    int m_commandCursor = -1; // строка курсора (для клавиш)
    bool m_scrollToCursor = false;
    bool m_commandDragging = false;
    bool m_paletteOpen = false;
    std::string m_palettePath;
    bool m_listBattle = false; // список команд — боевые события группы (M6b)
    bool m_paletteBattle = false; // палитра открыта из боевых событий: без команд, которые бой пропускает
    std::string m_paletteSearch;
    bool m_paletteFocus = false;
    CommandForm m_form;
    RouteForm m_routeForm;
    std::unique_ptr<MessagePreview> m_preview;
    std::uint64_t m_stringUsesRevision = 0;
    std::map<std::string, int, std::less<>> m_stringUses;
    std::vector<std::string> m_sheetNames; // листы персонажей проекта (assets/characters/*.meta.json)
    bool m_sheetsScanned = false;
    MiniMap m_miniMap;
    std::size_t m_selectionAnchor = 0; // команда, от которой Shift расширяет выделение

    // Окна разделов строки engineer (M14a): «База данных», «Геймплей», «Технологии», «Графика». У каждого — свой
    // раздел, запись, поиск и правка JSON: разделы записей есть в двух окнах (анимации и частицы — в «Графике»).
    std::array<SectionWindowState, kSectionWindowCount> m_windows;
    // Окно, которое сейчас рисуется: формы берут из него запись, поле из ошибки и правку JSON.
    SectionWindowState* m_win = &m_windows[0];
    struct DbRecordCache {
        bool valid = false;
        std::uint64_t change = 0; // EditorProject::changeCount() после сборки
        std::uint64_t check = 0; // checkCount(): язык таблицы строк
        std::vector<std::pair<int, std::string>> records;
    };
    std::array<DbRecordCache, static_cast<std::size_t>(DbSection::Names) + 1> m_dbRecordCache;
    std::vector<std::pair<std::string, std::string>> m_dbTextWrites; // ключ "str:…" → текст (за кадр)
    std::string m_badProjectId; // введённый ID проекта, который не подходит (поле «ID проекта»)
    struct DeleteRecordAsk {
        bool open = false;
        DbSection section = DbSection::Actors;
        int id = 0;
        std::vector<DataSite> uses;
    } m_deleteRecord;
    int m_namesNewId = 1;
    // Раздел «Имена» (M7b): строки и число мест — по номеру правки проекта (changeCount); число мест —
    // одним обходом проекта на вкладку (nameUseCounts), а не обходом на каждое имя.
    struct NamesCache {
        bool valid = false;
        std::uint64_t change = 0;
        std::array<std::vector<std::pair<int, std::string>>, 2> rows;
        std::array<std::optional<NameUseCounts>, 2> uses;
    } m_namesCache;
    int m_paramCurve = 2;
    // Формы боя (M6a): «Проверка» формулы урона и положение боя для шансов действий врага.
    struct FormulaCheckState {
        bool userEnemy = false;
        int userId = 0; // 0 — первый из начальной партии
        int userLevel = 0; // 0 — начальный уровень персонажа
        bool targetEnemy = true;
        int targetId = 0; // 0 — первый враг (или персонаж)
        int targetLevel = 0;
        std::map<std::string, int> userEdits; // числа бойцов, поправленные руками: ключ формулы → значение
        std::map<std::string, int> targetEdits;
    } m_formulaCheck;
    std::unique_ptr<script::ExpressionEngine> m_formulaEngine;
    std::vector<std::string> m_formulaEngineKeys;
    std::set<std::string> m_formulaSeen; // сколько разных формул скомпилировано (движок пересоздаётся)
    std::string m_formulaLive;
    std::map<std::string, std::pair<std::uint64_t, std::optional<Fighter>>> m_fighterCache; // по checkCount()
    EnemySituation m_enemySituation;
    // Плагины (M6c; окно открывается строкой окон).
    bool m_showPlugins = false;
    int m_focusPlugins = 0;
    struct PluginManifestCache {
        bool loaded = false;
        long long stamp = -1; // время изменения файла
        std::shared_ptr<const data::PluginDef> def;
        std::string error;
    };
    std::map<std::string, PluginManifestCache, std::less<>> m_pluginManifests;
    // Шейдеры плагинов (M13e): что и когда компилировалось.
    struct ShaderWatch {
        struct Source {
            long long stamp = -1; // время изменения исходника при последней компиляции
            data::PluginShaderKind kind = data::PluginShaderKind::Filter;
            std::string file;
        };
        std::map<std::string, Source, std::less<>> sources; // ID шейдера → исходник
        std::vector<shaders::PluginShaderStatus> statuses; // по ID шейдера
        double lastPoll = -1.0;
    } m_shaderWatch;
    std::vector<std::string> m_pluginFolders;
    double m_pluginFoldersTime = -1.0;
    std::string m_pluginSelected;
    struct NewPluginDialog {
        bool open = false;
        bool focus = false;
        std::string id;
        std::string name;
        std::string author;
        std::string error;
    } m_newPlugin;
    // Фокус клавиатуры у кадра (решение 8 плана M6c, key_focus.cpp).
    struct KeyFrameFocus {
        ImGuiID id = 0; // кадр с фокусом; 0 — ни у кого
        int lastFrame = -1; // кадр ImGui, в котором он последний раз рисовался
        int series = 0; // номер серии нажатий: растёт при каждом получении фокуса
    } m_keyFocus;
    // Ключ серии для следующей правки (Transaction::setSeries): серия нажатий стрелок — один шаг истории.
    std::string m_historySeries;
    // Группы врагов (M6b): выбранный враг расстановки и перетаскивание.
    struct TroopSelection {
        int troop = 0;
        int member = 0;
    } m_troopSelection;
    struct TroopDrag {
        bool active = false;
        int member = -1;
        float grabX = 0.0f; // мышь относительно точки привязки врага (лп кадра)
        float grabY = 0.0f;
        double x = 0.0; // место под мышью (доли поля)
        double y = 0.0;
    } m_troopDrag;
    // Частицы (M13a): предпросмотр эффекта записи — система частиц движка, цель рендера 480 × 270.
    struct ParticlePreview {
        int effect = 0; // ID записи, к которой относится состояние
        std::string json; // эмиттер записи, по которому разобран emitter
        std::string error; // эмиттер не разбирается — причина
        data::ParticleEmitter emitter;
        std::unique_ptr<scene::ParticleSystem> system;
        scene::ParticleHandle handle;
        render::RenderTarget target;
        double clock = 0.0;
        bool restart = false;
        long shownFrame = -10; // кадр, в котором раздел был на экране
    } m_particlePreview;
    // «Вид → Тон экрана» (M13a): тон команды «Тон экрана» на карте без плейтеста.
    struct TonePreview {
        bool shown = false; // окно «Тон экрана» открыто
        int red = -68;
        int green = -68;
        int blue = 0;
        int gray = 68;
        render::RenderTarget world; // окно карты без тона
        render::RenderTarget toned; // с тоном — его показывает колбэк окна карты
        bool ready = false; // toned нарисована в этом кадре
    } m_tonePreview;
    // «Вид → Погода» (M13b): погода движка поверх карты в окне карты.
    struct WeatherPreview {
        static constexpr int kOff = 0;
        static constexpr int kMap = 1; // погода карты по умолчанию
        static constexpr int kRain = 2;
        static constexpr int kStorm = 3;
        static constexpr int kSnow = 4;
        int mode = kOff;
        int power = data::kDefaultWeatherPower; // дождя, грозы и снега меню
        std::unique_ptr<gameplay::Weather> weather; // нет погоды и частиц — нет
        std::string map; // карта, для которой идёт погода: другая — погода сразу, без перехода
        std::uint64_t lastTime = 0; // m_time прошлого шага
    } m_weatherPreview;
    // «Вид → Параллакс» (M13c): слои параллакса карты под тайлами и над ними в окне карты (MapSession::parallax).
    bool m_showParallax = false;
    void drawParallaxPreview(render::Renderer& renderer, const render::RectF& visible, data::ParallaxPlace place);
    // Части тенетайлов поверх маски теней в «Виде → Освещение и тени» (своя тень на тенетайл не ложится, как в игре).
    void drawShadowtilePieces(render::Renderer& renderer, const render::RectF& visible);
    // «Вид → Освещение и тени» (M13d, lighting_preview.cpp): освещение и тени движка в окне карты в час ползунка, без
    // плейтеста. Цели рисуются до прохода интерфейса (renderLightingPreview), на мир накладываются в drawMapWorld.
    struct LightingPreview {
        bool shown = false;
        int minute = 12 * 60; // минута суток ползунка
        gameplay::MapLighting lighting;
        gameplay::ShadowtileIndex pieces; // части тенетайлов карты (доработка M13d)
        std::string map; // карта и ключ разбора, по которым собраны источники тайлов и части тенетайлов
        MapParseKey key;
        bool built = false;
        bool ready = false; // цели нарисованы в этом кадре и освещение у карты есть
    } m_lightingPreview;
    void setLightingPreview(std::string_view option);
    void drawLightingMenu();
    void renderLightingPreview();
    void destroyLightingPreview();
    [[nodiscard]] bool lightingPreviewShown() const noexcept;
    // «Вид → Фильтры плагинов» (M13e, filter_preview.cpp): фильтры шейдеров плагинов в окне карты без плейтеста.
    struct FilterPreview {
        std::set<std::string, std::less<>> enabled; // ID фильтров, выбранных в меню
        std::unique_ptr<gameplay::PluginShaders> shaders; // библиотека — как у плеера
        std::string signature; // шейдеры проекта, по которым она загружена
        std::vector<render::ScreenFilter> filters; // фильтры кадра
        render::RenderTarget world; // окно карты без фильтров
        render::RenderTarget ping; // фильтры — по очереди в эти две цели
        render::RenderTarget pong;
        const render::RenderTarget* result = nullptr; // последняя — её показывает колбэк окна карты
        bool ready = false;
    } m_filterPreview;
    void drawFilterMenu();
    void renderFilterPreview();
    void destroyFilterPreview();
    // Цели и библиотека — прочь (проект закрыт, программа закрывается).
    void resetFilterPreview();
    [[nodiscard]] bool filterPreviewShown() const noexcept;
    // Анимации (M6b): выбранный кадр и ячейка, проигрывание предпросмотра движком.
    struct AnimationPreview {
        int animation = 0; // ID записи, к которой относится состояние
        int frame = 0; // выбранный кадр
        int cell = 0; // выбранная ячейка кадра
        int sheetZoom = 0; // масштаб листа под кадром: 0 — вписать, 1 — ×1, 2 — ×2
        bool playing = false;
        bool loop = false;
        int step = 0; // шагов проиграно
        double clock = 0.0;
        bool targetEnemy = true;
        int enemy = 0; // враг-цель; 0 — первый враг БД
        bool dragging = false; // ячейку тянут мышью в предпросмотре
        int dragCell = -1;
        float grabX = 0.0f;
        float grabY = 0.0f;
        int dragX = 0; // сдвиг ячейки под мышью (пиксели листа)
        int dragY = 0;
        std::string json; // рабочая копия, по которой разобрано def
        std::string parseError;
        std::optional<data::AnimationDef> def;
        anim::EffectPlayer player;
        anim::Flash targetFlash;
        anim::Flash screenFlash;
        anim::Shake shake;
        int blink = 0; // мигание врага от вспышки цели (как в бою)
        int hitAge = -1; // шагов после кадра удара (-1 — ещё не было)
    } m_animPreview;
    // Ресурсы
    struct AssetRequest {
        unsigned int widget = 0;
        std::string folder;
    } m_assetRequest;
    struct AssetResult {
        unsigned int widget = 0;
        std::string path;
    } m_assetResult;
    std::vector<SoundConversion> m_conversions;
    std::unique_ptr<audio::AudioSystem> m_audio; // поднимается по первому «▶»
    std::string m_effectPreset = "room"; // пресет, выбранный в «Технологии → Звук → Эффекты» (M15c)
    std::string m_effectListenFile; // звук для прослушивания пресета
    bool m_effectListening = false; // звучит прослушивание через пресет: правка параметров — сразу в звук
    // Панель «Профайлер» (M6e).
    bool m_showProfiler = true;
    int m_focusProfiler = 0;
    // Окно «Ресурсы» (M6e; открывается строкой окон).
    bool m_showAssets = false;
    int m_focusAssets = 0;
    struct AssetsState {
        std::string search;
        bool unusedOnly = false;
        bool thirdPartyOnly = false;
        std::string selected; // файл (путь от корня)
        std::string folder = "assets"; // папка для импорта (последняя выбранная)
        std::vector<std::string> files;
        bool scanned = false;
        std::uint64_t refsCheck = ~std::uint64_t{0}; // проверка проекта, по которой собраны ссылки
        std::vector<gameplay::AssetRef> refs;
        std::set<std::string, std::less<>> unused;
        std::string licenses; // текст assets/LICENSES.md
        bool licensesLoaded = false;
        std::string licenseFor; // файл, строку которого правят
        std::optional<LicenseEntry> licenseEdit;
        float zoom = 0.0f; // масштаб превью картинки; 0 — вписать
        // Превью шрифтов, длина звука и текст файла — без ожидания диска (шаг M12b): файл читается в фоне, пока окно
        // пишет «Чтение файла…».
        std::map<std::string, ImFont*, std::less<>> fonts;
        std::string fontRead; // шрифт для превью, который читается: в атлас ImGui — до следующего кадра после чтения
        core::Future<core::Bytes> fontBytes;
        // Звук: длина, волна и теги петли (M15b) — файл декодируется в фоне один раз.
        std::map<std::string, std::shared_ptr<const SoundPreview>, std::less<>> sounds;
        std::map<std::string, core::Future<std::shared_ptr<const SoundPreview>>, std::less<>> soundReads;
        // «Слушать стык» (M15b): музыка seamPath с места перед концом петли — до seamUntil (SDL_GetTicks, мс).
        std::string seamPath;
        std::uint64_t seamUntil = 0;
        int waveMarker = 0; // метка петли, которую тянут на волне: 1 — начало, 2 — конец
        // SoundFont (M15d): сводка файла — в фоне один раз; мелодия для «Прослушать» в «Технологии → Звук».
        std::map<std::string, std::shared_ptr<const SoundFontSummary>, std::less<>> soundFonts;
        std::map<std::string, core::Future<std::shared_ptr<const SoundFontSummary>>, std::less<>> soundFontReads;
        std::string midiListen;
        std::string textFor;
        std::string text; // превью текста или JSON
        core::Future<core::Bytes> textBytes; // текст textFor, который читается
        bool renameOpen = false;
        bool renameFocus = false;
        std::string renameFrom;
        std::string renameText;
        std::string renameError;
        std::string message; // итог последнего действия
        bool refreshResources = false; // перечитать изменённые текстуры перед следующим кадром
        int sheetTab = 0; // кадров, в которые выбрать вкладку «Метаданные листа»
    } m_assets;
    // Форма метаданных листа персонажа (решение 3 плана M6e).
    struct SheetFormState {
        std::string sheet;
        std::string clip = "walk"; // выбранный клип (правка и предпросмотр)
        bool playing = true;
        std::uint64_t lastTime = 0; // шаг редактора, до которого проиграно
        std::string json; // рабочая копия, по которой разобрано def
        std::optional<data::CharacterSheetDef> def;
        std::string error;
        anim::ClipPlayer player;
        int columns = 4; // «по столбцам и строкам»
        int rows = 4;
        bool dragging = false; // опору тянут мышью
        int dragX = 0;
        int dragY = 0;
    } m_sheetForm;
    // Вопросы «убрать тайлмап карты» и «снять назначение слоя», когда от них что-то нарисовано.
    struct RemoveTilemapAsk {
        bool open = false;
        std::string id;
        int uses = 0;
    } m_removeTilemap;
    struct RemoveSlotAsk {
        bool open = false;
        data::CellKind kind = data::CellKind::Tile;
        int slot = 0;
        int uses = 0;
    } m_removeSlot;
    // Окно «Заменить тайл…»
    struct ReplaceTileState {
        bool open = false;
        TileRef from;
        TileRef to;
        bool allLayers = false;
        std::string result; // «Заменено клеток: N»
        std::uint64_t resultRevision = 0; // правка карты, после которой показана надпись
    } m_replaceTile;
    // Окно «Тайлмаппер» (строка окон, M11a)
    bool m_showTilemapper = false;
    int m_focusTilemapper = 0;
    struct TilemapperState {
        std::string id; // выбранный тайлмап
        int section = 0; // 0 — тайлсеты, 1 — автотайлы, 2 — анитайлы, 3 — тенетайлы
        bool selectSection = false; // выбрать вкладку section (сменилась не щелчком)
        int tileset = 1; // ID тайлсета на вкладке
        int image = 0; // вкладка мастер-файла
        bool properties = false; // режим «Свойства» (кисти), иначе «Вставка»
        TileBrush brush = TileBrush::Passage;
        int brushPassage = -1; // проходимость мазка: её берёт по кругу первая ячейка мазка (-1 — ещё нет)
        int brushTerrain = 1;
        int column = 0; // выбранная ячейка палитры раздела
        int row = 0;
        int frame = -1; // выбранный кадр анитайла
        int selectWidth = 1; // рамка выбора в палитре тенетайлов (от column, row)
        int selectHeight = 1;
        std::optional<std::pair<int, int>> paletteDrag; // начало рамки по палитре тенетайлов
        std::optional<data::ImageCell> drag; // начало рамки по мастер-файлу
        Transaction stroke; // мазок кистью свойств — один шаг истории
        std::set<std::pair<int, int>> strokeCells;
        std::string newId; // поле «ID» (переименование)
        // Вопрос «правка отнимет у карт нарисованное»
        bool ask = false;
        std::optional<data::TilemapDef> pending;
        std::string pendingLabel;
        std::vector<TileLoss> losses;
        std::uint64_t errorRevision = 0; // правка файла, для которой разобрана ошибка
        std::string error;
    } m_tilemapper;
    // Строки проекта (окно открывается строкой окон)
    bool m_showStrings = false;
    int m_focusStrings = 0;
    std::string m_stringsSearch;
    std::string m_stringsSelected;
    std::string m_stringsNewKey;
    std::string m_stringsRenameFrom;
    std::string m_stringsRenameTo;
    std::string m_stringsSitesKey;
    std::vector<DataSite> m_stringsSites;
    std::vector<std::string> m_unusedStrings;
    std::uint64_t m_unusedStringsEdit = 0;
    std::set<std::string, std::less<>> m_pluginStrings; // ключи, которые упоминают плагины
    // Проверка
    bool m_showCheck = true;
    int m_focusCheck = 0;
    std::uint64_t m_lastEdit = 0;
    std::uint64_t m_lastEditTime = 0;
    struct JsonFileWindow {
        bool open = false;
        std::string path;
        std::string text;
        bool dirty = false;
        bool parsedOnOpen = false;
        bool focus = false;
        std::uint64_t revision = 0; // номер правки документа, с которого взят текст
        bool fromFile = false; // текст взят из файла (окно открыто не на месте, где файла нет)
        bool gone = false; // файла, из которого взят текст, больше нет: его перенесли (отмена, повтор) или удалили
    } m_jsonFile;
    bool m_playtestAsk = false;
    PlaytestStart m_pendingPlaytest;
    // Тестовый бой
    struct TestBattleWindow {
        bool open = false;
        int troop = 0;
        std::vector<std::pair<int, int>> party; // персонаж и уровень
        int background = 0; // 0 — у группы (или система), 1 — карты, 2 — файл
        std::string file;
    } m_testBattle;
    // Перевод проекта в новый формат
    struct MigrationWindow {
        bool open = false;
        std::vector<LegacySlot> slots;
        bool tilesets = false; // открыть окно перевода тайлсетов (M11a)
    } m_migration;

    // Панели главного окна и отдельные окна: «Событие» и «Свойства карты» открываются, когда нужны.
    bool m_showMaps = true;
    bool m_showEvent = false;
    bool m_showProperties = false;
    int m_focusProperties = 0;
    bool m_showPalette = true;
    bool m_showLayers = true;
    bool m_showConsole = true;
    bool m_showDemo = false;
    bool m_resetLayout = false;
    // Раздел «Общие события» базы данных: поиск.
    std::string m_commonSearch;

    // Окна-вопросы
    Pending m_pending = Pending::None;
    std::string m_pendingPath;
    bool m_askSave = false;
    std::string m_errorText;
    std::string m_renameId;
    std::string m_renameText;
    std::string m_deleteId;
    // Поля ввода: значение, пока его правят, и признак «правят сейчас».
    struct FieldBuffer {
        std::string text;
        int number = 0;
        double real = 0.0;
        bool editing = false;
    };
    std::map<unsigned int, FieldBuffer> m_fields;

    // Результаты системных диалогов (приходят из другого потока).
    std::mutex m_dialogMutex;
    std::vector<std::pair<DialogKind, std::string>> m_dialogResults;

    bool m_running = true;
    long m_frameCount = 0;
    std::string m_pendingLanguage; // выбран в меню — применяется в начале следующего кадра
    std::string m_lastTitle;
};

template <typename Change>
bool EditorApp::editDocument(const std::string& path, const std::string& label, Change&& change) {
    if (!m_project || path.empty()) {
        return false;
    }
    Transaction edit(*m_project, label, {path, m_project->stringsPath()});
    edit.setSeries(std::exchange(m_historySeries, {}));
    JsonDocument* document = m_project->edit(path);
    if (document == nullptr) {
        edit.cancel();
        return false;
    }
    change(*document);
    return edit.commit(m_history);
}

} // namespace rccfrg::editor
