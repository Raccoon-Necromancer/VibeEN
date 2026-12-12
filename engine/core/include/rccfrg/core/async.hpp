#pragma once

// Асинхронное чтение и фоновая работа (шаг M12b, решение 4 плана M12).
//
//   core::readFileAsync("project://data/maps/meadow.json")             // запрос возвращается сразу
//       .then([](core::Future<core::Bytes>& done) {                     // колбэк — в главном потоке
//           if (done.failed()) { … done.error() … }
//           return core::runInBackground([bytes = done.take()] { return parse(bytes); });
//       })
//       .then([](core::Future<Map>& parsed) { … });
//
// Чтение идёт в одном потоке ввода-вывода (диск всё равно читает по очереди): запросы «нужно сейчас» — впереди
// предзагрузки. Разбор JSON и декодирование картинок — runInBackground: задача планировщика (core/jobs.hpp, с M12d;
// до него — два фоновых потока), приоритет «кадр» или «фон». Функция работает только с копиями данных (игровое
// состояние и JavaScript — только в главном потоке). Чтение с диска остаётся на потоке ввода-вывода: блокирующее
// чтение на рабочем потоке остановило бы кражу задач.
//
// Колбэки then вызываются в главном потоке — в pumpCompletions() в начале кадра плеера и редактора (там, где кадра
// нет — тесты, командная строка, — Future::wait). Брошенное обещание (Future удалён, не дождавшись результата)
// отменяет запрос: работа, которая ещё не началась, не идёт, а результат пропадает — колбэк не вызывается.

#include <rccfrg/core/jobs.hpp>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace rccfrg::core {

using Bytes = std::vector<std::uint8_t>;

// Чтение: Now — нужно к ближайшему кадру (карта, на которую идёт переход), Prefetch — заранее (картинки окон
// редактора, файлы проекта на будущее).
enum class ReadPriority : unsigned char { Now, Prefetch };

// Результат без значения (then с колбэком, который ничего не возвращает).
struct Done {};

template <typename T> class Future;
template <typename T> Future<std::vector<T>> whenAll(std::vector<Future<T>> futures);

namespace detail {

// Поставить колбэк в очередь главного потока (выполнит pumpCompletions).
void postToMain(std::function<void()> callback);
// Пришёл результат без колбэка: разбудить Future::wait.
void signalReady();
// Работа в потоке ввода-вывода и задачей планировщика.
void submitIo(ReadPriority priority, std::function<void()> job);
void submitWork(std::function<void()> job, JobPriority priority);
// Счётчик сигналов главному потоку: растёт, когда приходит результат или колбэк (Future::wait).
[[nodiscard]] std::uint64_t readySignals();
// Подождать не дольше timeoutMs, пока счётчик сигналов не уйдёт от seen (seen — до проверки результата: сигнал
// между проверкой и ожиданием не теряется).
void waitForMainWork(std::uint64_t seen, int timeoutMs);

class StateBase {
public:
    StateBase() = default;
    StateBase(const StateBase&) = delete;
    StateBase& operator=(const StateBase&) = delete;
    virtual ~StateBase() = default;

    [[nodiscard]] bool ready() const noexcept { return m_ready.load(std::memory_order_acquire); }
    [[nodiscard]] bool cancelled() const noexcept { return m_cancelled.load(std::memory_order_acquire); }
    // Отменить: колбэк не вызывается, работа, которая ещё не началась, не идёт. Отмена идёт и вверх по цепочке —
    // к запросам, из которых этот результат получается.
    void cancel();
    // Отменить только запросы вверх по цепочке (whenAll после первой ошибки: остальные не нужны).
    void cancelUpstream();
    // Колбэк главного потока, когда результат готов (если уже готов — в следующем pumpCompletions).
    void setContinuation(std::function<void()> continuation);
    // Запрос, из которого получается этот результат (then, whenAll): его отменяет cancel.
    void addUpstream(std::shared_ptr<StateBase> upstream);

protected:
    void markReady();

