// Панель «Профайлер» (решение 1 плана M6e): сводки профайлера плейтеста ("##profile" раз в секунду) —
// график кадров за последние 30 с по фазам (столбик — секунда: среднее время кадра по фазам, засечка —
// самый долгий кадр), счётчики последней секунды, таблица самых медленных событий и обработчиков
// плагинов с «Открыть» (событие — в панели «Событие», плагин — в «Плагинах»); «Пауза», «Сбросить».

#include "editor_app.hpp"

#include <rccfrg/editor/terms.hpp>

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace rccfrg::editor {

namespace {

ImU32 phaseColor(std::uint32_t rgb, int alpha = 255) {
    return IM_COL32(static_cast<int>(rgb >> 16), static_cast<int>((rgb >> 8) & 0xff), static_cast<int>(rgb & 0xff),
                    alpha);
}

std::string ms(double value) {
    char text[32];
    std::snprintf(text, sizeof(text), "%.2f", value);
    return text;
}

// Подпись фазы кадра — термин "profiler.phase.<ключ фазы>" (в плеере — русская подпись движка).
std::string phaseLabel(std::size_t phase) {
    const std::string key =
        "profiler.phase." + std::string(core::profilePhaseKey(static_cast<core::ProfilePhase>(phase)));
    return tr(key.c_str());
}

std::string megabytes(std::uint64_t bytes) {
    char text[32];
    std::snprintf(text, sizeof(text), "%.1f", static_cast<double>(bytes) / (1024.0 * 1024.0));
    return text;
}

} // namespace

void EditorApp::drawProfilerPanel() {
    if (m_focusProfiler > 0) {
        --m_focusProfiler;
        if (ImGui::FindWindowByName("###profiler") != nullptr) {
            ImGui::SetWindowFocus("###profiler");
        } else {
            ImGui::SetNextWindowFocus();
        }
    }
    if (!ImGui::Begin(windowTitle("panel.profiler", "profiler").c_str(), &m_showProfiler)) {
        ImGui::End();
        return;
    }
    ProfileHistory& history = m_playtest.profile();
    const bool paused = m_playtest.profilePaused();
    if (ImGui::Button(tr(paused ? "profiler.resume" : "profiler.pause"))) {
        m_playtest.setProfilePaused(!paused);
    }
    ImGui::SameLine();
    if (ImGui::Button(tr("profiler.reset"))) {
        history.clear();
    }
    ImGui::SameLine();
    if (history.empty()) {
        ImGui::TextDisabled("%s", tr(m_playtest.running() ? "profiler.waiting" : "profiler.noData"));
        ImGui::End();
        return;
    }
    const core::ProfileSummary& last = history.seconds().back();
    const std::string gpu =
        last.counters.gpuMs >= 0.0 ? trf("profiler.gpu", ms(last.counters.gpuMs)) : tr("profiler.noGpu");
    ImGui::Text("%s",
                trf("profiler.summary", std::to_string(last.frames), ms(last.avgFrameMs), ms(last.maxFrameMs)).c_str());
    ImGui::SameLine();
    ImGui::TextDisabled("· %s%s", gpu.c_str(), paused ? tr("profiler.pausedMark") : "");

    // Широкая панель (внизу, рядом с «Консолью») — две колонки: график и счётчики слева, медленное справа.
    const bool columns = ImGui::GetContentRegionAvail().x > ImGui::GetFontSize() * 45.0f;
    if (columns) {
        ImGui::BeginChild("left", ImVec2(ImGui::GetContentRegionAvail().x * 0.55f, 0.0f));
    }

    // --- график: столбик — секунда (среднее время кадра по фазам), засечка — самый долгий кадр секунды
    const auto& seconds = history.seconds();
    double top = 1000.0 / 30.0;
    for (const core::ProfileSummary& second : seconds) {
        top = std::max(top, std::min(second.maxFrameMs, 200.0));
    }
    top = std::ceil(top / 10.0) * 10.0;
    const float height = ImGui::GetFontSize() * 6.0f;
    const float labels = ImGui::CalcTextSize(trf("profiler.msValue", "200").c_str()).x + 6.0f;
    const float width = std::max(ImGui::GetFontSize() * 10.0f, ImGui::GetContentRegionAvail().x - labels);
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const ImVec2 graph(origin.x + labels, origin.y);
    ImGui::InvisibleButton("graph", ImVec2(width + labels, height));
    const bool hovered = ImGui::IsItemHovered();
    ImDrawList& draw = *ImGui::GetWindowDrawList();
    draw.AddRectFilled(graph, ImVec2(graph.x + width, graph.y + height), IM_COL32(20, 22, 26, 255));
    const auto yOf = [&](double value) { return graph.y + height - static_cast<float>(value / top) * height; };
    for (const double line : {1000.0 / 60.0, 1000.0 / 30.0}) {
        if (line <= top) {
            draw.AddLine(ImVec2(graph.x, yOf(line)), ImVec2(graph.x + width, yOf(line)), IM_COL32(255, 255, 255, 70));
            const std::string label = trf("profiler.msValue", ms(line).substr(0, ms(line).find('.') + 2));
            draw.AddText(ImVec2(origin.x, yOf(line) - ImGui::GetFontSize() / 2.0f),
                         ImGui::GetColorU32(ImGuiCol_TextDisabled), label.c_str());
        }
    }
    const float bar = width / static_cast<float>(ProfileHistory::kSeconds);
    const float start = graph.x + width - bar * static_cast<float>(seconds.size()); // новые секунды — справа
    int hoveredIndex = -1;
    for (std::size_t i = 0; i < seconds.size(); ++i) {
        const core::ProfileSummary& second = seconds[i];
        const float left = start + bar * static_cast<float>(i) + 1.0f;
        const float right = start + bar * static_cast<float>(i + 1) - 1.0f;
        double base = 0.0;
        const auto stack = [&](double value, ImU32 color) {
            if (value <= 0.0) {
                return;
            }
            const double next = std::min(top, base + value);
            draw.AddRectFilled(ImVec2(left, yOf(next)), ImVec2(right, yOf(base)), color);
            base = next;
        };
        for (std::size_t phase = 0; phase < core::kProfilePhaseCount; ++phase) {
            stack(second.phaseMs[phase], phaseColor(core::profilePhaseColor(static_cast<core::ProfilePhase>(phase))));
        }
        stack(second.otherMs, phaseColor(core::kProfileOtherColor));
        const float peak = yOf(std::min(top, second.maxFrameMs));
        draw.AddLine(ImVec2(left, peak), ImVec2(right, peak),
                     second.maxFrameMs > 1000.0 / 30.0 ? IM_COL32(255, 90, 80, 255) : IM_COL32(255, 255, 255, 200),
                     2.0f);
        if (hovered && ImGui::GetIO().MousePos.x >= left - 1.0f && ImGui::GetIO().MousePos.x <= right + 1.0f) {
            hoveredIndex = static_cast<int>(i);
            draw.AddRect(ImVec2(left - 1.0f, graph.y), ImVec2(right + 1.0f, graph.y + height),
                         IM_COL32(255, 255, 255, 120));
        }
    }
    if (hoveredIndex >= 0) {
        const core::ProfileSummary& second = seconds[static_cast<std::size_t>(hoveredIndex)];
        ImGui::BeginTooltip();
        ImGui::Text("%s", trf("profiler.secondAt", ms(second.time).substr(0, ms(second.time).find('.'))).c_str());
        ImGui::Text("%s",
                    trf("profiler.summary", std::to_string(second.frames), ms(second.avgFrameMs), ms(second.maxFrameMs))
                        .c_str());
        for (std::size_t phase = 0; phase < core::kProfilePhaseCount; ++phase) {
            ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(
                                   phaseColor(core::profilePhaseColor(static_cast<core::ProfilePhase>(phase)))),
                               "■");
            ImGui::SameLine();
            ImGui::Text("%s %s", phaseLabel(phase).c_str(), ms(second.phaseMs[phase]).c_str());
        }
        ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(phaseColor(core::kProfileOtherColor)), "■");
        ImGui::SameLine();
        ImGui::Text("%s %s", tr("profiler.other"), ms(second.otherMs).c_str());
        ImGui::EndTooltip();
    }
    // Подписи фаз (переносятся по ширине).
    for (std::size_t phase = 0; phase <= core::kProfilePhaseCount; ++phase) {
        const bool other = phase == core::kProfilePhaseCount;
        const std::uint32_t rgb =
            other ? core::kProfileOtherColor : core::profilePhaseColor(static_cast<core::ProfilePhase>(phase));
        if (phase > 0) {
            const std::string next =
                other ? std::string(tr("profiler.other")) + " 00.00" : phaseLabel(phase) + " 00.00";
            if (ImGui::GetItemRectMax().x + ImGui::CalcTextSize(next.c_str()).x + ImGui::GetFontSize() * 2.0f <
                ImGui::GetWindowPos().x + ImGui::GetWindowWidth() - ImGui::GetStyle().WindowPadding.x) {
                ImGui::SameLine();
            }
        }
        ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(phaseColor(rgb)), "■");
        ImGui::SameLine(0.0f, 3.0f);
        const std::string label =
            other ? std::string(tr("profiler.other")) : phaseLabel(phase) + " " + ms(last.phaseMs[phase]);
        ImGui::TextUnformatted(other ? (label + " " + ms(last.otherMs)).c_str() : label.c_str());
    }
    ImGui::TextDisabled("%s", tr("profiler.msHint"));

    // --- счётчики последней секунды
    const core::FrameCounters& c = last.counters;
    ImGui::TextUnformatted(
        trf("profiler.counters", std::to_string(c.drawCalls), std::to_string(c.vertices), std::to_string(c.textures))
            .c_str());
    ImGui::TextUnformatted(
        trf("profiler.memory", megabytes(c.textureBytes), megabytes(c.bufferBytes), std::to_string(c.entities))
            .c_str());
    if (columns) {
        ImGui::EndChild();
        ImGui::SameLine();
        ImGui::BeginChild("right", ImVec2(0.0f, 0.0f));
    }

    // --- медленное за хранимые секунды
    const std::vector<core::ProfileSlow> slowest = history.slowest();
    ImGui::SeparatorText(trf("profiler.slowTitle", std::to_string(seconds.size())).c_str());
    if (slowest.empty()) {
        ImGui::TextDisabled("%s", tr("profiler.noSlow"));
    }
    if (!slowest.empty() && ImGui::BeginTable("slow", 5,
                                              ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV |
                                                  ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp)) {
        ImGui::TableSetupColumn(tr("profiler.colWhat"), ImGuiTableColumnFlags_WidthStretch, 4.0f);
        ImGui::TableSetupColumn(tr("profiler.colTotal"), ImGuiTableColumnFlags_WidthStretch, 1.0f);
        ImGui::TableSetupColumn(tr("profiler.colMax"), ImGuiTableColumnFlags_WidthStretch, 1.0f);
        ImGui::TableSetupColumn(tr("profiler.colCalls"), ImGuiTableColumnFlags_WidthStretch, 0.8f);
        ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed,
                                ImGui::CalcTextSize(tr("profiler.open")).x + 16.0f);
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableHeadersRow();
        for (std::size_t i = 0; i < slowest.size(); ++i) {
            const core::ProfileSlow& slow = slowest[i];
            const core::ProfileSource& s = slow.source;
            std::string what;
            switch (s.kind) {
            case core::ProfileSource::Kind::MapEvent:
                what =
                    trf("profiler.mapEvent", mapDisplayName(s.map), std::to_string(s.id), std::to_string(s.page + 1));
                break;
            case core::ProfileSource::Kind::CommonEvent: {
                const auto it = m_project->game().commonEvents.find(s.id);
                what = trf("profiler.commonEvent", std::to_string(s.id),
                           it != m_project->game().commonEvents.end() ? it->second.name : std::string());
                break;
            }
            case core::ProfileSource::Kind::TroopEvent:
                what = trf("profiler.troopEvent", std::to_string(s.id), std::to_string(s.page + 1));
                break;
            case core::ProfileSource::Kind::Plugin:
                what = trf("profiler.plugin", s.plugin, s.what);
                break;
            }
            ImGui::PushID(static_cast<int>(i));
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(what.c_str());
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(ms(slow.totalMs).c_str());
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(ms(slow.maxMs).c_str());
            ImGui::TableNextColumn();
            ImGui::Text("%d", slow.calls);
            ImGui::TableNextColumn();
            const bool canOpen = s.kind != core::ProfileSource::Kind::Plugin || s.plugin != "script";
            ImGui::BeginDisabled(!canOpen);
            if (ImGui::SmallButton(tr("profiler.open"))) {
                switch (s.kind) {
                case core::ProfileSource::Kind::MapEvent:
                    selectMap(s.map);
                    m_event = {EventTarget::Kind::Map, s.map, s.id, std::max(0, s.page)};
                    m_selectedEvent = s.id;
                    m_layer = kEventsLayer;
                    m_showEvent = true;
                    m_focusEvent = 3;
                    m_selectPage = true;
                    break;
                case core::ProfileSource::Kind::CommonEvent:
                    m_commonSelected = s.id;
                    m_event = {EventTarget::Kind::Common, {}, s.id, 0};
                    m_commandSelection = {};
                    m_showEvent = true;
                    m_focusEvent = 3;
                    break;
                case core::ProfileSource::Kind::TroopEvent:
                    openTroopEvents(s.id, std::max(0, s.page));
                    break;
                case core::ProfileSource::Kind::Plugin:
                    m_showPlugins = true;
                    m_focusPlugins = 3;
                    m_pluginSelected = s.plugin;
                    break;
                }
            }
            ImGui::EndDisabled();
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    if (columns) {
        ImGui::EndChild();
    }
    ImGui::End();
}

void EditorApp::reloadPlaytest() {
    if (!m_project || !m_playtest.running()) {
        return;
    }
    // Несохранённое — сначала на диск (плеер читает файлы проекта).
    const std::vector<std::string> files = m_project->dirtyFiles();
    if (!files.empty()) {
        std::string error;
        if (!m_project->save(error)) {
            showError(trf("error.save", error));
            return;
        }
        m_assets.refreshResources = true;
    }
    m_playtest.sendReload(files);
}

} // namespace rccfrg::editor
