#include <rccfrg/core/file.hpp>
#include <rccfrg/core/frame_arena.hpp>
#include <rccfrg/core/jobs.hpp>
#include <rccfrg/core/log.hpp>

#include <algorithm>
#include <array>
#include <condition_variable>
#include <deque>
#include <exception>
#include <mutex>
#include <string>
#include <thread>

namespace rccfrg::core {

namespace detail {

struct Task {
    std::function<void()> fn;
    JobPriority priority = JobPriority::Frame;
    std::atomic<int> pending{1}; // невыполненных зависимостей и «ещё ставится»
    std::atomic<bool> done{false};
    std::mutex mutex;
    bool finished = false; // под mutex: зависимые больше не добавляются
    std::vector<std::shared_ptr<Task>> dependents;
};

} // namespace detail

bool TaskHandle::done() const noexcept {
    return m_task == nullptr || m_task->done.load(std::memory_order_acquire);
}

namespace {

using TaskPtr = std::shared_ptr<detail::Task>;
using Clock = std::chrono::steady_clock;

constexpr std::size_t kPriorities = 2;

std::size_t priorityIndex(JobPriority priority) {
    return static_cast<std::size_t>(priority);
}

std::uint64_t nanosecondsSince(Clock::time_point start) {
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start).count());
}

// Очередь потока (или общая): по деку на приоритет.
struct Queue {
    std::mutex mutex;
    std::array<std::deque<TaskPtr>, kPriorities> items;
};

std::atomic<std::thread::id> g_mainThread{};
std::atomic<bool> g_mainThreadSet{false};

[[noreturn]] void failTask(const char* what) {
    RCCFRG_LOG_ERROR("jobs", "Исключение в задаче: %s", what);
    flushLog();
    std::terminate();
}

} // namespace

struct Jobs::Impl {
    // Рабочий поток этого планировщика (номер) — у потоков, которые он создал.
    static inline thread_local const Impl* t_owner = nullptr;
    static inline thread_local int t_worker = -1;

    int configured = 0; // 0 — по умолчанию
    std::mutex control; // запуск и остановка
    std::atomic<bool> started{false};
    std::atomic<bool> stopping{false};
    std::vector<std::thread> threads;
    std::vector<std::unique_ptr<Queue>> queues; // по рабочему потоку
    std::vector<std::unique_ptr<std::atomic<std::uint64_t>>> busy;
    Queue global;
    std::array<std::atomic<std::size_t>, kPriorities> queued{};

    std::mutex sleepMutex;
    std::condition_variable workWake; // рабочие потоки: появилась задача
    std::condition_variable waitWake; // ждущие: задача выполнена или появилась
    std::atomic<int> waiters{0};
    std::atomic<int> workerCount{0};

    std::atomic<std::uint64_t> executed{0};
    std::atomic<std::uint64_t> stolen{0};
    std::atomic<std::uint64_t> mainWaitNs{0};

    [[nodiscard]] int self() const noexcept { return t_owner == this ? t_worker : -1; }

    void ensureStarted() {
        if (started.load(std::memory_order_acquire)) {
            return;
        }
        const std::lock_guard lock(control);
        if (started.load(std::memory_order_relaxed)) {
            return;
        }
        const int count = configured > 0 ? configured : defaultWorkers();
        queues.clear();
        busy.clear();
        for (int i = 0; i < count; ++i) {
            queues.push_back(std::make_unique<Queue>());
            busy.push_back(std::make_unique<std::atomic<std::uint64_t>>(0));
        }
        stopping.store(false);
        workerCount.store(count);
        for (int i = 0; i < count; ++i) {
            threads.emplace_back([this, i] { workerLoop(i); });
        }
        started.store(true, std::memory_order_release);
    }

