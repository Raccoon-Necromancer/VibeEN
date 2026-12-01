#pragma once

// Настройки редактора: недавние проекты, язык, версия раскладки панелей. Лежат в папке данных
// пользователя (…/RaccoonRPGForge/editor/) рядом с раскладкой ImGui (imgui.ini).

#include <map>
#include <string>
#include <vector>

namespace rccfrg::editor {

struct EditorSettings {
    // Раскладка по умолчанию; новая версия — раскладка заново (4 — «Плагины», M6c; 5 — «Ресурсы» и «Профайлер», M6e).
    static constexpr int kLayoutVersion = 5;
    static constexpr std::size_t kMaxRecent = 10;

    std::string language = "ru";
    std::vector<std::string> recentProjects; // свежие — первыми
    int layoutVersion = 0;
    std::string pluginAuthor; // автор нового плагина — последний введённый («Новый плагин…», M6c)
    bool autoReload = true;   // после сохранения — обновить запущенный плейтест (решение 4 плана M6e)

    // Сборка игры (решение 6 плана M6d): что относится к компьютеру, а не к игре — у каждого проекта.
    struct BuildPrefs {
        std::string outDir;                 // пусто — build/ в папке проекта
        std::vector<std::string> platforms; // "windows", "linux", "android"
        bool androidX86 = false;
        bool ownKey = false;  // свой ключ подписи APK; иначе — отладочный
        std::string keystore; // файл ключа
        std::string keyAlias;
    };
    std::map<std::string, BuildPrefs> build; // по файлу проекта
    std::string jdk;        // папка JDK; пусто — искать самим
    std::string androidSdk; // папка Android SDK; пусто — искать самим
    // Плагины редактора (план M6f): папка wasi-sdk (пусто — искать самим) и доверие к плагинам
    // редактора проекта (решение 10) — по файлу проекта: true — запускать, false — не запускать.
    std::string wasiSdk;
    std::map<std::string, bool> editorPluginTrust;

    void addRecent(const std::string& projectFile);
    void removeRecent(const std::string& projectFile);
};

// dir — папка настроек с "/" на конце. Файла нет — настройки по умолчанию.
[[nodiscard]] EditorSettings loadSettings(const std::string& dir);
bool saveSettings(const std::string& dir, const EditorSettings& settings);

} // namespace rccfrg::editor
