// Счётчик обычных выделений памяти (шаг M12d): замена operator new и delete. Подключается в программу
// библиотекой rccfrg_core_alloc_counter (плеер, тесты ядра) — каждое выделение C++ (new, контейнеры, строки)
// считается в core::threadAllocations() и core::totalAllocations(). Выделения через malloc (SDL, QuickJS, драйвер
// Vulkan) не считаются.
//
// В сборках с санитайзерами файл пустой: ASan и TSan подменяют operator new сами.

#include <rccfrg/core/memory.hpp>

#if defined(__SANITIZE_THREAD__)
#define RCCFRG_NO_ALLOC_COUNTER 1
#elif defined(__has_feature)
#if __has_feature(thread_sanitizer) || __has_feature(memory_sanitizer)
#define RCCFRG_NO_ALLOC_COUNTER 1
#endif
#endif
#if defined(RCCFRG_HAS_ASAN)
#define RCCFRG_NO_ALLOC_COUNTER 1
#endif

#if !defined(RCCFRG_NO_ALLOC_COUNTER)

#include <cstdlib>
#include <new>
#if defined(_WIN32)
#include <malloc.h> // _aligned_malloc, _aligned_free
#endif

namespace {

void* allocateCounted(std::size_t size) {
    rccfrg::core::detail::countAllocation();
    if (size == 0) {
        size = 1;
    }
    for (;;) {
        if (void* memory = std::malloc(size)) {
            return memory;
        }
        std::new_handler handler = std::get_new_handler();
        if (handler == nullptr) {
            throw std::bad_alloc();
        }
        handler();
    }
}

void* allocateAlignedCounted(std::size_t size, std::align_val_t alignment) {
    rccfrg::core::detail::countAllocation();
    const auto align = static_cast<std::size_t>(alignment);
    if (size == 0) {
        size = 1;
    }
    for (;;) {
#if defined(_WIN32)
        void* memory = _aligned_malloc(size, align);
#else
        void* memory = nullptr;
        if (posix_memalign(&memory, align < sizeof(void*) ? sizeof(void*) : align, size) != 0) {
            memory = nullptr;
        }
#endif
        if (memory != nullptr) {
            return memory;
        }
        std::new_handler handler = std::get_new_handler();
        if (handler == nullptr) {
            throw std::bad_alloc();
        }
        handler();
    }
}

void freeAligned(void* memory) noexcept {
#if defined(_WIN32)
    _aligned_free(memory);
#else
    std::free(memory);
#endif
}

// Счётчик включается при запуске программы, в которую подключён этот файл.
[[maybe_unused]] const bool g_enabled = [] {
    rccfrg::core::detail::enableAllocationCounting();
    return true;
}();

} // namespace

// NOLINTBEGIN(misc-new-delete-overloads): заменяется весь набор операторов программы, а не операторы класса.
void* operator new(std::size_t size) {
    return allocateCounted(size);
}
void* operator new[](std::size_t size) {
    return allocateCounted(size);
}
void* operator new(std::size_t size, const std::nothrow_t& /*tag*/) noexcept {
    try {
        return allocateCounted(size);
    } catch (...) {
        return nullptr;
    }
}
void* operator new[](std::size_t size, const std::nothrow_t& /*tag*/) noexcept {
    try {
        return allocateCounted(size);
    } catch (...) {
        return nullptr;
    }
}
void* operator new(std::size_t size, std::align_val_t alignment) {
    return allocateAlignedCounted(size, alignment);
}
void* operator new[](std::size_t size, std::align_val_t alignment) {
    return allocateAlignedCounted(size, alignment);
}
void* operator new(std::size_t size, std::align_val_t alignment, const std::nothrow_t& /*tag*/) noexcept {
    try {
        return allocateAlignedCounted(size, alignment);
    } catch (...) {
        return nullptr;
    }
}
void* operator new[](std::size_t size, std::align_val_t alignment, const std::nothrow_t& /*tag*/) noexcept {
    try {
        return allocateAlignedCounted(size, alignment);
    } catch (...) {
        return nullptr;
    }
}

void operator delete(void* memory) noexcept {
    std::free(memory);
}
void operator delete[](void* memory) noexcept {
    std::free(memory);
}
void operator delete(void* memory, std::size_t /*size*/) noexcept {
    std::free(memory);
}
void operator delete[](void* memory, std::size_t /*size*/) noexcept {
    std::free(memory);
}
void operator delete(void* memory, const std::nothrow_t& /*tag*/) noexcept {
    std::free(memory);
}
void operator delete[](void* memory, const std::nothrow_t& /*tag*/) noexcept {
    std::free(memory);
}
void operator delete(void* memory, std::align_val_t /*alignment*/) noexcept {
    freeAligned(memory);
}
void operator delete[](void* memory, std::align_val_t /*alignment*/) noexcept {
    freeAligned(memory);
}
void operator delete(void* memory, std::size_t /*size*/, std::align_val_t /*alignment*/) noexcept {
    freeAligned(memory);
}
void operator delete[](void* memory, std::size_t /*size*/, std::align_val_t /*alignment*/) noexcept {
    freeAligned(memory);
}
void operator delete(void* memory, std::align_val_t /*alignment*/, const std::nothrow_t& /*tag*/) noexcept {
    freeAligned(memory);
}
void operator delete[](void* memory, std::align_val_t /*alignment*/, const std::nothrow_t& /*tag*/) noexcept {
    freeAligned(memory);
}
// NOLINTEND(misc-new-delete-overloads)

#endif