    void stop() {
        const std::lock_guard lock(control);
        if (!started.load(std::memory_order_acquire)) {
            return;
        }
        {
            const std::lock_guard sleep(sleepMutex);
            stopping.store(true);
        }
        workWake.notify_all();
        waitWake.notify_all();
        for (std::thread& thread : threads) {
            thread.join();
        }
        threads.clear();
        // Задачи, что не начались, пропадают (их захваченное удаляется здесь, вне очередей).
        std::vector<TaskPtr> dropped;
        const auto drain = [&dropped](Queue& queue) {
            const std::lock_guard guard(queue.mutex);
            for (std::deque<TaskPtr>& items : queue.items) {
                std::move(items.begin(), items.end(), std::back_inserter(dropped));
                items.clear();
            }
        };
        drain(global);
        for (const std::unique_ptr<Queue>& queue : queues) {
            drain(*queue);
        }
        for (std::atomic<std::size_t>& count : queued) {
            count.store(0);
        }
        workerCount.store(0);
        started.store(false, std::memory_order_release);
    }

    void push(TaskPtr task) {
        const std::size_t priority = priorityIndex(task->priority);
        const int worker = self();
        Queue& queue = worker >= 0 ? *queues[static_cast<std::size_t>(worker)] : global;
        {
            const std::lock_guard lock(queue.mutex);
            queue.items[priority].push_back(std::move(task));
            queued[priority].fetch_add(1);
        }
        {
            const std::lock_guard lock(sleepMutex); // ждущий проверил условие под этим мьютексом — сигнал не теряется
        }
        workWake.notify_one();
        if (waiters.load() > 0) {
            waitWake.notify_all();
        }
    }

    TaskPtr popBack(Queue& queue, std::size_t priority) {
        const std::lock_guard lock(queue.mutex);
        std::deque<TaskPtr>& items = queue.items[priority];
        if (items.empty()) {
            return nullptr;
        }
        TaskPtr task = std::move(items.back());
        items.pop_back();
        queued[priority].fetch_sub(1);
        return task;
    }

    TaskPtr popFront(Queue& queue, std::size_t priority) {
        const std::lock_guard lock(queue.mutex);
        std::deque<TaskPtr>& items = queue.items[priority];
        if (items.empty()) {
            return nullptr;
        }
        TaskPtr task = std::move(items.front());
        items.pop_front();
        queued[priority].fetch_sub(1);
        return task;
    }

    // Задача для потока worker (-1 — не рабочий): своя с конца, общая, чужая с начала; «кадр» прежде «фона».
    TaskPtr findWork(int worker, bool background) {
        const std::size_t count = queues.size();
        for (std::size_t priority = 0; priority < (background ? kPriorities : 1); ++priority) {
            if (queued[priority].load() == 0) {
                continue;
            }
            if (worker >= 0) {
                if (TaskPtr task = popBack(*queues[static_cast<std::size_t>(worker)], priority)) {
                    return task;
                }
            }
            if (TaskPtr task = popFront(global, priority)) {
                return task;
            }
            const std::size_t first = worker >= 0 ? static_cast<std::size_t>(worker) + 1 : 0;
            for (std::size_t k = 0; k < count; ++k) {
                const std::size_t victim = (first + k) % count;
                if (worker >= 0 && victim == static_cast<std::size_t>(worker)) {
                    continue;
                }
                if (TaskPtr task = popFront(*queues[victim], priority)) {
                    stolen.fetch_add(1, std::memory_order_relaxed);
                    return task;
                }
            }
        }
        return nullptr;
    }

    void execute(const TaskPtr& task) {
        {
            const FrameArenaScope arena; // временная память задачи — до её конца
            try {
                task->fn();
            } catch (const std::exception& e) {
                failTask(e.what());
            } catch (...) {
                failTask("неизвестное исключение");
            }
        }
        task->fn = nullptr; // захваченное удаляется сразу
        std::vector<TaskPtr> ready;
        {
            const std::lock_guard lock(task->mutex);
            task->finished = true;
            ready.swap(task->dependents);
        }
        task->done.store(true);
        executed.fetch_add(1, std::memory_order_relaxed);
        for (TaskPtr& dependent : ready) {
            if (dependent->pending.fetch_sub(1) == 1) {
                push(std::move(dependent));
            }
        }
        if (waiters.load() > 0) {
            {
                const std::lock_guard lock(sleepMutex);
            }
            waitWake.notify_all();
        }
    }

