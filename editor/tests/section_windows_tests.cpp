// Окна разделов (M14a): «Система» и поля файла проекта разошлись по окнам «Геймплей», «Технологии» и «Графика» —
// ни одно поле не потеряно, каждое правит ровно один раздел (блок "time" — два: часы и кривая), и каждое поле
// читает разборщик движка. Навигация: раздел записей и поле файла находят свой раздел. Правка формы файла проекта
// сохраняет незнакомые ключи.

#include <rccfrg/data/database.hpp>
#include <rccfrg/data/json_writer.hpp>
#include <rccfrg/data/project.hpp>
#include <rccfrg/editor/database_documents.hpp>
#include <rccfrg/editor/history.hpp>
#include <rccfrg/editor/project.hpp>
#include <rccfrg/editor/section_windows.hpp>
#include <rccfrg/test/temp_folder.hpp>

#include <doctest/doctest.h>

#include <filesystem>
#include <map>
#include <set>
#include <string>
#include <vector>

using namespace rccfrg;
using namespace rccfrg::editor;

namespace {

// Сколько разделов правят поле key файла file (ключ верхнего уровня).
std::map<std::string, int> fieldCoverage(FieldFile file) {
    std::map<std::string, int> covered;
    for (const WindowPage& page : windowPages()) {
        for (const FieldGroup& group : page.groups) {
            if (group.file != file) {
                continue;
            }
            for (const DbField& field : group.fields) {
                ++covered[std::string(field.key)];
            }
        }
    }
    return covered;
}

std::span<const std::uint8_t> bytesOf(const std::string& text) {
    return {reinterpret_cast<const std::uint8_t*>(text.data()), text.size()};
}

JsonDocument readDemo(const char* relative) {
    std::string error;
    const std::filesystem::path path = std::filesystem::path(RCCFRG_DEMO_DIR) / relative;
    std::vector<std::uint8_t> bytes;
    REQUIRE(data::readDataFile(path.string(), bytes, error));
    std::optional<JsonDocument> document = data::parseJsonDocument(bytes, error);
    REQUIRE_MESSAGE(document.has_value(), error);
    return *document;
}

} // namespace

TEST_CASE("окна разделов: окна, разделы и их ID") {
    CHECK(windowPages().size() ==
          windowPages(SectionWindow::Database).size() + windowPages(SectionWindow::Gameplay).size() +
              windowPages(SectionWindow::Technology).size() + windowPages(SectionWindow::Graphics).size());
    for (std::size_t i = 0; i < kSectionWindowCount; ++i) {
        const auto window = static_cast<SectionWindow>(i);
        CHECK(windowById(windowId(window)) == window);
        CHECK_FALSE(windowPages(window).empty());
        std::set<std::string_view> ids;
        for (const WindowPage& page : windowPages(window)) {
            CHECK(page.window == window);
            CHECK(ids.insert(page.id).second); // ID раздела в окне не повторяется
            CHECK(findPage(window, page.id) == &page);
        }
    }
    CHECK_FALSE(windowById("system").has_value());
    // «Системы» в базе данных больше нет; анимации и частицы — в «Графике».
    CHECK(findPage(SectionWindow::Database, "system") == nullptr);
    CHECK(sectionPage(DbSection::System) == nullptr);
    REQUIRE(sectionPage(DbSection::Animations) != nullptr);
    CHECK(sectionPage(DbSection::Animations)->window == SectionWindow::Graphics);
    CHECK(sectionPage(DbSection::Particles)->window == SectionWindow::Graphics);
    CHECK(sectionPage(DbSection::Actors)->window == SectionWindow::Database);
    CHECK(sectionPage(DbSection::Names)->kind == PageKind::Names);
    CHECK(pageTitleKey(*findPage(SectionWindow::Gameplay, "battle")) == "section.battle");
    CHECK(pageTitleKey(*sectionPage(DbSection::Troops)) == "db.section.troops");
    // Каждый раздел-список базы данных (кроме «Системы» и имён) — ровно в одном окне.
    for (const DbSectionDesc& desc : databaseSections()) {
        if (desc.isList()) {
            CHECK_MESSAGE(sectionPage(desc.section) != nullptr, desc.id);
        }
    }
}

