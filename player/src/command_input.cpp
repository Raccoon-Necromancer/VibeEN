#include "command_input.hpp"

#include <rccfrg/core/log.hpp>

#include <cstdio>
#include <thread>
#include <utility>

namespace rccfrg::player {

std::optional<PlayerCommand> parsePlayerCommand(std::string_view line) {
    while (!line.empty() && (line.back() == '\n' || line.back() == '\r')) {
        line.remove_suffix(1);
    }
    if (line.empty()) {
        return std::nullopt;
    }
    std::vector<std::string> parts;
    while (true) {
        const std::size_t tab = line.find('\t');
        parts.emplace_back(line.substr(0, tab));
        if (tab == std::string_view::npos) {
            break;
        }
        line.remove_prefix(tab + 1);
    }
    if (parts.front() == "reload") {
        PlayerCommand command;
        command.kind = PlayerCommand::Kind::Reload;
        for (std::size_t i = 1; i < parts.size(); ++i) {
            if (!parts[i].empty()) {
                command.files.push_back(parts[i]);
            }
        }
        return command;
    }
    RCCFRG_LOG_WARN("player", "Неизвестная команда редактора: «%s»", parts.front().c_str());
    return std::nullopt;
}

CommandInput::CommandInput() : m_shared(std::make_shared<Shared>()) {
    std::thread([shared = m_shared] {
        std::string line;
        char buffer[4096];
        while (std::fgets(buffer, sizeof(buffer), stdin) != nullptr) {
            line += buffer;
            if (!line.empty() && line.back() == '\n') {
                const std::lock_guard lock(shared->mutex);
                shared->lines.push_back(std::move(line));
                line.clear();
            }
        }
        if (!line.empty()) {
            const std::lock_guard lock(shared->mutex);
            shared->lines.push_back(std::move(line));
        }
    }).detach();
    RCCFRG_LOG_INFO("player", "Команды редактора — через ввод процесса");
}

CommandInput::~CommandInput() = default;

std::vector<std::string> CommandInput::take() {
    const std::lock_guard lock(m_shared->mutex);
    return std::exchange(m_shared->lines, {});
}

} // namespace rccfrg::player
