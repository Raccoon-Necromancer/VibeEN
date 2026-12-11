#include "playtest.hpp"

#include "console.hpp"

#include <rccfrg/core/file.hpp>
#include <rccfrg/editor/terms.hpp>

#include <SDL3/SDL.h>

namespace rccfrg::editor {

Playtest::~Playtest() {
    stop();
}

std::string Playtest::playerPath() {
    if (const char* env = SDL_getenv("RCCFRG_PLAYER"); env != nullptr && *env != '\0') {
        return env;
    }
    const char* base = SDL_GetBasePath();
#ifdef _WIN32
    const char* name = "rccfrg-player.exe";
#else
    const char* name = "rccfrg-player";
#endif
    return std::string(base != nullptr ? base : "") + name;
}

bool Playtest::start(const PlaytestStart& start) {
    stop();
    const std::string player = playerPath();
    if (!core::fileExists(player)) {
        m_console.add(ConsoleLevel::Error, trf("playtest.noPlayer", player));
        return false;
    }
    // Сводки профайлера и команды редактора через ввод процесса (решения 1 и 4 плана M6e).
    std::vector<std::string> args{player, "--project", start.projectFile, "--profile", "--stdin-commands"};
    if (!start.mapId.empty()) {
        args.insert(args.end(), {"--start-map", start.mapId});
    }
    if (start.cell) {
        args.insert(args.end(),
                    {"--start-pos", std::to_string(start.cell->first) + "," + std::to_string(start.cell->second)});
    }
    args.insert(args.end(), start.extraArgs.begin(), start.extraArgs.end());
    std::vector<const char*> argv;
    std::string commandLine;
    for (const std::string& arg : args) {
        argv.push_back(arg.c_str());
        commandLine += (commandLine.empty() ? "" : " ") + arg;
    }
    argv.push_back(nullptr);

    const SDL_PropertiesID props = SDL_CreateProperties();
    SDL_SetPointerProperty(props, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, static_cast<void*>(argv.data()));
    SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDIN_NUMBER, SDL_PROCESS_STDIO_APP);
    SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDOUT_NUMBER, SDL_PROCESS_STDIO_APP);
    SDL_SetBooleanProperty(props, SDL_PROP_PROCESS_CREATE_STDERR_TO_STDOUT_BOOLEAN, true);
    m_process = SDL_CreateProcessWithProperties(props);
    SDL_DestroyProperties(props);
    if (m_process == nullptr) {
        m_console.add(ConsoleLevel::Error, trf("playtest.failed", SDL_GetError()));
        return false;
    }
    m_console.add(ConsoleLevel::Info, trf("playtest.started", commandLine));
    m_profile.clear();
    return true;
}

void Playtest::addLine(const std::string& line) {
    if (isProfileLine(line)) {
        if (!m_profilePaused) {
            if (std::optional<core::ProfileSummary> summary = parseProfileLine(line)) {
                m_profile.add(std::move(*summary));
            }
        }
        return;
    }
    m_console.addPlayerLine(line);
}

bool Playtest::sendLine(const std::string& line) {
    if (m_process == nullptr) {
        return false;
    }
    SDL_IOStream* input = SDL_GetProcessInput(m_process);
    if (input == nullptr) {
        return false;
    }
    if (SDL_WriteIO(input, line.data(), line.size()) != line.size() || !SDL_FlushIO(input)) {
        m_console.add(ConsoleLevel::Warning, trf("playtest.reloadFailed", SDL_GetError()));
        return false;
    }
    return true;
}

bool Playtest::sendReload(const std::vector<std::string>& files) {
    std::string line = "reload";
    for (const std::string& file : files) {
        line += "\t" + file;
    }
    if (!sendLine(line + "\n")) {
        return false;
    }
    m_console.add(ConsoleLevel::Info, trf("playtest.reloadSent", std::to_string(files.size())));
    return true;
}

bool Playtest::sendRecord(const std::string& file) {
    if (!sendLine("record\t" + file + "\n")) {
        return false;
    }
    m_console.add(ConsoleLevel::Info, trf("playtest.recordSent", file));
    return true;
}

void Playtest::readOutput() {
    SDL_IOStream* output = SDL_GetProcessOutput(m_process);
    if (output == nullptr) {
        return;
    }
    char buffer[4096];
    for (;;) {
        const std::size_t read = SDL_ReadIO(output, buffer, sizeof(buffer));
        if (read == 0) {
            break;
        }
        m_pending.append(buffer, read);
    }
    for (std::size_t newline = m_pending.find('\n'); newline != std::string::npos; newline = m_pending.find('\n')) {
        std::string line = m_pending.substr(0, newline);
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        m_pending.erase(0, newline + 1);
        addLine(line);
    }
}

void Playtest::poll() {
    if (m_process == nullptr) {
        return;
    }
    readOutput();
    int exitCode = 0;
    if (SDL_WaitProcess(m_process, false, &exitCode)) {
        readOutput();
        if (!m_pending.empty()) {
            addLine(m_pending);
            m_pending.clear();
        }
        m_console.add(exitCode == 0 ? ConsoleLevel::Info : ConsoleLevel::Error,
                      trf("playtest.finished", std::to_string(exitCode)));
        SDL_DestroyProcess(m_process);
        m_process = nullptr;
    }
}

void Playtest::stop() {
    if (m_process == nullptr) {
        return;
    }
    SDL_KillProcess(m_process, false);
    int exitCode = 0;
    // Мягкое завершение (SIGTERM — событие выхода у плеера) — до 2 с, вывод читается, чтобы плеер не
    // встал на полном канале; не вышел (завис GPU, загрузка) — принудительно. Раньше редактор ждал без
    // срока и зависал вместе с плеером — на «Стоп», F5, закрытии проекта и выходе.
    const std::uint64_t deadline = SDL_GetTicks() + 2000;
    while (!SDL_WaitProcess(m_process, false, &exitCode)) {
        readOutput();
        if (SDL_GetTicks() >= deadline) {
            SDL_KillProcess(m_process, true);
            SDL_WaitProcess(m_process, true, &exitCode);
            break;
        }
        SDL_Delay(10);
    }
    readOutput();
    SDL_DestroyProcess(m_process);
    m_process = nullptr;
    m_pending.clear();
    m_console.add(ConsoleLevel::Info, tr("playtest.stopped"));
}

} // namespace rccfrg::editor
