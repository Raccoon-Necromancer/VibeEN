#pragma once

// Профайлер кадра (решение 6 этапа M6, решение 1 плана M6e): свой и лёгкий. Плеер отмечает фазы кадра
// (ввод, логика, отрисовка, отправка в Vulkan, ожидание кадра), интерпретатор событий и движок плагинов —
// своё время (фазы «события» и «плагины» вложены в логику: время фазы — без вложенных, сумма фаз — время
// кадра без «прочего»). За каждую секунду — сводка: среднее и самое долгое время кадра, фазы, счётчики
// рендера и сцены, самые медленные события и обработчики плагинов; с M12c — и реестр ресурсов (её заполняет
// плеер); с M12d — память (обычные выделения главного потока за кадр, кадровая арена, пулы) и задачи
// планировщика. Её показывает панель отладки (F3), а в плейтесте плеер пишет её служебной строкой
// "##profile {…}" — панель «Профайлер» редактора.
//
// Сам профайлер за кадр памяти не выделяет: история кадров — кольцо, а медленное за секунду копирует строки
// источника, только когда источник новый.
//
// Один профайлер на программу (core::profiler()), только главный поток. Выключенный (по умолчанию)
// ничего не считает: зоны и записи стоят одной проверки. С опцией сборки RCCFRG_TRACY зоны те же —
// ещё и зоны Tracy (для разработчиков движка).

#include <rccfrg/core/memory.hpp>
#include <rccfrg/core/resources.hpp>

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#if defined(RCCFRG_TRACY)
#include <tracy/Tracy.hpp>
#endif

namespace rccfrg::core {

enum class ProfilePhase : std::uint8_t {
    Input, // события окна и ввод
    Logic, // логические шаги (без событий и плагинов)
    Events, // интерпретатор событий
    Plugins, // обработчики плагинов и код команды "script"
    Draw, // построение кадра (сцены рисуют)
    Submit, // отправка в Vulkan: конец кадра, отправка и показ
    Wait, // ожидание кадра: свободный буфер кадра и образ swapchain
};
inline constexpr std::size_t kProfilePhaseCount = 7;

// Ключ фазы в сводке ("input", "logic", …) и подпись для людей.
[[nodiscard]] std::string_view profilePhaseKey(ProfilePhase phase) noexcept;
[[nodiscard]] std::string_view profilePhaseLabel(ProfilePhase phase) noexcept;
// Цвет фазы на графиках (панель отладки, панель «Профайлер» редактора): 0xRRGGBB. «Прочее» — kProfileOtherColor.
[[nodiscard]] std::uint32_t profilePhaseColor(ProfilePhase phase) noexcept;
inline constexpr std::uint32_t kProfileOtherColor = 0x9aa0a6;

// Чьё время: событие карты, общее событие, боевое событие группы, обработчик плагина.
struct ProfileSource {
    enum class Kind : std::uint8_t { MapEvent, CommonEvent, TroopEvent, Plugin };
    Kind kind = Kind::MapEvent;
    std::string map; // карта события (MapEvent)
    int id = 0; // ID события карты, общего события или группы врагов
    int page = -1; // страница события (с 0); -1 — нет
    std::string plugin; // ID плагина ("script" — код команды "script")
    std::string what; // что вызвано: «команда chatter.phrase», «событие frame»

    friend auto operator<=>(const ProfileSource&, const ProfileSource&) = default;
};

// Источник без копий строк — для addSlow каждый кадр (строки должны жить до конца вызова).
struct ProfileSourceRef {
    ProfileSource::Kind kind = ProfileSource::Kind::MapEvent;
    std::string_view map;
    int id = 0;
    int page = -1;
    std::string_view plugin;
    std::string_view what;

