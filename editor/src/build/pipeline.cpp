#include <rccfrg/build/pipeline.hpp>

#include <rccfrg/build/android_tools.hpp>
#include <rccfrg/build/arsc.hpp>
#include <rccfrg/build/axml.hpp>
#include <rccfrg/build/icons.hpp>
#include <rccfrg/build/licenses.hpp>
#include <rccfrg/build/pe_resources.hpp>
#include <rccfrg/build/zip.hpp>
#include <rccfrg/core/file.hpp>
#include <rccfrg/core/pak.hpp>
#include <rccfrg/core/version.hpp>
#include <rccfrg/data/json_writer.hpp>
#include <rccfrg/data/plugin.hpp>
#include <rccfrg/gameplay/formula.hpp>
#include <rccfrg/gameplay/project_check.hpp>
#include <rccfrg/script/expression_engine.hpp>

#include <SDL3/SDL.h>
#include <stb_image.h>

#include <algorithm>
#include <ctime>
#include <filesystem>
#include <map>
#include <set>
#include <sstream>

namespace rccfrg::build {

namespace {

namespace fs = std::filesystem;

constexpr const char* kArchiveName = "game.rccpak";

fs::path fsPath(const std::string& utf8) {
    return fs::path(std::u8string(utf8.begin(), utf8.end()));
}

std::string utf8Path(const fs::path& path) {
    const std::u8string text = path.generic_u8string();
    return std::string(text.begin(), text.end());
}

std::string withSlash(std::string path) {
    if (!path.empty() && path.back() != '/' && path.back() != '\\') {
        path += '/';
    }
    return path;
}

bool hiddenPath(std::string_view path) {
    return path.starts_with('.') || path.find("/.") != std::string_view::npos;
}

bool junkPath(std::string_view path) {
    return path.ends_with(".bak") || path.ends_with(".tmp") || path.ends_with('~');
}

std::string sizeText(std::uint64_t bytes) {
    char text[32];
    if (bytes >= 1024ull * 1024ull) {
        std::snprintf(text, sizeof(text), "%.1f МБ", static_cast<double>(bytes) / (1024.0 * 1024.0));
    } else {
        std::snprintf(text, sizeof(text), "%.0f КБ", static_cast<double>(bytes) / 1024.0 + 0.5);
    }
    std::string result = text;
    std::replace(result.begin(), result.end(), '.', ',');
    return result;
}

bool writeBytes(const std::string& path, std::span<const std::uint8_t> bytes, std::string& error) {
    const std::size_t slash = path.find_last_of("/\\");
    if (slash != std::string::npos && !core::createDirectories(path.substr(0, slash))) {
        error = "не удалось создать папку для " + path;
        return false;
    }
    if (!core::writeFile(path, bytes)) {
        error = "не удалось записать " + path;
        return false;
    }
    return true;
}

bool writeText(const std::string& path, const std::string& text, std::string& error) {
    return writeBytes(path, std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(text.data()), text.size()), error);
}

void makeExecutable(const std::string& path) {
    std::error_code ignored;
    fs::permissions(fsPath(path),
                    fs::perms::owner_all | fs::perms::group_read | fs::perms::group_exec | fs::perms::others_read |
                        fs::perms::others_exec,
                    fs::perm_options::replace, ignored);
}

bool removeFolder(const std::string& path, std::string& error) {
    std::error_code code;
    fs::remove_all(fsPath(path), code);
    if (code) {
        error = "не удалось очистить " + path + ": " + code.message();
        return false;
    }
    return true;
}

// Файлы лицензий для папки licenses/: путь в папке → путь источника.
struct LicenseFiles {
    std::vector<std::pair<std::string, std::string>> files;
    LicenseList project;
    bool hasProjectList = false;
};

LicenseFiles collectLicenses(const std::string& root, const BuildResources& resources) {
    LicenseFiles result;
    const std::string list = root + "assets/LICENSES.md";
    if (const std::optional<std::vector<std::uint8_t>> bytes = core::fileExists(list) ? core::readFile(list) : std::nullopt) {
        result.hasProjectList = true;
        result.files.emplace_back("LICENSES.md", list);
        result.project = parseLicenses(std::string_view(reinterpret_cast<const char*>(bytes->data()), bytes->size()), "assets/",
                                       [&](const std::string& path) { return core::fileExists(root + path); });
        for (const std::string& text : result.project.texts) {
            result.files.emplace_back(text, root + text);
        }
    }
    if (!resources.engineLicenses.empty()) {
        for (const std::string& file : core::listFiles(resources.engineLicenses)) {
            result.files.emplace_back("engine/" + file, withSlash(resources.engineLicenses) + file);
        }
    }
    return result;
}

bool copyLicenses(const LicenseFiles& licenses, const std::string& dir, std::string& error) {
    for (const auto& [target, source] : licenses.files) {
        const std::optional<std::vector<std::uint8_t>> bytes = core::readFile(source);
        if (!bytes || !writeBytes(dir + "licenses/" + target, *bytes, error)) {
            error = error.empty() ? "не удалось прочитать " + source : error;
            return false;
        }
    }
    return true;
}

std::optional<render::Image> loadIcon(const std::string& path, std::string& error) {
    const std::optional<std::vector<std::uint8_t>> bytes = core::readFile(path);
    if (!bytes) {
        error = "не удалось прочитать значок " + path;
        return std::nullopt;
    }
    std::optional<render::Image> image = render::decodePng(*bytes);
    if (!image) {
        error = path + ": значок — не картинка PNG";
        return std::nullopt;
    }
    return squareIcon(*image);
}

// Распаковать deflate без заголовка zlib (файл ZIP, метод 8) — декодером stb_image.
std::optional<std::vector<std::uint8_t>> inflateRaw(const std::vector<std::uint8_t>& data, std::uint64_t size) {
    int length = 0;
    char* out = stbi_zlib_decode_noheader_malloc(reinterpret_cast<const char*>(data.data()), static_cast<int>(data.size()), &length);
    if (out == nullptr) {
        return std::nullopt;
    }
    std::vector<std::uint8_t> result(reinterpret_cast<std::uint8_t*>(out), reinterpret_cast<std::uint8_t*>(out) + length);
    stbi_image_free(out);
    if (result.size() != size) {
        return std::nullopt;
    }
    return result;
}

bool isSignatureFile(std::string_view name) {
    if (!name.starts_with("META-INF/")) {
        return false;
    }
    return name == "META-INF/MANIFEST.MF" || name.ends_with(".SF") || name.ends_with(".RSA") || name.ends_with(".DSA") ||
           name.ends_with(".EC");
}

// "res/mipmap-hdpi-v4/ic_launcher_round.png" → плотность и вид значка.
bool launcherIcon(std::string_view name, std::string& density, std::string& kind) {
    constexpr std::string_view prefix = "res/mipmap-";
    if (!name.starts_with(prefix)) {
        return false;
    }
    const std::size_t slash = name.find('/', prefix.size());
    if (slash == std::string_view::npos) {
        return false;
    }
    std::string_view folder = name.substr(prefix.size(), slash - prefix.size());
    if (const std::size_t dash = folder.find('-'); dash != std::string_view::npos) {
        folder = folder.substr(0, dash); // "-v4"
    }
    const std::string_view file = name.substr(slash + 1);
    if (file == "ic_launcher.png") {
        kind = "legacy";
    } else if (file == "ic_launcher_round.png") {
        kind = "round";
    } else if (file == "ic_launcher_foreground.png") {
        kind = "foreground";
    } else {
        return false;
    }
    density = std::string(folder);
    return true;
}

class Builder {
public:
    Builder(const BuildOptions& options, const BuildLog& log) : m_options(options), m_log(log) {}

