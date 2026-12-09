#include <rccfrg/core/frame_arena.hpp>
#include <rccfrg/core/jobs.hpp>
#include <rccfrg/core/memory.hpp>
#include <rccfrg/core/profiler.hpp>

#include <doctest/doctest.h>

#include <vector>

using rccfrg::core::FrameCounters;
using rccfrg::core::ProfilePhase;
using rccfrg::core::Profiler;
using rccfrg::core::ProfileSource;
using Clock = Profiler::Clock;
using std::chrono::milliseconds;

namespace {

std::size_t index(ProfilePhase phase) {
    return static_cast<std::size_t>(phase);
}

} // namespace

TEST_CASE("Профайлер: фазы без вложенных, сводка раз в секунду") {
    Profiler profiler;
    profiler.setEnabled(true);
    Clock::time_point t{};
    // 50 кадров по 20 мс: логика 4 мс, внутри — события 2 мс, внутри них — плагин 0,5 мс; кадр 3 мс.
    for (int frame = 0; frame < 50; ++frame) {
        profiler.frameBoundary(t);
        profiler.beginZone(ProfilePhase::Logic, t);
        profiler.beginZone(ProfilePhase::Events, t + milliseconds(1));
        profiler.beginZone(ProfilePhase::Plugins, t + milliseconds(2));
        profiler.endZone(t + milliseconds(2) + std::chrono::microseconds(500));
        profiler.endZone(t + milliseconds(3));
        profiler.endZone(t + milliseconds(4));
        profiler.beginZone(ProfilePhase::Draw, t + milliseconds(5));
        profiler.endZone(t + milliseconds(8));
        profiler.addSlow({ProfileSource::Kind::MapEvent, "meadow", 5, 0, {}, {}}, 2.0);
        if (frame % 2 == 0) {
            profiler.addSlow({ProfileSource::Kind::Plugin, {}, 0, -1, "chatter", "событие frame"}, 0.5);
        }
        profiler.setCounters({.drawCalls = 12,
                              .vertices = 400,
                              .textures = 9,
                              .textureBytes = 1024,
                              .bufferBytes = 2048,
                              .gpuMs = 0.75,
                              .lightingGpuMs = frame % 2 == 0 ? 0.25 : -1.0, // освещение — через кадр (M13d)
                              .entities = 7});
        CHECK_FALSE(profiler.takeSummary().has_value());
        t += milliseconds(20);
    }
    profiler.frameBoundary(t); // 50 × 20 мс = 1 с — секунда закончилась
    const auto summary = profiler.takeSummary();
    REQUIRE(summary.has_value());
    CHECK_FALSE(profiler.takeSummary().has_value()); // одна сводка — один раз
    CHECK(summary->frames == 50);
    CHECK(summary->avgFrameMs == doctest::Approx(20.0));
    CHECK(summary->maxFrameMs == doctest::Approx(20.0));
    CHECK(summary->phaseMs[index(ProfilePhase::Logic)] == doctest::Approx(2.0));
    CHECK(summary->phaseMs[index(ProfilePhase::Events)] == doctest::Approx(1.5));
    CHECK(summary->phaseMs[index(ProfilePhase::Plugins)] == doctest::Approx(0.5));
    CHECK(summary->phaseMs[index(ProfilePhase::Draw)] == doctest::Approx(3.0));
    CHECK(summary->otherMs == doctest::Approx(13.0));
    CHECK(summary->counters.drawCalls == 12);
    CHECK(summary->counters.gpuMs == doctest::Approx(0.75));
    CHECK(summary->counters.lightingGpuMs == doctest::Approx(0.25)); // среднее по кадрам, где оно было
    REQUIRE(summary->slow.size() == 2);
    CHECK(summary->slow[0].source.kind == ProfileSource::Kind::MapEvent);
    CHECK(summary->slow[0].source.map == "meadow");
    CHECK(summary->slow[0].calls == 50);
    CHECK(summary->slow[0].totalMs == doctest::Approx(100.0));
    CHECK(summary->slow[0].maxMs == doctest::Approx(2.0));
    CHECK(summary->slow[1].source.plugin == "chatter");
    CHECK(summary->slow[1].calls == 25);
    CHECK(profiler.history().size() == 50);
    CHECK(profiler.history().back().totalMs == doctest::Approx(20.0));
}

