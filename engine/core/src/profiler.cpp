#include <rccfrg/core/profiler.hpp>

#include <rccfrg/core/frame_arena.hpp>
#include <rccfrg/core/jobs.hpp>
#include <rccfrg/core/log.hpp>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <limits>
#include <tuple>

namespace rccfrg::core {

namespace {

constexpr std::array<std::string_view, kProfilePhaseCount> kPhaseKeys = {"input", "logic",  "events", "plugins",
                                                                         "draw",  "submit", "wait"};
constexpr std::array<std::string_view, kProfilePhaseCount> kPhaseLabels = {"ввод", "логика",   "события", "плагины",
                                                                           "кадр", "отправка", "ожидание"};

// Ожидание кадра — тёмное: при вертикальной синхронизации оно занимает почти весь кадр.
constexpr std::array<std::uint32_t, kProfilePhaseCount> kPhaseColors = {0x8ab4f8, 0x81c995, 0xfdd663, 0xf28b82,
                                                                        0xc58af9, 0x78d9ec, 0x4a4f57};

// Кадров за секунду бывает больше — тогда массив вырастет один раз.
constexpr std::size_t kFramesReserved = 1024;

double milliseconds(Profiler::Clock::duration duration) {
    return std::chrono::duration<double, std::milli>(duration).count();
}

void appendNumber(std::string& out, double value) {
    char buffer[48];
    std::snprintf(buffer, sizeof(buffer), "%.3f", value);
    // Без лишних нулей: 16.700 → 16.7, 2.000 → 2.
    std::string text = buffer;
    if (text.find('.') != std::string::npos) {
        while (text.back() == '0') {
            text.pop_back();
        }
        if (text.back() == '.') {
            text.pop_back();
        }
    }
    if (text == "-0") {
        text = "0";
    }
    out += text;
}

void appendString(std::string& out, std::string_view text) {
    out += '"';
    for (const char c : text) {
        switch (c) {
        case '"':
            out += "\\\"";
            break;
        case '\\':
            out += "\\\\";
            break;
        case '\n':
            out += "\\n";
            break;
        case '\r':
            out += "\\r";
            break;
        case '\t':
            out += "\\t";
            break;
        default:
            if (static_cast<unsigned char>(c) < 0x20) {
                char escaped[8];
                std::snprintf(escaped, sizeof(escaped), "\\u%04x",
                              static_cast<unsigned>(static_cast<unsigned char>(c)));
                out += escaped;
            } else {
                out += c;
            }
            break;
        }
    }
    out += '"';
}

std::string_view resourceStatusKey(ResourceStatus status) {
    switch (status) {
    case ResourceStatus::Loading:
        return "loading";
    case ResourceStatus::Ready:
        return "ready";
    case ResourceStatus::Failed:
        return "failed";
    }
    return "ready";
}

std::string_view kindKey(ProfileSource::Kind kind) {
    switch (kind) {
    case ProfileSource::Kind::MapEvent:
        return "event";
    case ProfileSource::Kind::CommonEvent:
        return "common";
    case ProfileSource::Kind::TroopEvent:
        return "troop";
    case ProfileSource::Kind::Plugin:
        return "plugin";
    }
    return "event";
}

} // namespace

std::string_view profilePhaseKey(ProfilePhase phase) noexcept {
    return kPhaseKeys[static_cast<std::size_t>(phase)];
}

std::string_view profilePhaseLabel(ProfilePhase phase) noexcept {
    return kPhaseLabels[static_cast<std::size_t>(phase)];
}

std::uint32_t profilePhaseColor(ProfilePhase phase) noexcept {
    return kPhaseColors[static_cast<std::size_t>(phase)];
}

Profiler& profiler() noexcept {
    static Profiler instance;
    return instance;
}

void FrameHistory::push(const FrameSample& sample) noexcept {
    if (m_size < kFrames) {
        m_frames[(m_start + m_size) % kFrames] = sample;
        ++m_size;
    } else {
        m_frames[m_start] = sample;
        m_start = (m_start + 1) % kFrames;
    }
}

void FrameHistory::clear() noexcept {
    m_start = 0;
    m_size = 0;
}

bool Profiler::SourceLess::operator()(const ProfileSourceRef& a, const ProfileSourceRef& b) const noexcept {
    // Тот же порядок, что у ProfileSource::operator<=> (поля по порядку).
    return std::tie(a.kind, a.map, a.id, a.page, a.plugin, a.what) <
           std::tie(b.kind, b.map, b.id, b.page, b.plugin, b.what);
}

void Profiler::setEnabled(bool enabled) {
    if (m_enabled == enabled) {
        return;
    }
    reset();
    m_enabled = enabled;
    if (enabled) {
        m_frameAllocations.reserve(kFramesReserved);
    }
}

void Profiler::reset() {
    m_inFrame = false;
    m_haveOrigin = false;
    m_zones.clear();
    m_frame = {};
    m_history.clear();
    m_frames = 0;
    m_totalMs = 0.0;
    m_maxMs = 0.0;
    m_phaseMs = {};
    m_gpuMs = 0.0;
    m_gpuFrames = 0;
    m_lightingGpuMs = 0.0;
    m_lightingGpuFrames = 0;
    m_counters = {};
    m_slow.clear();
    m_frameAllocations.clear();
    m_allocationMark = 0;
    m_frameBytes = 0;
    m_haveJobs = false;
    m_summary = {};
    m_summaryReady = false;
}

void Profiler::frameBoundary(Clock::time_point now) {
    if (!m_enabled) {
        return;
    }
    if (!m_haveOrigin) {
        m_origin = now;
        m_secondStart = now;
        m_haveOrigin = true;
        ProfileSummary start;
        finishJobs(start, 0.0); // счётчики задач на начало первой секунды
    }
    if (m_inFrame) {
        m_frame.totalMs = static_cast<float>(milliseconds(now - m_frameStart));
        m_history.push(m_frame);
        const std::uint64_t allocations = threadAllocations();
        m_frameAllocations.push_back(static_cast<std::uint32_t>(
            std::min<std::uint64_t>(allocations - m_allocationMark, std::numeric_limits<std::uint32_t>::max())));
        m_frameBytes = std::max(m_frameBytes, frameArena().framePeak());
        ++m_frames;
        m_totalMs += m_frame.totalMs;
        m_maxMs = std::max(m_maxMs, static_cast<double>(m_frame.totalMs));
        for (std::size_t i = 0; i < kProfilePhaseCount; ++i) {
            m_phaseMs[i] += m_frame.phaseMs[i];
        }
        if (m_counters.gpuMs >= 0.0) {
            m_gpuMs += m_counters.gpuMs;
            ++m_gpuFrames;
        }
        if (m_counters.lightingGpuMs >= 0.0) {
            m_lightingGpuMs += m_counters.lightingGpuMs;
            ++m_lightingGpuFrames;
        }
    }
    // Незакрытые зоны (их быть не должно) кадр не переживают.
    m_zones.clear();
    m_frame = {};
    m_frameStart = now;
    m_inFrame = true;
    if (now - m_secondStart >= std::chrono::seconds{1}) {
        finishSecond(now);
    }
    // Свои выделения сводки профайлер не считает: отсчёт кадра — отсюда.
    m_allocationMark = threadAllocations();
}

void Profiler::finishMemory(ProfileSummary& summary) {
    MemorySummary memory;
    memory.counting = allocationCounting();
    if (!m_frameAllocations.empty()) {
        std::uint64_t total = 0;
        for (const std::uint32_t count : m_frameAllocations) {
            total += count;
            memory.allocationsMax = std::max(memory.allocationsMax, count);
        }
        memory.allocationsTotal = total;
        const auto middle = m_frameAllocations.begin() + static_cast<std::ptrdiff_t>(m_frameAllocations.size() / 2);
        std::nth_element(m_frameAllocations.begin(), middle, m_frameAllocations.end());
        memory.allocations = *middle;
    }
    memory.frameBytes = m_frameBytes;
    memory.stats = memoryStats();
    memory.pools = poolList();
    summary.memory = std::move(memory);
    m_frameAllocations.clear();
    m_frameBytes = 0;
}

void Profiler::finishJobs(ProfileSummary& summary, double seconds) {
    const JobStats stats = jobs().stats();
    if (m_haveJobs && seconds > 0.0) {
        JobSummary result;
        result.workers = stats.workers;
        // Счётчики растут с запуска; планировщик перезапущен (stop) — они могли начаться заново.
        const auto delta = [](std::uint64_t now, std::uint64_t before) { return now >= before ? now - before : now; };
        const int frames = std::max(summary.frames, 1);
        result.perFrame = static_cast<double>(delta(stats.executed, m_jobsExecuted)) / frames;
        result.stolen = delta(stats.stolen, m_jobsStolen);
        result.waitMs = static_cast<double>(delta(stats.waitNs, m_jobsWaitNs)) / 1e6 / frames;
        result.load.reserve(stats.busyNs.size());
        for (std::size_t i = 0; i < stats.busyNs.size(); ++i) {
            const std::uint64_t before = i < m_jobsBusyNs.size() ? m_jobsBusyNs[i] : 0;
            result.load.push_back(
                std::clamp(static_cast<double>(delta(stats.busyNs[i], before)) / 1e9 / seconds, 0.0, 1.0));
        }
        summary.jobs = std::move(result);
    }
    m_haveJobs = true;
    m_jobsExecuted = stats.executed;
    m_jobsStolen = stats.stolen;
    m_jobsWaitNs = stats.waitNs;
    m_jobsBusyNs = stats.busyNs;
}

void Profiler::finishSecond(Clock::time_point now) {
    ProfileSummary summary;
    summary.time = std::chrono::duration<double>(now - m_origin).count();
    summary.frames = m_frames;
    if (m_frames > 0) {
        summary.avgFrameMs = m_totalMs / m_frames;
        summary.maxFrameMs = m_maxMs;
        double phases = 0.0;
        for (std::size_t i = 0; i < kProfilePhaseCount; ++i) {
            summary.phaseMs[i] = m_phaseMs[i] / m_frames;
            phases += summary.phaseMs[i];
        }
        summary.otherMs = std::max(0.0, summary.avgFrameMs - phases);
    }
    summary.counters = m_counters;
    summary.counters.gpuMs = m_gpuFrames > 0 ? m_gpuMs / m_gpuFrames : -1.0;
    summary.counters.lightingGpuMs = m_lightingGpuFrames > 0 ? m_lightingGpuMs / m_lightingGpuFrames : -1.0;
    summary.slow.reserve(m_slow.size());
    for (auto it = m_slow.begin(); it != m_slow.end();) {
        ProfileSlow& slow = it->second;
        if (slow.calls == 0) {
            it = m_slow.erase(it); // за секунду не вызывался
            continue;
        }
        summary.slow.push_back(slow);
        slow.totalMs = 0.0;
        slow.maxMs = 0.0;
        slow.calls = 0;
        ++it;
    }
    std::sort(summary.slow.begin(), summary.slow.end(), [](const ProfileSlow& a, const ProfileSlow& b) {
        return a.totalMs != b.totalMs ? a.totalMs > b.totalMs : a.source < b.source;
    });
    if (summary.slow.size() > kMaxSlow) {
        summary.slow.resize(kMaxSlow);
    }
    finishMemory(summary);
    finishJobs(summary, std::chrono::duration<double>(now - m_secondStart).count());
    m_summary = std::move(summary);
    m_summaryReady = true;

    m_secondStart = now;
    m_frames = 0;
    m_totalMs = 0.0;
    m_maxMs = 0.0;
    m_phaseMs = {};
    m_gpuMs = 0.0;
    m_gpuFrames = 0;
    m_lightingGpuMs = 0.0;
    m_lightingGpuFrames = 0;
}

void Profiler::beginZone(ProfilePhase phase, Clock::time_point now) {
    if (!m_enabled) {
        return;
    }
    m_zones.push_back({phase, now, 0.0});
}

void Profiler::endZone(Clock::time_point now) {
    if (!m_enabled || m_zones.empty()) {
        return;
    }
    const OpenZone zone = m_zones.back();
    m_zones.pop_back();
    const double total = milliseconds(now - zone.start);
    const double self = std::max(0.0, total - zone.childMs);
    m_frame.phaseMs[static_cast<std::size_t>(zone.phase)] += static_cast<float>(self);
    if (!m_zones.empty()) {
        m_zones.back().childMs += total;
    }
}

void Profiler::addSlow(const ProfileSourceRef& source, double milliseconds) {
    if (!m_enabled) {
        return;
    }
    auto it = m_slow.find(source);
    if (it == m_slow.end()) {
        // Новый источник: строки копируются один раз.
        ProfileSource owned{source.kind, std::string(source.map),    source.id,
                            source.page, std::string(source.plugin), std::string(source.what)};
        ProfileSlow slow{owned, 0.0, 0.0, 0};
        it = m_slow.emplace(std::move(owned), std::move(slow)).first;
    }
    ProfileSlow& slow = it->second;
    slow.totalMs += milliseconds;
    slow.maxMs = std::max(slow.maxMs, milliseconds);
    ++slow.calls;
}

void Profiler::setCounters(const FrameCounters& counters) {
    if (m_enabled) {
        m_counters = counters;
    }
}

std::optional<ProfileSummary> Profiler::takeSummary() {
    if (!m_summaryReady) {
        return std::nullopt;
    }
    m_summaryReady = false;
    return m_summary;
}

std::string profileSummaryJson(const ProfileSummary& summary) {
    std::string out = "{\"t\":";
    appendNumber(out, summary.time);
    out += ",\"frames\":" + std::to_string(summary.frames);
    out += ",\"frame\":{\"avg\":";
    appendNumber(out, summary.avgFrameMs);
    out += ",\"max\":";
    appendNumber(out, summary.maxFrameMs);
    out += "},\"phases\":{";
    for (std::size_t i = 0; i < kProfilePhaseCount; ++i) {
        out += i == 0 ? "\"" : ",\"";
        out += kPhaseKeys[i];
        out += "\":";
        appendNumber(out, summary.phaseMs[i]);
    }
    out += "},\"other\":";
    appendNumber(out, summary.otherMs);
    out += ",\"gpu\":";
    appendNumber(out, summary.counters.gpuMs);
    if (summary.counters.lightingGpuMs >= 0.0) {
        out += ",\"lightGpu\":"; // освещение карты (M13d) — только когда было
        appendNumber(out, summary.counters.lightingGpuMs);
    }
    const FrameCounters& c = summary.counters;
    out += ",\"counters\":{\"drawCalls\":" + std::to_string(c.drawCalls) +
           ",\"vertices\":" + std::to_string(c.vertices) + ",\"textures\":" + std::to_string(c.textures) +
           ",\"textureBytes\":" + std::to_string(c.textureBytes) + ",\"bufferBytes\":" + std::to_string(c.bufferBytes) +
           ",\"entities\":" + std::to_string(c.entities) + "}";
    out += ",\"slow\":[";
    for (std::size_t i = 0; i < summary.slow.size(); ++i) {
        const ProfileSlow& slow = summary.slow[i];
        const ProfileSource& s = slow.source;
        out += i == 0 ? "{" : ",{";
        out += "\"kind\":";
        appendString(out, kindKey(s.kind));
        if (s.kind == ProfileSource::Kind::Plugin) {
            out += ",\"plugin\":";
            appendString(out, s.plugin);
            out += ",\"what\":";
            appendString(out, s.what);
        } else {
            if (s.kind == ProfileSource::Kind::MapEvent) {
                out += ",\"map\":";
                appendString(out, s.map);
            }
            out += ",\"id\":" + std::to_string(s.id);
            if (s.page >= 0) {
                out += ",\"page\":" + std::to_string(s.page);
            }
        }
        out += ",\"total\":";
        appendNumber(out, slow.totalMs);
        out += ",\"max\":";
        appendNumber(out, slow.maxMs);
        out += ",\"calls\":" + std::to_string(slow.calls) + "}";
    }
    out += "]";
    if (summary.resources) {
        const ResourceStats& r = *summary.resources;
        out += ",\"resources\":{\"count\":" + std::to_string(r.count) + ",\"unused\":" + std::to_string(r.unused) +
               ",\"bytes\":" + std::to_string(r.bytes) + ",\"budget\":" + std::to_string(r.budget) + ",\"types\":[";
        for (std::size_t i = 0; i < r.types.size(); ++i) {
            const ResourceTypeStats& type = r.types[i];
            out += i == 0 ? "{\"name\":" : ",{\"name\":";
            appendString(out, type.name);
            out += ",\"count\":" + std::to_string(type.count) + ",\"unused\":" + std::to_string(type.unused) +
                   ",\"bytes\":" + std::to_string(type.bytes) + ",\"loads\":" + std::to_string(type.loads) +
                   ",\"reloads\":" + std::to_string(type.reloads) + "}";
        }
        out += "]}";
    }
    if (summary.resourceList) {
        out += ",\"resourceList\":[";
        for (std::size_t i = 0; i < summary.resourceList->size(); ++i) {
            const ResourceInfo& info = (*summary.resourceList)[i];
            out += i == 0 ? "{\"type\":" : ",{\"type\":";
            appendString(out, info.type);
            out += ",\"path\":";
            appendString(out, info.path);
            out += ",\"status\":";
            appendString(out, resourceStatusKey(info.status));
            out += ",\"refs\":" + std::to_string(info.refs) + ",\"bytes\":" + std::to_string(info.bytes) +
                   ",\"version\":" + std::to_string(info.version) + "}";
        }
        out += "]";
    }
    if (summary.memory) {
        const MemorySummary& m = *summary.memory;
        out += ",\"memory\":{\"counting\":";
        out += m.counting ? "true" : "false";
        out += ",\"allocs\":" + std::to_string(m.allocations) + ",\"allocsMax\":" + std::to_string(m.allocationsMax) +
               ",\"allocsTotal\":" + std::to_string(m.allocationsTotal) +
               ",\"frameBytes\":" + std::to_string(m.frameBytes) +
               ",\"poolBlocks\":" + std::to_string(m.stats.poolBlocksUsed) +
               ",\"poolCapacity\":" + std::to_string(m.stats.poolBlocks) +
               ",\"poolBytes\":" + std::to_string(m.stats.poolBytes) + ",\"arenas\":" + std::to_string(m.stats.arenas) +
               ",\"arenaBytes\":" + std::to_string(m.stats.arenaBytes) + ",\"pools\":[";
        for (std::size_t i = 0; i < m.pools.size(); ++i) {
            const PoolInfo& pool = m.pools[i];
            out += i == 0 ? "{\"name\":" : ",{\"name\":";
            appendString(out, pool.name);
            out += ",\"block\":" + std::to_string(pool.blockSize) + ",\"used\":" + std::to_string(pool.used) +
                   ",\"capacity\":" + std::to_string(pool.capacity) + ",\"peak\":" + std::to_string(pool.peak) + "}";
        }
        out += "]}";
    }
    if (summary.jobs) {
        const JobSummary& j = *summary.jobs;
        out += ",\"jobs\":{\"workers\":" + std::to_string(j.workers) + ",\"perFrame\":";
        appendNumber(out, j.perFrame);
        out += ",\"stolen\":" + std::to_string(j.stolen) + ",\"waitMs\":";
        appendNumber(out, j.waitMs);
        out += ",\"load\":[";
        for (std::size_t i = 0; i < j.load.size(); ++i) {
            if (i > 0) {
                out += ',';
            }
            appendNumber(out, j.load[i]);
        }
        out += "]}";
    }
    out += "}";
    return out;
}

namespace {

// Атомарный: автосохранение при уходе в фон пишется из наблюдателя событий SDL — на Android это другой поток.
std::atomic<bool> g_timingLog{false};

} // namespace

void setTimingLog(bool enabled) noexcept {
    g_timingLog.store(enabled, std::memory_order_relaxed);
}

bool timingLog() noexcept {
    return g_timingLog.load(std::memory_order_relaxed);
}

void logTiming(std::string_view what, double milliseconds) {
    if (!timingLog()) {
        return;
    }
    std::string line = "##time {\"what\":";
    appendString(line, what);
    line += ",\"ms\":";
    appendNumber(line, milliseconds);
    line += "}";
    logText(LogLevel::Info, "core", line);
}

} // namespace rccfrg::core
