#include <rccfrg/core/frame_arena.hpp>
#include <rccfrg/core/memory.hpp>

#include <doctest/doctest.h>

#include <cstdint>
#include <memory_resource>
#include <string>
#include <thread>
#include <vector>

using namespace rccfrg::core;

TEST_CASE("Арена: выравнивание и подряд в блоке") {
    FrameArena arena;
    void* a = arena.allocate(3, 1);
    void* b = arena.allocate(16, 16);
    void* c = arena.allocate(8, 64);
    CHECK(reinterpret_cast<std::uintptr_t>(a) % 8 == 0);
    CHECK(reinterpret_cast<std::uintptr_t>(b) % 16 == 0);
    CHECK(reinterpret_cast<std::uintptr_t>(c) % 64 == 0);
    CHECK(static_cast<std::byte*>(b) > static_cast<std::byte*>(a));
    CHECK(static_cast<std::byte*>(c) > static_cast<std::byte*>(b));
    CHECK(arena.used() >= 3 + 16 + 8);
    CHECK(arena.capacity() == FrameArena::kDefaultBlock);
}

TEST_CASE("Арена: сброс — та же память снова, O(1)") {
    FrameArena arena;
    void* first = arena.allocate(100, 8);
    (void)arena.allocate(1000, 8);
    const std::size_t used = arena.used();
    arena.reset();
    CHECK(arena.used() == 0);
    CHECK(arena.lastFrame() == used);
    CHECK(arena.allocate(100, 8) == first);
    CHECK(arena.overflows() == 0);
}

TEST_CASE("Арена: рост — следующий блок, со следующего кадра один большой") {
    FrameArena arena;
    constexpr std::size_t kPiece = std::size_t{100} * 1024;
    for (int i = 0; i < 5; ++i) {
        (void)arena.allocate(kPiece, 16);
    }
    CHECK(arena.overflows() > 0);
    CHECK(arena.capacity() > FrameArena::kDefaultBlock);
    CHECK(arena.used() >= 5 * kPiece);
    const std::size_t grown = arena.capacity();
    arena.reset();
    // Следующий кадр: всё помещается в один блок.
    const std::uint64_t overflows = arena.overflows();
    for (int i = 0; i < 5; ++i) {
        (void)arena.allocate(kPiece, 16);
    }
    CHECK(arena.overflows() == overflows);
    CHECK(arena.capacity() >= 5 * kPiece);
    CHECK(arena.capacity() <= grown);
    // Выделение больше блока — свой блок.
    void* huge = arena.allocate(std::size_t{4} * 1024 * 1024, 16);
    CHECK(huge != nullptr);
    CHECK(arena.peak() >= 5 * kPiece);
}

TEST_CASE("Арена: метка и откат") {
    FrameArena arena;
    (void)arena.allocate(64, 8);
    const FrameArena::Marker marker = arena.mark();
    void* inside = arena.allocate(256, 8);
    (void)arena.allocate(std::size_t{300} * 1024, 8); // в следующий блок
    const std::size_t held = arena.used();
    arena.rewind(marker);
    CHECK(arena.used() == marker.used);
    CHECK(arena.allocate(256, 8) == inside);
    // Память кадра — больше всего сразу, хотя часть уже отдана откатом.
    CHECK(arena.framePeak() == held);
    arena.reset();
    CHECK(arena.lastFrame() == held);
    CHECK(arena.framePeak() == 0);
}

TEST_CASE("Арена: контейнеры pmr") {
    FrameArena arena;
    {
        std::pmr::vector<int> numbers(&arena);
        for (int i = 0; i < 1000; ++i) {
            numbers.push_back(i);
        }
        std::pmr::string text("строка длиннее короткой строки без выделения памяти", &arena);
        text += " и ещё";
        CHECK(numbers.back() == 999);
        CHECK(text.size() > 50);
    }
    const std::uint64_t before = threadAllocations();
    {
        std::pmr::vector<int> numbers(&arena);
        numbers.reserve(64);
        numbers.push_back(1);
    }
    CHECK(threadAllocations() == before); // память — из арены
    CHECK(arena.used() > 4000);
    arena.reset();
}

TEST_CASE("Арена: после сброса память — узор и пометка для ASan") {
    FrameArena arena;
    auto* bytes = static_cast<unsigned char*>(arena.allocate(64, 8));
    bytes[0] = 42;
    CHECK_FALSE(memoryPoisoned(bytes));
    arena.reset();
    if (addressSanitizer()) {
        // Указатель пережил кадр: обращение к нему ASan остановит программу.
        CHECK(memoryPoisoned(bytes));
        CHECK(memoryPoisoned(bytes + 63));
    } else if (kMemoryDebug) {
        CHECK(bytes[0] == kFreedMemoryPattern);
    }
    auto* again = static_cast<unsigned char*>(arena.allocate(64, 8));
    CHECK(again == bytes);
    CHECK_FALSE(memoryPoisoned(again));
}

TEST_CASE("Арена: у каждого потока своя, в учёте памяти") {
    FrameArena* mine = &frameArena();
    (void)mine->allocate(16, 8);
    FrameArena* other = nullptr;
    std::size_t arenasInThread = 0;
    std::thread thread([&] {
        other = &frameArena();
        (void)other->allocate(16, 8);
        arenasInThread = memoryStats().arenas;
    });
    thread.join();
    CHECK(other != mine);
    CHECK(arenasInThread >= 2);
    CHECK(memoryStats().arenaBytes >= FrameArena::kDefaultBlock);
    {
        const FrameArenaScope scope;
        (void)frameArena().allocate(1024, 8);
    }
    mine->reset();
    CHECK(frameVector<int>().get_allocator().resource() == mine);
    mine->reset(); // в отладочной сборке MSVC пустой вектор взял из арены прокси итераторов
}
