#pragma once

// Сборка игры из редактора (решение 7 плана M6d): rccfrg-build — отдельным процессом, как плеер в
// плейтесте: сбой сборки не роняет редактор, окно не замирает. Строки вывода — в окно «Собрать игру…»
// и в «Консоль». Пароль ключа подписи передаётся переменной окружения, а не в командной строке.

#include <string>
#include <string_view>
#include <utility>
#include <vector>

struct SDL_Process;

namespace rccfrg::editor {

class Console;

// Вид строки вывода сборки — по её началу: «Ошибка: »/«Предупреждение: » на языке сборки (редактор
// передаёт ей свой язык), по-русски или "ERROR"/"WARNING" лога движка.
enum class BuildLineKind { Info, Warning, Error };
[[nodiscard]] BuildLineKind buildLineKind(std::string_view line);

class BuildRunner {
public:
    explicit BuildRunner(Console& console) : m_console(console) {}
    ~BuildRunner();
    BuildRunner(const BuildRunner&) = delete;
    BuildRunner& operator=(const BuildRunner&) = delete;

    // Путь к rccfrg-build: рядом с редактором.
    [[nodiscard]] static std::string toolPath();

    bool start(const std::vector<std::string>& args, const std::vector<std::pair<std::string, std::string>>& env);
    void stop();
    // Каждый кадр: прочитать вывод, заметить завершение.
    void poll();

    [[nodiscard]] bool running() const noexcept { return m_process != nullptr; }
    [[nodiscard]] bool finished() const noexcept { return m_finished; }
    [[nodiscard]] int exitCode() const noexcept { return m_exitCode; }
    [[nodiscard]] const std::vector<std::string>& lines() const noexcept { return m_lines; }
    void clear();

private:
    void readOutput();
    void addLine(std::string line);

    Console& m_console;
    SDL_Process* m_process = nullptr;
    std::string m_pending;
    std::vector<std::string> m_lines;
    bool m_finished = false;
    int m_exitCode = 0;
};

} // namespace rccfrg::editor
