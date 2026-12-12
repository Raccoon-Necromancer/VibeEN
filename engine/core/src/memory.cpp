#include <rccfrg/core/frame_arena.hpp>
#include <rccfrg/core/memory.hpp>
#include <rccfrg/core/pool.hpp>

#include <algorithm>
#include <atomic>
#include <mutex>

#if defined(RCCFRG_HAS_ASAN)
#include <sanitizer/asan_interface.h>
#endif

namespace rccfrg::core {

namespace {

std::atomic<bool> g_counting{false};
std::atomic<std::uint64_t> g_allocations{0};
// Простой тип без конструктора: обращение из operator new не запускает инициализацию потоковой переменной.
thread_local std::uint64_t t_allocations = 0;

// Пулы и арены, которые живут сейчас.
struct Registry {
    std::mutex mutex;
    std::vector<const BlockPool*> pools;
    std::vector<const FrameArena*> arenas;
};

Registry& registry() {
    // Не удаляется при выходе: арены потоков и пулы статических объектов уходят из учёта позже.
    static Registry* instance = new Registry();
    return *instance;
}

} // namespace

bool allocationCounting() noexcept {
    if (!g_counting.load(std::memory_order_relaxed)) {
        return false;
    }
    // Замена есть, но выделения могли пойти мимо неё (другая библиотека C++) — проверка одним выделением.
    // Прямой вызов operator new компилятор не убирает (в отличие от выражения new).
    static const bool works = [] {
        const std::uint64_t before = t_allocations;
        void* probe = ::operator new(16);
        ::operator delete(probe);
        return t_allocations != before;
    }();
    return works;
}

std::uint64_t threadAllocations() noexcept {
    return t_allocations;
}

std::uint64_t totalAllocations() noexcept {
    return g_allocations.load(std::memory_order_relaxed);
}

namespace detail {

void enableAllocationCounting() noexcept {
    g_counting.store(true, std::memory_order_relaxed);
}

void countAllocation() noexcept {
    ++t_allocations;
    g_allocations.fetch_add(1, std::memory_order_relaxed);
}

void poisonMemory([[maybe_unused]] const void* address, [[maybe_unused]] std::size_t size) noexcept {
#if defined(RCCFRG_HAS_ASAN)
    ASAN_POISON_MEMORY_REGION(address, size);
#endif
}

void unpoisonMemory([[maybe_unused]] const void* address, [[maybe_unused]] std::size_t size) noexcept {
#if defined(RCCFRG_HAS_ASAN)
    ASAN_UNPOISON_MEMORY_REGION(address, size);
#endif
}

void registerPool(const BlockPool* pool) {
    Registry& all = registry();
    const std::lock_guard lock(all.mutex);
    all.pools.push_back(pool);
}

void unregisterPool(const BlockPool* pool) noexcept {
    Registry& all = registry();
    const std::lock_guard lock(all.mutex);
    std::erase(all.pools, pool);
}

void registerArena(const FrameArena* arena) {
    Registry& all = registry();
    const std::lock_guard lock(all.mutex);
    all.arenas.push_back(arena);
}

void unregisterArena(const FrameArena* arena) noexcept {
    Registry& all = registry();
    const std::lock_guard lock(all.mutex);
    std::erase(all.arenas, arena);
}

} // namespace detail

bool memoryPoisoned([[maybe_unused]] const void* address) noexcept {
#if defined(RCCFRG_HAS_ASAN)
    return __asan_address_is_poisoned(address) != 0;
#else
    return false;
#endif
}

bool addressSanitizer() noexcept {
#if defined(RCCFRG_HAS_ASAN)
    return true;
#else
    return false;
#endif
}

bool sanitizedBuild() noexcept {
#if defined(RCCFRG_HAS_ASAN) || defined(__SANITIZE_THREAD__)
    return true;
#elif defined(__has_feature)
#if __has_feature(thread_sanitizer) || __has_feature(memory_sanitizer)
    return true;
#else
    return false;
#endif
#else
    return false;
#endif
}

MemoryStats memoryStats() {
    MemoryStats stats;
    stats.allocationCounting = allocationCounting();
    stats.allocations = totalAllocations();
    Registry& all = registry();
    const std::lock_guard lock(all.mutex);
    stats.pools = all.pools.size();
    for (const BlockPool* pool : all.pools) {
        stats.poolBlocksUsed += pool->used();
        stats.poolBlocks += pool->capacity();
        stats.poolBytes += pool->bytes();
    }
    // Арены чужих потоков: capacity меняет только их поток — число может быть на кадр старше, но не порченым
    // (размер — одно слово).
    stats.arenas = all.arenas.size();
    for (const FrameArena* arena : all.arenas) {
        stats.arenaBytes += arena->capacity();
    }
    return stats;
}

std::vector<PoolInfo> poolList() {
    std::vector<PoolInfo> result;
    Registry& all = registry();
    const std::lock_guard lock(all.mutex);
    for (const BlockPool* pool : all.pools) {
        const auto it = std::find_if(result.begin(), result.end(),
                                     [pool](const PoolInfo& info) { return info.name == pool->name(); });
        PoolInfo& info = it != result.end() ? *it : result.emplace_back();
        info.name = pool->name();
        info.blockSize = pool->blockSize();
        info.used += pool->used();
        info.capacity += pool->capacity();
        info.peak += pool->peak();
    }
    std::sort(result.begin(), result.end(), [](const PoolInfo& a, const PoolInfo& b) { return a.name < b.name; });
    return result;
}

} // namespace rccfrg::core