TEST_CASE("окна разделов: ни одно поле «Системы» не потеряно, каждое — в одном разделе") {
    const std::map<std::string, int> covered = fieldCoverage(FieldFile::System);
    for (const std::string_view key : sectionDesc(DbSection::System).keyOrder) {
        if (key == "format" || key == "version") {
            continue;
        }
        const auto it = covered.find(std::string(key));
        REQUIRE_MESSAGE(it != covered.end(), "поле «Системы» без раздела: " << key);
        // Блок "time" поделён: часы — «Геймплей», кривая — «Графика».
        CHECK_MESSAGE(it->second == (key == "time" ? 2 : 1), key);
    }
    for (const auto& [key, count] : covered) {
        const std::span<const std::string_view> order = sectionDesc(DbSection::System).keyOrder;
        CHECK_MESSAGE(std::find(order.begin(), order.end(), key) != order.end(), "лишнее поле: " << key);
    }
    REQUIRE(fieldPage(FieldFile::System, "time") != nullptr);
    CHECK(fieldPage(FieldFile::System, "time")->id == "time");
    CHECK(fieldPage(FieldFile::System, "time", "length")->window == SectionWindow::Gameplay);
    CHECK(fieldPage(FieldFile::System, "time", "curve")->id == "lighting");
    CHECK(fieldPage(FieldFile::System, "battle")->window == SectionWindow::Gameplay);
    CHECK(fieldPage(FieldFile::System, "icons")->window == SectionWindow::Graphics);
    CHECK(fieldPage(FieldFile::System, "camera")->window == SectionWindow::Technology);
    CHECK(fieldPage(FieldFile::System, "nope") == nullptr);
}

TEST_CASE("окна разделов: ни одно поле файла проекта не потеряно (кроме списка плагинов)") {
    const std::map<std::string, int> covered = fieldCoverage(FieldFile::Project);
    for (const std::string_view key : projectKeyOrder()) {
        if (key == "format" || key == "version" || key == "plugins") {
            CHECK(fieldPage(FieldFile::Project, key) == nullptr); // список плагинов — окно «Плагины»
            continue;
        }
        const auto it = covered.find(std::string(key));
        REQUIRE_MESSAGE(it != covered.end(), "поле проекта без раздела: " << key);
        // Выключатели (M14b) — в разделах «Возможности» трёх окон, у каждого свои флажки;
        // «Управление» (M16d) — раскладка по умолчанию и сетка букв на одной странице.
        const int expected = key == "features" ? 3 : key == "controls" ? 2 : 1;
        CHECK_MESSAGE(it->second == expected, key);
    }
    CHECK(covered.size() == projectKeyOrder().size() - 3);
    CHECK(fieldPage(FieldFile::Project, "font")->id == "windows");
    CHECK(fieldPage(FieldFile::Project, "title")->window == SectionWindow::Technology);
    CHECK(fieldPage(FieldFile::Project, "start")->window == SectionWindow::Gameplay);
    CHECK(fieldPage(FieldFile::Project, "build")->id == "build");
    CHECK(fieldPage(FieldFile::Project, "buttonPrompts")->id == "buttonPrompts"); // «Графика → Подсказки кнопок» (M16e)
    CHECK(fieldPage(FieldFile::Project, "buttonPrompts")->window == SectionWindow::Graphics);
    CHECK(fieldPage(FieldFile::Project, "controls")->id == "controls"); // «Технологии → Управление» (M16b)
    CHECK(fieldPage(FieldFile::Project, "controls")->window == SectionWindow::Technology);
    CHECK(fieldPage(FieldFile::Project, "features")->window == SectionWindow::Gameplay);
    CHECK(fieldPage(FieldFile::Project, "features", "weather")->window == SectionWindow::Graphics);
    CHECK(fieldPage(FieldFile::Project, "features", "plugins")->window == SectionWindow::Technology);
    CHECK(fieldPage(FieldFile::Project, "features", "battle")->id == "features");
}

TEST_CASE("окна разделов: «Возможности» в трёх окнах, разделы выключаемых возможностей знают свою (M14b)") {
    for (const data::FeatureArea area :
         {data::FeatureArea::Gameplay, data::FeatureArea::Technology, data::FeatureArea::Graphics}) {
        const WindowPage* page = findPage(featureWindow(area), "features");
        REQUIRE(page != nullptr);
        CHECK(page == &windowPages(featureWindow(area)).back()); // последний раздел окна
        REQUIRE(page->groups.size() == 1);
        CHECK(page->groups[0].fields[0].kind == DbFieldKind::Features);
        CHECK(page->groups[0].fields[0].values == data::featureAreaId(area));
    }
    CHECK(findPage(SectionWindow::Gameplay, "battle")->feature == "battle");
    CHECK(sectionPage(DbSection::Troops)->feature == "battle");
    CHECK(sectionPage(DbSection::Particles)->feature == "particles");
    CHECK(findPage(SectionWindow::Graphics, "shaders")->feature == "pluginShaders");
    CHECK(sectionPage(DbSection::Actors)->feature.empty());
    for (const WindowPage& page : windowPages()) {
        const bool known = page.feature.empty() || data::findFeature(page.feature) != nullptr;
        CHECK_MESSAGE(known, page.id);
    }
}