    BuildResult run();

private:
    void say(const std::string& line) const { m_log(line); }
    void step(const std::string& text) {
        ++m_step;
        say("[" + std::to_string(m_step) + "/" + std::to_string(m_steps) + "] " + text);
    }
    BuildResult fail(const std::string& message) {
        say("Ошибка: " + message);
        say("Сборка не закончена.");
        if (!m_staging.empty()) {
            (void)core::removeFile(m_staging);
        }
        return m_result;
    }

    bool check();
    bool prepareTools();
    bool pack();
    bool buildWindows();
    bool buildLinux();
    bool buildAndroid();
    void writeReport();

    const BuildOptions& m_options;
    const BuildLog& m_log;
    BuildResult m_result;
    int m_step = 0;
    int m_steps = 0;
    std::string m_error;

    std::string m_root;
    std::string m_projectName;
    std::string m_out;
    std::string m_excludeDir;
    std::string m_staging;
    gameplay::GameData m_game;
    std::vector<gameplay::AssetRef> m_refs;
    GameFiles m_files;
    bool m_allFiles = false;
    LicenseFiles m_licenses;
    std::optional<render::Image> m_icon;
    std::uint64_t m_archiveSize = 0;
    std::uint64_t m_archiveRawSize = 0;
    std::size_t m_archiveCount = 0;
    AndroidTools m_tools;
    std::string m_keyDescription;
    std::vector<std::string> m_platformLines;
    std::vector<std::string> m_warnings;
};

bool Builder::check() {
    step("Проверка проекта");
    const gameplay::FormulaCheck formulas = [](const data::Database& database) {
        std::vector<std::string> keys;
        for (const data::FormulaParam& param : database.system.battle.params) {
            keys.push_back(param.key);
        }
        script::ExpressionEngine engine(std::move(keys));
        return gameplay::compileDatabaseFormulas(engine, database, "data/database/skills.json");
    };
    const data::ProjectPaths paths = data::ProjectPaths::fromProjectFile(m_options.projectFile);
    gameplay::ProjectData data = gameplay::checkProject(m_options.projectFile, gameplay::diskFiles(paths), formulas);
    for (const gameplay::ProjectIssue& issue : data.issues) {
        say("  " + issue.message);
    }
    if (!data.issues.empty()) {
        m_error = "в проекте ошибок: " + std::to_string(data.issues.size()) +
                  " — сборка не начата (в редакторе они в панели «Проверка»)";
        return false;
    }
    m_game = std::move(data.game);
    say("  ошибок нет");
    return true;
}

bool Builder::prepareTools() {
    const auto has = [&](Platform p) {
        return std::find(m_options.platforms.begin(), m_options.platforms.end(), p) != m_options.platforms.end();
    };
    const BuildResources& r = m_options.resources;
    if (has(Platform::Windows) && !core::fileExists(r.windowsPlayer)) {
        m_error = "нет плеера Windows (" + r.windowsPlayer +
                  "): он лежит в пакете редактора из CI (rccfrg-windows или rccfrg-linux, папка editor/players/windows)";
        return false;
    }
    if (has(Platform::Linux) && !core::fileExists(r.linuxPlayer)) {
        m_error = "нет плеера Linux (" + r.linuxPlayer +
                  "): он лежит в пакете редактора из CI (rccfrg-windows или rccfrg-linux, папка editor/players/linux)";
        return false;
    }
    if (has(Platform::Android)) {
        if (!core::fileExists(r.androidTemplate)) {
            m_error = "нет шаблона APK (" + r.androidTemplate +
                      "): он лежит в пакете редактора из CI (rccfrg-windows или rccfrg-linux, папка editor/players/android)";
            return false;
        }
        m_tools = findAndroidTools(m_options.jdk, m_options.sdk);
        if (!m_tools.ready()) {
            m_error = "для подписи APK не хватает инструментов:";
            for (const std::string& note : m_tools.notes) {
                m_error += "\n  — " + note;
            }
            return false;
        }
        say("  Java " + std::to_string(m_tools.javaVersion) + ": " + m_tools.java);
        say("  Android SDK Build-Tools " + m_tools.buildTools + ": " + m_tools.sdk);
        if (!m_options.key.keystore.empty()) {
            if (!core::fileExists(m_options.key.keystore)) {
                m_error = "нет файла ключа подписи " + m_options.key.keystore;
                return false;
            }
            if (m_options.key.alias.empty()) {
                m_error = "не указан псевдоним ключа подписи";
                return false;
            }
            if (SDL_getenv("RCCFRG_KS_PASS") == nullptr) {
                m_error = "нет пароля ключа подписи (переменная окружения RCCFRG_KS_PASS)";
                return false;
            }
        }
    }
    return true;
}

bool Builder::pack() {
    step("Файлы игры");
    m_refs = gameplay::collectAssetRefs(m_game, gameplay::diskFiles(m_game.paths), m_projectName);
    m_allFiles = m_options.allFiles.value_or(m_game.project.build.allFiles);
    m_files = selectGameFiles(m_game, m_refs, m_projectName, m_allFiles, m_excludeDir);
    say(std::string("  ") + (m_allFiles ? "весь проект" : "только нужные файлы") + ": " + std::to_string(m_files.files.size() + 1) +
        " файлов; неиспользуемых в assets/ — " + std::to_string(m_files.unused.size()));
    for (const std::string& include : m_files.missingIncludes) {
        m_warnings.push_back("«build.include»: " + include + " — нет в проекте");
    }

    m_licenses = collectLicenses(m_root, m_options.resources);
    if (!m_licenses.hasProjectList) {
        m_warnings.push_back("нет assets/LICENSES.md — списка сторонних файлов и их лицензий");
    }
    for (const std::string& missing : m_licenses.project.missing) {
        m_warnings.push_back("assets/LICENSES.md: файла `" + missing + "` нет в проекте");
    }
    const std::set<std::string> packed(m_files.files.begin(), m_files.files.end());
    for (const LicensedFile& file : m_licenses.project.files) {
        if (!packed.contains(file.path)) {
            m_warnings.push_back("assets/LICENSES.md: " + file.path + " не попал в игру (данные на него не ссылаются)");
        }
    }
    if (m_options.resources.engineLicenses.empty() || core::listFiles(m_options.resources.engineLicenses).empty()) {
        m_warnings.push_back("нет лицензий библиотек движка (папка editor/licenses рядом с rccfrg-build): их тексты "
                             "нужно приложить к игре самому");
    }

    if (!m_game.project.icon.empty()) {
        m_icon = loadIcon(m_root + m_game.project.icon, m_error);
        if (!m_icon) {
            return false;
        }
        if (m_icon->width < 256) {
            m_warnings.push_back("значок " + m_game.project.icon + " меньше 256×256 — на больших значках он будет размытым");
        }
    }

    step("Архив game.rccpak");
    m_staging = m_out + ".game.rccpak";
    core::PakWriter writer;
    if (!writer.open(m_staging)) {
        m_error = writer.error();
        return false;
    }
    const auto add = [&](const std::string& inner, const std::string& source) {
        const std::optional<std::vector<std::uint8_t>> bytes = core::readFile(source);
        if (!bytes) {
            m_error = "не удалось прочитать " + source;
            return false;
        }
        m_archiveRawSize += bytes->size();
        if (!writer.add(inner, *bytes)) {
            m_error = writer.error();
            return false;
        }
        return true;
    };
    // Файл проекта — без плагинов редактора в списке (план M6f): их нет в архиве, и игре они не нужны.
    {
        const std::optional<std::vector<std::uint8_t>> bytes = core::readFile(m_options.projectFile);
        if (!bytes) {
            m_error = "не удалось прочитать " + m_options.projectFile;
            return false;
        }
        std::vector<std::uint8_t> project = *bytes;
        std::string parseError;
        if (std::optional<data::JsonDocument> document = data::parseJsonDocument(*bytes, parseError);
            document && document->is_object() && document->contains("plugins") && (*document)["plugins"].is_array()) {
            data::JsonDocument& list = (*document)["plugins"];
            const std::size_t before = list.size();
            data::JsonDocument kept = data::JsonDocument::array();
            for (const data::JsonDocument& entry : list) {
                const std::string id = entry.is_string()   ? entry.get<std::string>()
                                       : entry.is_object() ? entry.value("id", std::string())
                                                           : std::string();
                const data::PluginDef* plugin = m_game.plugin(id);
                if (plugin == nullptr || plugin->kind != data::PluginKind::Editor) {
                    kept.push_back(entry);
                }
            }
            if (kept.size() != before) {
                list = std::move(kept);
                const std::string text = data::writeJson(*document, data::jsonStyleForPath("game.rccfrg"));
                project.assign(text.begin(), text.end());
            }
        }
        m_archiveRawSize += project.size();
        if (!writer.add("game.rccfrg", project)) {
            m_error = writer.error();
            return false;
        }
    }
    for (const std::string& file : m_files.files) {
        if (!add(file, m_root + file)) {
            return false;
        }
    }
    for (const auto& [target, source] : m_licenses.files) {
        if (!add("licenses/" + target, source)) {
            return false;
        }
    }
    if (!writer.finish()) {
        m_error = writer.error();
        return false;
    }
    m_archiveSize = writer.size();
    m_archiveCount = writer.entries().size();
    say("  " + std::to_string(m_archiveCount) + " файлов, " + sizeText(m_archiveSize) + " (без сжатия — " +
        sizeText(m_archiveRawSize) + ")");
    return true;
}

bool Builder::buildWindows() {
    step("Windows");
    const std::string program = gameFileName(m_game.project);
    const std::string dir = m_out + program + "-windows/";
    if (!removeFolder(dir, m_error)) {
        return false;
    }
    const std::optional<std::vector<std::uint8_t>> player = core::readFile(m_options.resources.windowsPlayer);
    if (!player) {
        m_error = "не удалось прочитать " + m_options.resources.windowsPlayer;
        return false;
    }
    ExeResourcesPatch patch;
    if (m_icon) {
        patch.ico = makeIco(*m_icon, kIcoSizes);
    }
    VersionInfo version;
    version.version = m_game.project.build.version;
    version.title = m_game.text(m_game.project.title);
    version.author = m_game.project.build.author;
    version.fileName = program + ".exe";
    version.internalName = program;
    patch.version = version;
    const std::optional<std::vector<std::uint8_t>> exe = patchExeResources(*player, patch, m_error);
    if (!exe) {
        m_error = m_options.resources.windowsPlayer + ": " + m_error;
        return false;
    }
    const std::optional<std::vector<std::uint8_t>> archive = core::readFile(m_staging);
    if (!archive || !writeBytes(dir + program + ".exe", *exe, m_error) || !writeBytes(dir + kArchiveName, *archive, m_error) ||
        !copyLicenses(m_licenses, dir, m_error)) {
        return false;
    }
    say("  " + dir + program + ".exe" + (m_icon ? "" : " (значок плеера: у проекта нет \"icon\")"));
    m_result.outputs.push_back(dir);
    m_platformLines.push_back("Windows — `" + program + "-windows/" + program + ".exe` (" + sizeText(exe->size()) + "), рядом `" +
                              kArchiveName + "` и `licenses/`");
    return true;
}

bool Builder::buildLinux() {
    step("Linux");
    const std::string program = gameFileName(m_game.project);
    const std::string appId = m_game.project.appId();
    const std::string title = m_game.text(m_game.project.title);
    const std::string dir = m_out + program + "-linux/";
    if (!removeFolder(dir, m_error)) {
        return false;
    }
    const std::optional<std::vector<std::uint8_t>> player = core::readFile(m_options.resources.linuxPlayer);
    const std::optional<std::vector<std::uint8_t>> archive = core::readFile(m_staging);
    if (!player || !archive) {
        m_error = "не удалось прочитать " + (player ? m_staging : m_options.resources.linuxPlayer);
        return false;
    }
    if (!writeBytes(dir + program, *player, m_error) || !writeBytes(dir + kArchiveName, *archive, m_error)) {
        return false;
    }
    makeExecutable(dir + program);
    std::optional<render::Image> icon = m_icon;
    if (!icon && !m_options.resources.playerIcon.empty()) {
        std::string ignored;
        icon = loadIcon(m_options.resources.playerIcon, ignored);
    }
    if (icon) {
        for (const int size : kLinuxIconSizes) {
            const std::string path = dir + "icons/hicolor/" + std::to_string(size) + "x" + std::to_string(size) + "/apps/" + appId + ".png";
            if (!writeBytes(path, render::encodePng(resizeImage(*icon, size, size)), m_error)) {
                return false;
            }
        }
    } else {
        m_warnings.push_back("Linux: нет значка (ни \"icon\" у проекта, ни значка плеера) — ярлык будет без него");
    }
    if (!writeText(dir + program + ".desktop", linuxDesktopFile(title, program, appId), m_error) ||
        !writeText(dir + "install.sh", linuxInstallScript(program, appId, title), m_error) ||
        !copyLicenses(m_licenses, dir, m_error)) {
        return false;
    }
    makeExecutable(dir + "install.sh");
    say("  " + dir + program);
    m_result.outputs.push_back(dir);
    m_platformLines.push_back("Linux — `" + program + "-linux/` (программа `" + program + "`, `" + kArchiveName +
                              "`, значки, `install.sh` — добавляет игру в меню приложений; запуск: `sh install.sh`)");
    return true;
}

bool Builder::buildAndroid() {
    step("Android");
    const data::ProjectDef& project = m_game.project;
    const std::string program = gameFileName(project);
    const std::optional<std::vector<std::uint8_t>> templateBytes = core::readFile(m_options.resources.androidTemplate);
    if (!templateBytes) {
        m_error = "не удалось прочитать " + m_options.resources.androidTemplate;
        return false;
    }
    std::optional<std::vector<ZipEntry>> entries = readZip(*templateBytes, m_error);
    if (!entries) {
        m_error = m_options.resources.androidTemplate + ": " + m_error;
        return false;
    }
    std::map<std::string, AndroidIconSet> icons;
    if (m_icon) {
        for (AndroidIconSet& set : makeAndroidIcons(*m_icon)) {
            icons.emplace(set.density, std::move(set));
        }
    }
    const std::optional<std::vector<std::uint8_t>> archive = core::readFile(m_staging);
    if (!archive) {
        m_error = "не удалось прочитать " + m_staging;
        return false;
    }
    // Файлы значков — по таблице ресурсов (release укорачивает пути: res/8c.png), иначе по имени.
    std::map<std::string, std::pair<std::string, std::string>> iconFiles; // путь → плотность, вид
    for (const ZipEntry& entry : *entries) {
        if (entry.name == "resources.arsc" && entry.method == 0) {
            std::string arscError;
            if (const auto files = launcherIconFiles(entry.data, arscError)) {
                for (const LauncherIconFile& file : *files) {
                    iconFiles[file.path] = {file.density, file.kind};
                }
            } else {
                m_warnings.push_back("Android: таблица ресурсов шаблона не разобралась (" + arscError + ")");
            }
        }
    }
    std::vector<ZipEntry> apk;
    bool manifest = false;
    int replacedIcons = 0;
    for (ZipEntry& entry : *entries) {
        if (isSignatureFile(entry.name) || entry.name == std::string("assets/") + kArchiveName ||
            (!m_options.androidX86 && entry.name.starts_with("lib/x86_64/"))) {
            continue;
        }
        if (entry.name == "AndroidManifest.xml") {
            std::vector<std::uint8_t> plain = entry.data;
            if (entry.method == 8) {
                std::optional<std::vector<std::uint8_t>> inflated = inflateRaw(entry.data, entry.size);
                if (!inflated) {
                    m_error = "манифест шаблона APK не распаковался";
                    return false;
                }
                plain = std::move(*inflated);
            } else if (entry.method != 0) {
                m_error = "манифест шаблона APK сжат неизвестным способом";
                return false;
            }
            ManifestPatch patch;
            patch.package = project.appId();
            patch.label = m_game.text(project.title);
            patch.versionName = project.build.version;
            patch.versionCode = project.build.versionCode;
            std::optional<std::vector<std::uint8_t>> patched = patchManifest(plain, patch, m_error);
            if (!patched) {
                m_error = "манифест шаблона APK: " + m_error;
                return false;
            }
            apk.push_back(storedEntry(entry.name, std::move(*patched)));
            manifest = true;
            continue;
        }
        std::string density;
        std::string kind;
        if (const auto file = iconFiles.find(entry.name); file != iconFiles.end()) {
            density = file->second.first;
            kind = file->second.second;
        } else if (!launcherIcon(entry.name, density, kind)) {
            density.clear();
        }
        if (m_icon && !density.empty() && icons.contains(density)) {
            const AndroidIconSet& set = icons.at(density);
            const std::vector<std::uint8_t>& png = kind == "legacy" ? set.legacy : kind == "round" ? set.round : set.foreground;
            apk.push_back(storedEntry(entry.name, png));
            ++replacedIcons;
            continue;
        }
        apk.push_back(std::move(entry));
    }
    if (!manifest) {
        m_error = "в шаблоне APK нет AndroidManifest.xml";
        return false;
    }
    if (m_icon && replacedIcons == 0) {
        m_warnings.push_back("Android: в шаблоне APK не нашлось значков mipmap/ic_launcher*.png — у APK значок плеера");
    }
    apk.push_back(storedEntry(std::string("assets/") + kArchiveName, *archive));
    // Манифест — первым (так у aapt2).
    std::stable_partition(apk.begin(), apk.end(), [](const ZipEntry& e) { return e.name == "AndroidManifest.xml"; });

    const std::string versionTag = project.build.version.empty() ? std::string() : "-" + project.build.version;
    const std::string unsigned_ = m_out + program + versionTag + "-unsigned.apk";
    const std::string signed_ = m_out + program + versionTag + ".apk";
    const std::vector<std::uint8_t> bytes = writeZip(apk);
    if (!writeBytes(unsigned_, bytes, m_error)) {
        return false;
    }
    (void)core::removeFile(signed_);

    std::string keystore = m_options.key.keystore;
    std::string alias = m_options.key.alias;
    std::vector<std::pair<std::string, std::string>> env;
    if (keystore.empty()) {
        keystore = debugKeystore(m_tools, m_error);
        if (keystore.empty()) {
            return false;
        }
        alias = kDebugKeyAlias;
        env.emplace_back("RCCFRG_KS_PASS", kDebugKeyPassword);
        m_keyDescription = "отладочный ключ (" + keystore + ") — APK ставится на свой телефон, Google Play его не примет";
    } else {
        m_keyDescription = "ключ " + keystore + " («" + alias + "»)";
    }
    std::vector<std::string> sign = {m_tools.java, "-jar", m_tools.apksignerJar, "sign", "--ks", keystore, "--ks-key-alias",
                                     alias, "--ks-pass", "env:RCCFRG_KS_PASS"};
    if (!m_options.key.keystore.empty() && SDL_getenv("RCCFRG_KEY_PASS") != nullptr) {
        sign.insert(sign.end(), {"--key-pass", "env:RCCFRG_KEY_PASS"});
    }
    sign.insert(sign.end(), {"--out", signed_, unsigned_});
    say("  подпись: apksigner (Build-Tools " + m_tools.buildTools + ")");
    const ProcessResult signing = runProcess(sign, env);
    (void)core::removeFile(unsigned_);
    if (!signing.started || signing.exitCode != 0) {
        m_error = "apksigner не подписал APK:\n" + signing.output;
        return false;
    }
    const ProcessResult verify = runProcess({m_tools.java, "-jar", m_tools.apksignerJar, "verify", signed_});
    if (!verify.started || verify.exitCode != 0) {
        m_error = "подпись APK не проверилась (apksigner verify):\n" + verify.output;
        return false;
    }
    (void)core::removeFile(signed_ + ".idsig"); // v4-подпись для установки по adb — не нужна
    const std::optional<std::int64_t> size = std::optional<std::int64_t>(static_cast<std::int64_t>(fs::file_size(fsPath(signed_))));
    say("  " + signed_);
    m_result.outputs.push_back(signed_);
    m_platformLines.push_back("Android — `" + program + versionTag + ".apk` (" + sizeText(static_cast<std::uint64_t>(*size)) +
                              ", пакет `" + project.appId() + "`, versionCode " + std::to_string(project.build.versionCode) +
                              (m_options.androidX86 ? ", arm64-v8a и x86_64" : ", arm64-v8a") + "), подпись: " + m_keyDescription);
    return true;
}

void Builder::writeReport() {
    const data::ProjectDef& project = m_game.project;
    std::ostringstream md;
    const std::time_t now = std::time(nullptr);
    char date[32] = {};
    std::strftime(date, sizeof(date), "%d.%m.%Y %H:%M", std::localtime(&now));
    md << "# Сборка «" << m_game.text(project.title) << "» " << project.build.version << "\n\n";
    md << date << ", Raccoon RPG Forge " << core::versionString() << ". Файлы игры: "
       << (m_allFiles ? "весь проект" : "только нужные") << ".\n\n";
    md << "## Платформы\n\n";
    for (const std::string& line : m_platformLines) {
        md << "- " << line << "\n";
    }
    md << "\n## Архив\n\n`" << kArchiveName << "`: " << m_archiveCount << " файлов, " << sizeText(m_archiveSize)
       << " (без сжатия — " << sizeText(m_archiveRawSize) << ").\n\n";
    md << "## Сторонние файлы и лицензии\n\n";
    const std::set<std::string> packed(m_files.files.begin(), m_files.files.end());
    std::set<std::string> listed;
    bool any = false;
    for (const LicensedFile& file : m_licenses.project.files) {
        listed.insert(file.path);
        if (packed.contains(file.path)) {
            if (!any) {
                md << "| Файл | Лицензия |\n|---|---|\n";
                any = true;
            }
            md << "| `" << file.path << "` | " << file.license << " |\n";
        }
    }
    if (!any) {
        md << "Сторонних файлов (по `assets/LICENSES.md`) в игре нет.\n";
    }
    md << "\nТексты лицензий — в папке `licenses/` рядом с игрой (в APK — внутри архива): `LICENSES.md` проекта, тексты, "
          "на которые он ссылается, и лицензии библиотек движка (`licenses/engine/`).\n\n";
    md << "## Работа автора игры\n\nФайлы `assets/`, которых нет в `LICENSES.md`, — считаются работой автора игры:\n\n";
    int own = 0;
    for (const std::string& file : m_files.files) {
        if (file.starts_with("assets/") && !listed.contains(file) && !looksLikeLicenseText(file) && !file.ends_with(".md")) {
            md << "- `" << file << "`\n";
            ++own;
        }
    }
    if (own == 0) {
        md << "- нет\n";
    }
    if (!m_warnings.empty()) {
        md << "\n## Предупреждения\n\n";
        for (const std::string& warning : m_warnings) {
            md << "- " << warning << "\n";
        }
    }
    md << "\n## Неиспользуемые файлы\n\n";
    if (m_files.unused.empty()) {
        md << "Нет: данные ссылаются на все файлы `assets/`.\n";
    } else {
        md << (m_allFiles ? "В игре, хотя данные на них не ссылаются (файлы игры — «весь проект»):\n\n"
                          : "Не попали в игру — данные на них не ссылаются (если файл берёт плагин по имени, добавьте его в "
                            "«Всегда включать»):\n\n");
        for (const std::string& file : m_files.unused) {
            md << "- `" << file << "`\n";
        }
    }
    m_result.reportPath = m_out + "build-report.md";
    std::string ignored;
    if (writeText(m_result.reportPath, md.str(), ignored)) {
        say("Отчёт: " + m_result.reportPath);
    }
}

BuildResult Builder::run() {
    if (m_options.platforms.empty()) {
        return fail("не выбрана ни одна платформа");
    }
    const data::ProjectPaths paths = data::ProjectPaths::fromProjectFile(m_options.projectFile);
    m_root = paths.root();
    m_projectName = m_options.projectFile.substr(m_options.projectFile.find_last_of("/\\") + 1);
    m_out = withSlash(m_options.outDir.empty() ? m_root + "build" : m_options.outDir);
    {
        std::error_code code;
        const fs::path root = fs::weakly_canonical(fsPath(m_root.empty() ? "." : m_root), code);
        const fs::path out = fs::weakly_canonical(fsPath(m_out), code);
        if (root == out) {
            return fail("папка сборки — сама папка проекта; выберите другую (по умолчанию — build/ в папке проекта)");
        }
        const fs::path relative = out.lexically_relative(root);
        if (!relative.empty() && *relative.begin() != "..") {
            m_excludeDir = withSlash(utf8Path(relative));
        }
    }
    m_steps = 3 + static_cast<int>(m_options.platforms.size());
    say("Сборка: " + m_options.projectFile + " → " + m_out);
    if (!check()) {
        return fail(m_error);
    }
    if (!prepareTools()) {
        return fail(m_error);
    }
    if (!core::createDirectories(m_out)) {
        return fail("не удалось создать папку сборки " + m_out);
    }
    if (!pack()) {
        return fail(m_error);
    }
    for (const Platform platform : m_options.platforms) {
        const bool ok = platform == Platform::Windows ? buildWindows()
                        : platform == Platform::Linux ? buildLinux()
                                                      : buildAndroid();
        if (!ok) {
            return fail(m_error);
        }
    }
    (void)core::removeFile(m_staging);
    m_staging.clear();
    writeReport();
    for (const std::string& warning : m_warnings) {
        say("Предупреждение: " + warning);
    }
    say("Готово: " + m_out);
    m_result.ok = true;
    return m_result;
}

} // namespace

