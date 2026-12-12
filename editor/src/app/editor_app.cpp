#include "editor_app.hpp"

#include <rccfrg/core/async.hpp>
#include <rccfrg/core/file.hpp>
#include <rccfrg/core/frame_arena.hpp>
#include <rccfrg/core/log.hpp>
#include <rccfrg/core/profiler.hpp>
#include <rccfrg/core/version.hpp>
#include <rccfrg/core/vfs.hpp>
#include <rccfrg/editor/terms.hpp>
#include <rccfrg/render/resources.hpp>

#include <SDL3/SDL.h>
#include <imgui.h>
#include <imgui_impl_sdl3.h>
#include <imgui_internal.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <iterator>
#include <string_view>
#include <system_error>

namespace rccfrg::editor {

namespace {

// Строка со значками (строки system и engineer): значок — в две строки шрифта (32 точки при обычном масштабе),
// высота строки — значок и поля сверху и снизу.
struct IconBar {
    float side = 0.0f; // сторона значка, точки
    ImVec2 padding; // FramePadding строки: высота строки — шрифт и 2·padding.y
    float spacingY = 0.0f; // ItemSpacing.y пункта: подсветка пункта — почти на всю высоту строки
    std::string spaces; // подпись пункта — пробелы не уже значка; значок рисуется поверх
    float gap = 0.0f; // зазор между пунктами: подсветки двух открытых окон рядом не сливаются
};

IconBar iconBar() {
    const ImGuiStyle& style = ImGui::GetStyle();
    const float font = ImGui::GetFontSize();
    IconBar bar;
    bar.side = std::round(font * 2.0f);
    const float inset = std::max(1.0f, std::round(style.FramePadding.y * 0.75f));
    bar.padding = ImVec2(style.FramePadding.x, std::round((bar.side - font) * 0.5f) + inset);
    bar.spacingY = std::max(0.0f, 2.0f * (bar.padding.y - 1.0f));
    const float space = std::max(1.0f, ImGui::CalcTextSize(" ").x);
    bar.spaces.assign(static_cast<std::size_t>(std::ceil(bar.side / space)), ' ');
    bar.gap = std::max(2.0f, std::round(style.ItemSpacing.x * 0.25f));
    return bar;
}

// Зазор перед пунктом строки со значками (кроме первого).
void barGap(const IconBar& bar, bool& first) {
    if (!first) {
        const ImVec2 cursor = ImGui::GetCursorScreenPos();
        ImGui::SetCursorScreenPos(ImVec2(cursor.x + bar.gap, cursor.y));
    }
    first = false;
}

// Значок пункта, начатого с курсора start (до BeginMenu или MenuItem): подпись из пробелов начинается через
// половину ItemSpacing.x, значок — посередине подписи и строки.
void drawBarIcon(const MenuIcons& icons, const IconBar& bar, ImDrawList& list, MenuIcon icon, ImVec2 start,
                 float alpha) {
    const float labelWidth = ImGui::CalcTextSize(bar.spaces.c_str()).x;
    const float centerX = start.x + std::floor(ImGui::GetStyle().ItemSpacing.x * 0.5f) + labelWidth * 0.5f;
    const float centerY = start.y + bar.padding.y + ImGui::GetFontSize() * 0.5f;
    const ImVec2 min(std::floor(centerX - bar.side * 0.5f), std::floor(centerY - bar.side * 0.5f));
    icons.draw(list, icon, min, ImVec2(min.x + bar.side, min.y + bar.side),
               bar.side * ImGui::GetIO().DisplayFramebufferScale.x, alpha);
}

// Меню строки system значком: BeginMenu с подписью из пробелов (поведение меню ImGui — наведение с открытого
// меню, Alt, подменю — прежнее), поверх — значок, при наведении — название меню.
bool iconMenu(const MenuIcons& icons, const IconBar& bar, MenuIcon icon, const char* name, const char* id) {
    ImDrawList& list = *ImGui::GetWindowDrawList(); // строки: открытое меню делает текущим своё окно
    const ImVec2 start = ImGui::GetCursorScreenPos();
    const std::string label = bar.spaces + "###" + id;
    // FramePadding строки — для места всплывающего меню (под строкой), ItemSpacing.y — для высоты подсветки.
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, bar.padding);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(ImGui::GetStyle().ItemSpacing.x, bar.spacingY));
    const bool open = ImGui::BeginMenu(label.c_str());
    ImGui::PopStyleVar(2);
    if (!open && ImGui::IsItemHovered()) {
        ImGui::SetTooltip("%s", name);
    }
    drawBarIcon(icons, bar, list, icon, start, 1.0f);
    return open;
}

// Пункт строки engineer значком: MenuItem с подписью из пробелов, поверх — значок; недоступный — бледнее.
bool iconMenuItem(const MenuIcons& icons, const IconBar& bar, MenuIcon icon, const char* name, const char* id,
                  bool selected, bool enabled) {
    ImDrawList& list = *ImGui::GetWindowDrawList();
    const ImVec2 start = ImGui::GetCursorScreenPos();
    const std::string label = bar.spaces + "###" + id;
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(ImGui::GetStyle().ItemSpacing.x, bar.spacingY));
    const bool pressed = ImGui::MenuItem(label.c_str(), nullptr, selected, enabled);
    ImGui::PopStyleVar();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        ImGui::SetTooltip("%s", name);
    }
    drawBarIcon(icons, bar, list, icon, start, enabled ? 1.0f : ImGui::GetStyle().DisabledAlpha);
    return pressed;
}

// Путь к файлу проекта: файл *.rccfrg или папка с game.rccfrg.
std::string projectFilePath(std::string path) {
    if (path.ends_with(".rccfrg")) {
        return path;
    }
    if (!path.ends_with('/') && !path.ends_with('\\')) {
        path += '/';
    }
    return path + "game.rccfrg";
}

void applyStyle(float scale) {
    ImGui::StyleColorsDark();
    ImGuiStyle& style = ImGui::GetStyle();
    style.WindowRounding = 4.0f;
    style.FrameRounding = 3.0f;
    style.GrabRounding = 3.0f;
    style.TabRounding = 3.0f;
    style.WindowPadding = ImVec2(8.0f, 8.0f);
    style.FramePadding = ImVec2(6.0f, 4.0f);
    style.ItemSpacing = ImVec2(8.0f, 6.0f);
    ImVec4* colors = style.Colors;
    colors[ImGuiCol_WindowBg] = ImVec4(0.11f, 0.12f, 0.14f, 1.0f);
    // Поля ввода и флажки — заметно светлее фона окон и всплывающих окон.
    colors[ImGuiCol_FrameBg] = ImVec4(0.20f, 0.22f, 0.25f, 1.0f);
    colors[ImGuiCol_FrameBgHovered] = ImVec4(0.26f, 0.29f, 0.33f, 1.0f);
    colors[ImGuiCol_FrameBgActive] = ImVec4(0.29f, 0.33f, 0.38f, 1.0f);
    colors[ImGuiCol_TitleBgActive] = ImVec4(0.18f, 0.30f, 0.25f, 1.0f);
    colors[ImGuiCol_Header] = ImVec4(0.22f, 0.40f, 0.32f, 0.70f);
    colors[ImGuiCol_HeaderHovered] = ImVec4(0.26f, 0.50f, 0.38f, 0.80f);
    colors[ImGuiCol_HeaderActive] = ImVec4(0.30f, 0.58f, 0.44f, 1.0f);
    colors[ImGuiCol_Button] = ImVec4(0.22f, 0.40f, 0.32f, 0.60f);
    colors[ImGuiCol_ButtonHovered] = ImVec4(0.28f, 0.52f, 0.40f, 1.0f);
    colors[ImGuiCol_ButtonActive] = ImVec4(0.32f, 0.60f, 0.46f, 1.0f);
    colors[ImGuiCol_Tab] = ImVec4(0.16f, 0.24f, 0.21f, 1.0f);
    colors[ImGuiCol_TabSelected] = ImVec4(0.24f, 0.44f, 0.34f, 1.0f);
    colors[ImGuiCol_TabHovered] = ImVec4(0.30f, 0.56f, 0.42f, 1.0f);
    colors[ImGuiCol_CheckMark] = ImVec4(0.55f, 0.90f, 0.65f, 1.0f);
    colors[ImGuiCol_SliderGrab] = ImVec4(0.45f, 0.80f, 0.58f, 1.0f);
    colors[ImGuiCol_DockingPreview] = ImVec4(0.40f, 0.80f, 0.55f, 0.6f);
    style.ScaleAllSizes(scale);
    style.FontScaleDpi = scale;
}

// Плавающие окна (решение 2 плана M10): «Раскладка по умолчанию» стирает их место и размер — при следующем
// показе действует defaultWindowRect. «Консоль», «Проверка» и «Профайлер» — в плавающем доке раскладки.
constexpr const char* kFloatingWindows[] = {"###database", "###tilemapper", "###strings", "###assets",
                                            "###plugins",  "###properties", "###event"};

// Рабочая область главного окна в этом кадре — под строкой меню и строкой окон. WorkPos и WorkSize окна ImGui
// учитывают строки только со следующего кадра: окно, открытое при запуске, налезало на строку окон.
ImRect workRect() {
    return static_cast<ImGuiViewportP*>(ImGui::GetMainViewport())->GetBuildWorkRect();
}

// Пристыковать окно name к узлу node номером order среди вкладок узла (без номера вкладки идут в порядке
// первого показа окон).
void dockWindowAt(const char* name, ImGuiID node, short order) {
    ImGui::DockBuilderDockWindow(name, node);
    const ImGuiID id = ImHashStr(name);
    if (ImGuiWindow* window = ImGui::FindWindowByID(id)) {
        window->DockOrder = order;
    } else if (ImGuiWindowSettings* settings = ImGui::FindWindowSettingsByID(id)) {
        settings->DockOrder = order;
    }
}

} // namespace

