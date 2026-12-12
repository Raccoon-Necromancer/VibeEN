#include <rccfrg/editor/profile_log.hpp>

#include <rccfrg/data/json_writer.hpp>

#include <algorithm>
#include <map>

namespace rccfrg::editor {

namespace {

using data::JsonDocument;

double number(const JsonDocument& object, const char* key, double fallback = 0.0) {
    const auto it = object.find(key);
    return it != object.end() && it->is_number() ? it->get<double>() : fallback;
}

std::string text(const JsonDocument& object, const char* key) {
    const auto it = object.find(key);
    return it != object.end() && it->is_string() ? it->get<std::string>() : std::string();
}

template <typename T> T integer(const JsonDocument& object, const char* key) {
    const double value = number(object, key);
    return value > 0.0 ? static_cast<T>(value) : T{};
}

} // namespace

bool isProfileLine(std::string_view line) noexcept {
    return line.find(kProfileMarker) != std::string_view::npos;
}

std::optional<core::ProfileSummary> parseProfileLine(std::string_view line) {
    const std::size_t at = line.find(kProfileMarker);
    if (at == std::string_view::npos) {
        return std::nullopt;
    }
    const std::string_view json = line.substr(at + kProfileMarker.size());
    const JsonDocument document = JsonDocument::parse(json, nullptr, false);
    if (!document.is_object()) {
        return std::nullopt;
    }
    core::ProfileSummary summary;
    summary.time = number(document, "t");
    summary.frames = integer<int>(document, "frames");
    if (const auto frame = document.find("frame"); frame != document.end() && frame->is_object()) {
        summary.avgFrameMs = number(*frame, "avg");
        summary.maxFrameMs = number(*frame, "max");
    }
    if (const auto phases = document.find("phases"); phases != document.end() && phases->is_object()) {
        for (std::size_t i = 0; i < core::kProfilePhaseCount; ++i) {
            const std::string key(core::profilePhaseKey(static_cast<core::ProfilePhase>(i)));
            summary.phaseMs[i] = number(*phases, key.c_str());
        }
    }
    summary.otherMs = number(document, "other");
    summary.counters.gpuMs = number(document, "gpu", -1.0);
    summary.counters.lightingGpuMs = number(document, "lightGpu", -1.0);
    if (const auto counters = document.find("counters"); counters != document.end() && counters->is_object()) {
        summary.counters.drawCalls = integer<std::uint32_t>(*counters, "drawCalls");
        summary.counters.vertices = integer<std::uint32_t>(*counters, "vertices");
        summary.counters.textures = integer<std::uint32_t>(*counters, "textures");
        summary.counters.textureBytes = integer<std::uint64_t>(*counters, "textureBytes");
        summary.counters.bufferBytes = integer<std::uint64_t>(*counters, "bufferBytes");
        summary.counters.entities = integer<std::uint32_t>(*counters, "entities");
    }
    if (const auto slow = document.find("slow"); slow != document.end() && slow->is_array()) {
        for (const JsonDocument& entry : *slow) {
            if (!entry.is_object()) {
                continue;
            }
            core::ProfileSlow item;
            const std::string kind = text(entry, "kind");
            item.source.kind = kind == "plugin"   ? core::ProfileSource::Kind::Plugin
                               : kind == "common" ? core::ProfileSource::Kind::CommonEvent
                               : kind == "troop"  ? core::ProfileSource::Kind::TroopEvent
                                                  : core::ProfileSource::Kind::MapEvent;
            item.source.map = text(entry, "map");
            item.source.id = static_cast<int>(number(entry, "id"));
            item.source.page = entry.contains("page") ? static_cast<int>(number(entry, "page", -1.0)) : -1;
            item.source.plugin = text(entry, "plugin");
            item.source.what = text(entry, "what");
            item.totalMs = number(entry, "total");
            item.maxMs = number(entry, "max");
            item.calls = integer<int>(entry, "calls");
            summary.slow.push_back(std::move(item));
        }
    }
    if (const auto resources = document.find("resources"); resources != document.end() && resources->is_object()) {
        core::ResourceStats stats;
        stats.count = integer<std::size_t>(*resources, "count");
        stats.unused = integer<std::size_t>(*resources, "unused");
        stats.bytes = integer<std::uint64_t>(*resources, "bytes");
        stats.budget = integer<std::uint64_t>(*resources, "budget");
        if (const auto types = resources->find("types"); types != resources->end() && types->is_array()) {
            for (const JsonDocument& entry : *types) {
                if (!entry.is_object()) {
                    continue;
                }
                stats.types.push_back({.name = text(entry, "name"),
                                       .count = integer<std::size_t>(entry, "count"),
                                       .unused = integer<std::size_t>(entry, "unused"),
                                       .bytes = integer<std::uint64_t>(entry, "bytes"),
                                       .loads = integer<std::uint64_t>(entry, "loads"),
                                       .reloads = integer<std::uint64_t>(entry, "reloads")});
            }
        }
        summary.resources = std::move(stats);
    }
    if (const auto memory = document.find("memory"); memory != document.end() && memory->is_object()) {
        core::MemorySummary m;
        const auto counting = memory->find("counting");
        m.counting = counting != memory->end() && counting->is_boolean() && counting->get<bool>();
        m.allocations = integer<std::uint32_t>(*memory, "allocs");
        m.allocationsMax = integer<std::uint32_t>(*memory, "allocsMax");
        m.allocationsTotal = integer<std::uint64_t>(*memory, "allocsTotal");
        m.frameBytes = integer<std::size_t>(*memory, "frameBytes");
        m.stats.allocationCounting = m.counting;
        m.stats.poolBlocksUsed = integer<std::size_t>(*memory, "poolBlocks");
        m.stats.poolBlocks = integer<std::size_t>(*memory, "poolCapacity");
        m.stats.poolBytes = integer<std::uint64_t>(*memory, "poolBytes");
        m.stats.arenas = integer<std::size_t>(*memory, "arenas");
        m.stats.arenaBytes = integer<std::uint64_t>(*memory, "arenaBytes");
        if (const auto pools = memory->find("pools"); pools != memory->end() && pools->is_array()) {
            for (const JsonDocument& entry : *pools) {
                if (entry.is_object()) {
                    m.pools.push_back({.name = text(entry, "name"),
                                       .blockSize = integer<std::size_t>(entry, "block"),
                                       .used = integer<std::size_t>(entry, "used"),
                                       .capacity = integer<std::size_t>(entry, "capacity"),
                                       .peak = integer<std::size_t>(entry, "peak")});
                }
            }
        }
        m.stats.pools = m.pools.size();
        summary.memory = std::move(m);
    }
    if (const auto jobs = document.find("jobs"); jobs != document.end() && jobs->is_object()) {
        core::JobSummary j;
        j.workers = integer<int>(*jobs, "workers");
        j.perFrame = number(*jobs, "perFrame");
        j.stolen = integer<std::uint64_t>(*jobs, "stolen");
        j.waitMs = number(*jobs, "waitMs");
        if (const auto load = jobs->find("load"); load != jobs->end() && load->is_array()) {
            for (const JsonDocument& value : *load) {
                j.load.push_back(value.is_number() ? std::clamp(value.get<double>(), 0.0, 1.0) : 0.0);
            }
        }
        summary.jobs = std::move(j);
    }
    if (const auto list = document.find("resourceList"); list != document.end() && list->is_array()) {
        std::vector<core::ResourceInfo> resources;
        for (const JsonDocument& entry : *list) {
            if (!entry.is_object()) {
                continue;
            }
            const std::string status = text(entry, "status");
            resources.push_back({.type = text(entry, "type"),
                                 .path = text(entry, "path"),
                                 .status = status == "loading"  ? core::ResourceStatus::Loading
                                           : status == "failed" ? core::ResourceStatus::Failed
                                                                : core::ResourceStatus::Ready,
                                 .refs = integer<std::uint32_t>(entry, "refs"),
                                 .bytes = integer<std::uint64_t>(entry, "bytes"),
                                 .version = integer<std::uint32_t>(entry, "version")});
        }
        summary.resourceList = std::move(resources);
    }
    return summary;
}

void ProfileHistory::add(core::ProfileSummary summary) {
    if (summary.resourceList) {
        m_resources = std::move(*summary.resourceList);
        summary.resourceList.reset();
    }
    m_seconds.push_back(std::move(summary));
    while (m_seconds.size() > kSeconds) {
        m_seconds.pop_front();
    }
}

std::vector<core::ProfileSlow> ProfileHistory::slowest() const {
    std::map<core::ProfileSource, core::ProfileSlow> merged;
    for (const core::ProfileSummary& second : m_seconds) {
        for (const core::ProfileSlow& slow : second.slow) {
            core::ProfileSlow& target =
                merged.try_emplace(slow.source, core::ProfileSlow{slow.source, 0.0, 0.0, 0}).first->second;
            target.totalMs += slow.totalMs;
            target.maxMs = std::max(target.maxMs, slow.maxMs);
            target.calls += slow.calls;
        }
    }
    std::vector<core::ProfileSlow> list;
    list.reserve(merged.size());
    for (auto& [source, slow] : merged) {
        list.push_back(std::move(slow));
    }
    std::sort(list.begin(), list.end(), [](const core::ProfileSlow& a, const core::ProfileSlow& b) {
        return a.totalMs != b.totalMs ? a.totalMs > b.totalMs : a.source < b.source;
    });
    return list;
}

} // namespace rccfrg::editor
