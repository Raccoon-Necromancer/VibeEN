#pragma once

// Консоль редактора: лог самого редактора (перехват вывода SDL) и вывод плеера при плейтесте.

#include <mutex>
#include <string>
#include <vector>

namespace rccfrg::editor {

enum class ConsoleLevel { Info, Warning, Error };

struct ConsoleLine {
    ConsoleLevel level = ConsoleLevel::Info;
    std::string text;
};

class Console {
public:
    static constexpr std::size_t kMaxLines = 5000;

    // Перехватить лог SDL (и продолжать писать в стандартный вывод). Один экземпляр на программу.
    void captureLog();
    void releaseLog();

    void add(ConsoleLevel level, std::string text);
    // Строка вывода плеера: уровень — по префиксу "WARNING:" / "ERROR:".
    void addPlayerLine(const std::string& line);
    void clear();

    // Окно консоли (ImGui).
    void draw(const char* title, bool* open);

    [[nodiscard]] std::size_t errorCount() const;

private:
    mutable std::mutex m_mutex; // лог SDL может прийти из другого потока
    std::vector<ConsoleLine> m_lines;
    bool m_scrollToBottom = false;
    bool m_showInfo = true;
};

} // namespace rccfrg::editor