    void workerLoop(int index) {
        t_owner = this;
        t_worker = index;
        const FileThreadScope fileThread; // задачи читают файлы (проверка проекта)
        setLogThreadName("job" + std::to_string(index + 1));
        std::atomic<std::uint64_t>& busyNs = *busy[static_cast<std::size_t>(index)];
        for (;;) {
            if (stopping.load()) {
                return;
            }
            if (TaskPtr task = findWork(index, true)) {
                const Clock::time_point start = Clock::now();
                execute(task);
                busyNs.fetch_add(nanosecondsSince(start), std::memory_order_relaxed);
                continue;
            }
            std::unique_lock lock(sleepMutex);
            workWake.wait(lock, [this] { return stopping.load() || queued[0].load() + queued[1].load() > 0; });
        }
    }

    void wait(const detail::Task& task) {
        if (task.done.load(std::memory_order_acquire)) {
            return;
        }
        const bool background = task.priority == JobPriority::Background;
        const int worker = self();
        const bool main = isMainThread() && worker < 0;
        const Clock::time_point start = Clock::now();
        waiters.fetch_add(1);
        while (!task.done.load(std::memory_order_acquire) && started.load() && !stopping.load()) {
            if (TaskPtr other = findWork(worker, background)) {
                execute(other);
                continue;
            }
            std::unique_lock lock(sleepMutex);
            waitWake.wait_for(lock, std::chrono::milliseconds(50), [&] {
                return task.done.load() || stopping.load() || queued[0].load() > 0 ||
                       (background && queued[1].load() > 0);
            });
        }
        waiters.fetch_sub(1);
        if (main) {
            mainWaitNs.fetch_add(nanosecondsSince(start), std::memory_order_relaxed);
        }
    }

    TaskHandle schedule(std::function<void()> fn, const TaskHandle* dependencies, std::size_t count,
                        JobPriority priority);
};

int Jobs::defaultWorkers() noexcept {
    const unsigned cores = std::thread::hardware_concurrency();
    const int workers = cores > 1 ? static_cast<int>(cores) - 1 : 1;
    return std::clamp(workers, 1, 8);
}

Jobs::Jobs() : m_impl(std::make_unique<Impl>()) {}

Jobs::~Jobs() {
    stop();
}

TaskHandle Jobs::Impl::schedule(std::function<void()> fn, const TaskHandle* dependencies, std::size_t count,
                                JobPriority priority) {
    ensureStarted();
    auto task = std::make_shared<detail::Task>();
    task->fn = std::move(fn);
    task->priority = priority;
    for (std::size_t i = 0; i < count; ++i) {
        const std::shared_ptr<detail::Task>& dependency = dependencies[i].m_task;
        if (dependency == nullptr) {
            continue;
        }
        const std::lock_guard lock(dependency->mutex);
        if (!dependency->finished) {
            task->pending.fetch_add(1);
            dependency->dependents.push_back(task);
        }
    }
    TaskHandle handle(task);
    if (task->pending.fetch_sub(1) == 1) {
        push(std::move(task));
    }
    return handle;
}

TaskHandle Jobs::schedule(std::function<void()> fn, std::initializer_list<TaskHandle> dependencies,
                          JobPriority priority) {
    return m_impl->schedule(std::move(fn), dependencies.begin(), dependencies.size(), priority);
}

TaskHandle Jobs::schedule(std::function<void()> fn, const std::vector<TaskHandle>& dependencies, JobPriority priority) {
    return m_impl->schedule(std::move(fn), dependencies.data(), dependencies.size(), priority);
}