void defaultWindowRect(float x, float y, float width, float height) {
    const ImRect work = workRect();
    const ImVec2 size = work.GetSize();
    ImGui::SetNextWindowPos(ImVec2(work.Min.x + size.x * x, work.Min.y + size.y * y), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(size.x * width, size.y * height), ImGuiCond_FirstUseEver);
}

void focusWindowFrames(int& frames, const char* id) {
    if (frames <= 0) {
        return;
    }
    --frames;
    if (ImGui::FindWindowByName(id) != nullptr) {
        ImGui::SetWindowFocus(id); // вкладка в доке становится выбранной, плавающее окно — поверх других
    } else {
        ImGui::SetNextWindowFocus();
    }
}

std::string settingsDirectory(const std::string& settingsDir) {
    if (settingsDir.empty()) {
        return core::userDataPath("RaccoonRPGForge", "editor");
    }
    return settingsDir.ends_with('/') || settingsDir.ends_with('\\') ? settingsDir : settingsDir + '/';
}

std::string editorLanguage(const EditorOptions& options) {
    if (!options.language.empty()) {
        return options.language;
    }
    const EditorSettings settings = loadSettings(settingsDirectory(options.settingsDir));
    return knownLanguage(settings.language) ? settings.language : systemLanguage();
}

EditorApp::EditorApp(core::Window& window, render::Renderer& renderer, EditorOptions options)
    : m_window(window), m_renderer(renderer), m_options(std::move(options)) {
    m_console.captureLog();
    m_resourceDir = "engine://"; // ресурсы редактора — схема engine:// (main.cpp)
    m_settingsDir = settingsDirectory(m_options.settingsDir);
    core::createDirectories(m_settingsDir);
    m_settings = loadSettings(m_settingsDir);
    // Первый запуск — язык системы (решение 6 плана M7); он и запоминается.
    if (!knownLanguage(m_settings.language)) {
        m_settings.language = systemLanguage();
    }
    (void)loadLanguage(m_resourceDir + "lang/", m_options.language.empty() ? m_settings.language : m_options.language);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_DockingEnable | ImGuiConfigFlags_NavEnableKeyboard;
    // Окна стыкуются только с зажатым Shift (решение 5 плана M10): без него плавающее окно просто двигается.
    io.ConfigDockingWithShift = true;
    m_iniPath = m_settingsDir + "imgui.ini";
    io.IniFilename = m_iniPath.c_str();
    if (m_settings.layoutVersion != EditorSettings::kLayoutVersion) {
        m_resetLayout = true;
    }

    const float scale =
        SDL_GetWindowDisplayScale(window.handle()) > 0.0f ? SDL_GetWindowDisplayScale(window.handle()) : 1.0f;
    applyStyle(scale);

    // Реестр ресурсов (шаг M12c): картинки проекта, изображения мастер-файлов, листы персонажей. Изменённые на диске
    // файлы опрашиваются раз в секунду: текстуры встают на место прежних (окна видят новые сразу), а изменённый
    // мастер-файл карты — карта и мини-карта собираются заново.
    m_registry = std::make_unique<core::Resources>();
    render::registerResourceTypes(*m_registry, m_renderer);
    m_registry->setHotReload(true);
    m_reloadListener = core::events().subscribe<core::ResourceReloaded>([this](const core::ResourceReloaded& reload) {
        if (reload.type != "image" || reload.registry != m_registry->id()) {
            return;
        }
        if (std::any_of(m_map.masters.begin(), m_map.masters.end(),
                        [&](const core::ResourceRef& master) { return master.path() == reload.path; })) {
            m_map.stale = true;
        }
        m_miniMap = {};
    });
    ImGui::GetStyle().FontSizeBase = 16.0f;
    const std::string fontPath = core::realPath(m_resourceDir + "fonts/Inter-Regular.ttf"); // ImGui читает файл сам
    if (core::fileExists(fontPath) && io.Fonts->AddFontFromFileTTF(fontPath.c_str(), 16.0f) != nullptr) {
        RCCFRG_LOG_INFO("editor", "Шрифт интерфейса: %s", fontPath.c_str());
    } else {
        RCCFRG_LOG_WARN("editor", "Нет шрифта %s — встроенный шрифт ImGui (без кириллицы)", fontPath.c_str());
        io.Fonts->AddFontDefault();
    }

    ImGui_ImplSDL3_InitForOther(window.handle());
    m_imguiRenderer = std::make_unique<ImGuiRenderer>(renderer);
    RCCFRG_LOG_INFO("editor", "Raccoon RPG Forge %s · редактор · Dear ImGui %s", core::versionString(), IMGUI_VERSION);

    std::string project = m_options.project;
    if (!m_options.newProject.empty()) {
        createProject(m_options.newProject);
    } else if (project.empty()) {
        for (const std::string& recent : m_settings.recentProjects) {
            if (core::fileExists(recent)) {
                project = recent;
                break;
            }
        }
    }
    if (!project.empty() && m_options.newProject.empty()) {
        openProject(projectFilePath(project), true); // окна из командной строки — когда откроется
    } else {
        applyStartupOptions();
    }
    if (!m_options.profileLog.empty()) {
        // Проверки CI: сводки профайлера из записанного лога плейтеста.
        if (const auto bytes = core::readFile(m_options.profileLog)) {
            const std::string text(bytes->begin(), bytes->end());
            std::size_t start = 0;
            while (start < text.size()) {
                const std::size_t end = text.find('\n', start);
                const std::string line = text.substr(start, end == std::string::npos ? std::string::npos : end - start);
                start = end == std::string::npos ? text.size() : end + 1;
                if (std::optional<core::ProfileSummary> summary = parseProfileLine(line)) {
                    m_playtest.profile().add(std::move(*summary));
                }
            }
            RCCFRG_LOG_INFO("editor", "Профайлер: сводок из %s — %zu, ресурсов в списке — %zu",
                            m_options.profileLog.c_str(), m_playtest.profile().seconds().size(),
                            m_playtest.profile().resources().size());
        } else {
            RCCFRG_LOG_WARN("editor", "Не удалось прочитать %s", m_options.profileLog.c_str());
        }
        m_showProfiler = true;
        m_focusProfiler = 3;
    }
}

void EditorApp::applyStartupOptions() {
    if (!m_options.map.empty() && m_project) {
        selectMap(m_options.map);
    }
    if (!m_options.database.empty() && m_project) {
        // Проверки CI: раздел и запись базы данных — там, где раздел теперь лежит (решение 8 плана M14: анимации и
        // частицы — «Графика», «Система» — первый раздел «Геймплея»).
        const std::string& request = m_options.database;
        const std::size_t colon = request.find(':');
        const std::string sectionId = request.substr(0, colon);
        const int id = colon == std::string::npos ? 0 : std::atoi(request.c_str() + colon + 1);
        if (sectionId == "common-events") {
            openCommonEventRecord(id); // общие события (M10): раздел базы данных
        }
        for (const DbSectionDesc& desc : databaseSections()) {
            if (desc.id == sectionId) {
                openRecord(desc.section, id);
            }
        }
    }
    if (!m_options.window.empty() && m_project) {
        // Проверки CI: --window окно[:раздел[:ID]] (M14a) — «gameplay:battle», «graphics:particles:1».
        const std::string& request = m_options.window;
        const std::size_t first = request.find(':');
        const std::size_t second = first == std::string::npos ? std::string::npos : request.find(':', first + 1);
        const std::string windowName = request.substr(0, first);
        const std::string page =
            first == std::string::npos ? std::string() : request.substr(first + 1, second - first - 1);
        const int id = second == std::string::npos ? 0 : std::atoi(request.c_str() + second + 1);
        if (const std::optional<SectionWindow> window = windowById(windowName)) {
            if (page == "common-events") {
                openCommonEventRecord(id);
            } else if (page.empty()) {
                windowState(*window).show = true;
                windowState(*window).focus = 3;
            } else if (!openSection(*window, page, id)) {
                RCCFRG_LOG_WARN("editor", "--window: в окне «%s» нет раздела «%s»", windowName.c_str(), page.c_str());
            }
        } else {
            RCCFRG_LOG_WARN("editor", "--window: нет окна «%s» (database, gameplay, technology, graphics)",
                            windowName.c_str());
        }
    }
    if (!m_options.tilemapper.empty() && m_project) {
        // Проверки CI: окно «Тайлмаппер» с тайлмапом ("*" — первым в списке), после «:» — раздел.
        const std::vector<std::string> ids = tilemapIds(*m_project);
        std::string id = m_options.tilemapper;
        std::string section;
        if (const std::size_t colon = id.find(':'); colon != std::string::npos) {
            section = id.substr(colon + 1);
            id.resize(colon);
        }
        openTilemapper(id != "*" && !id.empty() ? id : ids.empty() ? std::string() : ids.front());
        constexpr std::string_view kSections[] = {"tilesets", "autotiles", "anitiles", "shadowtiles"};
        for (std::size_t i = 0; i < std::size(kSections); ++i) {
            if (section == kSections[i]) {
                m_tilemapper.section = static_cast<int>(i);
                m_tilemapper.selectSection = true;
            }
        }
    }
    if (!m_options.plugins.empty() && m_project) {
        // Проверки CI: окно «Плагины», выбранный плагин.
        m_showPlugins = true;
        m_focusPlugins = 3;
        if (m_options.plugins != "*") {
            m_pluginSelected = m_options.plugins;
        }
    }
    if (m_options.buildGame && m_project) {
        openBuildWindow(); // проверки CI: окно «Собрать игру…»
        if (m_options.buildGameRun) {
            startBuild(); // проверки CI: сборка из окна — сборщик отдельной программой, как кнопкой «Собрать»
        }
    }
    if (!m_options.screenTone.empty() && m_project) {
        // Проверки CI: окно «Тон экрана» с тоном "R,G,B,серость" — карта с тоном.
        TonePreview& tone = m_tonePreview;
        tone.shown = true;
        std::sscanf(m_options.screenTone.c_str(), "%d,%d,%d,%d", &tone.red, &tone.green, &tone.blue, &tone.gray);
    }
    if (!m_options.weather.empty()) {
        setWeatherPreview(m_options.weather); // проверки CI: «Вид → Погода»
    }
    if (m_options.parallax) {
        m_showParallax = true; // проверки CI: «Вид → Параллакс»
    }
    if (!m_options.lighting.empty()) {
        setLightingPreview(m_options.lighting); // проверки CI: «Вид → Освещение и тени»
    }
    // Проверки CI: «Вид → Фильтры плагинов» (M13e).
    for (std::size_t start = 0; start < m_options.pluginFilters.size();) {
        const std::size_t comma = std::min(m_options.pluginFilters.find(',', start), m_options.pluginFilters.size());
        if (comma > start) {
            m_filterPreview.enabled.insert(m_options.pluginFilters.substr(start, comma - start));
        }
        start = comma + 1;
    }
    // Проверки CI (M15e): импорт файлов и «Перевести в Ogg», как в «Ресурсах».
    if (!m_options.importFiles.empty() && m_project) {
        m_assets.folder = m_options.importFolder;
        importAssets(m_options.importFiles);
    }
    if (!m_options.convertAsset.empty() && m_project) {
        startSoundConversion(m_options.convertAsset);
    }
    if (!m_options.asset.empty() && m_project) {
        openAsset(m_options.asset); // проверки CI: файл в панели «Ресурсы»
    }
    if (m_options.event > 0 && m_project && !m_currentMap.empty()) {
        // Проверки CI: событие текущей карты открыто в окне, слой событий выбран.
        m_event = {EventTarget::Kind::Map, m_currentMap, m_options.event, 0};
        m_selectedEvent = m_options.event;
        m_layer = kEventsLayer;
        m_showEvent = true;
        m_focusEvent = 3;
        m_selectPage = true;
    }
    if (m_options.mapProperties && m_project) {
        openMapProperties(); // проверки CI: окно «Свойства карты»
    }
}

