#include "settings.hpp"

#include <rccfrg/core/file.hpp>
#include <rccfrg/data/json_writer.hpp>

#include <algorithm>

namespace rccfrg::editor {

void EditorSettings::addRecent(const std::string& projectFile) {
    removeRecent(projectFile);
    recentProjects.insert(recentProjects.begin(), projectFile);
    if (recentProjects.size() > kMaxRecent) {
        recentProjects.resize(kMaxRecent);
    }
}

void EditorSettings::removeRecent(const std::string& projectFile) {
    recentProjects.erase(std::remove(recentProjects.begin(), recentProjects.end(), projectFile), recentProjects.end());
}

EditorSettings loadSettings(const std::string& dir) {
    EditorSettings settings;
    const std::string path = dir + "settings.json";
    if (!core::fileExists(path)) {
        return settings;
    }
    const std::optional<std::vector<std::uint8_t>> bytes = core::readFile(path);
    std::string error;
    const std::optional<data::JsonDocument> document =
        bytes ? data::parseJsonDocument(*bytes, error) : std::optional<data::JsonDocument>{};
    if (!document || !document->is_object()) {
        return settings;
    }
    if (const auto it = document->find("language"); it != document->end() && it->is_string()) {
        settings.language = it->get<std::string>();
    }
    if (const auto it = document->find("layoutVersion"); it != document->end() && it->is_number_integer()) {
        settings.layoutVersion = it->get<int>();
    }
    if (const auto it = document->find("pluginAuthor"); it != document->end() && it->is_string()) {
        settings.pluginAuthor = it->get<std::string>();
    }
    if (const auto it = document->find("recentProjects"); it != document->end() && it->is_array()) {
        for (const data::JsonDocument& item : *it) {
            if (item.is_string()) {
                settings.recentProjects.push_back(item.get<std::string>());
            }
        }
    }
    return settings;
}

bool saveSettings(const std::string& dir, const EditorSettings& settings) {
    data::JsonDocument document = data::JsonDocument::object();
    document["format"] = "rccfrg.editor-settings";
    document["version"] = 1;
    document["language"] = settings.language;
    document["layoutVersion"] = settings.layoutVersion;
    document["recentProjects"] = settings.recentProjects;
    if (!settings.pluginAuthor.empty()) {
        document["pluginAuthor"] = settings.pluginAuthor;
    }
    const std::string text = data::writeJson(document, data::JsonStyle::Expanded);
    return core::createDirectories(dir) &&
           core::writeFileAtomic(dir + "settings.json",
                                 {reinterpret_cast<const std::uint8_t*>(text.data()), text.size()});
}

} // namespace rccfrg::editor
