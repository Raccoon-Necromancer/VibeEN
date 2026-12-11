#include <rccfrg/core/file.hpp>
#include <rccfrg/core/log.hpp>
#include <rccfrg/core/message.hpp>
#include <rccfrg/core/pak.hpp>
#include <rccfrg/core/vfs.hpp>

#include <SDL3/SDL.h>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <cerrno>
#include <unistd.h>
#endif

#include <algorithm>

namespace rccfrg::core {

namespace {

using detail::ResolvedPath;

// Файл из архива схемы: nullopt — нет файла или он не читается (текст в error).
std::optional<std::vector<std::uint8_t>> readArchived(const ResolvedPath& resolved, std::string& error) {
    const PakEntry* entry = resolved.archive->find(resolved.path);
    if (entry == nullptr) {
        error = core::msg("vfs.noArchiveFile", "такого файла нет в архиве игры");
        return std::nullopt;
    }
    return resolved.archive->read(*entry, error);
}

// Путь на диске для записи: только обычный путь или схема в папке; иначе — nullopt и текст в error.
std::optional<std::string> writablePath(const std::string& path, std::string& error) {
    ResolvedPath resolved = detail::resolvePath(path);
    switch (resolved.kind) {
    case ResolvedPath::Kind::Plain:
    case ResolvedPath::Kind::Disk:
        return std::move(resolved.path);
    case ResolvedPath::Kind::Archive:
    case ResolvedPath::Kind::Package:
        error = core::msg("vfs.readOnly", "схема смонтирована в архив или ресурсы программы — запись только в папку");
        return std::nullopt;
    case ResolvedPath::Kind::Error:
        error = std::move(resolved.error);
        return std::nullopt;
    }
    return std::nullopt;
}

} // namespace

std::optional<std::vector<std::uint8_t>> readFile(const std::string& path, std::string& error) {
    const ResolvedPath resolved = detail::resolvePath(path);
    switch (resolved.kind) {
    case ResolvedPath::Kind::Error:
        error = resolved.error;
        return std::nullopt;
    case ResolvedPath::Kind::Archive:
        return readArchived(resolved, error);
    case ResolvedPath::Kind::Plain:
    case ResolvedPath::Kind::Disk:
    case ResolvedPath::Kind::Package:
        break;
    }
    std::size_t size = 0;
    void* data = SDL_LoadFile(resolved.path.c_str(), &size);
    if (data == nullptr) {
        error = SDL_GetError();
        return std::nullopt;
    }
    const auto* bytes = static_cast<const std::uint8_t*>(data);
    std::vector<std::uint8_t> result(bytes, bytes + size);
    SDL_free(data);
    return result;
}

std::optional<std::vector<std::uint8_t>> readFile(const std::string& path) {
    std::string error;
    std::optional<std::vector<std::uint8_t>> bytes = readFile(path, error);
    if (!bytes) {
        RCCFRG_LOG_ERROR("core", "Не удалось прочитать '%s': %s", path.c_str(), error.c_str());
    }
    return bytes;
}

bool fileExists(const std::string& path) {
    const ResolvedPath resolved = detail::resolvePath(path);
    switch (resolved.kind) {
    case ResolvedPath::Kind::Error:
        return false;
    case ResolvedPath::Kind::Archive:
        return resolved.archive->find(resolved.path) != nullptr;
    case ResolvedPath::Kind::Plain:
    case ResolvedPath::Kind::Disk:
    case ResolvedPath::Kind::Package:
        break;
    }
    // SDL_IOFromFile читает и ресурсы APK на Android, поэтому проверка одна для всех платформ.
    SDL_IOStream* stream = SDL_IOFromFile(resolved.path.c_str(), "rb");
    if (stream == nullptr) {
        return false;
    }
    SDL_CloseIO(stream);
    return true;
}

FileThreadScope::~FileThreadScope() {
    SDL_CleanupTLS();
}

std::filesystem::path fsPath(std::string_view utf8) {
    if (isVirtualPath(utf8)) {
        // Схема в папке — путь на диске; в архиве, в APK или не смонтирована — путь как есть (на диске его нет).
        const ResolvedPath resolved = detail::resolvePath(utf8);
        if (resolved.kind == ResolvedPath::Kind::Disk) {
            return std::filesystem::path(std::u8string(resolved.path.begin(), resolved.path.end()));
        }
    }
    return std::filesystem::path(std::u8string(utf8.begin(), utf8.end()));
}

std::string utf8Path(const std::filesystem::path& path) {
    const std::u8string text = path.generic_u8string();
    return std::string(text.begin(), text.end());
}

std::string fileUrl(std::string_view absolutePath, bool windowsShell) {
    std::string url = absolutePath.starts_with("/") ? "file://" : "file:///";
    constexpr char kHex[] = "0123456789ABCDEF";
    for (const char c : absolutePath) {
        const auto byte = static_cast<unsigned char>(c);
        const bool plain =
            (byte >= 'a' && byte <= 'z') || (byte >= 'A' && byte <= 'Z') || (byte >= '0' && byte <= '9') ||
            std::string_view("-._~/:").find(c) != std::string_view::npos || (windowsShell && byte >= 0x80);
        if (plain) {
            url += c;
        } else {
            url += '%';
            url += kHex[byte >> 4];
            url += kHex[byte & 0x0F];
        }
    }
    return url;
}

bool openInSystem(const std::string& path) {
    if (isVirtualPath(path) && realPath(path).empty()) {
        RCCFRG_LOG_WARN("core", "Не удалось открыть %s: этого пути нет на диске", path.c_str());
        return false;
    }
    std::error_code ec;
    const std::string absolute = utf8Path(std::filesystem::absolute(fsPath(path), ec));
#if defined(_WIN32)
    const std::string url = fileUrl(absolute, true);
#else
    const std::string url = fileUrl(absolute, false);
#endif
    if (!SDL_OpenURL(url.c_str())) {
        RCCFRG_LOG_WARN("core", "Не удалось открыть %s: %s", url.c_str(), SDL_GetError());
        return false;
    }
    return true;
}

bool writeFile(const std::string& path, std::span<const std::uint8_t> data) {
    std::string error;
    const std::optional<std::string> disk = writablePath(path, error);
    if (!disk) {
        RCCFRG_LOG_ERROR("core", "Не удалось записать '%s': %s", path.c_str(), error.c_str());
        return false;
    }
    if (!SDL_SaveFile(disk->c_str(), data.data(), data.size())) {
        RCCFRG_LOG_ERROR("core", "Не удалось записать '%s': %s", path.c_str(), SDL_GetError());
        return false;
    }
    return true;
}

namespace {

// Записать файл и дождаться, пока данные дойдут до диска (SDL_FlushIO: fdatasync на POSIX,
// FlushFileBuffers на Windows). Без этого переименование могло опередить данные: после
// отключения питания на месте файла оставался бы пустой или обнулённый.
bool writeFileDurable(const std::string& path, std::span<const std::uint8_t> data) {
    SDL_IOStream* stream = SDL_IOFromFile(path.c_str(), "wb");
    if (stream == nullptr) {
        return false;
    }
    const bool written = SDL_WriteIO(stream, data.data(), data.size()) == data.size() && SDL_FlushIO(stream);
    const bool closed = SDL_CloseIO(stream);
    return written && closed;
}

} // namespace

bool writeFileAtomic(const std::string& virtualPath, std::span<const std::uint8_t> data, bool keepBackup) {
    std::string error;
    const std::optional<std::string> disk = writablePath(virtualPath, error);
    if (!disk) {
        RCCFRG_LOG_ERROR("core", "Не удалось записать '%s': %s", virtualPath.c_str(), error.c_str());
        return false;
    }
    const std::string& path = *disk;
    const std::string temporary = path + ".tmp";
    if (!writeFileDurable(temporary, data)) {
        RCCFRG_LOG_ERROR("core", "Не удалось записать '%s': %s", temporary.c_str(), SDL_GetError());
        SDL_RemovePath(temporary.c_str());
        return false;
    }
    SDL_PathInfo info{};
    if (keepBackup && SDL_GetPathInfo(path.c_str(), &info) && info.type == SDL_PATHTYPE_FILE) {
        const std::string backup = path + ".bak";
        SDL_RemovePath(backup.c_str());
        if (!SDL_RenamePath(path.c_str(), backup.c_str())) {
            RCCFRG_LOG_WARN("core", "Резервная копия '%s' не создана: %s", backup.c_str(), SDL_GetError());
        }
    }
    if (!SDL_RenamePath(temporary.c_str(), path.c_str())) {
        RCCFRG_LOG_ERROR("core", "Не удалось заменить '%s': %s", path.c_str(), SDL_GetError());
        SDL_RemovePath(temporary.c_str());
        return false;
    }
    return true;
}

bool removeFile(const std::string& path) {
    std::string error;
    const std::optional<std::string> disk = writablePath(path, error);
    if (!disk) {
        RCCFRG_LOG_ERROR("core", "Не удалось удалить '%s': %s", path.c_str(), error.c_str());
        return false;
    }
    SDL_PathInfo info{};
    if (!SDL_GetPathInfo(disk->c_str(), &info)) {
        return true;
    }
    return SDL_RemovePath(disk->c_str());
}

bool createDirectories(const std::string& path) {
    std::string error;
    const std::optional<std::string> disk = writablePath(path, error);
    if (!disk) {
        RCCFRG_LOG_ERROR("core", "Не удалось создать папку '%s': %s", path.c_str(), error.c_str());
        return false;
    }
    if (!SDL_CreateDirectory(disk->c_str())) {
        RCCFRG_LOG_ERROR("core", "Не удалось создать папку '%s': %s", path.c_str(), SDL_GetError());
        return false;
    }
    return true;
}

std::optional<std::int64_t> fileModifiedTime(const std::string& path) {
    const ResolvedPath resolved = detail::resolvePath(path);
    if (resolved.kind == ResolvedPath::Kind::Archive || resolved.kind == ResolvedPath::Kind::Error) {
        return std::nullopt; // у файлов архива времени нет: архив не меняется, пока игра идёт
    }
    SDL_PathInfo info{};
    if (!SDL_GetPathInfo(resolved.path.c_str(), &info) || info.type != SDL_PATHTYPE_FILE) {
        return std::nullopt;
    }
    return static_cast<std::int64_t>(info.modify_time);
}

std::optional<std::uint64_t> fileSize(const std::string& path) {
    const ResolvedPath resolved = detail::resolvePath(path);
    if (resolved.kind == ResolvedPath::Kind::Archive || resolved.kind == ResolvedPath::Kind::Error) {
        return std::nullopt;
    }
    SDL_PathInfo info{};
    if (!SDL_GetPathInfo(resolved.path.c_str(), &info) || info.type != SDL_PATHTYPE_FILE) {
        return std::nullopt;
    }
    return static_cast<std::uint64_t>(info.size);
}

namespace {

// Файлы (subtree) или имена в папке (!subtree) архива: prefix — папка внутри архива ("" — корень).
std::vector<std::string> listArchive(const PakArchive& archive, std::string prefix, bool subtree) {
    if (!prefix.empty() && !prefix.ends_with('/')) {
        prefix += '/';
    }
    std::vector<std::string> names;
    for (const PakEntry& entry : archive.entries()) {
        if (!entry.path.starts_with(prefix)) {
            continue;
        }
        std::string rest = entry.path.substr(prefix.size());
        if (!subtree) {
            if (const std::size_t slash = rest.find('/'); slash != std::string::npos) {
                rest.resize(slash);
            }
            if (!names.empty() && names.back() == rest) {
                continue; // оглавление по алфавиту: файлы одной папки идут подряд
            }
        }
        names.push_back(std::move(rest));
    }
    std::sort(names.begin(), names.end());
    names.erase(std::unique(names.begin(), names.end()), names.end());
    return names;
}

} // namespace

std::vector<std::string> listFiles(const std::string& virtualDirectory) {
    const ResolvedPath resolved = detail::resolvePath(virtualDirectory);
    switch (resolved.kind) {
    case ResolvedPath::Kind::Archive:
        return listArchive(*resolved.archive, resolved.path, true);
    case ResolvedPath::Kind::Package:
    case ResolvedPath::Kind::Error:
        return {};
    case ResolvedPath::Kind::Plain:
    case ResolvedPath::Kind::Disk:
        break;
    }
    const std::string& directory = resolved.path;
    std::vector<std::string> files;
    int count = 0;
    char** entries = SDL_GlobDirectory(directory.c_str(), nullptr, 0, &count);
    if (entries == nullptr) {
        return files;
    }
    std::string base = directory;
    if (!base.empty() && base.back() != '/' && base.back() != '\\') {
        base += '/';
    }
    for (int i = 0; i < count; ++i) {
        std::string relative = entries[i];
        std::replace(relative.begin(), relative.end(), '\\', '/');
        SDL_PathInfo info{};
        if (SDL_GetPathInfo((base + relative).c_str(), &info) && info.type == SDL_PATHTYPE_FILE) {
            files.push_back(std::move(relative));
        }
    }
    SDL_free(static_cast<void*>(entries));
    std::sort(files.begin(), files.end());
    return files;
}

std::vector<std::string> listDirectory(const std::string& virtualDirectory) {
    const ResolvedPath resolved = detail::resolvePath(virtualDirectory);
    switch (resolved.kind) {
    case ResolvedPath::Kind::Archive:
        return listArchive(*resolved.archive, resolved.path, false);
    case ResolvedPath::Kind::Package:
    case ResolvedPath::Kind::Error:
        return {};
    case ResolvedPath::Kind::Plain:
    case ResolvedPath::Kind::Disk:
        break;
    }
    const std::string& directory = resolved.path;
    std::vector<std::string> names;
    const auto collect = [](void* userdata, const char*, const char* name) -> SDL_EnumerationResult {
        static_cast<std::vector<std::string>*>(userdata)->emplace_back(name);
        return SDL_ENUM_CONTINUE;
    };
    if (!SDL_EnumerateDirectory(directory.c_str(), collect, &names)) {
        names.clear();
    }
    std::sort(names.begin(), names.end());
    return names;
}

std::optional<std::vector<std::uint8_t>> readFileHead(const std::string& path, std::size_t count) {
    const ResolvedPath resolved = detail::resolvePath(path);
    switch (resolved.kind) {
    case ResolvedPath::Kind::Error:
        return std::nullopt;
    case ResolvedPath::Kind::Archive: {
        std::string error;
        std::optional<std::vector<std::uint8_t>> bytes = readArchived(resolved, error);
        if (bytes && bytes->size() > count) {
            bytes->resize(count);
        }
        return bytes;
    }
    case ResolvedPath::Kind::Plain:
    case ResolvedPath::Kind::Disk:
    case ResolvedPath::Kind::Package:
        break;
    }
    SDL_IOStream* stream = SDL_IOFromFile(resolved.path.c_str(), "rb");
    if (stream == nullptr) {
        return std::nullopt;
    }
    std::vector<std::uint8_t> bytes(count);
    const std::size_t read = count == 0 ? 0 : SDL_ReadIO(stream, bytes.data(), count);
    bytes.resize(read);
    SDL_CloseIO(stream);
    return bytes;
}

std::string userDataPath(const std::string& organization, const std::string& application) {
    char* path = SDL_GetPrefPath(organization.c_str(), application.c_str());
    if (path == nullptr) {
        RCCFRG_LOG_ERROR("core", "Нет папки данных пользователя: %s", SDL_GetError());
        return {};
    }
    std::string result = path;
    SDL_free(path);
    return result;
}

std::string logDirectory(const std::string& organization, const std::string& application) {
#if defined(SDL_PLATFORM_ANDROID)
    if ((SDL_GetAndroidExternalStorageState() & SDL_ANDROID_EXTERNAL_STORAGE_WRITE) != 0) {
        if (const char* external = SDL_GetAndroidExternalStoragePath(); external != nullptr && *external != '\0') {
            return std::string(external) + "/logs/";
        }
    }
#endif
    const std::string base = userDataPath(organization, application);
    return base.empty() ? std::string() : base + "logs/";
}

std::size_t readStandardInput(char* buffer, std::size_t size) {
#if defined(_WIN32)
    DWORD read = 0;
    const HANDLE input = GetStdHandle(STD_INPUT_HANDLE);
    if (input == nullptr || input == INVALID_HANDLE_VALUE ||
        !ReadFile(input, buffer, static_cast<DWORD>(size), &read, nullptr)) {
        return 0;
    }
    return read;
#else
    for (;;) {
        const ssize_t read = ::read(STDIN_FILENO, buffer, size);
        if (read >= 0) {
            return static_cast<std::size_t>(read);
        }
        if (errno != EINTR) {
            return 0;
        }
    }
#endif
}

} // namespace rccfrg::core
