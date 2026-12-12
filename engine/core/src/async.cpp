#include <rccfrg/core/async.hpp>

#include <rccfrg/core/file.hpp>
#include <rccfrg/core/log.hpp>

#include <condition_variable>
#include <deque>
#include <thread>

namespace rccfrg::core {

namespace detail {

void StateBase::cancel() {
    std::function<void()> continuation;
    std::vector<std::shared_ptr<StateBase>> upstream;
    {
        const std::lock_guard lock(m_mutex);
        if (m_cancelled.load(std::memory_order_relaxed)) {
            return;
        }
        m_cancelled.store(true, std::memory_order_release);
        continuation = std::move(m_continuation);
        m_continuation = nullptr;
        upstream = std::move(m_upstream);
        m_upstream.clear();
    }
    for (const std::shared_ptr<StateBase>& state : upstream) {
        state->cancel();
    }
    // continuation удаляется здесь, без блокировки: в нём могут быть последние ссылки на другие состояния.
}

void StateBase::cancelUpstream() {
    std::vector<std::shared_ptr<StateBase>> upstream;
    {
        const std::lock_guard lock(m_mutex);
        upstream = std::move(m_upstream);
        m_upstream.clear();
    }
    for (const std::shared_ptr<StateBase>& state : upstream) {
        state->cancel();
    }
}

void StateBase::setContinuation(std::function<void()> continuation) {
    {
        const std::lock_guard lock(m_mutex);
        if (m_cancelled.load(std::memory_order_relaxed)) {
            return;
        }
        if (!m_ready.load(std::memory_order_relaxed)) {
            m_continuation = std::move(continuation);
            return;
        }
    }
    postToMain(std::move(continuation));
}

void StateBase::addUpstream(std::shared_ptr<StateBase> upstream) {
    {
        const std::lock_guard lock(m_mutex);
        if (!m_cancelled.load(std::memory_order_relaxed)) {
            if (!m_ready.load(std::memory_order_relaxed)) {
                m_upstream.push_back(std::move(upstream));
            }
            return;
        }
    }
    upstream->cancel(); // этот результат уже не нужен — и запрос, из которого он получается
}

void StateBase::markReady() {
    std::function<void()> continuation;
    std::vector<std::shared_ptr<StateBase>> upstream;
    {
        const std::lock_guard lock(m_mutex);
        m_ready.store(true, std::memory_order_release);
        if (!m_cancelled.load(std::memory_order_relaxed)) {
            continuation = std::move(m_continuation);
        }
        m_continuation = nullptr;
        upstream = std::move(m_upstream); // результат есть — запросы, из которых он получен, больше не нужны
        m_upstream.clear();
    }
    if (continuation) {
        postToMain(std::move(continuation));
    } else {
        signalReady(); // результат без колбэка — его может ждать Future::wait
    }
}

} // namespace detail

namespace {

// Поток ввода-вывода (одна очередь с приоритетами; запускается с первым чтением) и очередь колбэков главного потока.
// Фоновая работа — задачи планировщика (core/jobs.hpp).
class Runtime {
public:
    Runtime() = default;
    Runtime(const Runtime&) = delete;
    Runtime& operator=(const Runtime&) = delete;
    ~Runtime() { stop(); }

    void submitIo(ReadPriority priority, std::function<void()> job) {
        {
            const std::lock_guard lock(m_mutex);
            startLocked();
            (priority == ReadPriority::Now ? m_ioNow : m_ioLater).push_back(std::move(job));
        }
        m_ioWake.notify_one();
    }

    void postToMain(std::function<void()> callback) {
        {
            const std::lock_guard lock(m_mainMutex);
            m_main.push_back(std::move(callback));
            ++m_signals;
        }
        m_mainWake.notify_all();
    }

    void signalReady() {
        {
            const std::lock_guard lock(m_mainMutex);
            ++m_signals;
        }
        m_mainWake.notify_all();
    }

    std::uint64_t signals() {
        const std::lock_guard lock(m_mainMutex);
        return m_signals;
    }

    std::size_t pump() {
        std::size_t done = 0;
        // Пачка — массив, который живёт между кадрами (M12d): обмен с очередью и очистка без выделений памяти.
        // Колбэк может ждать обещание (Future::wait) — вложенный вызов берёт свою пачку.
        std::vector<std::function<void()>> nested;
        std::vector<std::function<void()>>& batch = m_pumping ? nested : m_batch;
        const bool outer = !m_pumping;
        m_pumping = true;
        // Колбэк может поставить новые (цепочка then): они выполняются в том же вызове, но не дольше
        // ограничения — бесконечная цепочка не останавливает кадр навсегда.
        for (int round = 0; round < 64; ++round) {
            {
                const std::lock_guard lock(m_mainMutex);
                if (m_main.empty()) {
                    break;
                }
                batch.swap(m_main);
            }
            for (std::function<void()>& callback : batch) {
                callback();
                ++done;
            }
            batch.clear();
        }
        if (outer) {
            m_pumping = false;
        }
        return done;
    }

    void waitForMain(std::uint64_t seen, int timeoutMs) {
        std::unique_lock lock(m_mainMutex);
        m_mainWake.wait_for(lock, std::chrono::milliseconds(timeoutMs),
                            [this, seen] { return !m_main.empty() || m_signals != seen; });
    }

