// Таблицы языка редактора (план M7, шаг M7c): русская — запасная, сообщения core::msg — из раздела
// "messages", ключи, которые код собирает из таблиц команд и полей БД, есть в таблицах обоих языков.
// Ключи-литералы tr("…") и одинаковость ключей и подстановок таблиц проверяет tools/check_lang.py.

#include <rccfrg/core/message.hpp>
#include <rccfrg/core/profiler.hpp>
#include <rccfrg/editor/command_table.hpp>
#include <rccfrg/editor/database_documents.hpp>
#include <rccfrg/editor/section_windows.hpp>
#include <rccfrg/editor/terms.hpp>

#include <doctest/doctest.h>

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using namespace rccfrg;
using namespace rccfrg::editor;

namespace {

const std::string kLangDir = std::string(RCCFRG_LANG_DIR) + "/";

// Язык теста — до конца теста; потом русский без таблицы сообщений, как у остальных тестов.
struct LanguageGuard {
    ~LanguageGuard() {
        (void)loadLanguage(kLangDir, "ru");
        core::setMessageTable(nullptr);
    }
};

bool hasCyrillic(std::string_view text) {
    // Кириллица в UTF-8 — первые байты 0xD0…0xD3.
    for (const char c : text) {
        const auto byte = static_cast<unsigned char>(c);
        if (byte >= 0xD0 && byte <= 0xD3) {
            return true;
        }
    }
    return false;
}

// Ключи терминов, которые редактор собирает из таблиц команд и полей базы данных.
std::vector<std::string> builtKeys() {
    std::vector<std::string> keys;
    for (const std::string_view group : kCommandGroupNames) {
        keys.push_back("cmdgroup." + std::string(group));
    }
    for (const CommandDesc& command : commandTable()) {
        keys.push_back("cmd." + std::string(command.id));
        keys.push_back("cmdhint." + std::string(command.id));
        for (const FieldDesc& field : command.fields) {
            if (!field.label.empty()) {
                keys.push_back("field." + std::string(field.label));
            }
        }
        if (const std::string_view end = blockEndTerm(command.id); !end.empty()) {
            keys.emplace_back(end);
        }
    }
    const auto addFields = [&keys](const auto& self, std::span<const DbField> fields) -> void {
        for (const DbField& field : fields) {
            if (!field.label.empty()) {
                keys.push_back("dbfield." + std::string(field.label));
            }
            self(self, field.children);
        }
    };
    for (std::size_t phase = 0; phase < core::kProfilePhaseCount; ++phase) {
        keys.push_back("profiler.phase." + std::string(core::profilePhaseKey(static_cast<core::ProfilePhase>(phase))));
    }
    for (const DbSectionDesc& section : databaseSections()) {
        keys.push_back("db.section." + std::string(section.id));
        addFields(addFields, section.fields);
    }
    // Окна разделов (M14a): названия окон и разделов, поля файла проекта и значения выбора.
    for (std::size_t window = 0; window < kSectionWindowCount; ++window) {
        keys.push_back("panel." + std::string(windowId(static_cast<SectionWindow>(window))));
    }
    for (const WindowPage& page : windowPages()) {
        keys.push_back(pageTitleKey(page));
        for (const FieldGroup& group : page.groups) {
            addFields(addFields, group.fields);
            for (const DbField& field : group.fields) {
                if (field.kind != DbFieldKind::Choice) {
                    continue; // у выключателей (M14b) values — ID окна, а не значения выбора
                }
                for (const std::string_view value : dbChoiceValues(field)) {
                    keys.push_back("dbvalue." + std::string(field.label) + "." + std::string(value));
                }
            }
        }
    }
    // Описания выключателей возможностей (M14b): что выключается.
    for (const data::FeatureInfo& feature : data::featureTable()) {
        keys.push_back("feature." + std::string(feature.id) + "Hint");
    }
    return keys;
}

void writeText(const std::filesystem::path& path, const std::string& text) {
    std::ofstream out(path, std::ios::binary);
    out << text;
}

} // namespace