EditorApp::~EditorApp() {
    // Фоновое чтение и разбор (шаг M12b) — до удаления проекта и ресурсов: работа на фоновых потоках читает их.
    core::stopAsync();
    m_playtest.stop();
    m_audio.reset();
    m_preview.reset();
    m_miniMap = {};
    m_mapLoad.reset();
    m_map = {};
    destroyRetiredTextures();
    m_menuIcons.destroy(m_renderer);
    m_particlePreview.system.reset();
    if (m_particlePreview.target.valid()) {
        m_renderer.destroyRenderTarget(m_particlePreview.target);
    }
    destroyTonePreview();
    destroyLightingPreview();
    resetFilterPreview();
    if (m_build.icon.valid()) {
        m_renderer.destroyTexture(m_build.icon);
    }
    m_resources.reset();
    m_reloadListener.reset();
    m_registry.reset(); // текстуры удаляет рендерер — до него и до ImGui
    m_imguiRenderer.reset();
    ImGui_ImplSDL3_Shutdown();
    ImGui::DestroyContext();
    saveSettings(m_settingsDir, m_settings);
    m_console.releaseLog();
}

int EditorApp::run() {
    if (m_options.resave) {
        if (m_opening) {
            (void)finishOpen(true);
        }
        if (!m_project) {
            RCCFRG_LOG_ERROR("editor", "--resave: проект не открыт");
            return 1;
        }
        resaveAll();
        return m_project->dirty() ? 1 : 0;
    }
    // Профайлер кадра (--profile, замеры M7b): ввод, логика (проверка после правок, разбор карты), построение
    // интерфейса (кадр), отправка и ожидание кадра — сводка раз в секунду строкой "##profile", как у плеера.
    core::Profiler& profiler = core::profiler();
    profiler.setEnabled(m_options.profile);
    while (m_running) {
        profiler.frameBoundary();
        core::frameArena().reset(); // временная память прошлого кадра (M12d)
        trackOpenFrames();
        if (std::optional<core::ProfileSummary> summary = profiler.takeSummary(); summary && m_options.profile) {
            core::logText(core::LogLevel::Info, "editor", "##profile " + core::profileSummaryJson(*summary));
        }
        {
            const core::ProfileZone zone(core::ProfilePhase::Input);
            SDL_Event event;
            while (SDL_PollEvent(&event)) {
                handleEvent(event);
            }
            m_playtest.poll();
            processDialogResults();
            updateSoundConversions(); // перевод звука в Ogg закончен — файл в проект (M15e)
        }
        {
            // Результаты фонового чтения и разбора (шаг M12b): колбэки — в начале кадра, в главном потоке.
            RCCFRG_PROFILE_ZONE(core::ProfilePhase::Logic, "Колбэки чтения");
            (void)core::pumpCompletions();
            if (m_opening && m_opening->project.ready()) {
                (void)finishOpen(false);
            }
        }
        {
            // Между кадрами: изменённые на диске файлы — перечитать, неиспользуемые сверх бюджета — выгрузить (M12c).
            RCCFRG_PROFILE_ZONE(core::ProfilePhase::Logic, "Ресурсы");
            m_registry->update();
        }
        if (m_audio) {
            m_audio->update();
            // «Слушать стык» (M15b) — несколько секунд вокруг стыка петли, дальше тишина.
            if (!m_assets.seamPath.empty() && SDL_GetTicks() >= m_assets.seamUntil) {
                if (m_audio->currentMusic() == m_assets.seamPath) {
                    m_audio->stopMusic(0.3f);
                }
                m_assets.seamPath.clear();
            }
        }
        if ((SDL_GetWindowFlags(m_window.handle()) & SDL_WINDOW_MINIMIZED) != 0) {
            SDL_Delay(16);
            continue;
        }
        m_time = SDL_GetTicks() * 60 / 1000;
        updateWeatherPreview();

        ImDrawData* drawData = nullptr;
        {
            const core::ProfileZone zone(core::ProfilePhase::Draw);
            prepareFrame();
            ImGui_ImplSDL3_NewFrame();
            ImGui::NewFrame();
            frame();
            ImGui::Render();
            drawData = ImGui::GetDrawData();
        }
        {
            const core::ProfileZone zone(core::ProfilePhase::Submit);
            m_imguiRenderer->updateTextures(drawData);
        }

        // Пока что-то читается в фоне (проект, карта, картинки) или идёт сборка, кадры не считаются для --frames:
        // снимок — с открытым проектом, прочитанными картинками и итогом сборки, как бы долго ни шли диск и сборка.
        const bool loading = loadingInBackground() || m_buildRunner.running();
        const bool lastFrame = !loading && m_options.frames > 0 && m_frameCount >= m_options.frames - 1;
        if (lastFrame && !m_options.screenshot.empty()) {
            m_renderer.requestScreenshot(m_options.screenshot);
        }
        bool frameBegun = false;
        {
            const core::ProfileZone zone(core::ProfilePhase::Wait);
            frameBegun = m_renderer.beginFrame({0.08f, 0.08f, 0.09f, 1.0f});
        }
        if (frameBegun) {
            {
                const core::ProfileZone zone(core::ProfilePhase::Submit);
                renderParticlePreview(); // цели предпросмотров частиц, света и тона — до прохода интерфейса
                renderLightingPreview(); // до тона и фильтров: карта в их целях — со светом
                renderTonePreview();
                renderFilterPreview();
                m_renderer.beginUi();
                m_imguiRenderer->render(drawData);
                m_renderer.endFrame();
            }
            if (m_options.profile) {
                const render::FrameStats stats = m_renderer.frameStats();
                profiler.setCounters({.drawCalls = stats.drawCalls,
                                      .vertices = stats.vertices,
                                      .textures = stats.textures,
                                      .textureBytes = stats.textureBytes,
                                      .bufferBytes = stats.bufferBytes,
                                      .gpuMs = stats.gpuMs});
            }
            if (m_opening) {
                ++m_opening->frames;
            }
            if (!loading) {
                ++m_frameCount;
            }
            if (lastFrame) {
                m_running = false;
                // Автоматический прогон (--frames) ничего не правит: если в истории появилась правка,
                // какая-то форма меняет запись при показе (CI ловит это предупреждение).
                if (m_history.canUndo() && m_options.convertAsset.empty()) {
                    RCCFRG_LOG_WARN("editor", "Проект изменён без правок пользователя: «%s»",
                                    m_history.undoLabel().c_str());
                }
            }
        } else {
            SDL_Delay(16);
        }
    }
    RCCFRG_LOG_INFO("editor", "Завершение, кадров: %ld", m_frameCount);
    return 0;
}

void EditorApp::handleEvent(const SDL_Event& event) {
    ImGui_ImplSDL3_ProcessEvent(&event);
    switch (event.type) {
    case SDL_EVENT_QUIT:
    case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
        requestPending(Pending::Quit);
        break;
    case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
        m_renderer.onWindowResized();
        break;
    default:
        break;
    }
}

OwnedAtlas::OwnedAtlas(OwnedAtlas&& other) noexcept
    : m_atlas(std::exchange(other.m_atlas, {})), m_retired(other.m_retired) {}

