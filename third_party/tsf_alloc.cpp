// Счётчик выделений памяти TinySoundFont и TinyMidiLoader (M15d, third_party/tsf_impl.c): атомарный — MIDI
// разбирается и в фоновых потоках редактора («Ресурсы»).
#include <atomic>
#include <cstddef>
#include <cstdlib>

namespace {
std::atomic<std::size_t> g_allocations{0};
}

extern "C" {

void* rccfrg_tsf_malloc(std::size_t size) {
    g_allocations.fetch_add(1, std::memory_order_relaxed);
    return std::malloc(size); // NOLINT(*-no-malloc): TinySoundFont освобождает память free
}

void* rccfrg_tsf_realloc(void* pointer, std::size_t size) {
    g_allocations.fetch_add(1, std::memory_order_relaxed);
    return std::realloc(pointer, size); // NOLINT(*-no-malloc)
}

std::size_t rccfrg_tsf_allocations() {
    return g_allocations.load(std::memory_order_relaxed);
}

} // extern "C"
