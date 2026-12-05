#include <rccfrg/build/android_tools.hpp>

#include <rccfrg/core/message.hpp>

#include <rccfrg/core/file.hpp>
#include <rccfrg/data/plugin.hpp>

#include <SDL3/SDL.h>

#include <algorithm>
#include <cstdlib>
#include <optional>

namespace rccfrg::build {

namespace {

#ifdef _WIN32
constexpr const char* kExe = ".exe";
constexpr char kPathSeparator = ';';
#else
constexpr const char* kExe = "";
constexpr char kPathSeparator = ':';
#endif

std::string env(const char* name) {
    const char* value = SDL_getenv(name);
    return value != nullptr ? value : "";
}

std::string withSlash(std::string path) {
    if (!path.empty() && path.back() != '/' && path.back() != '\\') {
        path += '/';
    }
    return path;
}

std::string home() {
    const char* folder = SDL_GetUserFolder(SDL_FOLDER_HOME);
    return folder != nullptr ? withSlash(folder) : std::string();
}

bool isFile(const std::string& path) {
    SDL_PathInfo info{};
    return !path.empty() && SDL_GetPathInfo(path.c_str(), &info) && info.type == SDL_PATHTYPE_FILE;
}

bool isDirectory(const std::string& path) {
    SDL_PathInfo info{};
    return !path.empty() && SDL_GetPathInfo(path.c_str(), &info) && info.type == SDL_PATHTYPE_DIRECTORY;
}

// Старшее число версии Java из вывода java -version: "17.0.12" → 17, "1.8.0_392" → 8.
int javaMajor(const std::string& output) {
    // «openjdk version "17.0.12" …» — перед ней могут быть другие строки (Picked up JAVA_TOOL_OPTIONS …).
    const std::size_t marker = output.find("version \"");
    if (marker == std::string::npos) {
        return 0;
    }
    const std::size_t quote = marker + 8;
    const int first = std::atoi(output.c_str() + quote + 1);
    if (first == 1) {
        const std::size_t dot = output.find('.', quote);
        return dot == std::string::npos ? 1 : std::atoi(output.c_str() + dot + 1);
    }
    return first;
}

// java из папки JDK (или сам путь к java).
std::string javaIn(const std::string& hint) {
    if (isFile(hint)) {
        return hint;
    }
    const std::string candidate = withSlash(hint) + "bin/java" + kExe;
    return isFile(candidate) ? candidate : std::string();
}

std::vector<std::string> javaCandidates(const std::string& hint) {
    std::vector<std::string> list;
    const auto add = [&](const std::string& jdk) {
        if (jdk.empty()) {
            return;
        }
        if (std::string java = javaIn(jdk); !java.empty() && std::find(list.begin(), list.end(), java) == list.end()) {
            list.push_back(std::move(java));
        }
    };
    add(hint);
    add(env("JAVA_HOME"));
#ifdef _WIN32
    add(env("ProgramFiles") + "/Android/Android Studio/jbr");
    add(env("LOCALAPPDATA") + "/Programs/Android Studio/jbr");
#else
    add("/opt/android-studio/jbr");
    add(home() + "android-studio/jbr");
    add("/usr/local/android-studio/jbr");
    add("/snap/android-studio/current/jbr");
#endif
    const std::string path = env("PATH");
    std::size_t start = 0;
    while (start <= path.size()) {
        const std::size_t end = path.find(kPathSeparator, start);
        const std::string dir = path.substr(start, end == std::string::npos ? std::string::npos : end - start);
        if (!dir.empty()) {
            const std::string java = withSlash(dir) + "java" + kExe;
            if (isFile(java) && std::find(list.begin(), list.end(), java) == list.end()) {
                list.push_back(java);
            }
        }
        if (end == std::string::npos) {
            break;
        }
        start = end + 1;
    }
    return list;
}

std::vector<std::string> sdkCandidates(const std::string& hint) {
    std::vector<std::string> list;
    for (const std::string& dir : {hint, env("ANDROID_HOME"), env("ANDROID_SDK_ROOT")}) {
        if (!dir.empty()) {
            list.push_back(withSlash(dir));
        }
    }
#ifdef _WIN32
    list.push_back(withSlash(env("LOCALAPPDATA")) + "Android/Sdk/");
#else
    list.push_back(home() + "Android/Sdk/");
    list.push_back(home() + "Android/sdk/");
#endif
    return list;
}

} // namespace

AndroidTools findAndroidTools(const std::string& jdk, const std::string& sdk) {
    AndroidTools tools;
    int bestOld = 0;
    for (const std::string& java : javaCandidates(jdk)) {
        const ProcessResult version = runProcess({java, "-version"});
        const int major = version.started ? javaMajor(version.output) : 0;
        if (major >= kMinJavaVersion) {
            tools.java = java;
            tools.javaVersion = major;
            break;
        }
        bestOld = std::max(bestOld, major);
    }
    if (tools.java.empty()) {
        tools.notes.push_back(
            bestOld > 0 ? core::msg("build.javaTooOld",
                                    "Java {0} слишком старая: нужен JDK {1} или новее (Temurin — adoptium.net, или "
                                    "Android Studio — в ней JDK уже есть)",
                                    bestOld, kMinJavaVersion)
                        : core::msg("build.javaMissing",
                                    "нет JDK {0}+: поставьте Temurin (adoptium.net) или Android Studio — в ней JDK уже "
                                    "есть; либо укажите папку JDK в окне сборки или переменной JAVA_HOME",
                                    kMinJavaVersion));
    } else {
        const std::string dir = tools.java.substr(0, tools.java.find_last_of("/\\") + 1);
        tools.keytool = dir + "keytool" + kExe;
        if (!isFile(tools.keytool)) {
            tools.keytool.clear();
        }
    }

    for (const std::string& root : sdkCandidates(sdk)) {
        if (!isDirectory(root + "build-tools")) {
            continue;
        }
        std::optional<data::Version> best;
        for (const std::string& name : core::listDirectory(root + "build-tools")) {
            const std::optional<data::Version> version = data::parseVersion(name.substr(0, name.find('-')));
            const std::string jar = root + "build-tools/" + name + "/lib/apksigner.jar";
            if (version && isFile(jar) && (!best || *version > *best)) {
                best = version;
                tools.buildTools = name;
                tools.apksignerJar = jar;
            }
        }
        if (best) {
            tools.sdk = root;
            break;
        }
    }
    if (tools.apksignerJar.empty()) {
        tools.notes.push_back(core::msg(
            "build.buildToolsMissing",
            "нет Android SDK Build-Tools (в них apksigner — подпись APK): поставьте Android Studio (SDK Manager → "
            "SDK Tools → Android SDK Build-Tools) или «command line tools» с developer.android.com и выполните "
            "sdkmanager \"build-tools;35.0.0\"; папку SDK можно указать в окне сборки или переменной ANDROID_HOME"));
    }
    return tools;
}

ProcessResult runProcess(const std::vector<std::string>& args,
                         const std::vector<std::pair<std::string, std::string>>& variables) {
    ProcessResult result;
    std::vector<const char*> argv;
    argv.reserve(args.size());
    for (const std::string& arg : args) {
        argv.push_back(arg.c_str());
    }
    argv.push_back(nullptr);
    const SDL_PropertiesID props = SDL_CreateProperties();
    SDL_SetPointerProperty(props, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, static_cast<void*>(argv.data()));
    SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDIN_NUMBER, SDL_PROCESS_STDIO_NULL);
    SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDOUT_NUMBER, SDL_PROCESS_STDIO_APP);
    SDL_SetBooleanProperty(props, SDL_PROP_PROCESS_CREATE_STDERR_TO_STDOUT_BOOLEAN, true);
    SDL_Environment* environment = nullptr;
    if (!variables.empty()) {
        environment = SDL_CreateEnvironment(true);
        for (const auto& [name, value] : variables) {
            SDL_SetEnvironmentVariable(environment, name.c_str(), value.c_str(), true);
        }
        SDL_SetPointerProperty(props, SDL_PROP_PROCESS_CREATE_ENVIRONMENT_POINTER, environment);
    }
    SDL_Process* process = SDL_CreateProcessWithProperties(props);
    SDL_DestroyProperties(props);
    if (environment != nullptr) {
        SDL_DestroyEnvironment(environment);
    }
    if (process == nullptr) {
        result.output = SDL_GetError();
        return result;
    }
    result.started = true;
    std::size_t size = 0;
    int exitCode = -1;
    if (void* data = SDL_ReadProcess(process, &size, &exitCode)) {
        result.output.assign(static_cast<const char*>(data), size);
        SDL_free(data);
    }
    result.exitCode = exitCode;
    SDL_DestroyProcess(process);
    return result;
}

