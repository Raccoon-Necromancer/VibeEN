#include "console.hpp"

#include "terms.hpp"

#include <SDL3/SDL_log.h>
#include <imgui.h>

namespace rccfrg::editor {

namespace {

Console* g_console = nullptr;
SDL_LogOutputFunction g_defaultOutput = nullptr;
void* g_defaultUserdata = nullptr;

void SDLCALL logOutput(void* userdata, int category, SDL_LogPriority priority, const char* message) {
    if (g_defaultOutput != nullptr) {
        g_defaultOutput(g_defaultUserdata, category, priority, message);
    }
    auto* console = static_cast<Console*>(userdata);
    const ConsoleLevel level = priority >= SDL_LOG_PRIORITY_ERROR  ? ConsoleLevel::Error
                               : priority >= SDL_LOG_PRIORITY_WARN ? ConsoleLevel::Warning
                                                                   : ConsoleLevel::Info;
    console->add(level, message);
}

ImVec4 levelColor(ConsoleLevel level) {
    switch (level) {
    case ConsoleLevel::Warning:
        return {1.0f, 0.8f, 0.35f, 1.0f};
    case ConsoleLevel::Error:
        return {1.0f, 0.45f, 0.4f, 1.0f};
    case ConsoleLevel::Info:
        break;
    }
    return ImGui::GetStyleColorVec4(ImGuiCol_Text);
}

} // namespace

void Console::captureLog() {
    SDL_GetLogOutputFunction(&g_defaultOutput, &g_defaultUserdata);
    g_console = this;
    SDL_SetLogOutputFunction(logOutput, this);
}

void Console::releaseLog() {
    if (g_console == this) {
        SDL_SetLogOutputFunction(g_defaultOutput, g_defaultUserdata);
        g_console = nullptr;
    }
}

void Console::add(ConsoleLevel level, std::string text) {
    while (!text.empty() && (text.back() == '\n' || text.back() == '\r')) {
        text.pop_back();
    }
    const std::lock_guard lock(m_mutex);
    if (m_lines.size() >= kMaxLines) {
        m_lines.erase(m_lines.begin(), m_lines.begin() + static_cast<std::ptrdiff_t>(kMaxLines / 10));
    }
    m_lines.push_back({level, std::move(text)});
    m_scrollToBottom = true;
}

void Console::addPlayerLine(const std::string& line) {
    ConsoleLevel level = ConsoleLevel::Info;
    if (line.starts_with("ERROR:") || line.find("] ERROR") != std::string::npos) {
        level = ConsoleLevel::Error;
    } else if (line.starts_with("WARNING:")) {
        level = ConsoleLevel::Warning;
    }
    add(level, "» " + line);
}

void Console::clear() {
    const std::lock_guard lock(m_mutex);
    m_lines.clear();
}

std::size_t Console::errorCount() const {
    const std::lock_guard lock(m_mutex);
    std::size_t count = 0;
    for (const ConsoleLine& line : m_lines) {
        count += line.level == ConsoleLevel::Error ? 1 : 0;
    }
    return count;
}

void Console::draw(const char* title, bool* open) {
    if (!ImGui::Begin(title, open)) {
        ImGui::End();
        return;
    }
    if (ImGui::Button(tr("console.clear"))) {
        clear();
    }
    ImGui::SameLine();
    ImGui::Checkbox(tr("console.showInfo"), &m_showInfo);
    ImGui::Separator();
    ImGui::BeginChild("lines", ImVec2(0, 0), ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar);
    {
        const std::lock_guard lock(m_mutex);
        for (const ConsoleLine& line : m_lines) {
            if (!m_showInfo && line.level == ConsoleLevel::Info) {
                continue;
            }
            ImGui::PushStyleColor(ImGuiCol_Text, levelColor(line.level));
            ImGui::TextUnformatted(line.text.c_str());
            ImGui::PopStyleColor();
        }
        if (m_scrollToBottom && ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 40.0f) {
            ImGui::SetScrollHereY(1.0f);
        }
        m_scrollToBottom = false;
    }
    ImGui::EndChild();
    ImGui::End();
}

} // namespace rccfrg::editor