OwnedAtlas& OwnedAtlas::operator=(OwnedAtlas&& other) noexcept {
    if (this != &other) {
        retire();
        m_atlas = std::exchange(other.m_atlas, {});
        m_retired = other.m_retired;
    }
    return *this;
}

void OwnedAtlas::retire() noexcept {
    if (m_retired != nullptr) {
        for (const render::Texture& page : m_atlas.pages) {
            if (page.valid()) {
                m_retired->push_back(page);
            }
        }
    }
    m_atlas = {};
}

void EditorApp::destroyRetiredTextures() {
    for (render::Texture& texture : m_retiredTextures) {
        m_renderer.destroyTexture(texture);
    }
    m_retiredTextures.clear();
}

void EditorApp::prepareFrame() {
    // Атласы, которые сменились в прошлом кадре (на них ещё ссылались списки отрисовки).
    destroyRetiredTextures();
    if (!m_options.switchLanguage.empty() && m_frameCount == 10) {
        m_pendingLanguage = std::exchange(m_options.switchLanguage, {});
    }
    if (!m_pendingLanguage.empty()) {
        applyLanguage(std::exchange(m_pendingLanguage, {}));
    }
    // Шрифт для превью в панели «Ресурсы»: атлас ImGui растёт по требованию (бэкенд обновляет текстуры).
    if (m_assets.fontBytes.ready() && m_project) {
        const std::string path = std::exchange(m_assets.fontRead, {});
        ImFont* font = nullptr;
        if (m_assets.fontBytes.ok() && !m_assets.fontBytes.get().empty()) {
            // Атлас ImGui владеет копией данных (освобождает её сам).
            const core::Bytes& bytes = m_assets.fontBytes.get();
            void* data = IM_ALLOC(bytes.size());
            std::memcpy(data, bytes.data(), bytes.size());
            ImFontConfig config;
            config.FontDataOwnedByAtlas = true;
            font = ImGui::GetIO().Fonts->AddFontFromMemoryTTF(data, static_cast<int>(bytes.size()), 24.0f, &config);
        }
        m_assets.fontBytes = {};
        m_assets.fonts[path] = font;
    }
    // Файлы ресурсов изменились на диске: изменённые текстуры удаляются до кадра (на них ещё не ссылается
    // ни один список отрисовки), карта и мини-карта строятся заново (листы и тайлсет — новые).
    if (m_assets.refreshResources && m_resources) {
        m_assets.refreshResources = false;
        m_map.tiles.clear();
        m_map.events.clear();
        m_map.atlas = {};
        m_map.stale = true;
        m_miniMap = {};
        const int refreshed = m_resources->refresh();
        if (refreshed > 0) {
            RCCFRG_LOG_INFO("editor", "Файлов ресурсов перечитано: %d", refreshed);
        }
    }
}

void EditorApp::frame() {
    m_historySeries.clear(); // ключ серии — только для правки того же кадра
    {
        const core::ProfileZone zone(core::ProfilePhase::Logic);
        checkAfterEdits();
        pollPluginShaders(false);
        syncMap();
    }
    handleShortcuts();
    drawMenuBar();
    drawWindowBar(); // до дока: док главного окна начинается под строкой окон
    drawDockspace();
    if (m_project) {
        if (m_showMaps) {
            drawMapTree();
        }
        if (m_showProperties) {
            drawMapProperties();
        }
        if (m_showPalette) {
            drawTilePalette();
        }
        if (m_showLayers) {
            drawLayers();
        }
        drawMapWindow();
        // Окна разделов (M14a): «База данных», «Геймплей», «Технологии», «Графика».
        for (std::size_t i = 0; i < kSectionWindowCount; ++i) {
            if (m_windows[i].show) {
                drawSectionWindow(static_cast<SectionWindow>(i));
            }
        }
        drawDeleteRecordModal();
        if (m_showTilemapper) {
            drawTilemapper();
        }
        if (m_showStrings) {
            drawStringsPanel();
        }
        if (m_showAssets) {
            drawAssetsPanel();
        }
        if (m_showPlugins) {
            drawPluginsPanel();
        }
        if (m_showEvent) {
            drawEventPanel();
        }
        drawPalette();
        drawCommandForm();
        drawRouteForm();
        drawJsonFileWindow();
        drawTestBattle();
        drawPlaytestQuestion();
        drawReplaceTileWindow();
        drawMigrationModal();
        drawNewPluginModal();
        drawBuildWindow();
        drawSoundConversions();
    } else {
        drawWelcome();
    }
    // Процесс сборки читается каждый кадр — и без открытого проекта: иначе его вывод не забирался бы,
    // и сборщик мог встать на полном канале.
    m_buildRunner.poll();
    if (m_options.buildGameRun && m_buildRunner.finished() && !m_buildRunReported) {
        // Проверки CI (--build-game run): ход сборки и итог — в лог редактора.
        m_buildRunReported = true;
        for (const std::string& line : m_buildRunner.lines()) {
            RCCFRG_LOG_INFO("build", "%s", line.c_str());
        }
        RCCFRG_LOG_INFO("editor", "Сборка из окна «Собрать игру…» закончена, код %d", m_buildRunner.exitCode());
    }
    // Док инструментов — и без проекта, все три вкладки (решение 4 плана M10): одно окно в плавающем доке
    // ImGui показывает без дока, в углу и по размеру содержимого. «Консоль» — последней: новое окно получает
    // фокус, а вкладка окна с фокусом в доке выбрана.
    if (m_project) {
        drawTonePanel();
    }
    if (m_showCheck) {
        drawCheckPanel();
    }
    if (m_showProfiler) {
        drawProfilerPanel();
    }
    if (m_showConsole) {
        m_console.draw(windowTitle("panel.console", "console").c_str(), &m_showConsole);
    }
    if (m_showDemo) {
        ImGui::ShowDemoWindow(&m_showDemo);
    }
    drawModals();
    updateTitle();
}

// ---------------------------------------------------------------------------------------------
// Меню, раскладка, приветствие

void EditorApp::loadMenuIcons() {
    if (m_menuIconsTried) {
        return;
    }
    m_menuIconsTried = true;
    const std::string path = m_resourceDir + "icons/menu.png";
    std::string error;
    if (!m_menuIcons.load(m_renderer, path, error)) {
        RCCFRG_LOG_WARN("editor", "Значки строк меню %s: %s — строки меню текстом", path.c_str(), error.c_str());
    }
}