    std::mutex m_mutex;

private:
    std::atomic<bool> m_ready{false};
    std::atomic<bool> m_cancelled{false};
    std::function<void()> m_continuation;
    std::vector<std::shared_ptr<StateBase>> m_upstream;
};

template <typename T> class State final : public StateBase {
public:
    void resolve(T value) {
        {
            const std::lock_guard lock(m_mutex);
            m_value.emplace(std::move(value));
        }
        markReady();
    }
    void reject(std::string error) {
        {
            const std::lock_guard lock(m_mutex);
            m_error = std::move(error);
            m_failed = true;
        }
        markReady();
    }

    // Только когда ready(): после него значение не меняется.
    std::optional<T> m_value;
    std::string m_error;
    bool m_failed = false;
};

template <typename R> struct IsFuture : std::false_type {};
template <typename U> struct IsFuture<Future<U>> : std::true_type {
    using Value = U;
};

// Тип результата then: колбэк вернул Future<U> — Future<U>, ничего — Future<Done>, значение U — Future<U>.
template <typename R> struct ThenResult {
    using Value = R;
};
template <> struct ThenResult<void> {
    using Value = Done;
};
template <typename U> struct ThenResult<Future<U>> {
    using Value = U;
};

} // namespace detail

// Обещание результата. Только перемещается; удалённое до результата — отменяет запрос.
template <typename T> class [[nodiscard]] Future {
public:
    Future() = default;
    explicit Future(std::shared_ptr<detail::State<T>> state) : m_state(std::move(state)) {}
    Future(Future&& other) noexcept = default;
    Future& operator=(Future&& other) noexcept {
        if (this != &other) {
            abandon();
            m_state = std::move(other.m_state);
        }
        return *this;
    }
    Future(const Future&) = delete;
    Future& operator=(const Future&) = delete;
    ~Future() { abandon(); }

    [[nodiscard]] static Future resolved(T value) {
        auto state = std::make_shared<detail::State<T>>();
        state->resolve(std::move(value));
        return Future(std::move(state));
    }
    [[nodiscard]] static Future failure(std::string error) {
        auto state = std::make_shared<detail::State<T>>();
        state->reject(std::move(error));
        return Future(std::move(state));
    }

    [[nodiscard]] bool valid() const noexcept { return m_state != nullptr; }
    // Результат пришёл: значение или ошибка.
    [[nodiscard]] bool ready() const noexcept { return m_state != nullptr && m_state->ready(); }
    [[nodiscard]] bool failed() const noexcept { return ready() && m_state->m_failed; }
    [[nodiscard]] bool ok() const noexcept { return ready() && !m_state->m_failed; }
    // Текст ошибки (failed()).
    [[nodiscard]] const std::string& error() const noexcept { return m_state->m_error; }
    // Значение (ok()).
    [[nodiscard]] T& get() { return *m_state->m_value; }
    [[nodiscard]] T take() { return std::move(*m_state->m_value); }

    // Отменить запрос (результат, если он уже пришёл, остаётся).
    void cancel() {
        if (m_state != nullptr && !m_state->ready()) {
            m_state->cancel();
        }
    }

    // Ждать результата, выполняя колбэки главного потока. Только в главном потоке и там, где кадра нет: тесты,
    // командная строка, выход из программы.
    void wait() {
        while (m_state != nullptr && !m_state->ready()) {
            pumpCompletionsImpl();
            const std::uint64_t seen = detail::readySignals();
            if (!m_state->ready()) {
                detail::waitForMainWork(seen, 10);
            }
        }
    }

    // Колбэк fn(Future<T>& done) — в главном потоке, когда результат пришёл (done.ready()). Возвращает обещание
    // результата колбэка: колбэк вернул Future<U> — его результат, ничего — Done, значение — его. Этот Future
    // становится пустым; удаление возвращённого отменяет и этот запрос. Исключение из колбэка — ошибка обещания.
    template <typename F>
    auto then(F&& fn) -> Future<typename detail::ThenResult<std::invoke_result_t<F, Future&>>::Value> {
        using R = std::invoke_result_t<F, Future&>;
        using U = typename detail::ThenResult<R>::Value;
        auto next = std::make_shared<detail::State<U>>();
        std::shared_ptr<detail::State<T>> source = std::move(m_state);
        if (source == nullptr) {
            next->reject("пустое обещание");
            return Future<U>(std::move(next));
        }
        // Источник держит next (upstream), пока next ждёт; колбэк — слабые ссылки: циклов нет.
        next->addUpstream(source);
        std::weak_ptr<detail::State<T>> weakSource = source;
        std::weak_ptr<detail::State<U>> weakNext = next;
        source->setContinuation([weakSource, weakNext, fn = std::forward<F>(fn)]() mutable {
            std::shared_ptr<detail::State<U>> target = weakNext.lock();
            std::shared_ptr<detail::State<T>> from = weakSource.lock();
            if (target == nullptr || from == nullptr || target->cancelled()) {
                return;
            }
            Future done(std::move(from));
            try {
                if constexpr (std::is_void_v<R>) {
                    fn(done);
                    target->resolve(Done{});
                } else if constexpr (detail::IsFuture<R>::value) {
                    chain(fn(done), target);
                } else {
                    target->resolve(fn(done));
                }
            } catch (const std::exception& e) {
                target->reject(e.what());
            }
            done.release();
        });
        return Future<U>(std::move(next));
    }

private:
    template <typename> friend class Future;
    template <typename U> friend Future<std::vector<U>> whenAll(std::vector<Future<U>> futures);

    // Результат inner — в target (then с колбэком, вернувшим Future).
    template <typename U> static void chain(Future<U> inner, const std::shared_ptr<detail::State<U>>& target) {
        if (!inner.valid()) {
            target->reject("пустое обещание");
            return;
        }
        target->addUpstream(inner.m_state);
        std::weak_ptr<detail::State<U>> weakInner = inner.m_state;
        std::weak_ptr<detail::State<U>> weakTarget = target;
        inner.m_state->setContinuation([weakInner, weakTarget] {
            std::shared_ptr<detail::State<U>> to = weakTarget.lock();
            std::shared_ptr<detail::State<U>> from = weakInner.lock();
            if (to == nullptr || from == nullptr || to->cancelled()) {
                return;
            }
            if (from->m_failed) {
                to->reject(from->m_error);
            } else {
                to->resolve(std::move(*from->m_value));
            }
        });
        inner.release();
    }

    void abandon() {
        if (m_state != nullptr && !m_state->ready()) {
            m_state->cancel();
        }
        m_state.reset();
    }
    // Забыть состояние без отмены (его держит цепочка then).
    void release() noexcept { m_state.reset(); }

    static void pumpCompletionsImpl();

    std::shared_ptr<detail::State<T>> m_state;
};

