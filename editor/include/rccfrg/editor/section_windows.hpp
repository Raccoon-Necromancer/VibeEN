#pragma once

// Окна разделов строки engineer (шаг M14a): «База данных», «Геймплей», «Технологии» и «Графика» устроены одинаково —
// слева разделы, справа форма. Здесь — какие разделы в каком окне и какие поля «Системы» (data/database/system.json)
// и файла проекта (game.rccfrg) правит каждый раздел; описания полей — те же, что у форм базы данных
// (database_documents.hpp: решение 6 плана M14 — перенос не меняет форм). Рисует EditorApp::drawSectionWindow
// (editor/src/app/section_window.cpp).
//
// Надписи: окно — термин "panel.<ID окна>", раздел записей — "db.section.<ID>", остальные разделы — "section.<ID>".

#include <rccfrg/data/features.hpp>
#include <rccfrg/editor/database_documents.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace rccfrg::editor {

enum class SectionWindow : std::uint8_t { Database, Gameplay, Technology, Graphics };
inline constexpr std::size_t kSectionWindowCount = 4;

enum class PageKind : std::uint8_t {
    Records, // записи раздела базы данных (WindowPage::records): список слева, форма записи справа
    CommonEvents, // общие события (M10)
    Names, // имена переменных и переключателей
    Fields, // группы полей «Системы» и файла проекта
    PluginShaders // шейдеры включённых плагинов (M13e): список, состояние компиляции, ошибки
};

// Файл, поля которого правит группа раздела.
enum class FieldFile : std::uint8_t { System, Project };

struct FieldGroup {
    FieldFile file = FieldFile::System;
    std::span<const DbField> fields;
};

struct WindowPage {
    SectionWindow window = SectionWindow::Database;
    std::string_view id; // "battle"; раздел записей — ID раздела БД ("actors"), общие события — "common-events"
    PageKind kind = PageKind::Fields;
    DbSection records = DbSection::Actors; // Records
    std::span<const FieldGroup> groups; // Fields
    // Возможность, без которой раздел не работает в игре (M14b): выключена — форма серая, с кнопкой «Включить».
    std::string_view feature = {};
};

// ID окна: "database", "gameplay", "technology", "graphics" (флаг --window, термин "panel.<ID>").
[[nodiscard]] std::string_view windowId(SectionWindow window) noexcept;
[[nodiscard]] std::optional<SectionWindow> windowById(std::string_view id) noexcept;

// Все разделы — по окнам, в порядке списка окна.
[[nodiscard]] std::span<const WindowPage> windowPages();
// Разделы окна по порядку.
[[nodiscard]] std::span<const WindowPage> windowPages(SectionWindow window);
// Раздел окна по ID; nullptr — нет такого.
[[nodiscard]] const WindowPage* findPage(SectionWindow window, std::string_view id);
// Термин названия раздела: "db.section.<ID>" у записей, общих событий и имён, иначе "section.<ID>".
[[nodiscard]] std::string pageTitleKey(const WindowPage& page);

// Где теперь раздел базы данных: записи — их раздел (анимации и частицы — в «Графике»), имена — раздел «Имена»;
// «Система» разошлась по разделам окон (fieldPage) — nullptr.
[[nodiscard]] const WindowPage* sectionPage(DbSection section);
// Раздел, который правит поле key (ключ верхнего уровня) файла file; nullptr — поле не правит ни один раздел
// (у файла проекта — "format", "version" и "plugins": список плагинов — окно «Плагины»). Блок "time" «Системы»
// поделён: subkey "curve" — кривая суток («Графика → Освещение и сутки»), остальное — часы («Геймплей → Время суток»).
// Объект "features" файла проекта (M14b) — в разделах «Возможности» трёх окон: subkey — ID возможности (её окно),
// без него — «Геймплей».
[[nodiscard]] const WindowPage* fieldPage(FieldFile file, std::string_view key, std::string_view subkey = {});

// Окно, в разделе «Возможности» которого выключатель области area (M14b).
[[nodiscard]] SectionWindow featureWindow(data::FeatureArea area) noexcept;

// Ключи файла проекта в привычном порядке (как в демо и шаблоне): правка формы вписывает новое поле на его место.
[[nodiscard]] std::span<const std::string_view> projectKeyOrder();

} // namespace rccfrg::editor
