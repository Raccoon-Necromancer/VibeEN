#pragma once

// Шина событий (шаг M12e, решение 9 плана M12). Модуль сообщает о случившемся событием и не знает, кто его слушает:
//
//   struct EnemyKilled { int enemyId = 0; int troopId = 0; };
//   RCCFRG_REFLECT(EnemyKilled, RCCFRG_FIELD(enemyId), RCCFRG_FIELD(troopId))
//
//   core::Subscription sub = core::events().subscribe<EnemyKilled>([](const EnemyKilled& e) { … });
//   core::events().publish(EnemyKilled{3, 1});   // сразу, обработчики — по порядку подписки
//   core::events().enqueue(EnemyKilled{3, 1});   // в очередь до конца кадра (можно из любого потока)
//   core::events().dispatchQueued();             // фаза «Шина» кадра: разослать очередь
//
// Событие — описанная структура (core/reflect.hpp): имя события и полей шина берёт из описания. По нему события
// пишутся в лог (уровень debug), попадают в список последних событий (панель отладки F3) и отдаются плагинам по имени
// (subscribe по описанию типа). Событие с атрибутом core::quiet() (каждого кадра) в лог и список не попадает.
//
// Подписка живёт, пока жив объект Subscription. Подписка и отписка во время рассылки безопасны: они вступают в силу
// после неё (отписанный обработчик больше не вызывается сразу). Вложенные публикации — до kMaxDepth уровней, глубже —
// ошибка в лог, событие не рассылается.
//
// publish, subscribe и dispatchQueued — из главного потока; enqueue — из любого.

#include <rccfrg/core/reflect.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace rccfrg::core {

class EventBus;

// Подписка на событие: отписка — при удалении или reset().
class Subscription {
public:
    Subscription() = default;
    Subscription(EventBus* bus, std::uint64_t id) noexcept : m_bus(bus), m_id(id) {}
    ~Subscription() { reset(); }
    Subscription(Subscription&& other) noexcept : m_bus(other.m_bus), m_id(other.m_id) { other.m_bus = nullptr; }
    Subscription& operator=(Subscription&& other) noexcept;
    Subscription(const Subscription&) = delete;
    Subscription& operator=(const Subscription&) = delete;

    void reset() noexcept;
    [[nodiscard]] bool active() const noexcept { return m_bus != nullptr; }

private:
    EventBus* m_bus = nullptr;
    std::uint64_t m_id = 0;
};

// Событие текстом: "enemyKilled {enemyId: 3, troopId: 1}" (обрезается по буферу, без выделения памяти).
std::size_t describeEvent(const TypeInfo& type, const void* event, char* buffer, std::size_t size) noexcept;
[[nodiscard]] std::string describeEvent(const TypeInfo& type, const void* event);

class EventBus {
public:
    using Handler = std::function<void(const void* event)>;
    static constexpr int kMaxDepth = 8;
    static constexpr std::size_t kRecentCount = 8;
    static constexpr std::size_t kRecentLength = 120;

    EventBus() = default;
    ~EventBus();
    EventBus(const EventBus&) = delete;
    EventBus& operator=(const EventBus&) = delete;

    template <Reflected E> [[nodiscard]] Subscription subscribe(std::function<void(const E&)> handler) {
        return subscribe(typeInfo<E>(),
                         [fn = std::move(handler)](const void* event) { fn(*static_cast<const E*>(event)); });
    }
    // Подписка по описанию типа (плагины — по имени события, findEvent).
    [[nodiscard]] Subscription subscribe(const TypeInfo& type, Handler handler);

    template <Reflected E> void publish(const E& event) { publish(typeInfo<E>(), &event); }
    // Есть ли подписчики: событие каждого кадра не собирается зря.
    template <Reflected E> [[nodiscard]] bool hasSubscribers() const noexcept { return hasSubscribers(typeInfo<E>()); }
    [[nodiscard]] bool hasSubscribers(const TypeInfo& type) const noexcept;
    void publish(const TypeInfo& type, const void* event);

    template <Reflected E> void enqueue(E event) {
        auto* copy = new E(std::move(event));
        enqueueErased(typeInfo<E>(), copy, [](void* object) { delete static_cast<E*>(object); });
    }
    // Разослать очередь: события, поставленные до вызова; поставленные во время рассылки — в следующий раз.
    void dispatchQueued();
    [[nodiscard]] std::size_t queued() const;

    // События по имени (TypeInfo::eventName) — для плагинов: регистрирует модуль, который их публикует.
    template <Reflected E> void registerEvent() { registerEvent(typeInfo<E>()); }
    void registerEvent(const TypeInfo& type);
    [[nodiscard]] const TypeInfo* findEvent(std::string_view name) const noexcept;
    [[nodiscard]] const std::vector<const TypeInfo*>& registeredEvents() const noexcept { return m_events; }

    // Последние события (не quiet), сначала новые — для панели отладки.
    [[nodiscard]] std::vector<std::string> recentEvents() const;
    // Разослано событий с запуска и подписок сейчас (строка «Шина» F3).
    [[nodiscard]] std::uint64_t publishedCount() const noexcept { return m_published; }
    [[nodiscard]] std::size_t subscriptionCount() const noexcept;

    // Отписать (Subscription).
    void unsubscribe(std::uint64_t id) noexcept;

private:
    struct Entry {
        std::uint64_t id = 0;
        Handler handler;
        bool removed = false;
    };
    struct Queued {
        const TypeInfo* type = nullptr;
        void* event = nullptr;
        void (*destroy)(void*) = nullptr;
    };

    void enqueueErased(const TypeInfo& type, void* event, void (*destroy)(void*));
    void record(const TypeInfo& type, const void* event);
    void settle();

    std::unordered_map<const TypeInfo*, std::vector<Entry>> m_handlers;
    std::unordered_map<std::uint64_t, const TypeInfo*> m_owners; // подписка → тип
    std::vector<std::pair<const TypeInfo*, Entry>> m_pending; // подписаны во время рассылки
    std::vector<const TypeInfo*> m_events;
    std::uint64_t m_nextId = 1;
    std::uint64_t m_published = 0;
    int m_depth = 0;
    bool m_dirty = false; // есть отписанные во время рассылки
    mutable std::mutex m_queueMutex;
    std::vector<Queued> m_queue;
    std::vector<Queued> m_dispatching;
    std::array<std::array<char, kRecentLength>, kRecentCount> m_recent{};
    std::size_t m_recentNext = 0;
    std::size_t m_recentCount = 0;
};

// Шина игры (плеер, редактор).
[[nodiscard]] EventBus& events();

} // namespace rccfrg::core
