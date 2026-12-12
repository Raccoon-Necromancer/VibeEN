// Панель «Профайлер» (решение 1 плана M6e): сводки профайлера плейтеста ("##profile" раз в секунду) —
// график кадров за последние 30 с по фазам (столбик — секунда: среднее время кадра по фазам, засечка —
// самый долгий кадр), счётчики последней секунды, таблица самых медленных событий и обработчиков
// плагинов с «Открыть» (событие — в панели «Событие», плагин — в «Плагинах»); «Пауза», «Сбросить».
// С M12c — реестр ресурсов плеера: строка, как «Ресурсы» на F3, и список ресурсов с числом ссылок. С M12d — память
// (выделения за кадр, кадровая арена, пулы) и задачи с загрузкой рабочих потоков — как строки «Память» и «Задачи» на
// F3.

#include "editor_app.hpp"

#include <rccfrg/editor/terms.hpp>
#include <rccfrg/gameplay/resource_cache.hpp>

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

std::string kilobytes(std::uint64_t bytes) {
    if (bytes == 0) {
        return "—";
    }
    char text[32];
    std::snprintf(text, sizeof(text), "%.0f", std::max(1.0, static_cast<double>(bytes) / 1024.0));
    return text;
}

} // namespace

void EditorApp::drawProfilerPanel() {
    focusWindowFrames(m_focusProfiler, "###profiler");
    if (!ImGui::Begin(windowTitle("panel.profiler", "profiler").c_str(), &m_showProfiler)) {
        ImGui::End();
        return;
    }
    if (!m_project) { // данные профайлера — о запуске игры проекта
        ImGui::TextDisabled("%s", tr("welcome.subtitle"));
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
    std::string gpu = last.counters.gpuMs >= 0.0 ? trf("profiler.gpu", ms(last.counters.gpuMs)) : tr("profiler.noGpu");
    if (last.counters.lightingGpuMs >= 0.0) {
        gpu += trf("profiler.lightingGpu", ms(last.counters.lightingGpuMs)); // освещение карты (M13d)
    }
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
    // Реестр ресурсов плеера (M12c) — те же числа, что в строке «Ресурсы» на F3.
    if (last.resources) {
        const gameplay::ResourceOverview r = gameplay::resourceOverview(*last.resources);
        ImGui::TextWrapped("%s", trf("profiler.resources", std::to_string(r.count), std::to_string(r.textures),
                                     megabytes(r.textureBytes), std::to_string(r.sounds), megabytes(r.soundBytes),
                                     std::to_string(r.data), std::to_string(r.unused))
                                     .c_str());
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ImGui::TextWrapped("%s", trf("profiler.resourceLoads", std::to_string(r.loads), std::to_string(r.reloads),
                                     megabytes(last.resources->bytes), megabytes(last.resources->budget))
                                     .c_str());
        ImGui::PopStyleColor();
    }
    // Память и задачи (M12d) — те же числа, что в строках «Память» и «Задачи» на F3.
    if (last.memory) {
        const core::MemorySummary& m = *last.memory;
        ImGui::TextWrapped("%s", m.counting ? trf("profiler.frameMemory", kilobytes(m.frameBytes),
                                                  std::to_string(m.allocations), std::to_string(m.allocationsMax))
                                                  .c_str()
                                            : trf("profiler.frameMemoryNoCount", kilobytes(m.frameBytes)).c_str());
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ImGui::TextWrapped("%s", trf("profiler.pools", std::to_string(m.stats.poolBlocksUsed),
                                     std::to_string(m.stats.poolBlocks), kilobytes(m.stats.poolBytes),
                                     std::to_string(m.stats.arenas), kilobytes(m.stats.arenaBytes))
                                     .c_str());
        ImGui::PopStyleColor();
        if (!m.pools.empty() && ImGui::IsItemHovered()) {
            ImGui::BeginTooltip();
            for (const core::PoolInfo& pool : m.pools) {
                ImGui::TextUnformatted(trf("profiler.poolLine", pool.name, std::to_string(pool.used),
                                           std::to_string(pool.capacity), std::to_string(pool.blockSize),
                                           std::to_string(pool.peak))
                                           .c_str());
            }
            ImGui::EndTooltip();
        }
    }
    if (last.jobs) {
        const core::JobSummary& j = *last.jobs;
        char perFrame[32];
        std::snprintf(perFrame, sizeof(perFrame), "%.1f", j.perFrame);
        ImGui::TextWrapped(
            "%s",
            trf("profiler.jobs", std::to_string(j.workers), perFrame, std::to_string(j.stolen), ms(j.waitMs)).c_str());
        if (!j.load.empty()) {
            ImGui::TextDisabled("%s", tr("profiler.threadLoad"));
            const float barWidth = std::min(ImGui::GetContentRegionAvail().x, ImGui::GetFontSize() * 16.0f);
            for (std::size_t i = 0; i < j.load.size(); ++i) {
                char percent[32];
                std::snprintf(percent, sizeof(percent), "%.0f%%", j.load[i] * 100.0);
                ImGui::TextUnformatted(trf("profiler.worker", std::to_string(i + 1)).c_str());
                ImGui::SameLine(ImGui::GetFontSize() * 5.0f);
                ImGui::ProgressBar(static_cast<float>(j.load[i]), ImVec2(barWidth, 0.0f), percent);
            }
        }
    }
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
    // Под списком ресурсов — вторая половина высоты.
    const std::vector<core::ResourceInfo>& resources = history.resources();
    const float slowHeight = resources.empty() ? 0.0f : ImGui::GetContentRegionAvail().y * 0.45f;
    if (!slowest.empty() && ImGui::BeginTable("slow", 5,
                                              ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV |
                                                  ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp,
                                              ImVec2(0.0f, slowHeight))) {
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
                    openCommonEvent(s.id);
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
    drawProfilerResources(resources);
    if (columns) {
        ImGui::EndChild();
    }
    ImGui::End();
}

// Список ресурсов плейтеста: тип, файл (у составного — имя), ссылок, размер, версия (растёт с перезагрузкой).
void EditorApp::drawProfilerResources(const std::vector<core::ResourceInfo>& resources) {
    if (resources.empty()) {
        return;
    }
    ImGui::SeparatorText(trf("profiler.resourcesTitle", std::to_string(resources.size())).c_str());
    if (!ImGui::BeginTable("resources", 5,
                           ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_ScrollY)) {
        return;
    }
    // Узкие столбцы — по ширине заголовка (или значения), файл — всё остальное.
    const auto fixed = [](const char* label, const char* sample) {
        ImGui::TableSetupColumn(label, ImGuiTableColumnFlags_WidthFixed,
                                std::max(ImGui::CalcTextSize(label).x, ImGui::CalcTextSize(sample).x));
    };
    fixed(tr("profiler.colType"), "texture");
    ImGui::TableSetupColumn(tr("profiler.colFile"), ImGuiTableColumnFlags_WidthStretch);
    fixed(tr("profiler.colRefs"), "00");
    fixed(tr("profiler.colSize"), "00000");
    fixed(tr("profiler.colVersion"), "00");
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableHeadersRow();
    ImGuiListClipper clipper;
    clipper.Begin(static_cast<int>(resources.size()));
    while (clipper.Step()) {
        for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row) {
            const core::ResourceInfo& info = resources[static_cast<std::size_t>(row)];
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(info.type.c_str());
            ImGui::TableNextColumn();
            if (info.status == core::ResourceStatus::Ready) {
                ImGui::TextUnformatted(info.path.c_str());
            } else {
                ImGui::TextDisabled("%s (%s)", info.path.c_str(),
                                    tr(info.status == core::ResourceStatus::Loading ? "profiler.resourceLoading"
                                                                                    : "profiler.resourceFailed"));
            }
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("%s", info.path.c_str());
            }
            ImGui::TableNextColumn();
            if (info.refs == 0) {
                ImGui::TextDisabled("0");
            } else {
                ImGui::Text("%u", info.refs);
            }
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(kilobytes(info.bytes).c_str());
            ImGui::TableNextColumn();
            ImGui::Text("%u", info.version);
        }
    }
    ImGui::EndTable();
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