TEST_CASE("Профайлер: выключенный ничего не копит, сводка — JSON одной строкой") {
    Profiler profiler;
    Clock::time_point t{};
    profiler.frameBoundary(t);
    profiler.beginZone(ProfilePhase::Draw, t);
    profiler.endZone(t + milliseconds(5));
    profiler.addSlow({}, 3.0);
    profiler.frameBoundary(t + std::chrono::seconds(2));
    CHECK(profiler.history().empty());
    CHECK_FALSE(profiler.takeSummary().has_value());

    rccfrg::core::ProfileSummary summary;
    summary.time = 3.0;
    summary.frames = 60;
    summary.avgFrameMs = 16.7;
    summary.maxFrameMs = 20.25;
    summary.phaseMs[index(ProfilePhase::Wait)] = 12.5;
    summary.counters = FrameCounters{.drawCalls = 3,
                                     .vertices = 12,
                                     .textures = 2,
                                     .textureBytes = 64,
                                     .bufferBytes = 128,
                                     .gpuMs = -1.0,
                                     .entities = 5};
    summary.slow.push_back({{ProfileSource::Kind::CommonEvent, {}, 3, -1, {}, {}}, 1.5, 1.5, 1});
    summary.slow.push_back({{ProfileSource::Kind::Plugin, {}, 0, -1, "chat\"ter", "команда a.b"}, 0.25, 0.125, 2});
    const std::string json = rccfrg::core::profileSummaryJson(summary);
    CHECK(json.find('\n') == std::string::npos);
    CHECK(json ==
          "{\"t\":3,\"frames\":60,\"frame\":{\"avg\":16.7,\"max\":20.25},\"phases\":{\"input\":0,\"logic\":0,"
          "\"events\":0,\"plugins\":0,\"draw\":0,\"submit\":0,\"wait\":12.5},\"other\":0,\"gpu\":-1,\"counters\":{"
          "\"drawCalls\":3,\"vertices\":12,\"textures\":2,\"textureBytes\":64,\"bufferBytes\":128,\"entities\":5},"
          "\"slow\":[{\"kind\":\"common\",\"id\":3,\"total\":1.5,\"max\":1.5,\"calls\":1},{\"kind\":\"plugin\","
          "\"plugin\":\"chat\\\"ter\",\"what\":\"команда a.b\",\"total\":0.25,\"max\":0.125,\"calls\":2}]}");

    // Реестр ресурсов (M12c): числа по типам и список — только когда они есть в сводке.
    summary.slow.clear();
    summary.resources =
        rccfrg::core::ResourceStats{.count = 2, .unused = 1, .bytes = 4096, .budget = 8192, .types = {}};
    summary.resources->types.push_back(
        {.name = "texture", .count = 2, .unused = 1, .bytes = 4096, .loads = 3, .reloads = 1});
    summary.resourceList = std::vector<rccfrg::core::ResourceInfo>{{.type = "texture",
                                                                    .path = "project://a.png",
                                                                    .status = rccfrg::core::ResourceStatus::Ready,
                                                                    .refs = 2,
                                                                    .bytes = 4096,
                                                                    .version = 1}};
    const std::string withResources = rccfrg::core::profileSummaryJson(summary);
    CHECK(withResources.find(
              "\"slow\":[],\"resources\":{\"count\":2,\"unused\":1,\"bytes\":4096,\"budget\":8192,\"types\":[{"
              "\"name\":\"texture\",\"count\":2,\"unused\":1,\"bytes\":4096,\"loads\":3,\"reloads\":1}]},"
              "\"resourceList\":[{\"type\":\"texture\",\"path\":\"project://a.png\",\"status\":\"ready\",\"refs\":2,"
              "\"bytes\":4096,\"version\":1}]}") != std::string::npos);

    // Время освещения карты на GPU (M13d) — только когда оно было.
    summary.counters.gpuMs = 2.0;
    summary.counters.lightingGpuMs = 0.5;
    CHECK(rccfrg::core::profileSummaryJson(summary).find("\"gpu\":2,\"lightGpu\":0.5,\"counters\"") !=
          std::string::npos);
}

