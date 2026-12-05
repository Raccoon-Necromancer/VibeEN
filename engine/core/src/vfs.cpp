#include <rccfrg/core/vfs.hpp>

#include <rccfrg/core/log.hpp>
#include <rccfrg/core/message.hpp>
#include <rccfrg/core/pak.hpp>

#include <map>
#include <mutex>
#include <utility>

namespace rccfrg::core {

namespace {

struct Mount {
    MountKind kind = MountKind::Directory;
    std::string source; // папка с "/" на конце (или пусто — рабочая папка, корень APK), файл архива
    std::shared_ptr<const PakArchive> archive;
};

std::mutex g_mutex;

std::map<std::string, Mount, std::less<>>& mounts() {
    static std::map<std::string, Mount, std::less<>> list;
    return list;
}

std::string withSlash(std::string_view directory) {
    std::string result(directory);
    for (char& c : result) {
        if (c == '\\') {
            c = '/';
        }
    }
    if (!result.empty() && result.back() != '/') {
        result += '/';
    }
    return result;
}

void setMount(std::string_view scheme, Mount mount) {
    const std::lock_guard lock(g_mutex);
    mounts().insert_or_assign(std::string(scheme), std::move(mount));
}

// Где кончается "схема://": позиция после "//"; npos — не виртуальный путь.
std::size_t schemeEnd(std::string_view path) noexcept {
    const std::size_t colon = path.find("://");
    if (colon == std::string_view::npos || !validSchemeName(path.substr(0, colon))) {
        return std::string_view::npos;
    }
    return colon + 3;
}

} // namespace

bool validSchemeName(std::string_view scheme) noexcept {
    if (scheme.size() < 2 || scheme.size() > 16 || scheme.front() < 'a' || scheme.front() > 'z') {
        return false;
    }
    for (const char c : scheme) {
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'))) {
            return false;
        }
    }
    return true;
}

bool mountDirectory(std::string_view scheme, std::string_view directory) {
    if (!validSchemeName(scheme)) {
        RCCFRG_LOG_ERROR("core", "Схема «%.*s» не подходит: строчные латинские буквы и цифры",
                         static_cast<int>(scheme.size()), scheme.data());
        return false;
    }
    Mount mount;
    mount.kind = MountKind::Directory;
    mount.source = withSlash(directory);
    RCCFRG_LOG_INFO("core", "%.*s:// — папка %s", static_cast<int>(scheme.size()), scheme.data(),
                    mount.source.empty() ? "./" : mount.source.c_str());
    setMount(scheme, std::move(mount));
    return true;
}

bool mountArchive(std::string_view scheme, const std::string& archivePath, std::string& error) {
    if (!validSchemeName(scheme)) {
        error = "схема «" + std::string(scheme) + "» не подходит";
        return false;
    }
    std::unique_ptr<PakArchive> archive = PakArchive::open(archivePath, error);
    if (!archive) {
        return false;
    }
    RCCFRG_LOG_INFO("core", "%.*s:// — архив %s, файлов %zu", static_cast<int>(scheme.size()), scheme.data(),
                    archivePath.c_str(), archive->entries().size());
    Mount mount;
    mount.kind = MountKind::Archive;
    mount.source = archivePath;
    mount.archive = std::move(archive);
    setMount(scheme, std::move(mount));
    return true;
}

bool mountPackage(std::string_view scheme, std::string_view prefix) {
    if (!validSchemeName(scheme)) {
        return false;
    }
    Mount mount;
    mount.kind = MountKind::Package;
    mount.source = withSlash(prefix);
    RCCFRG_LOG_INFO("core", "%.*s:// — ресурсы программы%s%s", static_cast<int>(scheme.size()), scheme.data(),
                    mount.source.empty() ? "" : ", папка ", mount.source.c_str());
    setMount(scheme, std::move(mount));
    return true;
}

void unmount(std::string_view scheme) {
    const std::lock_guard lock(g_mutex);
    if (const auto it = mounts().find(scheme); it != mounts().end()) {
        mounts().erase(it);
    }
}

void unmountAll() {
    const std::lock_guard lock(g_mutex);
    mounts().clear();
}

std::optional<MountInfo> mountInfo(std::string_view scheme) {
    const std::lock_guard lock(g_mutex);
    const auto it = mounts().find(scheme);
    if (it == mounts().end()) {
        return std::nullopt;
    }
    return MountInfo{it->second.kind, it->second.source};
}

bool isVirtualPath(std::string_view path) noexcept {
    return schemeEnd(path) != std::string_view::npos;
}

