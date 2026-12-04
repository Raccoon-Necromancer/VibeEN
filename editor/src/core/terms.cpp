#include <rccfrg/editor/terms.hpp>

#include <rccfrg/core/file.hpp>
#include <rccfrg/core/log.hpp>
#include <rccfrg/core/message.hpp>
#include <rccfrg/data/json_writer.hpp>

#include <SDL3/SDL_locale.h>
#include <SDL3/SDL_stdinc.h>

#include <algorithm>
#include <memory>
#include <optional>
#include <unordered_map>
#include <utility>

namespace rccfrg::editor {

namespace {

struct Language {
    std::string name = "ru";
    std::unordered_map<std::string, std::string> terms;
};

Language& language() {
    static Language current;
    return current;
}

// Разделы таблицы языка: "terms" и "messages" (у русской — только "terms"). nullopt — файла нет или он
// не таблица языка.
struct Table {
    std::unordered_map<std::string, std::string> terms;
    std::unordered_map<std::string, std::string> messages;
};

std::optional<Table> readTable(const std::string& path) {
    const std::optional<std::vector<std::uint8_t>> bytes = core::readFile(path);
    if (!bytes) {
        return std::nullopt;
    }
    std::string error;
    const std::optional<data::JsonDocument> document = data::parseJsonDocument(*bytes, error);
    if (!document || !document->is_object() || !document->contains("terms") || !(*document)["terms"].is_object()) {
        RCCFRG_LOG_ERROR("editor", "%s: не таблица терминов (%s)", path.c_str(), error.c_str());
        return std::nullopt;
    }
    Table table;
    const auto copy = [](const data::JsonDocument& section, std::unordered_map<std::string, std::string>& target) {
        for (const auto& [key, value] : section.items()) {
            if (value.is_string()) {
                target[key] = value.get<std::string>();
            }
        }
    };
    copy((*document)["terms"], table.terms);
    if (const auto it = document->find("messages"); it != document->end() && it->is_object()) {
        copy(*it, table.messages);
    }
    return table;
}

} // namespace

bool knownLanguage(std::string_view name) noexcept {
    return std::find(std::begin(kLanguages), std::end(kLanguages), name) != std::end(kLanguages);
}

std::string_view languageName(std::string_view name) noexcept {
    if (name == "ru") {
        return "Русский";
    }
    if (name == "en") {
        return "English";
    }
    return name;
}

bool loadLanguage(const std::string& dir, const std::string& name) {
    Language& current = language();
    std::optional<Table> russian = readTable(dir + "ru.json");
    if (!russian) {
        RCCFRG_LOG_ERROR("editor", "Нет таблицы терминов %sru.json — надписи показываются ключами", dir.c_str());
        current = {};
        core::setMessageTable(nullptr);
        return false;
    }
    current.name = "ru";
    current.terms = std::move(russian->terms);
    if (name == "ru") {
        core::setMessageTable(nullptr);
        RCCFRG_LOG_INFO("editor", "Язык редактора: ru, терминов %zu", current.terms.size());
        return true;
    }
    std::optional<Table> table = knownLanguage(name) ? readTable(dir + name + ".json") : std::nullopt;
    if (!table) {
        RCCFRG_LOG_ERROR("editor", "Нет таблицы языка «%s» в %s — редактор по-русски", name.c_str(), dir.c_str());
        core::setMessageTable(nullptr);
        return false;
    }
    current.name = name;
    for (auto& [key, value] : table->terms) {
        current.terms[key] = std::move(value);
    }
    const std::size_t messages = table->messages.size();
    core::setMessageTable(std::make_shared<const core::MessageTable>(std::move(table->messages)));
    RCCFRG_LOG_INFO("editor", "Язык редактора: %s, терминов %zu, сообщений %zu", name.c_str(), current.terms.size(),
                    messages);
    return true;
}

const std::string& currentLanguage() {
    return language().name;
}

std::string systemLanguage() {
    int count = 0;
    SDL_Locale** locales = SDL_GetPreferredLocales(&count);
    std::string result = "en";
    if (locales != nullptr && count > 0 && locales[0] != nullptr && locales[0]->language != nullptr &&
        std::string_view(locales[0]->language) == "ru") {
        result = "ru";
    }
    SDL_free(static_cast<void*>(locales));
    return result;
}

const char* tr(const char* key) {
    const auto& terms = language().terms;
    const auto it = terms.find(key);
    return it == terms.end() ? key : it->second.c_str();
}

std::string windowTitle(const char* key, const char* id) {
    return std::string(tr(key)) + "###" + id;
}

} // namespace rccfrg::editor