void EditorApp::drawMenuBar() {
    // Строка system: меню значками с подсказками (нет атласа значков — подписями).
    loadMenuIcons();
    const bool icons = m_menuIcons.loaded();
    const IconBar bar = iconBar();
    if (icons) {
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, bar.padding); // высота строки — по значку
    }
    const bool menuBar = ImGui::BeginMainMenuBar();
    if (icons) {
        ImGui::PopStyleVar();
    }
    if (!menuBar) {
        return;
    }
    bool first = true;
    const auto beginMenu = [&](MenuIcon icon, const char* key) {
        if (!icons) {
            return ImGui::BeginMenu(tr(key));
        }
        barGap(bar, first);
        return iconMenu(m_menuIcons, bar, icon, tr(key), key);
    };
    if (beginMenu(MenuIcon::Project, "menu.project")) {
        if (ImGui::MenuItem(tr("menu.project.new"))) {
            requestNewProjectDialog();
        }
        if (ImGui::MenuItem(tr("menu.project.open"), "Ctrl+O")) {
            requestOpenDialog();
        }
        if (ImGui::BeginMenu(tr("menu.project.recent"), !m_settings.recentProjects.empty())) {
            // Открыть — после обхода: открытие меняет этот же список (addRecent, removeRecent).
            std::string chosen;
            for (const std::string& recent : m_settings.recentProjects) {
                if (ImGui::MenuItem(recent.c_str())) {
                    chosen = recent;
                }
            }
            ImGui::EndMenu();
            if (!chosen.empty()) {
                requestPending(Pending::Open, chosen);
            }
        }
        ImGui::Separator();
        if (ImGui::MenuItem(tr("menu.project.save"), "Ctrl+S", false, m_project != nullptr)) {
            save();
        }
        if (ImGui::MenuItem(tr("menu.project.build"), "Ctrl+Shift+B", false, m_project != nullptr)) {
            openBuildWindow();
        }
        if (m_project && (hasLegacyEquipment(*m_project) || hasLegacyTilesets(*m_project)) &&
            ImGui::MenuItem(tr("menu.project.migrate"))) {
            openMigration();
        }
        if (ImGui::MenuItem(tr("menu.project.close"), nullptr, false, m_project != nullptr)) {
            requestPending(Pending::Close);
        }
        ImGui::Separator();
        // Папка файлов лога редактора (шаг M12a): лог нужен, когда что-то пошло не так.
        const std::string logFile = core::logFilePath();
        if (ImGui::MenuItem(tr("menu.project.logs"), nullptr, false, !logFile.empty())) {
            (void)core::openInSystem(core::utf8Path(core::fsPath(logFile).parent_path()));
        }
        if (ImGui::MenuItem(tr("menu.project.quit"), "Alt+F4")) {
            requestPending(Pending::Quit);
        }
        ImGui::EndMenu();
    }
    if (beginMenu(MenuIcon::Edit, "menu.edit")) {
        const std::string undoText =
            m_history.canUndo() ? trf("menu.edit.undoWhat", m_history.undoLabel()) : std::string(tr("menu.edit.undo"));
        const std::string redoText =
            m_history.canRedo() ? trf("menu.edit.redoWhat", m_history.redoLabel()) : std::string(tr("menu.edit.redo"));
        if (ImGui::MenuItem(undoText.c_str(), "Ctrl+Z", false, m_history.canUndo())) {
            undo();
        }
        if (ImGui::MenuItem(redoText.c_str(), "Ctrl+Y", false, m_history.canRedo())) {
            redo();
        }
        ImGui::Separator();
        if (m_layer == kEventsLayer && m_map.def) {
            // Слой событий: правка — выбранного события.
            const bool selected = m_selectedEvent != 0;
            if (ImGui::MenuItem(tr("menu.edit.cut"), "Ctrl+X", false, selected)) {
                copyMapEvent(m_selectedEvent);
                deleteMapEvent(m_selectedEvent);
            }
            if (ImGui::MenuItem(tr("menu.edit.copy"), "Ctrl+C", false, selected)) {
                copyMapEvent(m_selectedEvent);
            }
            if (ImGui::MenuItem(tr("menu.edit.paste"), "Ctrl+V", false, clipboardHas(ClipboardKind::Events))) {
                const MapSession::EventSprite* sprite = nullptr;
                for (const MapSession::EventSprite& event : m_map.events) {
                    sprite = event.id == m_selectedEvent ? &event : sprite;
                }
                pasteMapEvents(sprite != nullptr ? sprite->x : 0, sprite != nullptr ? sprite->y : 0);
            }
            if (ImGui::MenuItem(tr("menu.edit.delete"), "Delete", false, selected)) {
                deleteMapEvent(m_selectedEvent);
            }
        } else {
            const bool selection = m_selection.has_value() && m_map.def.has_value();
            if (ImGui::MenuItem(tr("menu.edit.cut"), "Ctrl+X", false, selection)) {
                copySelection(true);
            }
            if (ImGui::MenuItem(tr("menu.edit.copy"), "Ctrl+C", false, selection)) {
                copySelection(false);
            }
            if (ImGui::MenuItem(tr("menu.edit.paste"), "Ctrl+V", false, canPasteClipboard())) {
                pasteClipboard();
            }
            if (ImGui::MenuItem(tr("menu.edit.delete"), "Delete", false, selection)) {
                deleteSelection();
            }
        }
        ImGui::EndMenu();
    }
    if (beginMenu(MenuIcon::Map, "menu.map")) {
        if (ImGui::MenuItem(tr("menu.map.properties"), nullptr, false, m_project && !m_currentMap.empty())) {
            openMapProperties();
        }
        if (ImGui::MenuItem(tr("menu.map.replaceTile"), nullptr, false, m_map.def.has_value())) {
            openReplaceTile();
        }
        ImGui::EndMenu();
    }
    if (beginMenu(MenuIcon::View, "menu.view")) {
        // Панели главного окна и окно «Консоль · Проверка · Профайлер»; остальные окна — в строке окон, в меню
        // карты и по событиям (решение 6 плана M10).
        ImGui::MenuItem(tr("panel.maps"), nullptr, &m_showMaps);
        ImGui::MenuItem(tr("panel.palette"), nullptr, &m_showPalette);
        ImGui::MenuItem(tr("panel.layers"), nullptr, &m_showLayers);
        ImGui::Separator();
        ImGui::MenuItem(tr("panel.console"), nullptr, &m_showConsole);
        ImGui::MenuItem(tr("panel.check"), nullptr, &m_showCheck);
        ImGui::MenuItem(tr("panel.profiler"), nullptr, &m_showProfiler);
        ImGui::Separator();
        // Тон экрана (M13a): карта в окне — с тоном, пока открыто окно тона.
        ImGui::MenuItem(tr("menu.view.tone"), nullptr, &m_tonePreview.shown, m_project != nullptr);
        // Погода (M13b): погода движка поверх карты в окне карты.
        drawWeatherMenu();
        // Параллакс (M13c): слои карты под тайлами и над ними в окне карты.
        ImGui::MenuItem(tr("menu.view.parallax"), nullptr, &m_showParallax,
                        m_project != nullptr && featureOn("parallax"));
        // Освещение и тени (M13d): свет и тени карты в окне карты в выбранный час.
        drawLightingMenu();
        // Фильтры плагинов (M13e): шейдеры плагинов на карте в окне карты.
        drawFilterMenu();
        ImGui::Separator();
        if (ImGui::MenuItem(tr("menu.view.resetLayout"))) {
            m_resetLayout = true;
        }
        ImGui::MenuItem(tr("menu.view.imguiDemo"), nullptr, &m_showDemo);
        ImGui::Separator();
        // Названия языков — на них самих: найти свой язык можно и в незнакомом интерфейсе.
        if (ImGui::BeginMenu(tr("menu.view.language"))) {
            for (const std::string_view language : kLanguages) {
                if (ImGui::MenuItem(std::string(languageName(language)).c_str(), nullptr,
                                    currentLanguage() == language)) {
                    m_pendingLanguage = language;
                }
            }
            ImGui::EndMenu();
        }
        ImGui::EndMenu();
    }
    if (beginMenu(MenuIcon::Game, "menu.game")) {
        if (ImGui::MenuItem(tr("menu.game.playtest"), "F5", false, m_project != nullptr)) {
            startPlaytest({}, std::nullopt);
        }
        if (ImGui::MenuItem(tr("menu.game.playtestMap"), "Shift+F5", false, m_map.def.has_value())) {
            startPlaytest(m_map.id, std::nullopt);
        }
        if (ImGui::MenuItem(tr("menu.game.testBattle"), nullptr, false, m_project != nullptr)) {
            // Группа, открытая в «Базе данных», — сразу в бой.
            const SectionWindowState& database = windowState(SectionWindow::Database);
            const WindowPage& page = currentPage(SectionWindow::Database);
            openTestBattle(page.kind == PageKind::Records && page.records == DbSection::Troops ? database.record : 0);
        }
        if (ImGui::MenuItem(tr("menu.game.recordInput"), nullptr, false, m_project != nullptr)) {
            recordInput();
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("%s", tr("menu.game.recordInputHint"));
        }
        if (ImGui::MenuItem(tr("menu.game.playRecording"), nullptr, false, m_project != nullptr)) {
            requestRecordingDialog();
        }
        if (ImGui::MenuItem(tr("menu.game.check"), nullptr, false, m_project != nullptr)) {
            m_project->refresh();
            m_showCheck = true;
            m_focusCheck = 3;
        }
        if (ImGui::MenuItem(tr("menu.game.stop"), nullptr, false, m_playtest.running())) {
            m_playtest.stop();
        }
        ImGui::Separator();
        if (ImGui::MenuItem(tr("menu.game.reload"), "F6", false, m_playtest.running())) {
            reloadPlaytest();
        }
        if (ImGui::MenuItem(tr("menu.game.autoReload"), nullptr, &m_settings.autoReload)) {
            saveSettings(m_settingsDir, m_settings);
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("%s", tr("menu.game.autoReloadHint"));
        }
        ImGui::EndMenu();
    }
    if (m_playtest.running()) {
        ImGui::TextColored(ImVec4(0.55f, 0.9f, 0.65f, 1.0f), "%s", tr("status.playtestRunning"));
    }
    ImGui::EndMainMenuBar();
}

void EditorApp::drawWindowBar() {
    // Строка engineer — вторая строка, как строка меню (BeginMainMenuBar): щелчок по значку открывает окно и
    // выводит его вперёд, открытое окно подсвечено, при наведении — название окна; закрывается окно своим
    // крестиком. Нет атласа значков — подписи.
    ImGuiViewport* viewport = ImGui::GetMainViewport();
    const ImGuiWindowFlags flags =
        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_MenuBar;
    const bool icons = m_menuIcons.loaded();
    const IconBar bar = iconBar();
    if (icons) {
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, bar.padding); // высота строки — по значку
    }
    const bool sideBar =
        ImGui::BeginViewportSideBar("##WindowBar", viewport, ImGuiDir_Up, ImGui::GetFrameHeight(), flags);
    const bool menuBar = sideBar && ImGui::BeginMenuBar();
    if (icons) {
        ImGui::PopStyleVar();
    }
    if (menuBar) {
        const bool project = m_project != nullptr;
        bool first = true;
        const auto item = [&](MenuIcon icon, const char* key, bool& show, int& focus) {
            // Зазор между кнопками: подсветки двух открытых окон рядом не сливаются в одну полосу.
            if (icons) {
                barGap(bar, first);
            } else {
                if (!first) {
                    ImGui::Dummy(ImVec2(ImGui::GetStyle().ItemSpacing.x * 0.5f, 0.0f));
                }
                first = false;
            }
            const bool pressed = icons ? iconMenuItem(m_menuIcons, bar, icon, tr(key), key, project && show, project)
                                       : ImGui::MenuItem(tr(key), nullptr, project && show, project);
            if (pressed) {
                show = true;
                focus = 3;
            }
        };
        const auto sectionItem = [&](MenuIcon icon, SectionWindow window) {
            SectionWindowState& state = windowState(window);
            const std::string key = "panel." + std::string(windowId(window));
            item(icon, key.c_str(), state.show, state.focus);
        };
        sectionItem(MenuIcon::Database, SectionWindow::Database);
        sectionItem(MenuIcon::Gameplay, SectionWindow::Gameplay);
        sectionItem(MenuIcon::Technology, SectionWindow::Technology);
        sectionItem(MenuIcon::Graphics, SectionWindow::Graphics);
        item(MenuIcon::Tilemapper, "panel.tilemapper", m_showTilemapper, m_focusTilemapper);
        item(MenuIcon::Strings, "panel.strings", m_showStrings, m_focusStrings);
        item(MenuIcon::Assets, "panel.assets", m_showAssets, m_focusAssets);
        item(MenuIcon::Plugins, "panel.plugins", m_showPlugins, m_focusPlugins);
        ImGui::EndMenuBar();
    }
    ImGui::End();
}

