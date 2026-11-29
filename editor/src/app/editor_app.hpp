#pragma once

// Редактор: окно, панели с докингом, проект, редактор карт, плейтест.
// Реализация разнесена по файлам: editor_app.cpp — оболочка (меню, проекты, диалоги, раскладка),
// panels.cpp — дерево карт, свойства, палитра тайлов, слои, map_view.cpp — окно карты и инструменты.

#include "console.hpp"
#include "imgui_backend.hpp"
#include "playtest.hpp"
#include "settings.hpp"

#include <rccfrg/core/platform.hpp>
#include <rccfrg/editor/history.hpp>
#include <rccfrg/editor/project.hpp>
#include <rccfrg/editor/tile_ops.hpp>
#include <rccfrg/gameplay/game_data.hpp>
#include <rccfrg/gameplay/map_tiles.hpp>
#include <rccfrg/physics/collision.hpp>
#include <rccfrg/render/renderer.hpp>

#include <imgui.h>

#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

union SDL_Event;
struct ImDrawList;
struct ImDrawCmd;

namespace rccfrg::editor {

struct EditorOptions {
    std::string project;     // файл *.rccfrg или папка с game.rccfrg; пусто — последний проект
    std::string map;         // открыть карту
    std::string newProject;  // создать проект из шаблона в этой папке и открыть его
    std::string settingsDir; // папка настроек; пусто — папка данных пользователя
    std::string screenshot;  // снимок окна последнего кадра
    long frames = 0;         // закрыться после N кадров
    bool resave = false;     // открыть проект, записать все файлы JSON и закрыться
};

enum class Tool { Pencil, Rectangle, Fill, Eyedropper, Select };

// Открытая карта: документ разобран движком, графика построена.
struct MapSession {
    std::string id;
    std::string path;
    std::uint64_t revision = 0; // номер правки документа, по которому построено всё ниже
    std::optional<data::MapDef> def;
    std::string error; // карта не разбирается — текст ошибки
    data::TilesetDef tileset;
    render::Texture tilesetTexture;
    gameplay::MapTileGraphics tiles;
    std::optional<physics::PassabilityGrid> passability; // строится по запросу

    struct EventSprite {
        int id = 0;
        int x = 0;
        int y = 0;
        const gameplay::CharacterSheet* sheet = nullptr; // nullptr — без графики
        data::Direction direction = data::Direction::Down;
    };
    std::vector<EventSprite> events;

    [[nodiscard]] float tileSize() const noexcept { return static_cast<float>(tileset.tileSize); }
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
    enum class DialogKind { OpenProject, NewProjectFolder };

    // --- оболочка (editor_app.cpp)
    void handleEvent(const SDL_Event& event);
    void frame();
    void drawMenuBar();
    void drawDockspace();
    void buildDefaultLayout(unsigned int dockspace);
    void drawWelcome();
    void drawModals();
    void handleShortcuts();
    void updateTitle();
    void processDialogResults();

    void requestOpenDialog();
    void requestNewProjectDialog();
    // Действие, которое теряет несохранённые изменения: сначала вопрос «Сохранить?».
    void requestPending(Pending action, std::string path = {});
    void runPending();
    bool openProject(const std::string& path);
    bool createProject(const std::string& folder);
    void closeProject();
    bool save();
    void resaveAll();
    void undo();
    void redo();
    void startPlaytest(const std::string& mapId, std::optional<std::pair<int, int>> cell);
    void showError(std::string message);

    // --- карта (map_view.cpp)
    void syncMap();
    void reloadMap();
    void drawMapWindow();
    void drawMapToolbar();
    void drawMapCanvas();
    void drawMapOverlay(ImDrawList& drawList, const ImVec2& origin);
    static void drawMapCallback(const ImDrawList* list, const ImDrawCmd* cmd);
    void renderMap(const ImDrawCmd& cmd);
    void handleCanvasInput(const ImVec2& origin, bool hovered);
    void fitView(const ImVec2& canvasSize);
    [[nodiscard]] ImVec2 worldToScreen(const ImVec2& origin, float x, float y) const;
    [[nodiscard]] std::optional<std::pair<int, int>> cellAt(const ImVec2& origin, const ImVec2& screen) const;

    // Клетки текущего слоя (тайлы или регионы) как числа.
    [[nodiscard]] std::vector<int> layerCells() const;
    // Изменить клетки текущего слоя: op меняет копию и возвращает задетую область. Пишется в документ
    // и в графику; правка должна идти внутри транзакции m_stroke.
    template <typename Op>
    void paint(Op&& op);
    void beginStroke(const char* label);
    void endStroke();
    [[nodiscard]] TileBlock currentStamp() const;
    void pick(int x, int y);
    void copySelection(bool cut);
    void deleteSelection();
    void pasteClipboard();
    void setStart(int x, int y);

    // --- панели (panels.cpp)
    void drawMapTree();
    void drawMapTreeNode(const data::MapIndex& index, const data::MapIndexEntry& entry);
    void drawMapProperties();
    void drawTilePalette();
    void drawLayers();
    void createMap(const std::string& parent);
    void deleteMap(const std::string& id);
    void selectMap(const std::string& id);
    // Правка документа текущей карты одним шагом истории.
    template <typename Change>
    bool editMap(const char* label, Change&& change);
    // Поле ввода, правка которого применяется по окончании ввода (Enter, уход фокуса).
    bool textField(const char* label, const std::string& current, std::string& result);
    bool intField(const char* label, int current, int& result, int step = 1);
    [[nodiscard]] const data::MapIndex& mapIndex();
    [[nodiscard]] std::string mapDisplayName(const std::string& id);

    core::Window& m_window;
    render::Renderer& m_renderer;
    EditorOptions m_options;
    std::unique_ptr<ImGuiRenderer> m_imguiRenderer;
    Console m_console;
    Playtest m_playtest{m_console};
    std::string m_settingsDir;
    std::string m_iniPath;
    std::string m_resourceDir; // папка editor/ рядом с программой
    EditorSettings m_settings;

    std::unique_ptr<EditorProject> m_project;
    History m_history;
    std::unique_ptr<gameplay::ResourceCache> m_resources;
    std::uint64_t m_indexRevision = 0;
    data::MapIndex m_indexCache;

    // Карта
    std::string m_currentMap;
    MapSession m_map;
    Tool m_tool = Tool::Pencil;
    int m_layer = 0; // текущий слой; kRegionsLayer — регионы
    std::vector<bool> m_layerHidden;
    TileBlock m_stamp = TileBlock::single(0);
    std::optional<CellRect> m_paletteSelection; // штамп выбран в палитре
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
    std::pair<int, int> m_menuCell{0, 0};

    // Панели
    bool m_showMaps = true;
    bool m_showProperties = true;
    bool m_showPalette = true;
    bool m_showLayers = true;
    bool m_showConsole = true;
    bool m_showDemo = false;
    bool m_resetLayout = false;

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
        bool editing = false;
    };
    std::map<unsigned int, FieldBuffer> m_fields;

    // Результаты системных диалогов (приходят из другого потока).
    std::mutex m_dialogMutex;
    std::vector<std::pair<DialogKind, std::string>> m_dialogResults;

    bool m_running = true;
    long m_frameCount = 0;
    std::string m_lastTitle;
};

} // namespace rccfrg::editor
