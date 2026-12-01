#include <rccfrg/editor/plugin_build.hpp>

#include <algorithm>
#include <cstdlib>
#include <system_error>

namespace rccfrg::editor {

namespace {

std::string environment(const char* name) {
#ifdef _WIN32
    char* value = nullptr;
    std::size_t size = 0;
    if (_dupenv_s(&value, &size, name) != 0 || value == nullptr) {
        return {};
    }
    std::string text(value);
    std::free(value);
    return text;
#else
    const char* value = std::getenv(name);
    return value != nullptr ? std::string(value) : std::string();
#endif
}

// Папки parent/<prefix>* (wasi-sdk-33.0-x86_64-linux и т. п.) — новые версии первыми.
std::vector<std::filesystem::path> versioned(const std::filesystem::path& parent, std::string_view prefix) {
    std::vector<std::filesystem::path> found;
    std::error_code ec;
    for (auto it = std::filesystem::directory_iterator(parent, ec); !ec && it != std::filesystem::directory_iterator();
         it.increment(ec)) {
        const std::string name = it->path().filename().string();
        if (it->is_directory(ec) && name.starts_with(prefix)) {
            found.push_back(it->path());
        }
    }
    std::sort(found.begin(), found.end(), [](const auto& a, const auto& b) { return a.filename() > b.filename(); });
    return found;
}

} // namespace

std::optional<WasiSdk> wasiSdkAt(const std::filesystem::path& root) {
    if (root.empty()) {
        return std::nullopt;
    }
    WasiSdk sdk;
    sdk.root = root;
#ifdef _WIN32
    sdk.compiler = root / "bin" / "clang++.exe";
#else
    sdk.compiler = root / "bin" / "clang++";
#endif
    sdk.sysroot = root / "share" / "wasi-sysroot";
    std::error_code ec;
    if (!std::filesystem::is_regular_file(sdk.compiler, ec) || !std::filesystem::is_directory(sdk.sysroot, ec)) {
        return std::nullopt;
    }
    return sdk;
}

std::optional<WasiSdk> findWasiSdk(const std::string& configured) {
    std::vector<std::filesystem::path> candidates;
    if (!configured.empty()) {
        candidates.emplace_back(configured);
    }
    if (const std::string env = environment("WASI_SDK_PATH"); !env.empty()) {
        candidates.emplace_back(env);
    }
#ifdef _WIN32
    for (const char* drive : {"C:/", "D:/"}) {
        for (const auto& path : versioned(drive, "wasi-sdk")) {
            candidates.push_back(path);
        }
    }
    if (const std::string local = environment("LOCALAPPDATA"); !local.empty()) {
        for (const auto& path : versioned(local, "wasi-sdk")) {
            candidates.push_back(path);
        }
    }
    if (const std::string home = environment("USERPROFILE"); !home.empty()) {
        for (const auto& path : versioned(home, "wasi-sdk")) {
            candidates.push_back(path);
        }
    }
#else
    candidates.emplace_back("/opt/wasi-sdk");
    for (const auto& path : versioned("/opt", "wasi-sdk")) {
        candidates.push_back(path);
    }
    if (const std::string home = environment("HOME"); !home.empty()) {
        for (const auto& path : versioned(home, "wasi-sdk")) {
            candidates.push_back(path);
        }
    }
#endif
    for (const auto& candidate : candidates) {
        if (std::optional<WasiSdk> sdk = wasiSdkAt(candidate)) {
            return sdk;
        }
    }
    return std::nullopt;
}

PluginBuildCommand pluginBuildCommand(const WasiSdk& sdk, const std::filesystem::path& sdkDir,
                                      const std::filesystem::path& pluginDir, const data::PluginDef& def) {
    PluginBuildCommand command;
    command.output = pluginDir / def.main;
    std::error_code ec;
    for (auto it = std::filesystem::recursive_directory_iterator(pluginDir / "src", ec);
         !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
        const std::string extension = it->path().extension().string();
        if (it->is_regular_file(ec) && (extension == ".cpp" || extension == ".cc" || extension == ".c")) {
            command.sources.push_back(std::filesystem::relative(it->path(), pluginDir, ec).generic_string());
        }
    }
    std::sort(command.sources.begin(), command.sources.end()); // порядок — тот же на любой машине
    if (command.sources.empty()) {
        command.error = "нет исходников plugins/" + def.id + "/src/*.cpp";
        return command;
    }
    const std::string include = (sdkDir / "include").generic_string();
    // Флаги компилятора — и для сборки, и для подсказок clangd (compile_flags.txt).
    const std::vector<std::string> flags = {
        "--target=wasm32-wasip1",
        "--sysroot=" + sdk.sysroot.generic_string(),
        "-std=c++20",
        "-fno-exceptions",
        "-I" + include,
    };
    command.args.push_back(sdk.compiler.generic_string());
    command.args.insert(command.args.end(), flags.begin(), flags.end());
    command.args.insert(command.args.end(), {
                                                "-O2",
                                                "-mexec-model=reactor",
                                                // Пути машины в модуль не попадают — сборка воспроизводима.
                                                "-ffile-prefix-map=" + pluginDir.generic_string() + "=.",
                                                "-ffile-prefix-map=" + sdkDir.generic_string() + "=sdk",
                                                "-Wl,-z,stack-size=1048576",
                                                // Отладочная информация библиотек sysroot — две трети модуля;
                                                // имена функций (трасса ловушек) остаются.
                                                "-Wl,--strip-debug",
                                            });
    for (const std::string& source : command.sources) {
        command.args.push_back((pluginDir / source).generic_string());
    }
    command.args.insert(command.args.end(), {"-o", command.output.generic_string()});
    for (const std::string& flag : flags) {
        command.compileFlags += flag + "\n";
    }
    return command;
}

} // namespace rccfrg::editor