TEST_CASE("языки: русский — запасной, нет термина и там — ключ; сообщения — из раздела messages") {
    const LanguageGuard guard;
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "rccfrg-terms-test";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    writeText(dir / "ru.json", R"({"format": "rccfrg.editor-terms", "version": 1, "language": "ru",
        "terms": {"a": "Русский А", "b": "Русский Б {0}"}})");
    writeText(dir / "en.json", R"({"format": "rccfrg.editor-terms", "version": 1, "language": "en",
        "terms": {"a": "English A"}, "messages": {"test.msg": "English {1} {0}"}})");
    const std::string folder = dir.generic_string() + "/";

    REQUIRE(loadLanguage(folder, "en"));
    CHECK(currentLanguage() == "en");
    CHECK(std::string(tr("a")) == "English A");
    CHECK(trf("b", 7) == "Русский Б 7"); // нет в английской — русский
    CHECK(std::string(tr("c")) == "c"); // нет нигде — ключ
    CHECK(core::msg("test.msg", "Русский {0} {1}", "x", 2) == "English 2 x");
    CHECK(core::msg("test.other", "Русский {0}", "y") == "Русский y");

    REQUIRE(loadLanguage(folder, "ru"));
    CHECK(currentLanguage() == "ru");
    CHECK(std::string(tr("a")) == "Русский А");
    CHECK(core::msg("test.msg", "Русский {0} {1}", "x", 2) == "Русский x 2");

    // Неизвестный язык и язык без таблицы — русский.
    CHECK_FALSE(loadLanguage(folder, "de"));
    CHECK(currentLanguage() == "ru");
    std::filesystem::remove(dir / "en.json");
    CHECK_FALSE(loadLanguage(folder, "en"));
    CHECK(currentLanguage() == "ru");
    CHECK(std::string(tr("a")) == "Русский А");
    std::filesystem::remove_all(dir);
}

TEST_CASE("языки: ключи команд, полей и разделов БД — в таблицах ru и en") {
    const LanguageGuard guard;
    const std::vector<std::string> keys = builtKeys();
    REQUIRE(keys.size() > 100);
    for (const std::string_view language : kLanguages) {
        CAPTURE(language);
        REQUIRE(loadLanguage(kLangDir, std::string(language)));
        for (const std::string& key : keys) {
            CAPTURE(key);
            const std::string text = tr(key.c_str());
            CHECK(text != key);
            if (language != "ru") {
                CHECK_FALSE(hasCyrillic(text)); // не запасной русский
            }
        }
    }
}

TEST_CASE("языки: английская таблица переводит сообщения проверки") {
    const LanguageGuard guard;
    REQUIRE(loadLanguage(kLangDir, "en"));
    REQUIRE(core::messageTable() != nullptr);
    const std::string message = core::msg("data.inFileField", "{0}: поле «{1}»: {2}", "a.json", "x", "y");
    CHECK(message.starts_with("a.json: "));
    CHECK_FALSE(hasCyrillic(message));
    REQUIRE(loadLanguage(kLangDir, "ru"));
    CHECK(core::messageTable() == nullptr);
}

TEST_CASE("языки: названия возможностей и их окон — на языке редактора (M14b)") {
    const LanguageGuard guard;
    REQUIRE(loadLanguage(kLangDir, "en"));
    for (const data::FeatureInfo& feature : data::featureTable()) {
        CAPTURE(feature.id);
        CHECK_FALSE(hasCyrillic(data::featureTitle(feature)));
        CHECK_FALSE(hasCyrillic(data::featureAreaTitle(feature.area)));
    }
    CHECK(data::featureTitle(*data::findFeature("weather")) == "Weather");
    REQUIRE(loadLanguage(kLangDir, "ru"));
    CHECK(data::featureTitle(*data::findFeature("weather")) == "Погода");
    CHECK(data::featureAreaTitle(data::FeatureArea::Graphics) == "Графика");
}