// Выполнить колбэки главного потока, результаты которых пришли (then). Вызывается в начале кадра плеера и
// редактора. Сколько колбэков выполнено.
std::size_t pumpCompletions();

template <typename T> void Future<T>::pumpCompletionsImpl() {
    (void)pumpCompletions();
}

// Обещание, которое выполняет сам вызывающий, а не чтение или фоновая работа: результат, который собирается по
// частям в главном потоке, тесты. future() — один раз; resolve или reject — один раз, из любого потока.
template <typename T> class Promise {
public:
    Promise() : m_state(std::make_shared<detail::State<T>>()) {}

    [[nodiscard]] Future<T> future() { return Future<T>(m_state); }
    void resolve(T value) { m_state->resolve(std::move(value)); }
    void reject(std::string error) { m_state->reject(std::move(error)); }
    // Обещание брошено: результат уже никому не нужен.
    [[nodiscard]] bool cancelled() const noexcept { return m_state->cancelled(); }

private:
    std::shared_ptr<detail::State<T>> m_state;
};

// Прочитать файл (виртуальный путь или путь диска) в потоке ввода-вывода. Ошибка — failed() и текст в error(),
// в лог не пишется: сообщение собирает тот, кто ждёт результата.
[[nodiscard]] Future<Bytes> readFileAsync(std::string path, ReadPriority priority = ReadPriority::Now);

