#include <rccfrg/core/profiler.hpp>

#include <doctest/doctest.h>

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
}
