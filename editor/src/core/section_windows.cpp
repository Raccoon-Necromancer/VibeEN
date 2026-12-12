#include <rccfrg/editor/section_windows.hpp>

#include <algorithm>
#include <array>
#include <vector>

namespace rccfrg::editor {

namespace {

using K = DbFieldKind;
using S = DbSection;
using W = SectionWindow;

constexpr DbField projectField(std::string_view key, DbFieldKind kind, std::string_view label, bool optional) {
    return {key, kind, label, 0, 0, 0, {}, S::Actors, {}, optional, {}, {}};
}
constexpr DbField projectObject(std::string_view key, std::string_view label, std::span<const DbField> children,
                                std::span<const std::string_view> order, bool optional) {
    return {key, K::Object, label, 0, 0, 0, {}, S::Actors, {}, optional, children, order};
}

// --- поля файла проекта (data/project.hpp: parseProject)
constexpr std::string_view kProjectOrder[] = {
    "format",  "version",  "id",       "title",      "language",    "tileSize",      "filter",
    "start",   "player",   "font",     "windowSkin", "titleScreen", "buttonPrompts", "sounds",
    "plugins", "features", "controls", "icon",       "build"};
constexpr std::string_view kPlayerOrder[] = {"sheet"};
constexpr DbField kPlayer[] = {projectField("sheet", K::Sheet, "playerSheet", false)};
constexpr std::string_view kUiSoundsOrder[] = {"cursor", "ok", "cancel"};
constexpr DbField kUiSounds[] = {
    projectField("cursor", K::Sound, "soundCursor", true),
    projectField("ok", K::Sound, "soundOk", true),
    projectField("cancel", K::Sound, "soundCancel", true),
};
constexpr std::string_view kTitleOrder[] = {"image", "music"};
constexpr DbField kTitle[] = {
    {"image", K::Image, "titleImage", 0, 0, 0, {}, S::Actors, "assets/system", true, {}, {}},
    projectField("music", K::Music, "titleMusic", true),
};

constexpr DbField kStartProject[] = {
    projectField("start", K::StartPoint, "startPoint", false),
    projectObject("player", "player", kPlayer, kPlayerOrder, false),
};
constexpr DbField kProjectMain[] = {
    projectField("id", K::ProjectId, "projectId", true),
    projectField("title", K::Text, "gameTitle", false),
    projectField("language", K::Language, "gameLanguage", true),
};
constexpr DbField kScreenProject[] = {
    {"tileSize", K::Int, "tileSize", 8, 256, 48, {}, S::Actors, {}, false, {}, {}},
    {"filter", K::Choice, "filter", 0, 0, 0, "pixel-art|smooth", S::Actors, {}, false, {}, {}},
};
constexpr DbField kSoundProject[] = {projectObject("sounds", "uiSounds", kUiSounds, kUiSoundsOrder, true)};
constexpr DbField kBuildProject[] = {
    projectField("icon", K::GameIcon, "gameIcon", true),
    projectField("build", K::Build, "build", true),
};
constexpr DbField kWindowsProject[] = {
    projectField("windowSkin", K::WindowSkin, "windowSkin", true),
    projectField("font", K::Font, "font", true),
};
constexpr DbField kTitleProject[] = {projectObject("titleScreen", "titleScreen", kTitle, kTitleOrder, true)};
// Свой лист значков кнопок (M16e) с предпросмотром всех видов значков.
constexpr DbField kButtonPromptsProject[] = {projectField("buttonPrompts", K::ButtonPrompts, "buttonPrompts", true)};
// Управление: раскладка по умолчанию (M16d) и страницы сетки букв (M16b).
constexpr DbField kControlsProject[] = {projectField("controls", K::KeyBindings, "keyBindings", true),
                                        projectField("controls", K::LetterPages, "letterPages", true)};
// Выключатели возможностей (M14b): один объект "features", у каждого окна — свои флажки (values — ID окна).
constexpr DbField kFeaturesGameplay[] = {
    {"features", K::Features, "featuresGameplay", 0, 0, 0, "gameplay", S::Actors, {}, true, {}, {}}};
constexpr DbField kFeaturesTechnology[] = {
    {"features", K::Features, "featuresTechnology", 0, 0, 0, "technology", S::Actors, {}, true, {}, {}}};
constexpr DbField kFeaturesGraphics[] = {
    {"features", K::Features, "featuresGraphics", 0, 0, 0, "graphics", S::Actors, {}, true, {}, {}}};
constexpr FieldGroup kFeaturesGameplayGroups[] = {{FieldFile::Project, kFeaturesGameplay}};
constexpr FieldGroup kFeaturesTechnologyGroups[] = {{FieldFile::Project, kFeaturesTechnology}};
constexpr FieldGroup kFeaturesGraphicsGroups[] = {{FieldFile::Project, kFeaturesGraphics}};

// Поле «Системы» по ключу (и виду — у поделённого блока "time"): описания — из kSystemFields
// (database_documents.cpp), чтобы форма раздела была той же, что у прежней формы «Системы».
const DbField& systemField(std::string_view key, std::optional<DbFieldKind> kind = std::nullopt) {
    const std::span<const DbField> fields = sectionDesc(S::System).fields;
    const auto it = std::find_if(fields.begin(), fields.end(), [&](const DbField& field) {
        return field.key == key && (!kind || field.kind == *kind);
    });
    return *it; // ключи ниже — из kSystemFields (тест «разделы окон» сверяет)
}

struct Tables {
    // Поля «Системы» по разделам (копии описаний kSystemFields — тот же порядок, что в прежней форме).
    std::vector<DbField> start;
    std::vector<DbField> equipment;
    std::vector<DbField> elements;
    std::vector<DbField> battle;
    std::vector<DbField> saves;
    std::vector<DbField> clock;
    std::vector<DbField> camera;
    std::vector<DbField> sounds;
    std::vector<DbField> icons;
    std::vector<DbField> curve;
    std::vector<DbField> footsteps;
    // Группы разделов.
    std::array<FieldGroup, 2> startGroups;
    std::array<FieldGroup, 1> equipmentGroups;
    std::array<FieldGroup, 1> elementsGroups;
    std::array<FieldGroup, 1> battleGroups;
    std::array<FieldGroup, 1> savesGroups;
    std::array<FieldGroup, 1> clockGroups;
    std::array<FieldGroup, 1> projectGroups;
    std::array<FieldGroup, 2> screenGroups;
    std::array<FieldGroup, 2> soundGroups;
    std::array<FieldGroup, 1> controlsGroups;
    std::array<FieldGroup, 1> buildGroups;
    std::array<FieldGroup, 1> windowsGroups;
    std::array<FieldGroup, 1> iconsGroups;
    std::array<FieldGroup, 1> titleGroups;
    std::array<FieldGroup, 1> buttonPromptsGroups;
    std::array<FieldGroup, 1> curveGroups;
    std::array<FieldGroup, 1> footstepsGroups;
    std::vector<WindowPage> pages;

