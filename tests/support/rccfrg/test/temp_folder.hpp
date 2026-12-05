// Временная папка теста (M7a; одна на все наборы тестов — M7b, раньше у четырёх наборов была своя копия). Имя —
// заданное и случайный суффикс: раньше имена были постоянными («rccfrg-db-copy»), и тесты, запущенные параллельно
// из нескольких папок сборки, удаляли и переписывали файлы друг друга. Папка удаляется в деструкторе — и когда тест
// остановился на REQUIRE (раньше она оставалась в папке временных файлов, а у тестов без remove_all в конце — после
// каждого прогона).

#pragma once

#include <chrono>
#include <filesystem>
#include <random>
#include <string>
#include <system_error>
#include <utility>

namespace rccfrg::test {

class TempFolder {
public:
    // Папка не создаётся: её создаёт тот, кто кладёт в неё файлы (copy, create_directories).
    explicit TempFolder(const std::string& name)
        : m_path(std::filesystem::temp_directory_path() / (name + "-" + uniqueSuffix())) {}
    TempFolder(TempFolder&& other) noexcept : m_path(std::exchange(other.m_path, {})) {}
    TempFolder(const TempFolder&) = delete;
    TempFolder& operator=(const TempFolder&) = delete;
    TempFolder& operator=(TempFolder&&) = delete;
    ~TempFolder() {
        if (!m_path.empty()) {
            std::error_code ec;
            std::filesystem::remove_all(m_path, ec);
        }
    }

    [[nodiscard]] const std::filesystem::path& path() const noexcept { return m_path; }
    // Как путь: copy(…, folder), openProject(folder), folder / "game.rccfrg".
    operator const std::filesystem::path&() const noexcept { return m_path; }
    [[nodiscard]] std::filesystem::path operator/(const std::filesystem::path& rest) const { return m_path / rest; }

private:
    // Случайное число и время: суффикс разный у процессов, запущенных одновременно.
    static std::string uniqueSuffix() {
        std::random_device device;
        const auto now = std::chrono::steady_clock::now().time_since_epoch().count();
        return std::to_string(device()) + "-" + std::to_string(now);
    }

    std::filesystem::path m_path;
};

} // namespace rccfrg::test
