#include "command_input.hpp"

#include <rccfrg/core/file.hpp>
#include <rccfrg/core/log.hpp>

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
    if (parts.front() == "record" && parts.size() == 2 && !parts[1].empty()) {
        PlayerCommand command;
        command.kind = PlayerCommand::Kind::Record;
        command.files.push_back(parts[1]);
        return command;
    }
    RCCFRG_LOG_WARN("player", "Неизвестная команда редактора: «%s»", parts.front().c_str());
    return std::nullopt;
}

CommandInput::CommandInput() : m_shared(std::make_shared<Shared>()) {
    std::thread([shared = m_shared] {
        std::string pending;
        char buffer[4096];
        // Чтение без stdio (core::readStandardInput): иначе выход из плеера ждал бы этот поток.
        for (std::size_t read = core::readStandardInput(buffer, sizeof(buffer)); read > 0;
             read = core::readStandardInput(buffer, sizeof(buffer))) {
            pending.append(buffer, read);
            for (std::size_t newline = pending.find('\n'); newline != std::string::npos; newline = pending.find('\n')) {
                const std::lock_guard lock(shared->mutex);
                shared->lines.push_back(pending.substr(0, newline + 1));
                pending.erase(0, newline + 1);
            }
        }
        if (!pending.empty()) {
            const std::lock_guard lock(shared->mutex);
            shared->lines.push_back(std::move(pending));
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