std::string_view platformKey(Platform platform) noexcept {
    switch (platform) {
    case Platform::Windows:
        return "windows";
    case Platform::Linux:
        return "linux";
    case Platform::Android:
        return "android";
    }
    return {};
}

std::optional<Platform> platformByKey(std::string_view key) noexcept {
    for (const Platform platform : {Platform::Windows, Platform::Linux, Platform::Android}) {
        if (platformKey(platform) == key) {
            return platform;
        }
    }
    return std::nullopt;
}

Platform hostPlatform() noexcept {
#ifdef _WIN32
    return Platform::Windows;
#else
    return Platform::Linux;
#endif
}

BuildResources defaultBuildResources() {
    const char* basePath = SDL_GetBasePath();
    const std::string base = basePath != nullptr ? basePath : "";
    const std::string players = base + "editor/players/";
    BuildResources resources;
    resources.windowsPlayer = players + "windows/rccfrg-player.exe";
    resources.linuxPlayer = players + "linux/rccfrg-player";
    std::string own = base + (hostPlatform() == Platform::Windows ? "rccfrg-player.exe" : "rccfrg-player");
    if (const char* env = SDL_getenv("RCCFRG_PLAYER"); env != nullptr && *env != '\0') {
        own = env;
    }
    (hostPlatform() == Platform::Windows ? resources.windowsPlayer : resources.linuxPlayer) = own;
    resources.androidTemplate = players + "android/player-template.apk";
    resources.engineLicenses = base + "editor/licenses";
    resources.playerIcon = players + "player-icon.png";
    return resources;
}

