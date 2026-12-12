#pragma once

// Планировщик задач (шаг M12d, решение 2 плана M12): мелкие независимые работы — на всех ядрах.
//
//   core::TaskHandle decode = core::jobs().schedule([&] { image = decodePng(bytes); });
//   core::TaskHandle atlas = core::jobs().schedule([&] { build(image); }, {decode});   // после decode
//   core::jobs().wait(atlas);                                                             // ждущий сам работает
//   core::jobs().parallelFor(files.size(), 4, [&](std::size_t begin, std::size_t end) { … });
//
// Рабочих потоков — на один меньше, чем ядер, но от 1 до 8. У каждого своя очередь под мьютексом: свои задачи поток
// берёт с конца (последняя поставленная — в кэше), чужие крадёт с начала (самые старые — крупные куски работы).
// Задачи главного и посторонних потоков идут в общую очередь. Приоритеты: «кадр» (Frame — нужно скоро: разбор
// карты, картинки, атлас) идёт впереди «фона» (Background — автосохранение, «Проверка», сжатие при сборке игры):
// долгая фоновая работа не задерживает кадр. Ждущий поток (wait, parallelFor) не спит, а выполняет задачи сам —
// «кадр», а если ждёт фоновую — любые.
//
// Задача работает только со своими данными: игровое состояние и JavaScript — только в главном потоке
// (assertMainThread проверяет это в отладочной сборке). Результат в главный поток приходит обещанием
// (core::runInBackground, Future::then — core/async.hpp). Исключение из задачи не выпускается: текст — в лог,
// затем std::terminate. Каждая задача получает кадровую арену своего потока с меткой: после задачи арена
// откатывается (core/frame_arena.hpp).

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <memory>
#include <vector>

namespace rccfrg::core {

enum class JobPriority : std::uint8_t {
    Frame, // «кадр»: нужно к ближайшим кадрам
    Background, // «фон»: долгая работа, которая может подождать
};

namespace detail {
struct Task;
} // namespace detail

// Поставленная задача. Копия — та же задача; пустой хэндл — valid() ложно (как задача, которая уже выполнена).
class TaskHandle {
public:
    TaskHandle() = default;
    [[nodiscard]] bool valid() const noexcept { return m_task != nullptr; }
    // Выполнена (пустой — тоже).
    [[nodiscard]] bool done() const noexcept;

private:
    friend class Jobs;
    explicit TaskHandle(std::shared_ptr<detail::Task> task) : m_task(std::move(task)) {}
    std::shared_ptr<detail::Task> m_task;
};

// Счётчики (строка «Задачи» на F3, сводка профайлера).
struct JobStats {
    int workers = 0; // рабочих потоков
    std::uint64_t executed = 0; // задач выполнено с запуска (всеми потоками, и ждущими)
    std::uint64_t stolen = 0; // из них украдено у других рабочих потоков
    std::uint64_t waitNs = 0; // главный поток ждал задач (wait, parallelFor), с запуска
    std::size_t queued = 0; // задач в очередях сейчас
    std::vector<std::uint64_t> busyNs; // время работы каждого рабочего потока с запуска (по одному на поток)
};

class Jobs {
public:
    // Рабочих потоков по умолчанию: ядер − 1, от 1 до 8.
    [[nodiscard]] static int defaultWorkers() noexcept;

    Jobs();
    Jobs(const Jobs&) = delete;
    Jobs& operator=(const Jobs&) = delete;
    ~Jobs();

    // Поставить задачу: она начнётся, когда выполнятся все dependencies (пустые хэндлы не ждутся).
    TaskHandle schedule(std::function<void()> fn, std::initializer_list<TaskHandle> dependencies = {},
                        JobPriority priority = JobPriority::Frame);
    TaskHandle schedule(std::function<void()> fn, const std::vector<TaskHandle>& dependencies,
                        JobPriority priority = JobPriority::Frame);

    // Ждать задачу, выполняя другие. После stop — не ждёт.
    void wait(const TaskHandle& task);
    void waitAll(const std::vector<TaskHandle>& tasks);

    // fn(begin, end) по кускам [0, count) не больше grain: куски идут на рабочих потоках и в этом потоке, вызов
    // возвращается, когда выполнены все.
    void parallelFor(std::size_t count, std::size_t grain, const std::function<void(std::size_t, std::size_t)>& fn,
                     JobPriority priority = JobPriority::Frame);

    // Число рабочих потоков (0 — по умолчанию). Потоки пересоздаются при следующей задаче (тесты).
    void setWorkers(int workers);
    [[nodiscard]] int workers() const noexcept;

    // Остановить рабочие потоки, дождавшись начатых задач; задачи в очередях пропадают. Следующая задача запустит
    // потоки снова.
    void stop();

    [[nodiscard]] JobStats stats() const;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

// Планировщик программы.
[[nodiscard]] Jobs& jobs() noexcept;

// --- главный поток -------------------------------------------------------------------------------

// Отметить этот поток главным (плеер и редактор — в начале main). Пока не отмечен — главным считается любой.
void setMainThread() noexcept;
[[nodiscard]] bool isMainThread() noexcept;
// Отладочная сборка: не главный поток — строка в лог и std::terminate. Игровое состояние, JavaScript, реестр
// ресурсов и колбэки обещаний — только в главном потоке.
#if defined(NDEBUG)
inline void assertMainThread() noexcept {}
#else
void assertMainThread() noexcept;
#endif

} // namespace rccfrg::core
