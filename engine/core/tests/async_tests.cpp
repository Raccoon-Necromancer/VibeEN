#include <rccfrg/core/async.hpp>
#include <rccfrg/core/file.hpp>
#include <rccfrg/test/temp_folder.hpp>

#include <doctest/doctest.h>

#include <atomic>
#include <condition_variable>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using namespace rccfrg::core;

namespace {

using rccfrg::test::TempFolder;

std::string writeText(const std::filesystem::path& path, const std::string& content) {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream(path, std::ios::binary) << content;
    return utf8Path(path);
}

std::string text(const Bytes& bytes) {
    return {bytes.begin(), bytes.end()};
}

// Колбэки главного потока — пока не выполнится условие (не дольше 5 с).
template <typename Condition> bool pumpUntil(Condition done) {
    for (int i = 0; i < 500 && !done(); ++i) {
        pumpCompletions();
        if (!done()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
    }
    pumpCompletions();
    return done();
}

// Занять поток ввода-вывода, пока тест не отпустит: запросы встают в очередь.
class IoGate {
public:
    IoGate() {
        detail::submitIo(ReadPriority::Now, [this] {
            std::unique_lock lock(m_mutex);
            m_entered = true;
            m_wake.notify_all();
            m_wake.wait(lock, [this] { return m_open; });
            m_left = true;
            m_wake.notify_all();
        });
        std::unique_lock lock(m_mutex);
        m_wake.wait(lock, [this] { return m_entered; });
    }
    IoGate(const IoGate&) = delete;
    IoGate& operator=(const IoGate&) = delete;
    // Задача потока ввода-вывода держит ссылку на объект: деструктор ждёт, пока она выйдет.
    ~IoGate() {
        open();
        std::unique_lock lock(m_mutex);
        m_wake.wait(lock, [this] { return m_left; });
    }
    void open() {
        const std::lock_guard lock(m_mutex);
        m_open = true;
        m_wake.notify_all();
    }

private:
    std::mutex m_mutex;
    std::condition_variable m_wake;
    bool m_entered = false;
    bool m_open = false;
    bool m_left = false;
};

} // namespace

TEST_CASE("Асинхронное чтение: колбэк — в главном потоке, в pumpCompletions") {
    const TempFolder folder("rccfrg_async_read");
    const std::string path = writeText(folder / "a.json", "{\"a\": 1}");
    const std::thread::id mainThread = std::this_thread::get_id();
    std::thread::id callbackThread;
    std::string got;
    Future<Done> chain = readFileAsync(path).then([&](Future<Bytes>& done) {
        callbackThread = std::this_thread::get_id();
        REQUIRE(done.ok());
        got = text(done.get());
    });
    // Без pumpCompletions колбэк не вызывается, даже когда файл уже прочитан.
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    CHECK(got.empty());
    REQUIRE(pumpUntil([&] { return chain.ready(); }));
    CHECK(got == "{\"a\": 1}");
    CHECK(callbackThread == mainThread);
    CHECK(chain.ok());
}

TEST_CASE("Асинхронное чтение: ошибка — текст с путём, wait без кадра") {
    const TempFolder folder("rccfrg_async_missing");
    const std::string path = utf8Path(folder / "nope.json");
    Future<Bytes> read = readFileAsync(path);
    read.wait();
    REQUIRE(read.failed());
    CHECK(read.error().find("nope.json") != std::string::npos);

    Future<Bytes> ready = Future<Bytes>::resolved({1, 2});
    CHECK(ready.ok());
    CHECK(ready.get().size() == 2);
}

TEST_CASE("Порядок: «нужно сейчас» — впереди предзагрузки, колбэки — по порядку результатов") {
    const TempFolder folder("rccfrg_async_order");
    const std::string a = writeText(folder / "a.txt", "a");
    const std::string b = writeText(folder / "b.txt", "b");
    const std::string c = writeText(folder / "c.txt", "c");
    std::vector<std::string> order;
    std::vector<Future<Done>> reads;
    {
        IoGate gate;
        for (const auto& [path, priority] : {std::pair{a, ReadPriority::Prefetch}, std::pair{b, ReadPriority::Prefetch},
                                             std::pair{c, ReadPriority::Now}}) {
            reads.push_back(readFileAsync(path, priority).then([&order](Future<Bytes>& done) {
                order.push_back(text(done.get()));
            }));
        }
    }
    REQUIRE(pumpUntil([&] { return order.size() == 3; }));
    CHECK(order == std::vector<std::string>{"c", "a", "b"});
}

TEST_CASE("Отмена: брошенное обещание — файл не читается, колбэк не вызывается") {
    const TempFolder folder("rccfrg_async_cancel");
    const std::string path = writeText(folder / "x.txt", "x");
    bool called = false;
    std::uint64_t readsBefore = 0;
    Future<Bytes> kept;
    {
        IoGate gate;
        readsBefore = asyncStats().reads;
        {
            Future<Done> dropped = readFileAsync(path).then([&](Future<Bytes>&) { called = true; });
        } // удалено до чтения
        Future<Bytes> cancelled = readFileAsync(path);
        cancelled.cancel();
        kept = readFileAsync(path); // следующий запрос идёт как обычно
    }
    kept.wait();
    CHECK(kept.ok());
    pumpCompletions();
    CHECK_FALSE(called);
    CHECK(asyncStats().reads == readsBefore + 1); // прочитан только kept
}

TEST_CASE("Фоновая работа: результат, исключение — ошибка, цепочка чтение → разбор") {
    const std::thread::id mainThread = std::this_thread::get_id();
    Future<std::thread::id> where = runInBackground([] { return std::this_thread::get_id(); });
    where.wait();
    REQUIRE(where.ok());
    CHECK(where.get() != mainThread);

    Future<int> broken = runInBackground([]() -> int { throw std::runtime_error("сломалось"); });
    broken.wait();
    REQUIRE(broken.failed());
    CHECK(broken.error() == "сломалось");

    const TempFolder folder("rccfrg_async_chain");
    const std::string path = writeText(folder / "n.txt", "12345");
    Future<std::size_t> parsed = readFileAsync(path).then(
        [](Future<Bytes>& done) { return runInBackground([bytes = done.take()] { return bytes.size() * 2; }); });
    parsed.wait();
    REQUIRE(parsed.ok());
    CHECK(parsed.get() == 10);

    // Ошибка чтения доходит до конца цепочки, если колбэк её передаёт.
    Future<int> failedChain = readFileAsync(utf8Path(folder / "nope.txt")).then([](Future<Bytes>& done) -> Future<int> {
        if (done.failed()) {
            return Future<int>::failure(done.error());
        }
        return Future<int>::resolved(1);
    });
    failedChain.wait();
    REQUIRE(failedChain.failed());
    CHECK(failedChain.error().find("nope.txt") != std::string::npos);
}

TEST_CASE("Группа: значения по порядку, первая ошибка — ошибка группы") {
    const TempFolder folder("rccfrg_async_group");
    std::vector<std::string> paths;
    paths.reserve(8);
    for (int i = 0; i < 8; ++i) {
        paths.push_back(writeText(folder / ("f" + std::to_string(i) + ".txt"), std::to_string(i)));
    }
    std::vector<Future<Bytes>> reads;
    reads.reserve(paths.size());
    for (const std::string& path : paths) {
        reads.push_back(readFileAsync(path, ReadPriority::Prefetch));
    }
    Future<std::vector<Bytes>> all = whenAll(std::move(reads));
    all.wait();
    REQUIRE(all.ok());
    REQUIRE(all.get().size() == 8);
    for (int i = 0; i < 8; ++i) {
        CHECK(text(all.get()[static_cast<std::size_t>(i)]) == std::to_string(i));
    }

    std::vector<Future<Bytes>> withMissing;
    withMissing.push_back(readFileAsync(paths[0]));
    withMissing.push_back(readFileAsync(utf8Path(folder / "missing.txt")));
    withMissing.push_back(readFileAsync(paths[1]));
    Future<std::vector<Bytes>> broken = whenAll(std::move(withMissing));
    broken.wait();
    REQUIRE(broken.failed());
    CHECK(broken.error().find("missing.txt") != std::string::npos);

    Future<std::vector<Bytes>> empty = whenAll(std::vector<Future<Bytes>>{});
    CHECK(empty.ok());

    // Отмена группы: брошенная группа не зовёт колбэк.
    bool called = false;
    {
        IoGate gate;
        std::vector<Future<Bytes>> late;
        late.push_back(readFileAsync(paths[2]));
        late.push_back(readFileAsync(paths[3]));
        Future<Done> dropped = whenAll(std::move(late)).then([&](Future<std::vector<Bytes>>&) { called = true; });
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    pumpCompletions();
    CHECK_FALSE(called);
}

TEST_CASE("Остановка потоков: stopAsync, следующий запрос запускает их снова") {
    const TempFolder folder("rccfrg_async_stop");
    const std::string path = writeText(folder / "s.txt", "s");
    stopAsync();
    Future<Bytes> read = readFileAsync(path);
    read.wait();
    CHECK(read.ok());
    stopAsync();
    stopAsync(); // уже остановлены — ничего
}