std::string gameFileName(const data::ProjectDef& project) {
    return project.id.empty() ? "game" : project.id;
}

GameFiles selectGameFiles(const gameplay::GameData& game, const std::vector<gameplay::AssetRef>& refs,
                          std::string_view projectFileName, bool allFiles, std::string_view excludeDir) {
    const std::string root = game.paths.root();
    const std::vector<std::string> all = core::listFiles(root.empty() ? "." : root);
    const std::set<std::string> existing(all.begin(), all.end());
    // Плагины редактора (план M6f) в игру не идут — ни в «нужных файлах», ни во «всём проекте».
    std::vector<std::string> editorPlugins;
    for (const data::ProjectPlugin& entry : game.project.plugins) {
        const data::PluginDef* plugin = game.plugin(entry.id);
        if (plugin != nullptr && plugin->kind == data::PluginKind::Editor) {
            editorPlugins.push_back("plugins/" + entry.id + "/");
        }
    }
    const auto skip = [&](const std::string& path) {
        return hiddenPath(path) || junkPath(path) || path == projectFileName ||
               (!excludeDir.empty() && path.starts_with(excludeDir)) ||
               std::any_of(editorPlugins.begin(), editorPlugins.end(),
                           [&](const std::string& prefix) { return path.starts_with(prefix); });
    };
    std::set<std::string> referenced;
    for (const gameplay::AssetRef& ref : refs) {
        if (gameplay::validAssetPath(ref.path) && existing.contains(ref.path)) {
            referenced.insert(ref.path);
        }
    }
    GameFiles result;
    std::set<std::string> chosen;
    if (allFiles) {
        for (const std::string& path : all) {
            if (!skip(path)) {
                chosen.insert(path);
            }
        }
    } else {
        for (const std::string& path : all) {
            if (path.starts_with("data/") && !skip(path)) {
                chosen.insert(path);
            }
        }
        chosen.insert(referenced.begin(), referenced.end());
        for (const data::ProjectPlugin& entry : game.project.plugins) {
            const data::PluginDef* plugin = game.plugin(entry.id);
            if (!entry.enabled || plugin == nullptr || plugin->kind != data::PluginKind::Game) {
                continue;
            }
            const std::string prefix = "plugins/" + entry.id + "/";
            for (const std::string& path : all) {
                if (path.starts_with(prefix) && !skip(path) && !path.ends_with("/rccfrg.d.ts") &&
                    !path.ends_with("/jsconfig.json")) {
                    chosen.insert(path);
                }
            }
        }
        for (const std::string& include : game.project.build.include) {
            bool found = false;
            for (const std::string& path : all) {
                const bool match = include.ends_with('/') ? path.starts_with(include) : path == include;
                if (match && !skip(path)) {
                    chosen.insert(path);
                    found = true;
                }
            }
            if (!found) {
                result.missingIncludes.push_back(include);
            }
        }
    }
    result.files.assign(chosen.begin(), chosen.end());
    for (const std::string& path : all) {
        if (path.starts_with("assets/") && !skip(path) && !referenced.contains(path) && !path.ends_with(".md") &&
            !looksLikeLicenseText(path)) {
            result.unused.push_back(path);
        }
    }
    return result;
}

