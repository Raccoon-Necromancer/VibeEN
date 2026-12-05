#include <rccfrg/core/profiler.hpp>

#include <rccfrg/core/log.hpp>

#include <algorithm>
#include <atomic>
#include <cstdio>

namespace rccfrg::core {

namespace {

constexpr std::array<std::string_view, kProfilePhaseCount> kPhaseKeys = {"input", "logic",  "events", "plugins",
                                                                         "draw",  "submit", "wait"};
constexpr std::array<std::string_view, kProfilePhaseCount> kPhaseLabels = {"ввод", "логика",   "события", "плагины",
                                                                           "кадр", "отправка", "ожидание"};

// Ожидание кадра — тёмное: при вертикальной синхронизации оно занимает почти весь кадр.
constexpr std::array<std::uint32_t, kProfilePhaseCount> kPhaseColors = {0x8ab4f8, 0x81c995, 0xfdd663, 0xf28b82,
                                                                        0xc58af9, 0x78d9ec, 0x4a4f57};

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

void Profiler::setEnabled(bool enabled) {
    if (m_enabled == enabled) {
        return;
    }
    reset();
    m_enabled = enabled;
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
    m_counters = {};
    m_slow.clear();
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
    }
    if (m_inFrame) {
        m_frame.totalMs = static_cast<float>(milliseconds(now - m_frameStart));
        m_history.push_back(m_frame);
        while (m_history.size() > kHistoryFrames) {
            m_history.pop_front();
        }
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
    }
    // Незакрытые зоны (их быть не должно) кадр не переживают.
    m_zones.clear();
    m_frame = {};
    m_frameStart = now;
    m_inFrame = true;
    if (now - m_secondStart >= std::chrono::seconds{1}) {
        finishSecond(now);
    }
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
    summary.slow.reserve(m_slow.size());
    for (auto& [source, slow] : m_slow) {
        summary.slow.push_back(std::move(slow));
    }
    std::sort(summary.slow.begin(), summary.slow.end(), [](const ProfileSlow& a, const ProfileSlow& b) {
        return a.totalMs != b.totalMs ? a.totalMs > b.totalMs : a.source < b.source;
    });
    if (summary.slow.size() > kMaxSlow) {
        summary.slow.resize(kMaxSlow);
    }
    m_summary = std::move(summary);
    m_summaryReady = true;

    m_secondStart = now;
    m_frames = 0;
    m_totalMs = 0.0;
    m_maxMs = 0.0;
    m_phaseMs = {};
    m_gpuMs = 0.0;
    m_gpuFrames = 0;
    m_slow.clear();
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

void Profiler::addSlow(const ProfileSource& source, double milliseconds) {
    if (!m_enabled) {
        return;
    }
    auto it = m_slow.find(source);
    if (it == m_slow.end()) {
        it = m_slow.emplace(source, ProfileSlow{source, 0.0, 0.0, 0}).first;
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