    ProfileSourceRef() = default;
    ProfileSourceRef(ProfileSource::Kind sourceKind, std::string_view sourceMap, int sourceId, int sourcePage,
                     std::string_view sourcePlugin, std::string_view sourceWhat) noexcept
        : kind(sourceKind), map(sourceMap), id(sourceId), page(sourcePage), plugin(sourcePlugin), what(sourceWhat) {}
    // NOLINTNEXTLINE(google-explicit-constructor): источник подходит везде, где нужна ссылка на него
    ProfileSourceRef(const ProfileSource& source) noexcept
        : ProfileSourceRef(source.kind, source.map, source.id, source.page, source.plugin, source.what) {}
};

// Медленное за секунду: сколько всего, самый долгий вызов, сколько вызовов.
struct ProfileSlow {
    ProfileSource source;
    double totalMs = 0.0;
    double maxMs = 0.0;
    int calls = 0;
};

// Счётчики кадра от рендера и сцены (их передаёт плеер).
struct FrameCounters {
    std::uint32_t drawCalls = 0; // вызовы рисования
    std::uint32_t vertices = 0; // вершин нарисовано
    std::uint32_t textures = 0; // текстур в памяти GPU
    std::uint64_t textureBytes = 0; // память текстур (и промежуточных целей)
    std::uint64_t bufferBytes = 0; // память буферов
    double gpuMs = -1.0; // время кадра на GPU; < 0 — устройство не умеет метки времени
    double lightingGpuMs = -1.0; // из них освещение и тени карты (M13d); < 0 — нет меток или освещения
    std::uint32_t entities = 0; // сущностей сцены
};

// Один кадр: всё время и фазы, мс.
struct FrameSample {
    float totalMs = 0.0f;
    std::array<float, kProfilePhaseCount> phaseMs{};
};

// Последние кадры (график панели отладки): кольцо без выделений памяти. [0] — самый старый.
class FrameHistory {
public:
    static constexpr std::size_t kFrames = 120; // 2 с при 60 кадрах

    [[nodiscard]] std::size_t size() const noexcept { return m_size; }
    [[nodiscard]] bool empty() const noexcept { return m_size == 0; }
    [[nodiscard]] const FrameSample& operator[](std::size_t index) const noexcept {
        return m_frames[(m_start + index) % kFrames];
    }
    [[nodiscard]] const FrameSample& back() const noexcept { return (*this)[m_size - 1]; }
    void push(const FrameSample& sample) noexcept;
    void clear() noexcept;

    class Iterator {
    public:
        Iterator(const FrameHistory& history, std::size_t index) noexcept : m_history(&history), m_index(index) {}
        const FrameSample& operator*() const noexcept { return (*m_history)[m_index]; }
        Iterator& operator++() noexcept {
            ++m_index;
            return *this;
        }
        bool operator!=(const Iterator& other) const noexcept { return m_index != other.m_index; }

    private:
        const FrameHistory* m_history;
        std::size_t m_index;
    };
    [[nodiscard]] Iterator begin() const noexcept { return {*this, 0}; }
    [[nodiscard]] Iterator end() const noexcept { return {*this, m_size}; }

private:
    std::array<FrameSample, kFrames> m_frames{};
    std::size_t m_start = 0;
    std::size_t m_size = 0;
};

// Память за секунду (M12d).
struct MemorySummary {
    // Обычные выделения считаются: в плеере без санитайзеров (у редактора и сборок с санитайзерами счётчика нет).
    bool counting = false;
    std::uint32_t allocations = 0; // обычных выделений главного потока за кадр — медиана по кадрам секунды
    std::uint32_t allocationsMax = 0; // больше всего за кадр
    std::uint64_t allocationsTotal = 0; // всего за секунду в главном потоке
    std::size_t frameBytes = 0; // кадровая арена главного потока: больше всего за кадр секунды
    MemoryStats stats; // пулы и арены на конец секунды
    std::vector<PoolInfo> pools;
};

// Задачи планировщика за секунду (M12d).
struct JobSummary {
    int workers = 0;
    double perFrame = 0.0; // задач выполнено за кадр (среднее)
    std::uint64_t stolen = 0; // украдено за секунду
    double waitMs = 0.0; // главный поток ждал задач — мс за кадр (среднее)
    std::vector<double> load; // загрузка рабочих потоков: доля секунды, которую поток работал
};

// Сводка за секунду.
struct ProfileSummary {
    double time = 0.0; // секунд с начала замеров — конец этой секунды
    int frames = 0;
    double avgFrameMs = 0.0;
    double maxFrameMs = 0.0;
    std::array<double, kProfilePhaseCount> phaseMs{}; // среднее за кадр
    double otherMs = 0.0; // среднее за кадр вне фаз (звук, сводка, сон)
    FrameCounters counters; // последнего кадра секунды; gpuMs — среднее
    std::vector<ProfileSlow> slow; // самые медленные — по убыванию времени за секунду
    // Реестр ресурсов (M12c) на конец секунды — заполняет программа; нет — реестра нет.
    std::optional<ResourceStats> resources;
    // Список ресурсов — только в сводке, после которой он изменился (Resources::listChanges), и в первой.
    std::optional<std::vector<ResourceInfo>> resourceList;
    // Память и задачи (M12d) — профайлер заполняет сам.
    std::optional<MemorySummary> memory;
    std::optional<JobSummary> jobs;
};

class Profiler {
public:
    static constexpr std::size_t kHistoryFrames = FrameHistory::kFrames; // график панели отладки
    static constexpr std::size_t kMaxSlow = 8; // строк медленного в сводке

