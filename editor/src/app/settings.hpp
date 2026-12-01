#pragma once

// Настройки редактора: недавние проекты, язык, версия раскладки панелей. Лежат в папке данных
// пользователя (…/RaccoonRPGForge/editor/) рядом с раскладкой ImGui (imgui.ini).

#include <string>
#include <vector>

namespace rccfrg::editor {

struct EditorSettings {
    static constexpr int kLayoutVersion = 4; // раскладка по умолчанию; новая версия — раскладка заново (4 — «Плагины», M6c)
    static constexpr std::size_t kMaxRecent = 10;

    std::string language = "ru";
    std::vector<std::string> recentProjects; // свежие — первыми
    int layoutVersion = 0;
    std::string pluginAuthor; // автор нового плагина — последний введённый («Новый плагин…», M6c)

    void addRecent(const std::string& projectFile);
    void removeRecent(const std::string& projectFile);
};

// dir — папка настроек с "/" на конце. Файла нет — настройки по умолчанию.
[[nodiscard]] EditorSettings loadSettings(const std::string& dir);
bool saveSettings(const std::string& dir, const EditorSettings& settings);

} // namespace rccfrg::editor
