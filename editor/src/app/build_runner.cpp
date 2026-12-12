#include "build_runner.hpp"

#include "console.hpp"

#include <rccfrg/core/message.hpp>
#include <rccfrg/editor/terms.hpp>

#include <SDL3/SDL.h>

namespace rccfrg::editor {

BuildLineKind buildLineKind(std::string_view line) {
    const std::string error = core::msg("build.error", "Ошибка: {0}", "");
    const std::string warning = core::msg("build.warning", "Предупреждение: {0}", "");
    if (line.starts_with(error) || line.starts_with("Ошибка") || line.starts_with("ERROR")) {
        return BuildLineKind::Error;
    }
    if (line.starts_with(warning) || line.starts_with("Предупреждение") || line.starts_with("WARNING")) {
        return BuildLineKind::Warning;
    }
    return BuildLineKind::Info;
}

BuildRunner::~BuildRunner() {
    stop();
}

std::string BuildRunner::toolPath() {
    const char* base = SDL_GetBasePath();
#ifdef _WIN32
    const char* name = "rccfrg-build.exe";
#else
    const char* name = "rccfrg-build";
#endif
    return std::string(base != nullptr ? base : "") + name;
}

void BuildRunner::clear() {
    m_lines.clear();
    m_pending.clear();
    m_finished = false;
    m_exitCode = 0;
}

bool BuildRunner::start(const std::vector<std::string>& args,
                        const std::vector<std::pair<std::string, std::string>>& env) {
    stop();
    clear();
    std::vector<const char*> argv;
    argv.reserve(args.size());
    for (const std::string& arg : args) {
        argv.push_back(arg.c_str());
    }
    argv.push_back(nullptr);
    const SDL_PropertiesID props = SDL_CreateProperties();
    SDL_SetPointerProperty(props, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, static_cast<void*>(argv.data()));
    SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDIN_NUMBER, SDL_PROCESS_STDIO_NULL);
    SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDOUT_NUMBER, SDL_PROCESS_STDIO_APP);
    SDL_SetBooleanProperty(props, SDL_PROP_PROCESS_CREATE_STDERR_TO_STDOUT_BOOLEAN, true);
    SDL_Environment* environment = SDL_CreateEnvironment(true);
    for (const auto& [name, value] : env) {
        SDL_SetEnvironmentVariable(environment, name.c_str(), value.c_str(), true);
    }
    SDL_SetPointerProperty(props, SDL_PROP_PROCESS_CREATE_ENVIRONMENT_POINTER, environment);
    m_process = SDL_CreateProcessWithProperties(props);
    SDL_DestroyProperties(props);
    SDL_DestroyEnvironment(environment);
    if (m_process == nullptr) {
        addLine(core::msg("build.error", "Ошибка: {0}", trf("build.runFailed", args.front(), SDL_GetError())));
        m_finished = true;
        m_exitCode = -1;
        return false;
    }
    std::string commandLine;
    for (const std::string& arg : args) {
        commandLine += (commandLine.empty() ? "" : " ") + arg;
    }
    m_console.add(ConsoleLevel::Info, trf("build.consoleStart", commandLine));
    return true;
}

void BuildRunner::addLine(std::string line) {
    if (!line.empty() && line.back() == '\r') {
        line.pop_back();
    }
    // Строки лога движка ("[game] …") — только в консоль: в окне сборки — ход сборки.
    const bool engineLog = line.starts_with("[") && line.find("] ") != std::string::npos &&
                           !(line.size() > 1 && line[1] >= '0' && line[1] <= '9');
    const BuildLineKind kind = buildLineKind(line);
    const ConsoleLevel level = kind == BuildLineKind::Error     ? ConsoleLevel::Error
                               : kind == BuildLineKind::Warning ? ConsoleLevel::Warning
                                                                : ConsoleLevel::Info;
    m_console.add(level, line);
    if (!engineLog && !line.starts_with("WARNING:") && !line.starts_with("INFO:")) {
        m_lines.push_back(std::move(line));
    }
}

void BuildRunner::readOutput() {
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
        m_pending.erase(0, newline + 1);
        addLine(std::move(line));
    }
}

void BuildRunner::poll() {
    if (m_process == nullptr) {
        return;
    }
    readOutput();
    int exitCode = 0;
    if (SDL_WaitProcess(m_process, false, &exitCode)) {
        readOutput();
        if (!m_pending.empty()) {
            addLine(std::move(m_pending));
            m_pending.clear();
        }
        SDL_DestroyProcess(m_process);
        m_process = nullptr;
        m_finished = true;
        m_exitCode = exitCode;
    }
}

void BuildRunner::stop() {
    if (m_process == nullptr) {
        return;
    }
    SDL_KillProcess(m_process, false);
    int exitCode = 0;
    SDL_WaitProcess(m_process, true, &exitCode);
    SDL_DestroyProcess(m_process);
    m_process = nullptr;
    m_finished = true;
    m_exitCode = -1;
    addLine(tr("build.stopped"));
}

} // namespace rccfrg::editor