TEST_CASE("Профайлер: история кадров — кольцо") {
    rccfrg::core::FrameHistory history;
    CHECK(history.empty());
    for (int i = 0; i < 130; ++i) {
        history.push({static_cast<float>(i), {}});
    }
    REQUIRE(history.size() == rccfrg::core::FrameHistory::kFrames);
    CHECK(history[0].totalMs == doctest::Approx(10.0)); // самые старые 10 кадров ушли
    CHECK(history.back().totalMs == doctest::Approx(129.0));
    float previous = -1.0f;
    std::size_t count = 0;
    for (const rccfrg::core::FrameSample& sample : history) {
        CHECK(sample.totalMs > previous);
        previous = sample.totalMs;
        ++count;
    }
    CHECK(count == history.size());
    history.clear();
    CHECK(history.empty());
}

TEST_CASE("Профайлер: память за кадр — медиана выделений, арена; задачи") {
    Profiler profiler;
    profiler.setEnabled(true);
    Clock::time_point t{};
    std::vector<int*> kept;
    kept.reserve(64);
    // 10 кадров по 100 мс: в одном — 5 выделений, в остальных — ни одного; в арене — 4 КБ за кадр.
    for (int frame = 0; frame < 10; ++frame) {
        profiler.frameBoundary(t);
        rccfrg::core::frameArena().reset();
        (void)rccfrg::core::frameArena().allocate(4096, 8);
        if (frame == 3) {
            for (int i = 0; i < 5; ++i) {
                kept.push_back(new int(i)); // NOLINT(cppcoreguidelines-owning-memory)
            }
        }
        profiler.addSlow({ProfileSource::Kind::Plugin, {}, 0, -1, "chatter", "событие frame — длинное имя"}, 0.1);
        t += milliseconds(100);
    }
    profiler.frameBoundary(t);
    rccfrg::core::frameArena().reset();
    for (int* value : kept) {
        delete value; // NOLINT(cppcoreguidelines-owning-memory)
    }
    const auto summary = profiler.takeSummary();
    REQUIRE(summary.has_value());
    REQUIRE(summary->memory.has_value());
    const rccfrg::core::MemorySummary& memory = *summary->memory;
    CHECK(memory.counting == rccfrg::core::allocationCounting());
    CHECK(memory.allocations == 0);
    if (memory.counting) {
        CHECK(memory.allocationsMax >= 5);
        CHECK(memory.allocationsTotal >= 5);
    }
    CHECK(memory.frameBytes >= 4096);
    CHECK(memory.stats.arenas >= 1);
    REQUIRE(summary->jobs.has_value());
    CHECK(summary->jobs->workers == rccfrg::core::jobs().stats().workers);
    CHECK(summary->jobs->load.size() == static_cast<std::size_t>(summary->jobs->workers));
    REQUIRE(summary->slow.size() == 1);
    CHECK(summary->slow[0].calls == 10);
    const std::string json = rccfrg::core::profileSummaryJson(*summary);
    CHECK(json.find(",\"memory\":{\"counting\":") != std::string::npos);
    CHECK(json.find("\"allocs\":0,") != std::string::npos);
    CHECK(json.find(",\"jobs\":{\"workers\":") != std::string::npos);

    // Ещё две секунды с тем же источником: вторая — без выделений (первую начинают проверки выше). Профайлер за
    // кадр памяти не выделяет: строки источника скопированы в первую секунду.
    for (int frame = 0; frame < 20; ++frame) {
        profiler.frameBoundary(t);
        profiler.addSlow({ProfileSource::Kind::Plugin, {}, 0, -1, "chatter", "событие frame — длинное имя"}, 0.1);
        t += milliseconds(100);
    }
    profiler.frameBoundary(t);
    const auto steady = profiler.takeSummary();
    REQUIRE(steady.has_value());
    REQUIRE(steady->slow.size() == 1);
    CHECK(steady->slow[0].calls == 10);
    if (steady->memory->counting) {
        CHECK(steady->memory->allocationsMax == 0);
    }
    // Секунда без вызовов — источник уходит из таблицы.
    for (int frame = 0; frame < 10; ++frame) {
        profiler.frameBoundary(t);
        t += milliseconds(100);
    }
    profiler.frameBoundary(t);
    const auto quiet = profiler.takeSummary();
    REQUIRE(quiet.has_value());
    CHECK(quiet->slow.empty());
}
