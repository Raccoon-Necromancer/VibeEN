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
    if (const auto it = document->find("autoReload"); it != document->end() && it->is_boolean()) {
        settings.autoReload = it->get<bool>();
    }
    const auto text = [](const data::JsonDocument& object, const char* key) {
        const auto it = object.find(key);
        return it != object.end() && it->is_string() ? it->get<std::string>() : std::string();
    };
    settings.jdk = text(*document, "jdk");
    settings.androidSdk = text(*document, "androidSdk");
    settings.wasiSdk = text(*document, "wasiSdk");
    if (const auto it = document->find("editorPluginTrust"); it != document->end() && it->is_object()) {
        for (const auto& [project, trusted] : it->items()) {
            if (trusted.is_boolean()) {
                settings.editorPluginTrust[project] = trusted.get<bool>();
            }
        }
    }
    if (const auto it = document->find("build"); it != document->end() && it->is_object()) {
        for (const auto& [project, prefs] : it->items()) {
            if (!prefs.is_object()) {
                continue;
            }
            EditorSettings::BuildPrefs& target = settings.build[project];
            target.outDir = text(prefs, "outDir");
            target.keystore = text(prefs, "keystore");
            target.keyAlias = text(prefs, "keyAlias");
            target.androidX86 = prefs.value("androidX86", false);
            target.ownKey = prefs.value("ownKey", false);
            if (const auto platforms = prefs.find("platforms"); platforms != prefs.end() && platforms->is_array()) {
                for (const data::JsonDocument& platform : *platforms) {
                    if (platform.is_string()) {
                        target.platforms.push_back(platform.get<std::string>());
                    }
                }
            }
        }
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
    if (!settings.autoReload) {
        document["autoReload"] = false;
    }
    if (!settings.jdk.empty()) {
        document["jdk"] = settings.jdk;
    }
    if (!settings.androidSdk.empty()) {
        document["androidSdk"] = settings.androidSdk;
    }
    if (!settings.wasiSdk.empty()) {
        document["wasiSdk"] = settings.wasiSdk;
    }
    if (!settings.editorPluginTrust.empty()) {
        data::JsonDocument trust = data::JsonDocument::object();
        for (const auto& [project, trusted] : settings.editorPluginTrust) {
            trust[project] = trusted;
        }
        document["editorPluginTrust"] = std::move(trust);
    }
    if (!settings.build.empty()) {
        data::JsonDocument build = data::JsonDocument::object();
        for (const auto& [project, prefs] : settings.build) {
            data::JsonDocument item = data::JsonDocument::object();
            item["outDir"] = prefs.outDir;
            item["platforms"] = prefs.platforms;
            item["androidX86"] = prefs.androidX86;
            item["ownKey"] = prefs.ownKey;
            item["keystore"] = prefs.keystore;
            item["keyAlias"] = prefs.keyAlias;
            build[project] = std::move(item);
        }
        document["build"] = std::move(build);
    }
    const std::string text = data::writeJson(document, data::JsonStyle::Expanded);
    return core::createDirectories(dir) &&
           core::writeFileAtomic(dir + "settings.json",
                                 {reinterpret_cast<const std::uint8_t*>(text.data()), text.size()});
}

} // namespace rccfrg::editor