    Tables() {
        const auto pick = [](std::initializer_list<std::string_view> keys) {
            std::vector<DbField> fields;
            for (const std::string_view key : keys) {
                fields.push_back(systemField(key));
            }
            return fields;
        };
        start = pick({"party", "gold", "currency"});
        equipment = pick({"equipSlots"});
        elements = pick({"elements"});
        battle = pick({"battle"});
        saves = pick({"saveSlots", "saveInMenu"});
        clock = {systemField("time", K::DayClock)};
        camera = pick({"camera"});
        sounds = pick({"sounds", "audio"}); // системные звуки, джинглы и громкости по умолчанию (M15a)
        icons = pick({"icons"});
        curve = {systemField("time", K::DayCurve)};
        footsteps = pick({"footsteps"});

        startGroups = {FieldGroup{FieldFile::Project, kStartProject}, FieldGroup{FieldFile::System, start}};
        equipmentGroups = {FieldGroup{FieldFile::System, equipment}};
        elementsGroups = {FieldGroup{FieldFile::System, elements}};
        battleGroups = {FieldGroup{FieldFile::System, battle}};
        savesGroups = {FieldGroup{FieldFile::System, saves}};
        clockGroups = {FieldGroup{FieldFile::System, clock}};
        projectGroups = {FieldGroup{FieldFile::Project, kProjectMain}};
        screenGroups = {FieldGroup{FieldFile::Project, kScreenProject}, FieldGroup{FieldFile::System, camera}};
        soundGroups = {FieldGroup{FieldFile::Project, kSoundProject}, FieldGroup{FieldFile::System, sounds}};
        controlsGroups = {FieldGroup{FieldFile::Project, kControlsProject}};
        buildGroups = {FieldGroup{FieldFile::Project, kBuildProject}};
        windowsGroups = {FieldGroup{FieldFile::Project, kWindowsProject}};
        iconsGroups = {FieldGroup{FieldFile::System, icons}};
        titleGroups = {FieldGroup{FieldFile::Project, kTitleProject}};
        buttonPromptsGroups = {FieldGroup{FieldFile::Project, kButtonPromptsProject}};
        curveGroups = {FieldGroup{FieldFile::System, curve}};
        footstepsGroups = {FieldGroup{FieldFile::System, footsteps}};

        // «База данных»: всё RPG-содержимое — разделы записей по порядку, затем общие события и имена.
        for (const DbSectionDesc& desc : databaseSections()) {
            if (desc.isList() && desc.section != S::Animations && desc.section != S::Particles) {
                // Враги и группы — только для боя (M14b).
                const bool battleOnly = desc.section == S::Enemies || desc.section == S::Troops;
                pages.push_back(
                    {W::Database, desc.id, PageKind::Records, desc.section, {}, battleOnly ? "battle" : ""});
            }
        }
        pages.push_back({W::Database, "common-events", PageKind::CommonEvents, S::Actors, {}});
        pages.push_back({W::Database, "names", PageKind::Names, S::Names, {}});
        // «Геймплей» — правила игры.
        pages.push_back({W::Gameplay, "start", PageKind::Fields, S::System, startGroups});
        pages.push_back({W::Gameplay, "equipment", PageKind::Fields, S::System, equipmentGroups});
        pages.push_back({W::Gameplay, "elements", PageKind::Fields, S::System, elementsGroups});
        pages.push_back({W::Gameplay, "battle", PageKind::Fields, S::System, battleGroups, "battle"});
        pages.push_back({W::Gameplay, "saves", PageKind::Fields, S::System, savesGroups, "saves"});
        pages.push_back({W::Gameplay, "time", PageKind::Fields, S::System, clockGroups, "dayTime"});
        pages.push_back({W::Gameplay, "footsteps", PageKind::Fields, S::System, footstepsGroups}); // M15b
        pages.push_back({W::Gameplay, "features", PageKind::Fields, S::System, kFeaturesGameplayGroups});
        // «Технологии» — проект, экран, звук, управление, сборка.
        pages.push_back({W::Technology, "project", PageKind::Fields, S::System, projectGroups});
        pages.push_back({W::Technology, "screen", PageKind::Fields, S::System, screenGroups});
        pages.push_back({W::Technology, "sound", PageKind::Fields, S::System, soundGroups});
        pages.push_back({W::Technology, "controls", PageKind::Fields, S::System, controlsGroups}); // M16b
        pages.push_back({W::Technology, "build", PageKind::Fields, S::System, buildGroups});
        pages.push_back({W::Technology, "features", PageKind::Fields, S::System, kFeaturesTechnologyGroups});
        // «Графика» — окна, иконки, титул, подсказки кнопок, анимации, частицы, свет, шейдеры.
        pages.push_back({W::Graphics, "windows", PageKind::Fields, S::System, windowsGroups});
        pages.push_back({W::Graphics, "icons", PageKind::Fields, S::System, iconsGroups});
        pages.push_back({W::Graphics, "title", PageKind::Fields, S::System, titleGroups});
        pages.push_back({W::Graphics, "buttonPrompts", PageKind::Fields, S::System, buttonPromptsGroups}); // M16e
        pages.push_back({W::Graphics, "animations", PageKind::Records, S::Animations, {}});
        pages.push_back({W::Graphics, "particles", PageKind::Records, S::Particles, {}, "particles"});
        pages.push_back({W::Graphics, "lighting", PageKind::Fields, S::System, curveGroups, "lighting"});
        pages.push_back({W::Graphics, "shaders", PageKind::PluginShaders, S::System, {}, "pluginShaders"});
        pages.push_back({W::Graphics, "features", PageKind::Fields, S::System, kFeaturesGraphicsGroups});
    }
};

const Tables& tables() {
    static const Tables kTables;
    return kTables;
}

constexpr std::string_view kWindowIds[] = {"database", "gameplay", "technology", "graphics"};

} // namespace

std::string_view windowId(SectionWindow window) noexcept {
    return kWindowIds[static_cast<std::size_t>(window)];
}

std::optional<SectionWindow> windowById(std::string_view id) noexcept {
    for (std::size_t i = 0; i < std::size(kWindowIds); ++i) {
        if (kWindowIds[i] == id) {
            return static_cast<SectionWindow>(i);
        }
    }
    return std::nullopt;
}

std::span<const WindowPage> windowPages() {
    return tables().pages;
}

std::span<const WindowPage> windowPages(SectionWindow window) {
    const std::span<const WindowPage> all = windowPages();
    const auto first =
        std::find_if(all.begin(), all.end(), [&](const WindowPage& page) { return page.window == window; });
    const auto last = std::find_if(first, all.end(), [&](const WindowPage& page) { return page.window != window; });
    return {first, last};
}

const WindowPage* findPage(SectionWindow window, std::string_view id) {
    for (const WindowPage& page : windowPages(window)) {
        if (page.id == id) {
            return &page;
        }
    }
    return nullptr;
}

std::string pageTitleKey(const WindowPage& page) {
    switch (page.kind) {
    case PageKind::Records:
        return "db.section." + std::string(page.id);
    case PageKind::CommonEvents:
        return "db.section.commonEvents";
    case PageKind::Names:
        return "db.section.names";
    case PageKind::Fields:
    case PageKind::PluginShaders:
        break;
    }
    return "section." + std::string(page.id);
}

const WindowPage* sectionPage(DbSection section) {
    for (const WindowPage& page : windowPages()) {
        if ((page.kind == PageKind::Records && page.records == section) ||
            (page.kind == PageKind::Names && section == S::Names)) {
            return &page;
        }
    }
    return nullptr;
}

SectionWindow featureWindow(data::FeatureArea area) noexcept {
    switch (area) {
    case data::FeatureArea::Gameplay:
        return W::Gameplay;
    case data::FeatureArea::Technology:
        return W::Technology;
    case data::FeatureArea::Graphics:
        break;
    }
    return W::Graphics;
}

const WindowPage* fieldPage(FieldFile file, std::string_view key, std::string_view subkey) {
    // Выключатели (M14b): раздел «Возможности» окна возможности subkey.
    if (file == FieldFile::Project && key == "features") {
        const data::FeatureInfo* feature = data::findFeature(subkey);
        return findPage(featureWindow(feature != nullptr ? feature->area : data::FeatureArea::Gameplay), "features");
    }
    for (const WindowPage& page : windowPages()) {
        for (const FieldGroup& group : page.groups) {
            if (group.file != file) {
                continue;
            }
            for (const DbField& field : group.fields) {
                if (field.key != key) {
                    continue;
                }
                // Блок "time": кривая — в «Освещении и сутках», остальное — в «Времени суток».
                if (field.kind == K::DayCurve && subkey != "curve") {
                    continue;
                }
                if (field.kind == K::DayClock && subkey == "curve") {
                    continue;
                }
                return &page;
            }
        }
    }
    return nullptr;
}

std::span<const std::string_view> projectKeyOrder() {
    return kProjectOrder;
}

} // namespace rccfrg::editor
