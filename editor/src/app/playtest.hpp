#pragma once

// Плейтест (решение 6 плана M5): редактор сохраняет проект и запускает плеер отдельным процессом —
// падение игры не роняет редактор. Вывод плеера построчно идёт в консоль редактора, сводки профайлера
// ("##profile", раз в секунду) — в историю для панели «Профайлер» (решение 1 плана M6e). Через ввод
// процесса редактор шлёт команду горячей перезагрузки (решение 4 плана M6e).

#include <rccfrg/editor/profile_log.hpp>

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

    // Горячая перезагрузка: команда "reload" с сохранёнными файлами (пусто — данные целиком). false — игра
    // не идёт или ввод процесса закрыт.
    bool sendReload(const std::vector<std::string>& files);
    // Запись ввода с этого места (M16c): команда "record" с файлом записи. false — игра не идёт или ввод закрыт.
    bool sendRecord(const std::string& file);

    // Сводки профайлера запущенной (или последней) игры; пауза — новые не добавляются.
    [[nodiscard]] ProfileHistory& profile() noexcept { return m_profile; }
    void setProfilePaused(bool paused) noexcept { m_profilePaused = paused; }
    [[nodiscard]] bool profilePaused() const noexcept { return m_profilePaused; }
    // Строка вывода плеера: сводка профайлера — в историю, остальное — в консоль.
    void addLine(const std::string& line);

private:
    void readOutput();
    // Строка команды — во ввод процесса. false — игра не идёт или ввод закрыт (причина — в консоли).
    bool sendLine(const std::string& line);

    Console& m_console;
    SDL_Process* m_process = nullptr;
    std::string m_pending; // начало строки без перевода строки
    ProfileHistory m_profile;
    bool m_profilePaused = false;
};

} // namespace rccfrg::editor