void EditorApp::drawDockspace() {
    const ImGuiID dockspace = ImGui::GetID("MainDockspace");
    if (m_resetLayout || ImGui::DockBuilderGetNode(dockspace) == nullptr) {
        buildDefaultLayout(dockspace);
        m_resetLayout = false;
        m_settings.layoutVersion = EditorSettings::kLayoutVersion;
        saveSettings(m_settingsDir, m_settings);
    }
    ImGui::DockSpaceOverViewport(dockspace, ImGui::GetMainViewport());
}

void EditorApp::buildDefaultLayout(ImGuiID dockspace) {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    // Все узлы дока — и плавающие, которые пользователь собрал из окон, — заново; окна из них отстыкованы.
    ImGui::DockContextClearNodes(ImGui::GetCurrentContext(), 0, true);
    for (const char* window : kFloatingWindows) {
        ImGui::ClearWindowSettings(window); // место и размер по умолчанию — при следующем показе
    }
    // Главное окно (решение 6 плана M10): слева — «Карты» на всю высоту, посередине — карта (и «Начало» без
    // проекта), справа — «Тайлы» и под ними «Слои».
    ImGui::DockBuilderAddNode(dockspace, ImGuiDockNodeFlags_DockSpace);
    ImGui::DockBuilderSetNodeSize(dockspace, viewport->WorkSize);
    ImGuiID center = dockspace;
    const ImGuiID left = ImGui::DockBuilderSplitNode(center, ImGuiDir_Left, 0.18f, nullptr, &center);
    ImGuiID right = ImGui::DockBuilderSplitNode(center, ImGuiDir_Right, 0.30f, nullptr, &center);
    const ImGuiID rightBottom = ImGui::DockBuilderSplitNode(right, ImGuiDir_Down, 0.30f, nullptr, &right);
    ImGui::DockBuilderDockWindow("###maps", left);
    ImGui::DockBuilderDockWindow("###palette", right);
    ImGui::DockBuilderDockWindow("###layers", rightBottom);
    ImGui::DockBuilderDockWindow("###map", center);
    ImGui::DockBuilderDockWindow("###welcome", center);
    ImGui::DockBuilderFinish(dockspace);
    // «Консоль», «Проверка», «Профайлер» — плавающий док с тремя вкладками внизу, поверх карты (решение 4);
    // выбрана «Консоль».
    const ImGuiID tools = ImGui::GetID("ToolsDock");
    const ImRect work = workRect();
    const ImVec2 size = work.GetSize();
    ImGui::DockBuilderAddNode(tools, ImGuiDockNodeFlags_None);
    ImGui::DockBuilderSetNodePos(tools, ImVec2(work.Min.x + size.x * 0.19f, work.Min.y + size.y * 0.69f));
    ImGui::DockBuilderSetNodeSize(tools, ImVec2(size.x * 0.50f, size.y * 0.30f));
    dockWindowAt("###console", tools, 0);
    dockWindowAt("###check", tools, 1);
    dockWindowAt("###profiler", tools, 2);
    ImGui::DockBuilderFinish(tools);
    if (ImGuiDockNode* node = ImGui::DockBuilderGetNode(tools)) {
        node->SelectedTabId = ImHashStr("#TAB", 0, ImHashStr("###console")); // ID вкладки окна (ImGuiWindow::TabId)
    }
}

void EditorApp::drawWelcome() {
    if (!ImGui::Begin(windowTitle("panel.welcome", "welcome").c_str())) {
        ImGui::End();
        return;
    }
    ImGui::TextUnformatted("Raccoon RPG Forge");
    ImGui::TextDisabled("%s", tr("welcome.subtitle"));
    ImGui::Spacing();
    if (ImGui::Button(tr("menu.project.new"))) {
        requestNewProjectDialog();
    }
    ImGui::SameLine();
    if (ImGui::Button(tr("menu.project.open"))) {
        requestOpenDialog();
    }
    ImGui::Spacing();
    if (m_opening) {
        // Проект открывается в фоне (шаг M12b): ход по файлам, затем проверка; окно при этом рисуется.
        const EditorProject::OpenProgress& progress = *m_opening->progress;
        ImGui::SeparatorText(tr("welcome.opening"));
        ImGui::TextWrapped("%s", m_opening->path.c_str());
        const float width = ImGui::GetFontSize() * 24.0f;
        if (progress.total == 0) {
            ImGui::ProgressBar(0.0f, ImVec2(width, 0.0f), tr("welcome.listing"));
        } else if (progress.read < progress.total) {
            ImGui::ProgressBar(static_cast<float>(progress.read) / static_cast<float>(progress.total),
                               ImVec2(width, 0.0f), trf("welcome.openingFiles", progress.read, progress.total).c_str());
        } else {
            ImGui::ProgressBar(-0.3f * static_cast<float>(ImGui::GetTime()), ImVec2(width, 0.0f),
                               tr("welcome.checking"));
        }
        if (ImGui::Button(tr("modal.cancel"))) {
            cancelOpen();
        }
        ImGui::End();
        return;
    }
    ImGui::SeparatorText(tr("menu.project.recent"));
    if (m_settings.recentProjects.empty()) {
        ImGui::TextDisabled("%s", tr("welcome.noRecent"));
    }
    std::string chosen; // открыть — после обхода: открытие меняет этот же список
    for (const std::string& recent : m_settings.recentProjects) {
        if (ImGui::Selectable(recent.c_str())) {
            chosen = recent;
        }
    }
    ImGui::End();
    if (!chosen.empty()) {
        requestPending(Pending::Open, chosen);
    }
}

void EditorApp::applyLanguage(const std::string& language) {
    if (!knownLanguage(language)) {
        return;
    }
    m_options.language.clear(); // --lang действовал до выбора в меню
    m_settings.language = language;
    saveSettings(m_settingsDir, m_settings);
    if (!loadLanguage(m_resourceDir + "lang/", language)) {
        showError(trf("error.language", language));
    }
    RCCFRG_LOG_INFO("editor", "Язык редактора сменён: %s", currentLanguage().c_str());
    m_pluginManifests.clear();
    m_animPreview.json.clear();
    m_map.stale = true;
    if (m_project) {
        m_project->refresh(); // ошибки проекта — на новом языке (идущая в фоне проверка отменяется)
    }
}

void EditorApp::updateTitle() {
    std::string title = tr("app.title");
    if (m_project) {
        title += " · " + m_project->text(m_project->game().project.title);
        if (m_project->dirty()) {
            title += " *";
        }
    }
    if (title != m_lastTitle) {
        m_window.setTitle(title);
        m_lastTitle = title;
    }
}

// ---------------------------------------------------------------------------------------------
// Горячие клавиши и окна-вопросы

void EditorApp::handleShortcuts() {
    if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_S, ImGuiInputFlags_RouteGlobal) && m_project) {
        save();
    }
    if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_O, ImGuiInputFlags_RouteGlobal)) {
        requestOpenDialog();
    }
    if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_Z, ImGuiInputFlags_RouteGlobal | ImGuiInputFlags_Repeat)) {
        undo();
    }
    if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_Y, ImGuiInputFlags_RouteGlobal | ImGuiInputFlags_Repeat) ||
        ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_Z,
                        ImGuiInputFlags_RouteGlobal | ImGuiInputFlags_Repeat)) {
        redo();
    }
    if (ImGui::Shortcut(ImGuiKey_F5, ImGuiInputFlags_RouteGlobal) && m_project) {
        startPlaytest({}, std::nullopt);
    }
    if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_B, ImGuiInputFlags_RouteGlobal) && m_project) {
        openBuildWindow();
    }
    if (ImGui::Shortcut(ImGuiMod_Shift | ImGuiKey_F5, ImGuiInputFlags_RouteGlobal) && m_map.def) {
        startPlaytest(m_map.id, std::nullopt);
    }
    if (ImGui::Shortcut(ImGuiKey_F6, ImGuiInputFlags_RouteGlobal) && m_playtest.running()) {
        reloadPlaytest();
    }
}

void EditorApp::showError(std::string message) {
    RCCFRG_LOG_ERROR("editor", "%s", message.c_str());
    m_errorText = std::move(message);
}