std::optional<VirtualPath> parseVirtualPath(std::string_view path, std::string* error) {
    const auto fail = [&](std::string text) -> std::optional<VirtualPath> {
        if (error != nullptr) {
            *error = std::move(text);
        }
        return std::nullopt;
    };
    const std::size_t end = schemeEnd(path);
    if (end == std::string_view::npos) {
        return fail(core::msg("vfs.notVirtual", "путь без схемы (нужно project://, user:// или engine://)"));
    }
    VirtualPath result;
    result.scheme = std::string(path.substr(0, end - 3));
    std::string_view rest = path.substr(end);
    if (rest.find('\\') != std::string_view::npos) {
        return fail(core::msg("vfs.backslash", "в пути «\\» — между папками пишется «/»"));
    }
    result.directory = rest.ends_with('/');
    if (result.directory) {
        rest.remove_suffix(1);
    }
    std::vector<std::string_view> parts;
    while (!rest.empty()) {
        const std::size_t slash = rest.find('/');
        const std::string_view part = rest.substr(0, slash);
        rest = slash == std::string_view::npos ? std::string_view{} : rest.substr(slash + 1);
        if (part.empty() || (slash != std::string_view::npos && rest.empty())) {
            return fail(core::msg("vfs.emptyPart", "в пути пустая часть («//» или «/» в начале)"));
        }
        if (part == ".") {
            continue;
        }
        if (part == "..") {
            if (parts.empty()) {
                return fail(core::msg("vfs.aboveRoot", "путь выходит выше корня схемы («..»)"));
            }
            parts.pop_back();
            continue;
        }
        parts.push_back(part);
    }
    for (std::size_t i = 0; i < parts.size(); ++i) {
        if (i > 0) {
            result.relative += '/';
        }
        result.relative += parts[i];
    }
    return result;
}

std::string realPath(std::string_view path) {
    const detail::ResolvedPath resolved = detail::resolvePath(path);
    switch (resolved.kind) {
    case detail::ResolvedPath::Kind::Plain:
    case detail::ResolvedPath::Kind::Disk:
        return resolved.path;
    case detail::ResolvedPath::Kind::Package:
    case detail::ResolvedPath::Kind::Archive:
    case detail::ResolvedPath::Kind::Error:
        break;
    }
    return {};
}

std::string joinPath(std::string_view base, std::string_view name) {
    std::string result(base);
    while (name.starts_with('/')) {
        name.remove_prefix(1);
    }
    if (!result.empty() && !result.ends_with('/') && !result.ends_with('\\') && !name.empty()) {
        result += '/';
    }
    result += name;
    return result;
}

std::string parentPath(std::string_view path) {
    const std::size_t root = isVirtualPath(path) ? path.find("://") + 3 : 0;
    const std::size_t slash = path.find_last_of("/\\");
    if (slash == std::string_view::npos || slash < root) {
        return std::string(path.substr(0, root));
    }
    return std::string(path.substr(0, slash));
}

namespace detail {

ResolvedPath resolvePath(std::string_view path) {
    ResolvedPath resolved;
    if (!isVirtualPath(path)) {
        resolved.kind = ResolvedPath::Kind::Plain;
        resolved.path = std::string(path);
        return resolved;
    }
    std::string error;
    std::optional<VirtualPath> parsed = parseVirtualPath(path, &error);
    if (!parsed) {
        resolved.kind = ResolvedPath::Kind::Error;
        resolved.error = std::move(error);
        return resolved;
    }
    resolved.directory = parsed->directory;
    Mount mount;
    {
        const std::lock_guard lock(g_mutex);
        const auto it = mounts().find(parsed->scheme);
        if (it == mounts().end()) {
            resolved.kind = ResolvedPath::Kind::Error;
            resolved.error = core::msg("vfs.notMounted", "схема {0}:// не смонтирована", parsed->scheme);
            return resolved;
        }
        mount = it->second;
    }
    switch (mount.kind) {
    case MountKind::Directory:
    case MountKind::Package:
        resolved.kind = mount.kind == MountKind::Directory ? ResolvedPath::Kind::Disk : ResolvedPath::Kind::Package;
        resolved.path = mount.source + parsed->relative;
        if (parsed->directory && !parsed->relative.empty()) {
            resolved.path += '/';
        }
        if (resolved.path.empty()) {
            resolved.path = "./";
        }
        break;
    case MountKind::Archive:
        resolved.kind = ResolvedPath::Kind::Archive;
        resolved.path = std::move(parsed->relative);
        resolved.archive = std::move(mount.archive);
        break;
    }
    return resolved;
}

} // namespace detail

} // namespace rccfrg::core
