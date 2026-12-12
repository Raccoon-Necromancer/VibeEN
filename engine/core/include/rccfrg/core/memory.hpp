#pragma once

// Учёт памяти (шаг M12d): обычные выделения (operator new), пулы и кадровые арены — по категориям, для строки
// «Память» панели отладки (F3) и сводки профайлера "##profile".
//
// Выделения считает замена operator new в программе (библиотека rccfrg_core_alloc_counter — её подключает
// плеер): у каждого потока свой счётчик, плюс общий. В сборках с санитайзерами замены нет — они подменяют new
// сами, и allocationCounting() ложно. Пулы и арены регистрируются в учёте сами, пока живут.
//
// Отладочные узоры: память, которая освобождена (блок пула, арена после сброса), заполняется узором и помечается
// для ASan (если сборка с ним) — указатель, переживший блок или кадр, ловится при первом обращении.

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace rccfrg::core {

// Сборка с AddressSanitizer: GCC определяет __SANITIZE_ADDRESS__, Clang отвечает __has_feature.
#if defined(__SANITIZE_ADDRESS__)
#define RCCFRG_HAS_ASAN 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define RCCFRG_HAS_ASAN 1
#endif
#endif

// Отладочные проверки памяти (узоры): в отладочной сборке и в сборках с ASan.
#if !defined(NDEBUG) || defined(RCCFRG_HAS_ASAN)
inline constexpr bool kMemoryDebug = true;
#else
inline constexpr bool kMemoryDebug = false;
#endif

// Узор освобождённой памяти.
inline constexpr unsigned char kFreedMemoryPattern = 0xDD;

// --- обычные выделения ---------------------------------------------------------------------------

// Выделения считаются (operator new заменён в этой программе).
[[nodiscard]] bool allocationCounting() noexcept;
// Выделений с запуска: в этом потоке и во всех потоках. Без счётчика — 0.
[[nodiscard]] std::uint64_t threadAllocations() noexcept;
[[nodiscard]] std::uint64_t totalAllocations() noexcept;

namespace detail {
// Вызывает замена operator new: счётчик включён, ещё одно выделение.
void enableAllocationCounting() noexcept;
void countAllocation() noexcept;
// Пометка памяти для ASan: недоступна (poison) и снова доступна (unpoison). Без ASan — ничего.
void poisonMemory(const void* address, std::size_t size) noexcept;
void unpoisonMemory(const void* address, std::size_t size) noexcept;
} // namespace detail

// Помечена ли память недоступной для ASan (тесты). Без ASan — false.
[[nodiscard]] bool memoryPoisoned(const void* address) noexcept;
// Сборка с AddressSanitizer; с любым санитайзером (ASan, TSan) — у таких сборок нет счётчика выделений.
[[nodiscard]] bool addressSanitizer() noexcept;
[[nodiscard]] bool sanitizedBuild() noexcept;

// --- пулы и арены в учёте ------------------------------------------------------------------------

// Пул в учёте (BlockPool регистрирует себя сам).
struct PoolInfo {
    std::string name;
    std::size_t blockSize = 0;
    std::size_t used = 0; // блоков занято
    std::size_t capacity = 0; // блоков всего
    std::size_t peak = 0; // занято больше всего
};

class BlockPool;
class FrameArena;

namespace detail {
void registerPool(const BlockPool* pool);
void unregisterPool(const BlockPool* pool) noexcept;
void registerArena(const FrameArena* arena);
void unregisterArena(const FrameArena* arena) noexcept;
} // namespace detail

// Вся память ядра по категориям.
struct MemoryStats {
    bool allocationCounting = false;
    std::uint64_t allocations = 0; // обычных выделений с запуска (все потоки)
    std::size_t pools = 0; // пулов
    std::size_t poolBlocksUsed = 0;
    std::size_t poolBlocks = 0;
    std::uint64_t poolBytes = 0; // память кусков пулов
    std::size_t arenas = 0; // кадровых арен (по одной у потока, который ею пользовался)
    std::uint64_t arenaBytes = 0; // память блоков арен
};
[[nodiscard]] MemoryStats memoryStats();
// Пулы по имени (одноимённые сложены).
[[nodiscard]] std::vector<PoolInfo> poolList();

} // namespace rccfrg::core