void EditorApp::drawModals() {
    if (m_askSave) {
        ImGui::OpenPopup(tr("modal.unsaved.title"));
        m_askSave = false;
    }
    if (ImGui::BeginPopupModal(tr("modal.unsaved.title"), nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextUnformatted(tr("modal.unsaved.text"));
        for (const std::string& file : m_project ? m_project->dirtyFiles() : std::vector<std::string>{}) {
            ImGui::BulletText("%s", file.c_str());
        }
        ImGui::Spacing();
        if (ImGui::Button(tr("modal.unsaved.save"))) {
            ImGui::CloseCurrentPopup();
            if (save()) {
                runPending();
            } else {
                m_pending = Pending::None;
            }
        }
        ImGui::SameLine();
        if (ImGui::Button(tr("modal.unsaved.discard"))) {
            ImGui::CloseCurrentPopup();
            runPending();
        }
        ImGui::SameLine();
        if (ImGui::Button(tr("modal.cancel")) || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
            ImGui::CloseCurrentPopup();
            m_pending = Pending::None;
        }
        ImGui::EndPopup();
    }

    if (!m_errorText.empty()) {
        ImGui::OpenPopup(tr("modal.error.title"));
    }
    if (ImGui::BeginPopupModal(tr("modal.error.title"), nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 40.0f);
        ImGui::TextUnformatted(m_errorText.c_str());
        ImGui::PopTextWrapPos();
        if (ImGui::Button(tr("modal.ok")) || ImGui::IsKeyPressed(ImGuiKey_Enter) ||
            ImGui::IsKeyPressed(ImGuiKey_Escape)) {
            m_errorText.clear();
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    if (!m_renameId.empty()) {
        ImGui::OpenPopup(tr("modal.rename.title"));
    }
    if (ImGui::BeginPopupModal(tr("modal.rename.title"), nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        if (ImGui::IsWindowAppearing()) {
            ImGui::SetKeyboardFocusHere();
        }
        const bool enter = ImGui::InputText("##name", &m_renameText, ImGuiInputTextFlags_EnterReturnsTrue);
        if (ImGui::Button(tr("modal.ok")) || enter) {
            const std::string id = m_renameId;
            const std::string path = m_project->mapPath(id);
            Transaction rename(*m_project, trf("history.renameMap", id), {path, m_project->stringsPath()});
            if (JsonDocument* map = m_project->edit(path)) {
                const std::string current = stringOr(*map, "name", id);
                (*map)["name"] = m_project->setText(current, m_renameText);
            }
            rename.commit(m_history);
            m_renameId.clear();
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button(tr("modal.cancel")) || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
            m_renameId.clear();
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    if (!m_deleteId.empty()) {
        ImGui::OpenPopup(tr("modal.deleteMap.title"));
    }
    if (ImGui::BeginPopupModal(tr("modal.deleteMap.title"), nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 30.0f);
        ImGui::TextUnformatted(trf("modal.deleteMap.text", mapDisplayName(m_deleteId), m_deleteId).c_str());
        ImGui::PopTextWrapPos();
        if (ImGui::Button(tr("modal.delete"))) {
            deleteMap(m_deleteId);
            m_deleteId.clear();
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button(tr("modal.cancel")) || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
            m_deleteId.clear();
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
}

// ---------------------------------------------------------------------------------------------
// Системные диалоги (SDL3): ответ приходит в колбэк, возможно из другого потока.

void EditorApp::requestOpenDialog() {
    static const SDL_DialogFileFilter filters[] = {{"Raccoon RPG Forge", "rccfrg"}};
    auto* context = new std::pair<EditorApp*, DialogKind>(this, DialogKind::OpenProject);
    SDL_ShowOpenFileDialog(
        [](void* userdata, const char* const* files, int) {
            auto* request = static_cast<std::pair<EditorApp*, DialogKind>*>(userdata);
            if (files != nullptr && files[0] != nullptr) {
                const std::lock_guard lock(request->first->m_dialogMutex);
                request->first->m_dialogResults.emplace_back(request->second, files[0]);
            } else if (files == nullptr) {
                RCCFRG_LOG_WARN("editor", "Диалог выбора файла: %s", SDL_GetError());
            }
            delete request;
        },
        context, m_window.handle(), filters, 1, nullptr, false);
}

std::string EditorApp::recordingsDirectory() const {
    if (!m_project) {
        return {};
    }
    const std::string& id = m_project->game().project.id;
    const std::string base = core::userDataPath("RaccoonRPGForge", id.empty() ? "game" : id);
    return base.empty() ? std::string() : base + "recordings/";
}

void EditorApp::recordInput() {
    const std::string directory = recordingsDirectory();
    if (directory.empty()) {
        return;
    }
    char name[64];
    const std::time_t now = std::time(nullptr);
    std::tm local{};
#if defined(_WIN32)
    localtime_s(&local, &now);
#else
    localtime_r(&now, &local);
#endif
    std::strftime(name, sizeof(name), "rec-%Y%m%d-%H%M%S.rccrec", &local);
    const std::string file = directory + name;
    // Игра идёт — запись с этого места (снимок и сразу его загрузка, решение 7 плана M16); нет — плейтест с записью.
    if (m_playtest.running() && m_playtest.sendRecord(file)) {
        return;
    }
    m_console.add(ConsoleLevel::Info, trf("playtest.recordFile", file));
    requestPlaytest({m_project->projectFile(), {}, std::nullopt, {"--record", file}});
}

void EditorApp::requestRecordingDialog() {
    static const SDL_DialogFileFilter filters[] = {{"Запись ввода (*.rccrec)", "rccrec"}};
    const std::string directory = recordingsDirectory();
    core::createDirectories(directory);
    auto* context = new std::pair<EditorApp*, DialogKind>(this, DialogKind::PlayRecording);
    SDL_ShowOpenFileDialog(
        [](void* userdata, const char* const* files, int) {
            auto* request = static_cast<std::pair<EditorApp*, DialogKind>*>(userdata);
            if (files != nullptr && files[0] != nullptr) {
                const std::lock_guard lock(request->first->m_dialogMutex);
                request->first->m_dialogResults.emplace_back(request->second, files[0]);
            } else if (files == nullptr) {
                RCCFRG_LOG_WARN("editor", "Диалог выбора файла: %s", SDL_GetError());
            }
            delete request;
        },
        context, m_window.handle(), filters, 1, directory.empty() ? nullptr : directory.c_str(), false);
}

void EditorApp::requestNewProjectDialog() {
    auto* context = new std::pair<EditorApp*, DialogKind>(this, DialogKind::NewProjectFolder);
    SDL_ShowOpenFolderDialog(
        [](void* userdata, const char* const* files, int) {
            auto* request = static_cast<std::pair<EditorApp*, DialogKind>*>(userdata);
            if (files != nullptr && files[0] != nullptr) {
                const std::lock_guard lock(request->first->m_dialogMutex);
                request->first->m_dialogResults.emplace_back(request->second, files[0]);
            } else if (files == nullptr) {
                RCCFRG_LOG_WARN("editor", "Диалог выбора папки: %s", SDL_GetError());
            }
            delete request;
        },
        context, m_window.handle(), nullptr, false);
}

void EditorApp::processDialogResults() {
    std::vector<std::pair<DialogKind, std::string>> results;
    {
        const std::lock_guard lock(m_dialogMutex);
        results.swap(m_dialogResults);
    }
    std::vector<std::string> imports;
    for (const auto& [kind, path] : results) {
        if (kind == DialogKind::AddAsset) {
            addAsset(path);
        } else if (kind == DialogKind::ImportAssets) {
            imports.push_back(path);
        } else if (kind == DialogKind::PlayRecording) {
            if (m_project) {
                requestPlaytest({m_project->projectFile(), {}, std::nullopt, {"--replay", path}});
            }
        } else {
            requestPending(kind == DialogKind::OpenProject ? Pending::Open : Pending::New, path);
        }
    }
    if (!imports.empty()) {
        importAssets(imports);
    }
}

// ---------------------------------------------------------------------------------------------
// Проекты

void EditorApp::requestPending(Pending action, std::string path) {
    m_pending = action;
    m_pendingPath = std::move(path);
    if (m_project && m_project->dirty() && m_options.frames == 0) {
        m_askSave = true;
    } else {
        runPending();
    }
}

void EditorApp::runPending() {
    const Pending action = std::exchange(m_pending, Pending::None);
    switch (action) {
    case Pending::Quit:
        m_running = false;
        break;
    case Pending::Open:
        openProject(projectFilePath(m_pendingPath));
        break;
    case Pending::New:
        createProject(m_pendingPath);
        break;
    case Pending::Close:
        closeProject();
        break;
    case Pending::None:
        break;
    }
}

void EditorApp::openProject(const std::string& path, bool startup) {
    cancelOpen();
    // Схема project:// — одна: проект, который открывается, монтирует её сразу, и прежний закрывается до этого.
    closeProject();
    Opening opening;
    opening.path = path;
    opening.progress = std::make_shared<EditorProject::OpenProgress>();
    opening.startup = startup;
    opening.project = EditorProject::openAsync(path, opening.progress);
    RCCFRG_LOG_INFO("editor", "Открытие проекта: %s", path.c_str());
    m_opening = std::move(opening);
    m_openFrames = OpenFrames{};
    m_openFrames.active = true;
}

bool EditorApp::openProjectNow(const std::string& path) {
    openProject(path);
    return finishOpen(true);
}

void EditorApp::trackOpenFrames() {
    if (!m_openFrames.active) {
        return;
    }
    const auto now = std::chrono::steady_clock::now();
    // Первый кадр программы (окно, шрифты) — не в счёт: он был бы таким и без проекта.
    if (m_openFrames.frames >= 2) {
        m_openFrames.maxMs =
            std::max(m_openFrames.maxMs, std::chrono::duration<double, std::milli>(now - m_openFrames.last).count());
    }
    m_openFrames.last = now;
    ++m_openFrames.frames;
    // Открылся и карта показана — или не открылся (отмена, ошибка).
    if (!m_opening && (!m_project || !loadingInBackground())) {
        m_openFrames.active = false;
        if (m_project && core::timingLog()) {
            core::logTiming("open-frame-max", m_openFrames.maxMs);
        }
    }
}

void EditorApp::cancelOpen() {
    if (!m_opening) {
        return;
    }
    RCCFRG_LOG_INFO("editor", "Открытие проекта отменено: %s", m_opening->path.c_str());
    const bool startup = m_opening->startup;
    m_opening.reset(); // брошенное обещание отменяет чтение и разбор, которые ещё не начались
    if (startup) {
        applyStartupOptions();
    }
}

bool EditorApp::finishOpen(bool wait) {
    if (!m_opening) {
        return m_project != nullptr;
    }
    if (wait) {
        m_opening->project.wait();
    }
    if (!m_opening->project.ready()) {
        return false;
    }
    Opening opening = std::move(*m_opening);
    m_opening.reset();
    if (opening.project.failed()) {
        showError(trf("error.openProject", opening.path, opening.project.error()));
        m_settings.removeRecent(opening.path);
        if (opening.startup) {
            applyStartupOptions();
        }
        return false;
    }
    m_project = opening.project.take();
    m_featuresProject = nullptr; // выключатели (M14b) — заново из файла нового проекта
    RCCFRG_LOG_INFO("editor", "Открытие проекта: файлов %zu, кадров за время открытия %ld", opening.progress->total,
                    opening.frames);
    // Шейдеры плагинов (M13e): .spv для исходников, которые изменились без редактора; ошибки — в «Консоль».
    m_shaderWatch = {};
    pollPluginShaders(true);
    const bool pixelArt = m_project->game().project.filter == data::FilterMode::PixelArt;
    m_resources = std::make_unique<gameplay::ResourceCache>(*m_registry, m_renderer, m_project->paths(),
                                                            pixelArt ? render::TextureFilter::Nearest
                                                                     : render::TextureFilter::Linear);
    std::error_code ec;
    const std::string absolute =
        core::utf8Path(std::filesystem::absolute(core::fsPath(opening.path), ec).lexically_normal());
    m_settings.addRecent(ec ? opening.path : absolute);
    saveSettings(m_settingsDir, m_settings);
    const data::MapIndex& index = mapIndex();
    const std::string& start = m_project->game().project.startMap;
    selectMap(index.find(start) != nullptr ? start : (index.maps.empty() ? std::string() : index.maps.front().id));
    // Проект в старом формате (тайлсеты до M11, снаряжение до M5d) — предложить перевод.
    if (!m_options.resave) {
        openMigration();
    }
    if (opening.startup) {
        applyStartupOptions();
    }
    return true;
}

bool EditorApp::createProject(const std::string& folder) {
    std::error_code ec;
    const std::filesystem::path target = core::fsPath(folder);
    if (std::filesystem::exists(target / "game.rccfrg", ec)) {
        showError(trf("error.projectExists", folder));
        return false;
    }
    const std::filesystem::path source = core::fsPath(m_resourceDir) / "template";
    std::filesystem::copy(source, target,
                          std::filesystem::copy_options::recursive | std::filesystem::copy_options::skip_existing, ec);
    // Новый проект — на языке редактора (решение 7 плана M7): поверх русского шаблона — файлы шаблона языка
    // (template-<язык>/: название, герой, класс, валюта, "language" и тексты интерфейса игры
    // data/strings/<язык>.json); русская таблица строк такому проекту не нужна.
    const std::filesystem::path localized = core::fsPath(m_resourceDir) / ("template-" + currentLanguage());
    if (!ec && currentLanguage() != "ru" && std::filesystem::is_directory(localized, ec)) {
        std::filesystem::copy(
            localized, target,
            std::filesystem::copy_options::recursive | std::filesystem::copy_options::overwrite_existing, ec);
        if (!ec) {
            std::filesystem::remove(target / "data" / "strings" / "ru.json", ec);
        }
    }
    if (ec) {
        showError(trf("error.createProject", folder, ec.message()));
        return false;
    }
    const std::string projectFile = core::utf8Path(target / "game.rccfrg");
    if (!openProjectNow(projectFile)) {
        return false;
    }
    // ID проекта — по имени папки (латиница, цифры, «-» и «_»): по нему — папка сохранений игры.
    std::string id;
    for (const char c : core::utf8Path(target.filename())) {
        const bool latin =
            (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_';
        id += latin ? static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c) : '-';
    }
    if (JsonDocument* project = m_project->edit(m_project->projectFileName()); project != nullptr && !id.empty()) {
        (*project)["id"] = id;
    }
    save();
    RCCFRG_LOG_INFO("editor", "Новый проект: %s", projectFile.c_str());
    return true;
}

void EditorApp::closeProject() {
    m_playtest.stop();
    if (m_tilemapper.stroke.active()) {
        m_tilemapper.stroke.cancel();
    }
    m_tilemapper = {};
    m_replaceTile = {};
    if (m_audio) {
        m_audio->stopMusic(0.0f);
    }
    for (SectionWindowState& state : m_windows) {
        state.json.clear();
        state.record = 0;
        state.focusField.clear();
    }
    m_badProjectId.clear();
    m_dbTextWrites.clear();
    m_deleteRecord = {};
    m_namesCache = {};
    m_jsonFile = {};
    m_testBattle = {};
    m_playtestAsk = false;
    m_stringsSites.clear();
    m_unusedStrings.clear();
    m_unusedStringsEdit = 0;
    m_assetRequest = {};
    m_assetResult = {};
    m_form = {};
    m_routeForm = {};
    m_paletteOpen = false;
    m_event = {};
    m_selectedEvent = 0;
    m_commonSelected = 0;
    m_commandSelection = {};
    m_listPath.clear();
    m_sheetsScanned = false;
    m_miniMap = {};
    m_stringUses.clear();
    m_stringUsesRevision = 0;
    m_preview.reset();
    // Состояние панелей — от закрытого проекта: «Ресурсы» хранят его файлы и текст LICENSES.md (запись
    // строки лицензии в новом проекте затёрла бы его LICENSES.md чужим), окна переименования и удаления
    // карты — её ID, кэши — бойцов, манифесты плагинов и поля ввода.
    {
        AssetsState fresh;
        fresh.folder = m_assets.folder;
        fresh.zoom = m_assets.zoom;
        m_assets = std::move(fresh);
    }
    m_sheetForm = {};
    m_renameId.clear();
    m_deleteId.clear();
    m_pluginManifests.clear();
    m_fighterCache.clear();
    m_fields.clear();
    // Идущая сборка переходит в следующий проект вместе со своей папкой: «Отчёт» и «Открыть папку» — её
    // (раньше папка сбрасывалась, и кнопки открывали папку сборки нового проекта рядом с журналом старой).
    if (!m_buildRunner.running()) {
        m_buildRunner.clear();
        m_build.outDir.clear();
    }
    m_build.message.clear();
    m_build.badVersion.clear();
    m_build.badAppId.clear();
    m_build.include.clear();
    m_mapLoad.reset(); // его колбэки обращаются к проекту и кэшу ресурсов
    m_map = {};
    m_currentMap.clear();
    m_history.clear();
    m_selection.reset();
    // Буфер карты и окно «Заменить тайл…» — тайлы тайлсетов закрытого проекта: в новом их может не быть.
    m_clipboard = {};
    m_clipboardRegions = false;
    m_replaceTile = {};
    resetFilterPreview(); // хэндлы ресурсов проекта — до кэша
    m_resources.reset();
    // Ресурсы закрытого проекта никто не держит — выгрузить все (пути project:// нового проекта те же).
    const std::size_t unloaded = m_registry->collect();
    RCCFRG_LOG_DEBUG("editor", "Ресурсов закрытого проекта выгружено: %zu", unloaded);
    m_project.reset();
    m_shaderWatch = {};
    m_indexStamp.reset();
    m_dbRecordCache = {};
    m_commandRowsCache.clear();
}

bool EditorApp::save() {
    if (!m_project) {
        return false;
    }
    if (m_stroke.active()) {
        endStroke();
    }
    const std::vector<std::string> saved = m_project->dirtyFiles();
    std::string error;
    if (!m_project->save(error)) {
        showError(trf("error.save", error));
        return false;
    }
    // Запущенный плейтест подхватывает сохранённое (решение 4 плана M6e; флажок — в меню «Игра»).
    if (m_playtest.running() && m_settings.autoReload && !saved.empty()) {
        m_playtest.sendReload(saved);
    }
    // Метаданные листов и другие файлы ресурсов могли измениться на диске — превью и карта читают их заново.
    m_assets.refreshResources = true;
    m_sheetsScanned = false;
    return true;
}

void EditorApp::resaveAll() {
    m_project->markAllDirty();
    const std::size_t files = m_project->dirtyFiles().size();
    std::string error;
    if (!m_project->save(error)) {
        RCCFRG_LOG_ERROR("editor", "--resave: %s", error.c_str());
        return;
    }
    RCCFRG_LOG_INFO("editor", "--resave: записано файлов: %zu", files);
}

void EditorApp::undo() {
    // Пока открыта форма, она правит копию: отмена под ней сделала бы её устаревшей. Посреди штриха
    // (кисть карты или свойств тайлсета) — тоже: «до» штриха содержало бы отменённую правку.
    if (m_stroke.active() || m_tilemapper.stroke.active() || !m_project || m_form.open || m_routeForm.open) {
        return;
    }
    m_history.undo(*m_project);
    if (!m_history.lastError().empty()) {
        showError(m_history.lastError());
    }
    assetsChanged(); // шаг мог перенести файлы (переименование, корзина)
}

void EditorApp::redo() {
    if (m_stroke.active() || m_tilemapper.stroke.active() || !m_project || m_form.open || m_routeForm.open) {
        return;
    }
    m_history.redo(*m_project);
    if (!m_history.lastError().empty()) {
        showError(m_history.lastError());
    }
    assetsChanged();
}

void EditorApp::startPlaytest(const std::string& mapId, std::optional<std::pair<int, int>> cell) {
    requestPlaytest({m_project ? m_project->projectFile() : std::string(), mapId, cell, {}});
}

void EditorApp::requestPlaytest(PlaytestStart start) {
    if (!m_project || !save()) {
        return;
    }
    // Сохранение проверило проект заново: с ошибками игра может не запуститься — сначала вопрос.
    if (!m_project->issues().empty() && m_options.frames == 0) {
        m_pendingPlaytest = std::move(start);
        m_playtestAsk = true;
        return;
    }
    launchPlayer(start);
}

void EditorApp::launchPlayer(const PlaytestStart& start) {
    m_showConsole = true;
    m_playtest.start(start);
}

} // namespace rccfrg::editor