std::string linuxDesktopFile(const std::string& title, const std::string& program, const std::string& appId) {
    return "[Desktop Entry]\n"
           "Type=Application\n"
           "Version=1.5\n"
           "Name=" + title + "\n"
           "Exec=\"@DIR@/" + program + "\"\n"
           "Path=@DIR@\n"
           "Icon=" + appId + "\n"
           "Terminal=false\n"
           "Categories=Game;RolePlaying;\n"
           "StartupNotify=true\n"
           "StartupWMClass=" + appId + "\n";
}

std::string linuxInstallScript(const std::string& program, const std::string& appId, const std::string& title) {
    return "#!/bin/sh\n"
           "# Добавить игру «" + title + "» в меню приложений текущего пользователя: значки — в\n"
           "# ~/.local/share/icons/hicolor, ярлык — в ~/.local/share/applications. Ярлык ведёт на программу в\n"
           "# этой папке: если папку перенести, запустите скрипт снова. Собрано Raccoon RPG Forge.\n"
           "#\n"
           "#     sh install.sh               установить\n"
           "#     sh install.sh --uninstall   убрать из меню\n"
           "set -eu\n"
           "\n"
           "DIR=$(cd \"$(dirname \"$0\")\" && pwd)\n"
           "DATA=${XDG_DATA_HOME:-$HOME/.local/share}\n"
           "APPS=\"$DATA/applications\"\n"
           "ICONS=\"$DATA/icons/hicolor\"\n"
           "APP=" + appId + "\n"
           "\n"
           "refresh() {\n"
           "    if command -v update-desktop-database >/dev/null 2>&1; then\n"
           "        update-desktop-database \"$APPS\" >/dev/null 2>&1 || true\n"
           "    fi\n"
           "    if command -v gtk-update-icon-cache >/dev/null 2>&1; then\n"
           "        gtk-update-icon-cache -q -t \"$ICONS\" >/dev/null 2>&1 || true\n"
           "    fi\n"
           "}\n"
           "\n"
           "if [ \"${1:-}\" = \"--uninstall\" ]; then\n"
           "    rm -f \"$APPS/$APP.desktop\"\n"
           "    rm -f \"$ICONS\"/*/apps/\"$APP.png\"\n"
           "    refresh\n"
           "    echo \"Игра убрана из меню приложений.\"\n"
           "    exit 0\n"
           "fi\n"
           "\n"
           "# Собранная на Windows игра теряет при копировании признак «исполняемый» — ставим его.\n"
           "chmod +x \"$DIR/" + program + "\"\n"
           "ESCAPED=$(printf '%s' \"$DIR\" | sed 's/[\\\\&|]/\\\\&/g')\n"
           "mkdir -p \"$APPS\"\n"
           "for icon in \"$DIR\"/icons/hicolor/*/apps/\"$APP.png\"; do\n"
           "    [ -f \"$icon\" ] || continue\n"
           "    size=$(basename \"$(dirname \"$(dirname \"$icon\")\")\")\n"
           "    mkdir -p \"$ICONS/$size/apps\"\n"
           "    cp \"$icon\" \"$ICONS/$size/apps/$APP.png\"\n"
           "done\n"
           "sed \"s|@DIR@|$ESCAPED|g\" \"$DIR/" + program + ".desktop\" > \"$APPS/$APP.desktop\"\n"
           "chmod 644 \"$APPS/$APP.desktop\"\n"
           "refresh\n"
           "echo \"Игра добавлена в меню приложений (ярлык — $APPS/$APP.desktop).\"\n";
}

BuildResult buildGame(const BuildOptions& options, const BuildLog& log) {
    return Builder(options, log).run();
}

} // namespace rccfrg::build