    using Clock = std::chrono::steady_clock;

    void setEnabled(bool enabled);
    [[nodiscard]] bool enabled() const noexcept { return m_enabled; }

    // Граница кадров: закончить кадр (если он был) и начать следующий. Раз в секунду готова сводка. Выделения
    // памяти и кадровую арену профайлер считает в потоке, который зовёт frameBoundary (главном); арену после
    // границы сбрасывает программа.
    void frameBoundary() { frameBoundary(Clock::now()); }
    void frameBoundary(Clock::time_point now);

    void beginZone(ProfilePhase phase) { beginZone(phase, Clock::now()); }
    void beginZone(ProfilePhase phase, Clock::time_point now);
    void endZone() { endZone(Clock::now()); }
    void endZone(Clock::time_point now);

    // Время вызова события или плагина (их меряют сами — время вызова целиком, с вложенными).
    void addSlow(const ProfileSourceRef& source, double milliseconds);
    // Счётчики текущего кадра.
    void setCounters(const FrameCounters& counters);

    // Кадры последних 2 с, по порядку (последний — самый новый).
    [[nodiscard]] const FrameHistory& history() const noexcept { return m_history; }
    // Сводка последней полной секунды (frames == 0 — ещё нет).
    [[nodiscard]] const ProfileSummary& lastSummary() const noexcept { return m_summary; }
    // Новая сводка (один раз после каждой полной секунды).
    [[nodiscard]] std::optional<ProfileSummary> takeSummary();

    // Забыть всё (тесты, новая игра).
    void reset();

private:
    struct OpenZone {
        ProfilePhase phase;
        Clock::time_point start;
        double childMs = 0.0;
    };
    void finishSecond(Clock::time_point now);
    void finishMemory(ProfileSummary& summary);
    void finishJobs(ProfileSummary& summary, double seconds);

    // Сравнение источников и ссылок на них — поиск без копий строк.
    struct SourceLess {
        using is_transparent = void;
        bool operator()(const ProfileSourceRef& a, const ProfileSourceRef& b) const noexcept;
    };

    bool m_enabled = false;
    bool m_inFrame = false;
    Clock::time_point m_frameStart{};
    Clock::time_point m_secondStart{};
    Clock::time_point m_origin{};
    bool m_haveOrigin = false;
    std::vector<OpenZone> m_zones;
    FrameSample m_frame;
    FrameHistory m_history;

