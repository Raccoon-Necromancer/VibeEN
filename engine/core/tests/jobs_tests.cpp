#include <rccfrg/core/async.hpp>
#include <rccfrg/core/frame_arena.hpp>
#include <rccfrg/core/jobs.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <numeric>
#include <set>
#include <stdexcept>
#include <thread>
#include <vector>

using namespace rccfrg::core;

namespace {

// Закрытая дверь: задача ждёт, пока тест её не откроет (рабочий поток занят).
class Gate {
public:
    void wait() {
        std::unique_lock lock(m_mutex);
        ++m_waiting;
        m_wake.notify_all();
        m_wake.wait(lock, [this] { return m_open; });
    }
    void waitForWaiters(int count) {
        std::unique_lock lock(m_mutex);
        m_wake.wait(lock, [this, count] { return m_waiting >= count; });
    }
    void open() {
        const std::lock_guard lock(m_mutex);
        m_open = true;
        m_wake.notify_all();
    }

private:
    std::mutex m_mutex;
    std::condition_variable m_wake;
    int m_waiting = 0;
    bool m_open = false;
};

// Планировщик с заданным числом потоков на время теста.
class WorkerCount {
public:
    explicit WorkerCount(int workers) { jobs().setWorkers(workers); }
    ~WorkerCount() { jobs().setWorkers(0); }
    WorkerCount(const WorkerCount&) = delete;
    WorkerCount& operator=(const WorkerCount&) = delete;
};

} // namespace

TEST_CASE("Задачи: рабочих потоков — ядер минус один, от 1 до 8") {
    const int workers = Jobs::defaultWorkers();
    CHECK(workers >= 1);
    CHECK(workers <= 8);
    const unsigned cores = std::thread::hardware_concurrency();
    if (cores >= 2 && cores <= 9) {
        CHECK(workers == static_cast<int>(cores) - 1);
    }
}

TEST_CASE("Задачи: порядок по зависимостям") {
    const WorkerCount count(4);
    std::mutex mutex;
    std::vector<char> order;
    const auto record = [&](char name) {
        return [&, name] {
            const std::lock_guard lock(mutex);
            order.push_back(name);
        };
    };
    // a → b, a → c, (b, c) → d
    const TaskHandle a = jobs().schedule(record('a'));
    const TaskHandle b = jobs().schedule(record('b'), {a});
    const TaskHandle c = jobs().schedule(record('c'), {a});
    const TaskHandle d = jobs().schedule(record('d'), {b, c, TaskHandle{}});
    jobs().wait(d);
    CHECK(a.done());
    CHECK(b.done());
    CHECK(c.done());
    REQUIRE(order.size() == 4);
    CHECK(order.front() == 'a');
    CHECK(order.back() == 'd');
    // Зависимость, которая уже выполнена, не ждётся.
    std::atomic<bool> ran{false};
    const TaskHandle late = jobs().schedule([&] { ran = true; }, {a, d});
    jobs().wait(late);
    CHECK(ran);
    CHECK(TaskHandle{}.done());
}

TEST_CASE("Задачи: 100 000 задач") {
    std::atomic<int> sum{0};
    std::vector<TaskHandle> tasks;
    tasks.reserve(100000);
    const std::uint64_t before = jobs().stats().executed;
    for (int i = 0; i < 100000; ++i) {
        tasks.push_back(jobs().schedule([&sum] { sum.fetch_add(1, std::memory_order_relaxed); }));
    }
    jobs().waitAll(tasks);
    CHECK(sum == 100000);
    CHECK(jobs().stats().executed - before == 100000);
    CHECK(std::all_of(tasks.begin(), tasks.end(), [](const TaskHandle& task) { return task.done(); }));
}

TEST_CASE("Задачи: цепочка из 10 000 зависимостей") {
    int value = 0; // только по очереди: каждая следующая — после предыдущей
    TaskHandle previous;
    for (int i = 0; i < 10000; ++i) {
        previous = jobs().schedule([&value] { ++value; }, {previous});
    }
    jobs().wait(previous);
    CHECK(value == 10000);
}