// Файл и время его изменения (core::fileModifiedTime) — до чтения: изменение во время чтения не теряется (опрос
// файлов реестра ресурсов, шаг M12c).
struct StampedBytes {
    Bytes bytes;
    std::optional<std::int64_t> modified;
};
[[nodiscard]] Future<StampedBytes> readStampedFileAsync(std::string path, ReadPriority priority = ReadPriority::Now);

// Выполнить fn() задачей планировщика (рабочий поток). Исключение из fn — ошибка обещания (текст — what()).
template <typename F>
[[nodiscard]] auto runInBackground(F&& fn,
                                   JobPriority priority = JobPriority::Frame) -> Future<std::invoke_result_t<F>> {
    using R = std::invoke_result_t<F>;
    auto state = std::make_shared<detail::State<R>>();
    std::weak_ptr<detail::State<R>> weak = state;
    detail::submitWork(
        [weak, fn = std::forward<F>(fn)]() mutable {
            std::shared_ptr<detail::State<R>> target = weak.lock();
            if (target == nullptr || target->cancelled()) {
                return; // обещание брошено — работа не нужна
            }
            try {
                target->resolve(fn());
            } catch (const std::exception& e) {
                target->reject(e.what());
            }
        },
        priority);
    return Future<R>(std::move(state));
}

// Все обещания группы: значения по порядку; первая ошибка — ошибка группы (остальные отменяются). Удаление
// результата отменяет все запросы группы.
template <typename T> [[nodiscard]] Future<std::vector<T>> whenAll(std::vector<Future<T>> futures) {
    auto result = std::make_shared<detail::State<std::vector<T>>>();
    if (futures.empty()) {
        result->resolve({});
        return Future<std::vector<T>>(std::move(result));
    }
    struct Group {
        std::vector<std::optional<T>> values;
        std::size_t left = 0;
        bool finished = false;
    };
    auto group = std::make_shared<Group>();
    group->values.resize(futures.size());
    group->left = futures.size();
    std::weak_ptr<detail::State<std::vector<T>>> weak = result;
    std::vector<Future<Done>> links;
    for (std::size_t i = 0; i < futures.size(); ++i) {
        // Колбэки — в главном потоке, по одному: группу никто не трогает одновременно.
        links.push_back(futures[i].then([group, weak, i](Future<T>& done) {
            std::shared_ptr<detail::State<std::vector<T>>> target = weak.lock();
            if (group->finished || target == nullptr || target->cancelled()) {
                return;
            }
            if (done.failed()) {
                group->finished = true;
                target->cancelUpstream(); // остальные запросы группы не нужны (до reject: он забывает их)
                target->reject(done.error());
                return;
            }
            group->values[i].emplace(done.take());
            if (--group->left == 0) {
                group->finished = true;
                std::vector<T> values;
                values.reserve(group->values.size());
                for (std::optional<T>& value : group->values) {
                    values.push_back(std::move(*value));
                }
                target->resolve(std::move(values));
            }
        }));
    }
    // Звенья держит сама группа: пока результат жив, они не отменяются; его отмена отменяет и их.
    for (Future<Done>& link : links) {
        result->addUpstream(link.m_state);
        link.release();
    }
    return Future<std::vector<T>>(std::move(result));
}

// Сколько работы ждёт и идёт (для панели отладки и тестов).
struct AsyncStats {
    std::size_t ioQueued = 0; // чтений в очереди
    std::size_t workQueued = 0; // задач планировщика в очередях
    std::size_t busy = 0; // поток ввода-вывода сейчас читает (0 или 1)
    std::uint64_t reads = 0; // прочитано файлов с запуска
};
[[nodiscard]] AsyncStats asyncStats();

// Остановить поток ввода-вывода и рабочие потоки планировщика, дождавшись начатой работы (очереди пропадают). Плеер
// и редактор вызывают её при выходе; следующий запрос запустит потоки снова.
void stopAsync();

} // namespace rccfrg::core
