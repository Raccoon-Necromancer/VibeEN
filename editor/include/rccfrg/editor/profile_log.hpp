#pragma once

// Сводки профайлера плейтеста (решение 1 плана M6e): плеер раз в секунду пишет в вывод строку
// "##profile {…}" (core::profileSummaryJson), редактор разбирает её для панели «Профайлер».

#include <rccfrg/core/profiler.hpp>

#include <cstddef>
#include <deque>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace rccfrg::editor {

inline constexpr std::string_view kProfileMarker = "##profile ";

// Строка вывода — сводка профайлера (где бы ни стоял маркер: перед ним — префикс лога SDL и канал).
[[nodiscard]] bool isProfileLine(std::string_view line) noexcept;
// Разобрать сводку из строки с маркером; nullopt — не сводка или JSON с ошибкой.
[[nodiscard]] std::optional<core::ProfileSummary> parseProfileLine(std::string_view line);

// Сводки последних секунд (панель «Профайлер» — график за 30 с).
class ProfileHistory {
public:
    static constexpr std::size_t kSeconds = 30;

    // Список ресурсов из сводки (он приходит, только когда изменился) запоминается до следующего.
    void add(core::ProfileSummary summary);
    void clear() {
        m_seconds.clear();
        m_resources.clear();
    }
    [[nodiscard]] const std::deque<core::ProfileSummary>& seconds() const noexcept { return m_seconds; }
    [[nodiscard]] bool empty() const noexcept { return m_seconds.empty(); }

    // Медленное за все хранимые секунды: время сложено, самый долгий вызов — наибольший, по убыванию времени.
    [[nodiscard]] std::vector<core::ProfileSlow> slowest() const;
    // Последний присланный список ресурсов плейтеста (M12c): по типу, затем по пути.
    [[nodiscard]] const std::vector<core::ResourceInfo>& resources() const noexcept { return m_resources; }

private:
    std::deque<core::ProfileSummary> m_seconds;
    std::vector<core::ResourceInfo> m_resources;
};

} // namespace rccfrg::editor
