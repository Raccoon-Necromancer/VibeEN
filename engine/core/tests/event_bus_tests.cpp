#include <rccfrg/core/event_bus.hpp>

#include <doctest/doctest.h>

#include <string>
#include <thread>
#include <vector>

namespace bus_sample {

struct EnemyKilled {
    int enemyId = 0;
    int troopId = 0;
};
RCCFRG_REFLECT(EnemyKilled, RCCFRG_FIELD(enemyId), RCCFRG_FIELD(troopId))

struct Ticked {
    int frame = 0;
};
RCCFRG_REFLECT(Ticked, rccfrg::core::quiet(), RCCFRG_FIELD(frame))

struct Entered {
    std::string mapId;
};
RCCFRG_REFLECT(Entered, rccfrg::core::name("mapEnter"), RCCFRG_FIELD(mapId))

} // namespace bus_sample

using namespace rccfrg::core;
using bus_sample::EnemyKilled;

TEST_CASE("Шина: рассылка по порядку подписки, отписка при удалении подписки") {
    EventBus bus;
    std::vector<std::string> calls;
    Subscription first =
        bus.subscribe<EnemyKilled>([&](const EnemyKilled& e) { calls.push_back("a" + std::to_string(e.enemyId)); });
    {
        Subscription second =
            bus.subscribe<EnemyKilled>([&](const EnemyKilled& e) { calls.push_back("b" + std::to_string(e.enemyId)); });
        CHECK(bus.subscriptionCount() == 2);
        bus.publish(EnemyKilled{3, 1});
    }
    CHECK(bus.subscriptionCount() == 1);
    bus.publish(EnemyKilled{4, 1});
    CHECK(calls == std::vector<std::string>{"a3", "b3", "a4"});
    CHECK(bus.publishedCount() == 2);

    Subscription moved = std::move(first);
    // Проверка, что подписка перешла.
    // NOLINTNEXTLINE(bugprone-use-after-move,clang-analyzer-cplusplus.Move)
    CHECK_FALSE(first.active());
    bus.publish(EnemyKilled{5, 1});
    CHECK(calls.back() == "a5");
    moved.reset();
    bus.publish(EnemyKilled{6, 1});
    CHECK(calls.back() == "a5");
}

TEST_CASE("Шина: подписка и отписка во время рассылки — после неё; предел вложенности") {
    EventBus bus;
    int lateCalls = 0;
    int victimCalls = 0;
    Subscription late;
    Subscription victim;
    Subscription killer = bus.subscribe<EnemyKilled>([&](const EnemyKilled&) {
        victim.reset(); // отписка соседа — он больше не вызывается, даже в этой рассылке
        if (!late.active()) {
            late = bus.subscribe<EnemyKilled>([&](const EnemyKilled&) { ++lateCalls; });
        }
    });
    victim = bus.subscribe<EnemyKilled>([&](const EnemyKilled&) { ++victimCalls; });
    bus.publish(EnemyKilled{});
    CHECK(victimCalls == 0);
    CHECK(lateCalls == 0); // подписан во время рассылки — со следующей
    bus.publish(EnemyKilled{});
    CHECK(lateCalls == 1);

    // Подписан и отписан во время одной рассылки — не вызывается никогда.
    Subscription ghost;
    Subscription maker = bus.subscribe<bus_sample::Ticked>([&](const bus_sample::Ticked&) {
        ghost = bus.subscribe<EnemyKilled>([&](const EnemyKilled&) { ++victimCalls; });
        ghost.reset();
    });
    bus.publish(bus_sample::Ticked{});
    bus.publish(EnemyKilled{});
    CHECK(victimCalls == 0);

    // Бесконечная вложенность обрывается.
    int depth = 0;
    Subscription recursive = bus.subscribe<bus_sample::Entered>([&](const bus_sample::Entered& e) {
        ++depth;
        bus.publish(e);
    });
    bus.publish(bus_sample::Entered{"m"});
    CHECK(depth == EventBus::kMaxDepth);
}

TEST_CASE("Шина: очередь до конца кадра, постановка из другого потока") {
    EventBus bus;
    std::vector<int> got;
    Subscription sub = bus.subscribe<EnemyKilled>([&](const EnemyKilled& e) {
        got.push_back(e.enemyId);
        if (e.enemyId == 1) {
            bus.enqueue(EnemyKilled{100, 0}); // во время рассылки — в следующий раз
        }
    });
    bus.enqueue(EnemyKilled{1, 0});
    std::thread other([&] {
        for (int i = 2; i <= 5; ++i) {
            bus.enqueue(EnemyKilled{i, 0});
        }
    });
    other.join();
    CHECK(got.empty());
    CHECK(bus.queued() == 5);
    bus.dispatchQueued();
    CHECK(got == std::vector<int>{1, 2, 3, 4, 5});
    CHECK(bus.queued() == 1);
    bus.dispatchQueued();
    CHECK(got.back() == 100);
    bus.enqueue(EnemyKilled{7, 0}); // не разосланное удаляется с шиной
}

TEST_CASE("Шина: имена событий, описание текстом, последние события") {
    EventBus bus;
    bus.registerEvent<EnemyKilled>();
    bus.registerEvent<bus_sample::Entered>();
    bus.registerEvent<EnemyKilled>();
    CHECK(bus.registeredEvents().size() == 2);
    CHECK(bus.findEvent("enemyKilled") == &typeInfo<EnemyKilled>());
    CHECK(bus.findEvent("mapEnter") == &typeInfo<bus_sample::Entered>());
    CHECK(bus.findEvent("entered") == nullptr);
    CHECK(bus.findEvent("EnemyKilled") == nullptr);

    const EnemyKilled killed{3, 1};
    CHECK(describeEvent(typeInfo<EnemyKilled>(), &killed) == "enemyKilled {enemyId: 3, troopId: 1}");
    const bus_sample::Entered entered{"meadow"};
    CHECK(describeEvent(typeInfo<bus_sample::Entered>(), &entered) == "mapEnter {mapId: \"meadow\"}");

    // Подписка по описанию типа (как у плагинов).
    int erased = 0;
    Subscription sub = bus.subscribe(
        typeInfo<EnemyKilled>(), [&](const void* event) { erased += static_cast<const EnemyKilled*>(event)->enemyId; });
    for (int i = 1; i <= 10; ++i) {
        bus.publish(EnemyKilled{i, 0});
        bus.publish(bus_sample::Ticked{i}); // quiet — не в списке
    }
    CHECK(erased == 55);
    const std::vector<std::string> recent = bus.recentEvents();
    REQUIRE(recent.size() == EventBus::kRecentCount);
    CHECK(recent.front() == "enemyKilled {enemyId: 10, troopId: 0}");
    CHECK(recent.back() == "enemyKilled {enemyId: 3, troopId: 0}");
}
