#pragma once

// Плейтест (решение 6 плана M5): редактор сохраняет проект и запускает плеер отдельным процессом —
// падение игры не роняет редактор. Вывод плеера построчно идёт в консоль редактора.

#include <optional>
#include <string>
#include <vector>

struct SDL_Process;
struct SDL_IOStream;

namespace rccfrg::editor {

class Console;

struct PlaytestStart {
    std::string projectFile;
    std::string mapId; // пусто — стартовая карта проекта
    std::optional<std::pair<int, int>> cell;
    std::vector<std::string> extraArgs; // ещё флаги плеера (тестовый бой: --test-battle …)
};

class Playtest {
public:
    explicit Playtest(Console& console) : m_console(console) {}
    ~Playtest();
    Playtest(const Playtest&) = delete;
    Playtest& operator=(const Playtest&) = delete;

    // Путь к плееру: рядом с редактором (переменная окружения RCCFRG_PLAYER — важнее).
    [[nodiscard]] static std::string playerPath();

    // Запустить игру; уже идущая останавливается. false — не удалось (причина — в консоли).
    bool start(const PlaytestStart& start);
    void stop();
    [[nodiscard]] bool running() const noexcept { return m_process != nullptr; }

    // Каждый кадр: прочитать вывод, заметить завершение.
    void poll();

private:
    void readOutput();

    Console& m_console;
    SDL_Process* m_process = nullptr;
    std::string m_pending; // начало строки без перевода строки
};

} // namespace rccfrg::editor