void Jobs::wait(const TaskHandle& task) {
    if (task.m_task != nullptr) {
        m_impl->wait(*task.m_task);
    }
}

void Jobs::waitAll(const std::vector<TaskHandle>& tasks) {
    for (const TaskHandle& task : tasks) {
        wait(task);
    }
}

void Jobs::parallelFor(std::size_t count, std::size_t grain, const std::function<void(std::size_t, std::size_t)>& fn,
                       JobPriority priority) {
    if (count == 0) {
        return;
    }
    grain = std::max<std::size_t>(grain, 1);
    const std::size_t chunks = (count + grain - 1) / grain;
    m_impl->ensureStarted();
    const std::size_t helpers = std::min(chunks - 1, static_cast<std::size_t>(std::max(m_impl->workerCount.load(), 0)));
    if (helpers == 0) {
        fn(0, count);
        return;
    }
    // Куски раздаёт счётчик: помощники и этот поток берут следующий, пока они есть. Первое исключение
    // останавливает раздачу и выходит из parallelFor в этом потоке, когда все помощники закончили.
    std::atomic<std::size_t> next{0};
    std::mutex errorMutex;
    std::exception_ptr error;
    const auto body = [&] {
        for (;;) {
            const std::size_t chunk = next.fetch_add(1);
            if (chunk >= chunks) {
                return;
            }
            const std::size_t begin = chunk * grain;
            try {
                fn(begin, std::min(count, begin + grain));
            } catch (...) {
                const std::lock_guard lock(errorMutex);
                if (!error) {
                    error = std::current_exception();
                }
                next.store(chunks);
                return;
            }
        }
    };
    std::vector<TaskHandle> tasks;
    tasks.reserve(helpers);
    for (std::size_t i = 0; i < helpers; ++i) {
        tasks.push_back(schedule(body, {}, priority));
    }
    body();
    waitAll(tasks);
    if (error) {
        std::rethrow_exception(error);
    }
}

void Jobs::setWorkers(int workers) {
    stop();
    const std::lock_guard lock(m_impl->control);
    m_impl->configured = std::max(workers, 0);
}

int Jobs::workers() const noexcept {
    const int running = m_impl->workerCount.load();
    if (running > 0) {
        return running;
    }
    return m_impl->configured > 0 ? m_impl->configured : defaultWorkers();
}

void Jobs::stop() {
    m_impl->stop();
}

JobStats Jobs::stats() const {
    JobStats stats;
    stats.workers = workers();
    stats.executed = m_impl->executed.load(std::memory_order_relaxed);
    stats.stolen = m_impl->stolen.load(std::memory_order_relaxed);
    stats.waitNs = m_impl->mainWaitNs.load(std::memory_order_relaxed);
    stats.queued = m_impl->queued[0].load() + m_impl->queued[1].load();
    // Список счётчиков меняется только при запуске и остановке (под control).
    const std::lock_guard lock(m_impl->control);
    for (const auto& busy : m_impl->busy) {
        stats.busyNs.push_back(busy->load(std::memory_order_relaxed));
    }
    // Потоки ещё не запущены (запускает первая задача) — по нулю на каждый.
    stats.busyNs.resize(std::max(stats.busyNs.size(), static_cast<std::size_t>(stats.workers)), 0);
    return stats;
}

Jobs& jobs() noexcept {
    static Jobs instance;
    return instance;
}

void setMainThread() noexcept {
    g_mainThread.store(std::this_thread::get_id());
    g_mainThreadSet.store(true);
}

bool isMainThread() noexcept {
    return !g_mainThreadSet.load() || g_mainThread.load() == std::this_thread::get_id();
}

#if !defined(NDEBUG)
void assertMainThread() noexcept {
    if (!isMainThread()) {
        RCCFRG_LOG_ERROR("core", "Игровое состояние, JavaScript или реестр ресурсов — не из главного потока");
        flushLog();
        std::terminate();
    }
}
#endif

} // namespace rccfrg::core