TEST_CASE("Задачи: кража у занятого потока") {
    const WorkerCount count(3);
    // Задача рабочего потока ставит свои задачи (в его очередь) и ждёт: их крадут другие потоки и он сам.
    const std::uint64_t stolenBefore = jobs().stats().stolen;
    std::mutex mutex;
    std::set<std::thread::id> threads;
    std::atomic<int> done{0};
    const TaskHandle parent = jobs().schedule([&] {
        std::vector<TaskHandle> children;
        children.reserve(64);
        for (int i = 0; i < 64; ++i) {
            children.push_back(jobs().schedule([&] {
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
                const std::lock_guard lock(mutex);
                threads.insert(std::this_thread::get_id());
                ++done;
            }));
        }
        jobs().waitAll(children); // ждущий сам выполняет задачи
    });
    // Главный поток не помогает: иначе он сам взял бы parent из общей очереди, и дети пошли бы в общую очередь.
    for (int i = 0; i < 500 && !parent.done(); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    jobs().wait(parent);
    CHECK(done == 64);
    CHECK(jobs().stats().stolen > stolenBefore);
    CHECK(threads.size() >= 2);
}

TEST_CASE("Задачи: wait из задачи и из главного потока выполняет задачи") {
    const WorkerCount count(1);
    Gate gate;
    // Единственный рабочий поток занят: задачу выполнит ждущий главный поток.
    const TaskHandle blocker = jobs().schedule([&gate] { gate.wait(); });
    gate.waitForWaiters(1);
    std::thread::id ranOn;
    const TaskHandle task = jobs().schedule([&ranOn] { ranOn = std::this_thread::get_id(); });
    jobs().wait(task);
    CHECK(ranOn == std::this_thread::get_id());
    gate.open();
    jobs().wait(blocker);
    // Вложенное ожидание в задаче.
    std::atomic<int> inner{0};
    const TaskHandle outer = jobs().schedule([&inner] {
        const TaskHandle nested = jobs().schedule([&inner] { inner = 7; });
        jobs().wait(nested);
        CHECK(inner == 7);
    });
    jobs().wait(outer);
    CHECK(inner == 7);
    CHECK(jobs().stats().waitNs > 0);
}

TEST_CASE("Задачи: «кадр» прежде «фона»") {
    const WorkerCount count(1);
    Gate gate;
    const TaskHandle blocker = jobs().schedule([&gate] { gate.wait(); });
    gate.waitForWaiters(1);
    std::mutex mutex;
    std::vector<char> order;
    std::vector<TaskHandle> tasks;
    tasks.reserve(6);
    for (int i = 0; i < 3; ++i) {
        tasks.push_back(jobs().schedule(
            [&] {
                const std::lock_guard lock(mutex);
                order.push_back('b');
            },
            {}, JobPriority::Background));
    }
    for (int i = 0; i < 3; ++i) {
        tasks.push_back(jobs().schedule([&] {
            const std::lock_guard lock(mutex);
            order.push_back('f');
        }));
    }
    gate.open();
    // Главный поток не помогает (иначе он взял бы задачу одновременно с рабочим): один рабочий поток выполняет
    // задачи по одной, порядок задают приоритеты.
    for (int i = 0; i < 500 && !std::all_of(tasks.begin(), tasks.end(), [](const TaskHandle& t) { return t.done(); });
         ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    jobs().wait(blocker);
    REQUIRE(order.size() == 6);
    CHECK(order == std::vector<char>{'f', 'f', 'f', 'b', 'b', 'b'});
}

TEST_CASE("Задачи: parallelFor — все куски, сумма, исключение") {
    std::vector<int> values(10000);
    std::iota(values.begin(), values.end(), 1);
    std::atomic<long long> sum{0};
    std::atomic<int> calls{0};
    jobs().parallelFor(values.size(), 128, [&](std::size_t begin, std::size_t end) {
        long long part = 0;
        for (std::size_t i = begin; i < end; ++i) {
            part += values[i];
        }
        sum += part;
        ++calls;
    });
    CHECK(sum == 10000LL * 10001 / 2);
    CHECK(calls == (10000 + 127) / 128);

    std::atomic<int> single{0};
    jobs().parallelFor(5, 100, [&](std::size_t begin, std::size_t end) { single += static_cast<int>(end - begin); });
    CHECK(single == 5);
    jobs().parallelFor(0, 1, [](std::size_t, std::size_t) { FAIL("пустой диапазон"); });

    CHECK_THROWS_AS(jobs().parallelFor(1000, 10,
                                       [](std::size_t begin, std::size_t) {
                                           if (begin == 500) {
                                               throw std::runtime_error("кусок 50");
                                           }
                                       }),
                    std::runtime_error);
}

TEST_CASE("Задачи: арена откатывается после задачи") {
    // Задачу выполняет рабочий поток или главный, пока ждёт (он помогает), — проверяется арена того, кто выполнил.
    FrameArena* arena = nullptr;
    std::size_t usedBefore = 0;
    std::size_t usedInTask = 0;
    const TaskHandle task = jobs().schedule([&] {
        arena = &frameArena();
        usedBefore = arena->used();
        (void)arena->allocate(4096, 8);
        usedInTask = arena->used() - usedBefore;
    });
    jobs().wait(task);
    REQUIRE(arena != nullptr);
    CHECK(usedInTask >= 4096);
    CHECK(arena->used() == usedBefore);
}

TEST_CASE("Задачи: runInBackground — задача, результат в главном потоке") {
    Future<int> result = runInBackground([] { return 6 * 7; });
    result.wait();
    REQUIRE(result.ok());
    CHECK(result.get() == 42);
    Future<int> background = runInBackground([] { return 1; }, JobPriority::Background);
    background.wait();
    CHECK(background.ok());
}

TEST_CASE("Задачи: остановка и новый запуск") {
    jobs().stop();
    std::atomic<bool> ran{false};
    const TaskHandle task = jobs().schedule([&ran] { ran = true; });
    jobs().wait(task);
    CHECK(ran);
    CHECK(jobs().stats().workers == jobs().workers());
}

TEST_CASE("Главный поток") {
    setMainThread();
    CHECK(isMainThread());
    bool other = true;
    std::thread thread([&other] { other = isMainThread(); });
    thread.join();
    CHECK_FALSE(other);
    assertMainThread();
}
