#include <rccfrg/core/file.hpp>
#include <rccfrg/core/log.hpp>
#include <rccfrg/core/pak.hpp>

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

std::optional<std::vector<std::uint8_t>> readFile(const std::string& path) {
    if (const std::optional<detail::MountedLookup> mounted = detail::lookupMounted(path)) {
        if (mounted->entry == nullptr) {
            RCCFRG_LOG_ERROR("core", "Не удалось прочитать '%s': такого файла нет в архиве игры", path.c_str());
            return std::nullopt;
        }
        std::string error;
        std::optional<std::vector<std::uint8_t>> bytes = mounted->archive->read(*mounted->entry, error);
        if (!bytes) {
            RCCFRG_LOG_ERROR("core", "%s", error.c_str());
        }
        return bytes;
    }
    std::size_t size = 0;
    void* data = SDL_LoadFile(path.c_str(), &size);
    if (data == nullptr) {
        RCCFRG_LOG_ERROR("core", "Не удалось прочитать '%s': %s", path.c_str(), SDL_GetError());
        return std::nullopt;
    }
    const auto* bytes = static_cast<const std::uint8_t*>(data);
    std::vector<std::uint8_t> result(bytes, bytes + size);
    SDL_free(data);
    return result;
}

bool fileExists(const std::string& path) {
    if (const std::optional<detail::MountedLookup> mounted = detail::lookupMounted(path)) {
        return mounted->entry != nullptr;
    }
    // SDL_IOFromFile читает и ресурсы APK на Android, поэтому проверка одна для всех платформ.
    SDL_IOStream* stream = SDL_IOFromFile(path.c_str(), "rb");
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
    if (!SDL_SaveFile(path.c_str(), data.data(), data.size())) {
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

bool writeFileAtomic(const std::string& path, std::span<const std::uint8_t> data, bool keepBackup) {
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
    SDL_PathInfo info{};
    if (!SDL_GetPathInfo(path.c_str(), &info)) {
        return true;
    }
    return SDL_RemovePath(path.c_str());
}

bool createDirectories(const std::string& path) {
    if (!SDL_CreateDirectory(path.c_str())) {
        RCCFRG_LOG_ERROR("core", "Не удалось создать папку '%s': %s", path.c_str(), SDL_GetError());
        return false;
    }
    return true;
}

std::optional<std::int64_t> fileModifiedTime(const std::string& path) {
    SDL_PathInfo info{};
    if (!SDL_GetPathInfo(path.c_str(), &info) || info.type != SDL_PATHTYPE_FILE) {
        return std::nullopt;
    }
    return static_cast<std::int64_t>(info.modify_time);
}

std::vector<std::string> listFiles(const std::string& directory) {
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

std::vector<std::string> listDirectory(const std::string& directory) {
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
    if (const std::optional<detail::MountedLookup> mounted = detail::lookupMounted(path)) {
        if (mounted->entry == nullptr) {
            return std::nullopt;
        }
        std::string error;
        std::optional<std::vector<std::uint8_t>> bytes = mounted->archive->read(*mounted->entry, error);
        if (bytes && bytes->size() > count) {
            bytes->resize(count);
        }
        return bytes;
    }
    SDL_IOStream* stream = SDL_IOFromFile(path.c_str(), "rb");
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

std::string assetPath(std::string_view relative) {
#if defined(SDL_PLATFORM_ANDROID)
    return std::string(relative);
#else
    const char* base = SDL_GetBasePath();
    std::string path = base != nullptr ? base : "";
    path += "assets/";
    path += relative;
    return path;
#endif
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