    AsyncStats stats() {
        AsyncStats result;
        const std::lock_guard lock(m_mutex);
        result.ioQueued = m_ioNow.size() + m_ioLater.size();
        result.busy = m_busy;
        result.reads = m_reads;
        return result;
    }

    void countRead() {
        const std::lock_guard lock(m_mutex);
        ++m_reads;
    }

    void stop() {
        stopThreads();
        // Колбэки, которые не успели выполниться, — тоже: в них могут быть хэндлы ресурсов (реестр удаляется после
        // stopAsync, а очередь главного потока — только при выходе из программы).
        std::vector<std::function<void()>> dropped;
        {
            const std::lock_guard lock(m_mainMutex);
            dropped.swap(m_main);
        }
    }

private:
    void stopThreads() {
        std::vector<std::thread> threads;
        {
            const std::lock_guard lock(m_mutex);
            if (!m_started) {
                return;
            }
            m_stopping = true;
            m_ioNow.clear();
            m_ioLater.clear();
            threads = std::move(m_threads);
            m_threads.clear();
        }
        m_ioWake.notify_all();
        for (std::thread& thread : threads) {
            thread.join();
        }
        const std::lock_guard lock(m_mutex);
        m_started = false;
        m_stopping = false;
    }

    void startLocked() {
        if (m_started) {
            return;
        }
        m_started = true;
        m_threads.emplace_back([this] { ioLoop(); });
    }

    void ioLoop() {
        const FileThreadScope fileThread; // чтение идёт через SDL — поток не SDL
        setLogThreadName("io");
        std::unique_lock lock(m_mutex);
        for (;;) {
            m_ioWake.wait(lock, [this] { return m_stopping || !m_ioNow.empty() || !m_ioLater.empty(); });
            if (m_stopping) {
                return;
            }
            std::deque<std::function<void()>>& queue = m_ioNow.empty() ? m_ioLater : m_ioNow;
            std::function<void()> job = std::move(queue.front());
            queue.pop_front();
            ++m_busy;
            lock.unlock();
            job();
            job = nullptr; // захваченное удаляется вне блокировки
            lock.lock();
            --m_busy;
        }
    }

    std::mutex m_mutex;
    std::condition_variable m_ioWake;
    std::deque<std::function<void()>> m_ioNow;
    std::deque<std::function<void()>> m_ioLater;
    std::vector<std::thread> m_threads;
    std::size_t m_busy = 0;
    std::uint64_t m_reads = 0;
    bool m_started = false;
    bool m_stopping = false;

    std::mutex m_mainMutex;
    std::condition_variable m_mainWake;
    std::vector<std::function<void()>> m_main;
    std::vector<std::function<void()>> m_batch; // пачка pump (только главный поток)
    bool m_pumping = false;
    std::uint64_t m_signals = 0; // результаты и колбэки — для Future::wait
};

Runtime& runtime() {
    static Runtime instance;
    return instance;
}

} // namespace

namespace detail {

void postToMain(std::function<void()> callback) {
    runtime().postToMain(std::move(callback));
}

void submitIo(ReadPriority priority, std::function<void()> job) {
    runtime().submitIo(priority, std::move(job));
}

void submitWork(std::function<void()> job, JobPriority priority) {
    (void)jobs().schedule(std::move(job), {}, priority);
}

std::uint64_t readySignals() {
    return runtime().signals();
}

void waitForMainWork(std::uint64_t seen, int timeoutMs) {
    runtime().waitForMain(seen, timeoutMs);
}

void signalReady() {
    runtime().signalReady();
}

} // namespace detail

std::size_t pumpCompletions() {
    return runtime().pump();
}

Future<Bytes> readFileAsync(std::string path, ReadPriority priority) {
    auto state = std::make_shared<detail::State<Bytes>>();
    std::weak_ptr<detail::State<Bytes>> weak = state;
    detail::submitIo(priority, [weak, path = std::move(path)] {
        std::shared_ptr<detail::State<Bytes>> target = weak.lock();
        if (target == nullptr || target->cancelled()) {
            return; // обещание брошено — файл не читается
        }
        std::string error;
        std::optional<Bytes> bytes = readFile(path, error);
        runtime().countRead();
        if (bytes) {
            target->resolve(std::move(*bytes));
        } else {
            target->reject(path + ": " + error);
        }
    });
    return Future<Bytes>(std::move(state));
}

Future<StampedBytes> readStampedFileAsync(std::string path, ReadPriority priority) {
    auto state = std::make_shared<detail::State<StampedBytes>>();
    std::weak_ptr<detail::State<StampedBytes>> weak = state;
    detail::submitIo(priority, [weak, path = std::move(path)] {
        std::shared_ptr<detail::State<StampedBytes>> target = weak.lock();
        if (target == nullptr || target->cancelled()) {
            return;
        }
        const std::optional<std::int64_t> modified = fileModifiedTime(path);
        std::string error;
        std::optional<Bytes> bytes = readFile(path, error);
        runtime().countRead();
        if (bytes) {
            target->resolve(StampedBytes{std::move(*bytes), modified});
        } else {
            target->reject(path + ": " + error);
        }
    });
    return Future<StampedBytes>(std::move(state));
}

AsyncStats asyncStats() {
    AsyncStats stats = runtime().stats();
    stats.workQueued = jobs().stats().queued;
    return stats;
}

void stopAsync() {
    runtime().stop();
    jobs().stop();
}

} // namespace rccfrg::core