std::string debugKeystore(const AndroidTools& tools, std::string& error) {
    const std::string dir = core::userDataPath("RaccoonRPGForge", "editor");
    if (dir.empty()) {
        error = core::msg("build.noDebugKeyDir", "нет папки данных редактора для отладочного ключа");
        return {};
    }
    std::string path = dir + "debug.keystore";
    if (isFile(path)) {
        return path;
    }
    if (!createKeystore(tools, path, kDebugKeyAlias, "CN=Android Debug,O=Android,C=US", kDebugKeyPassword, error)) {
        return {};
    }
    return path;
}

bool createKeystore(const AndroidTools& tools, const std::string& path, const std::string& alias,
                    const std::string& distinguishedName, const std::string& password, std::string& error) {
    if (tools.keytool.empty()) {
        error = core::msg("build.noKeytool", "нет keytool (он в JDK): {0}",
                          tools.notes.empty() ? core::msg("build.noJdk", "JDK не найден") : tools.notes.front());
        return false;
    }
    if (isFile(path)) {
        error = core::msg("build.keyExists", "{0}: файл уже есть — новый ключ его не заменяет", path);
        return false;
    }
    const ProcessResult run = runProcess({tools.keytool,
                                          "-genkeypair",
                                          "-noprompt",
                                          "-keystore",
                                          path,
                                          "-storetype",
                                          "PKCS12",
                                          "-alias",
                                          alias,
                                          "-keyalg",
                                          "RSA",
                                          "-keysize",
                                          "2048",
                                          "-validity",
                                          "10950",
                                          "-dname",
                                          distinguishedName,
                                          "-storepass:env",
                                          "RCCFRG_KS_PASS",
                                          "-keypass:env",
                                          "RCCFRG_KS_PASS"},
                                         {{"RCCFRG_KS_PASS", password}});
    if (!run.started || run.exitCode != 0 || !isFile(path)) {
        error = core::msg("build.keytoolFailed", "keytool не создал ключ: {0}", run.output);
        return false;
    }
    return true;
}

} // namespace rccfrg::build