    // Накопленное за текущую секунду.
    int m_frames = 0;
    double m_totalMs = 0.0;
    double m_maxMs = 0.0;
    std::array<double, kProfilePhaseCount> m_phaseMs{};
    double m_gpuMs = 0.0;
    int m_gpuFrames = 0;
    double m_lightingGpuMs = 0.0;
    int m_lightingGpuFrames = 0;
    FrameCounters m_counters;
    // Медленное: записи живут, пока источник вызывается (секунда без вызовов — удаляется).
    std::map<ProfileSource, ProfileSlow, SourceLess> m_slow;
    // Память: выделения главного потока по кадрам секунды и с запуска (на начало кадра), кадровая арена.
    std::vector<std::uint32_t> m_frameAllocations;
    std::uint64_t m_allocationMark = 0;
    std::size_t m_frameBytes = 0;
    // Задачи: счётчики планировщика на начало секунды.
    bool m_haveJobs = false;
    std::uint64_t m_jobsExecuted = 0;
    std::uint64_t m_jobsStolen = 0;
    std::uint64_t m_jobsWaitNs = 0;
    std::vector<std::uint64_t> m_jobsBusyNs;

    ProfileSummary m_summary;
    bool m_summaryReady = false;
};

// Профайлер программы.
[[nodiscard]] Profiler& profiler() noexcept;

// Зона фазы на время блока: { ProfileZone zone(ProfilePhase::Draw); … }.
class ProfileZone {
public:
    explicit ProfileZone(ProfilePhase phase) : m_active(profiler().enabled()) {
        if (m_active) {
            profiler().beginZone(phase);
        }
    }
    ~ProfileZone() {
        if (m_active) {
            profiler().endZone();
        }
    }
    ProfileZone(const ProfileZone&) = delete;
    ProfileZone& operator=(const ProfileZone&) = delete;

private:
    bool m_active;
};

// Сводка строкой JSON (одной строкой, без переводов строк) — для "##profile" и тестов.
[[nodiscard]] std::string profileSummaryJson(const ProfileSummary& summary);

// Время долгих операций (замеры M7b, tools/measure.py): запуск, загрузка карты, запись и чтение сохранения,
// открытие и проверка проекта в редакторе. Журнал включён (--profile у плеера и редактора) — по строке
// "##time {"what":"map-load","ms":12.5}" в лог на каждую операцию; выключен (по умолчанию) — одна проверка.
void setTimingLog(bool enabled) noexcept;
[[nodiscard]] bool timingLog() noexcept;
// Записать время операции what (короткий ключ латиницей: "startup", "map-load"…), если журнал включён.
void logTiming(std::string_view what, double milliseconds);

// Время блока: { ScopedTiming timing("save-write"); … }.
class ScopedTiming {
public:
    explicit ScopedTiming(std::string_view what) : m_what(what), m_active(timingLog()) {
        if (m_active) {
            m_start = Profiler::Clock::now();
        }
    }
    ~ScopedTiming() {
        if (m_active) {
            logTiming(m_what, std::chrono::duration<double, std::milli>(Profiler::Clock::now() - m_start).count());
        }
    }
    ScopedTiming(const ScopedTiming&) = delete;
    ScopedTiming& operator=(const ScopedTiming&) = delete;

private:
    std::string_view m_what;
    bool m_active;
    Profiler::Clock::time_point m_start{};
};

} // namespace rccfrg::core

// Зона фазы до конца блока; с RCCFRG_TRACY — ещё и зона Tracy с тем же именем.
#define RCCFRG_PROFILE_CAT2(a, b) a##b
#define RCCFRG_PROFILE_CAT(a, b) RCCFRG_PROFILE_CAT2(a, b)
#if defined(RCCFRG_TRACY)
#define RCCFRG_PROFILE_ZONE(phase, name)                                                                               \
    ZoneScopedN(name);                                                                                                 \
    ::rccfrg::core::ProfileZone RCCFRG_PROFILE_CAT(rccfrgProfileZone, __LINE__)(phase)
#define RCCFRG_PROFILE_FRAME() FrameMark
#else
#define RCCFRG_PROFILE_ZONE(phase, name)                                                                               \
    ::rccfrg::core::ProfileZone RCCFRG_PROFILE_CAT(rccfrgProfileZone, __LINE__)(phase)
#define RCCFRG_PROFILE_FRAME() ((void)0)
#endif