TEST_CASE("окна разделов: каждое поле разделов читает разборщик движка") {
    // Поле с неверным значением ([[]] — не число, не строка, не объект и не список записей) — ошибка разбора
    // именно в этом поле: значит, описание раздела и разборщик говорят об одном ключе.
    const JsonDocument system = readDemo("data/database/system.json");
    for (const auto& [key, count] : fieldCoverage(FieldFile::System)) {
        JsonDocument broken = system;
        broken[key] = JsonDocument::parse("[[]]");
        const std::string text = data::writeJson(broken, data::JsonStyle::Expanded);
        const data::LoadResult<data::SystemDef> parsed = data::parseSystem(bytesOf(text), "system.json");
        REQUIRE_MESSAGE(!parsed.ok(), "разборщик «Системы» не читает поле " << key);
        CHECK_MESSAGE(parsed.field.starts_with(key), key << ": ошибка в поле «" << parsed.field << "»");
    }
    const JsonDocument project = readDemo("game.rccfrg");
    for (const auto& [key, count] : fieldCoverage(FieldFile::Project)) {
        JsonDocument broken = project;
        broken[key] = JsonDocument::parse("[[]]");
        const std::string text = data::writeJson(broken, data::JsonStyle::Expanded);
        const data::LoadResult<data::ProjectDef> parsed = data::parseProject(bytesOf(text), "game.rccfrg");
        REQUIRE_MESSAGE(!parsed.ok(), "разборщик проекта не читает поле " << key);
        CHECK_MESSAGE(parsed.field.starts_with(key), key << ": ошибка в поле «" << parsed.field << "»");
    }
}

TEST_CASE("окна разделов: правка формы файла проекта — шаг истории, незнакомые ключи остаются") {
    test::TempFolder dir("section-windows-project");
    std::filesystem::copy(RCCFRG_DEMO_DIR, dir, std::filesystem::copy_options::recursive);
    auto opened = EditorProject::open((std::filesystem::path(dir) / "game.rccfrg").string());
    REQUIRE_MESSAGE(opened.ok(), opened.error);
    EditorProject& project = **opened.value;
    const std::string path = project.projectFileName();
    REQUIRE(project.document(path) != nullptr);

    // Ключ, которого движок не знает (плагин или будущая версия), — в файле.
    History history;
    {
        Transaction add(project, "extra", {path});
        (*project.edit(path))["x-tool"] = JsonDocument::parse(R"({"keep": true})");
        add.commit(history);
    }
    // Форма раздела правит рабочую копию и пишет её целиком (как commitObject редактора).
    JsonDocument working = *project.document(path);
    setOrdered(working, "tileSize", 32, projectKeyOrder());
    {
        Transaction edit(project, "Раздел «Экран»", {path});
        *project.edit(path) = working;
        edit.commit(history);
    }
    const JsonDocument& after = *project.document(path);
    CHECK(after["tileSize"] == 32);
    CHECK(after["x-tool"]["keep"] == true);
    CHECK(after["plugins"].size() == 4); // список плагинов форма не трогает
    project.refresh();
    CHECK(project.game().project.tileSize == 32);
    // Отмена возвращает прежнее значение.
    REQUIRE(history.canUndo());
    (void)history.undo(project);
    CHECK((*project.document(path))["tileSize"] == 48);
}

TEST_CASE("окна разделов: «Звуки шагов» — в «Геймплее», поле footsteps «Системы» (M15b)") {
    const WindowPage* page = findPage(SectionWindow::Gameplay, "footsteps");
    REQUIRE(page != nullptr);
    CHECK(pageTitleKey(*page) == "section.footsteps");
    REQUIRE(page->groups.size() == 1);
    REQUIRE(page->groups[0].fields.size() == 1);
    CHECK(page->groups[0].fields[0].key == "footsteps");
    CHECK(page->groups[0].fields[0].kind == DbFieldKind::Footsteps);
}
