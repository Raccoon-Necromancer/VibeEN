#include <rccfrg/core/memory.hpp>
#include <rccfrg/core/pool.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <memory>
#include <set>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using namespace rccfrg::core;

namespace {

struct Counted {
    static inline int alive = 0;
    explicit Counted(int v) : value(v) { ++alive; }
    Counted(const Counted&) = delete;
    Counted& operator=(const Counted&) = delete;
    ~Counted() { --alive; }
    int value = 0;
    double padding[3]{};
};

struct Throws {
    explicit Throws(bool fail) {
        if (fail) {
            throw std::runtime_error("конструктор");
        }
    }
};

// Размер равен выравниванию: иначе MSVC предупреждает о добавленных байтах (C4324), а предупреждения — ошибки.
struct alignas(64) Wide {
    char bytes[64]{};
};

} // namespace

TEST_CASE("Пул: создание и удаление, блоки используются снова") {
    Pool<Counted> pool("tests.counted", 4);
    CHECK(pool.capacity() == 4);
    Counted* a = pool.create(1);
    Counted* b = pool.create(2);
    REQUIRE(a != nullptr);
    REQUIRE(b != nullptr);
    CHECK(a != b);
    CHECK(a->value == 1);
    CHECK(b->value == 2);
    CHECK(pool.used() == 2);
    CHECK(Counted::alive == 2);
    CHECK(pool.owns(a));
    pool.destroy(a);
    CHECK(Counted::alive == 1);
    CHECK(pool.used() == 1);
    // Освобождённый блок — первый в списке свободных: следующий объект встаёт на его место.
    Counted* c = pool.create(3);
    CHECK(c == a);
    CHECK(c->value == 3);
    pool.destroy(b);
    pool.destroy(c);
    CHECK(pool.used() == 0);
    CHECK(Counted::alive == 0);
}

TEST_CASE("Пул: указатели стабильны, пул растёт кусками") {
    Pool<Counted> pool("tests.grow", 2);
    std::vector<Counted*> objects;
    objects.reserve(300);
    for (int i = 0; i < 300; ++i) {
        objects.push_back(pool.create(i));
    }
    CHECK(pool.used() == 300);
    CHECK(pool.capacity() == 2 + 5 * BlockPool::kChunkBlocks);
    // Рост не двигает прежние объекты: значения на месте, адреса разные.
    for (int i = 0; i < 300; ++i) {
        CHECK(objects[static_cast<std::size_t>(i)]->value == i);
    }
    CHECK(std::set<Counted*>(objects.begin(), objects.end()).size() == 300);
    for (Counted* object : objects) {
        pool.destroy(object);
    }
    CHECK(pool.used() == 0);
    CHECK(pool.blocks().peak() == 300);
}

TEST_CASE("Пул: предел — create при полном пуле даёт nullptr") {
    Pool<Counted> pool("tests.fixed", 3, PoolGrowth::Fixed);
    Counted* a = pool.create(1);
    Counted* b = pool.create(2);
    Counted* c = pool.create(3);
    CHECK(c != nullptr);
    CHECK(pool.create(4) == nullptr);
    CHECK(pool.capacity() == 3);
    pool.destroy(b);
    Counted* d = pool.create(5);
    CHECK(d == b);
    pool.destroy(a);
    pool.destroy(c);
    pool.destroy(d);
}

TEST_CASE("Пул: выделение и освобождение — O(1), без обычных выделений памяти") {
    Pool<Counted> pool("tests.bulk", 100000, PoolGrowth::Fixed);
    std::vector<Counted*> objects;
    objects.reserve(100000);
    const std::uint64_t before = threadAllocations();
    for (int round = 0; round < 3; ++round) {
        for (int i = 0; i < 100000; ++i) {
            objects.push_back(pool.create(i));
        }
        for (Counted* object : objects) {
            pool.destroy(object);
        }
        objects.clear();
    }
    // Счётчик есть только в программах с заменой operator new; где его нет, оба числа — 0.
    CHECK(threadAllocations() == before);
    CHECK(pool.used() == 0);
}

TEST_CASE("Пул: исключение конструктора возвращает блок") {
    Pool<Throws> pool("tests.throws", 2);
    CHECK_THROWS((void)pool.create(true));
    CHECK(pool.used() == 0);
    Throws* ok = pool.create(false);
    CHECK(ok != nullptr);
    pool.destroy(ok);
}

TEST_CASE("Пул: выравнивание и владеющий указатель") {
    Pool<Wide> pool("tests.wide", 4);
    {
        Pool<Wide>::Ptr a = pool.make();
        Pool<Wide>::Ptr b = pool.make();
        CHECK(reinterpret_cast<std::uintptr_t>(a.get()) % 64 == 0);
        CHECK(reinterpret_cast<std::uintptr_t>(b.get()) % 64 == 0);
        CHECK(pool.used() == 2);
    }
    CHECK(pool.used() == 0);
}

TEST_CASE("Пул: освобождённый блок — узор и пометка для ASan") {
    Pool<Counted> pool("tests.poison", 2);
    Counted* object = pool.create(7);
    const auto* bytes = reinterpret_cast<const unsigned char*>(object);
    pool.destroy(object);
    if (addressSanitizer()) {
        CHECK(memoryPoisoned(bytes + sizeof(void*)));
    } else if (kMemoryDebug) {
        // Без ASan память читается: после указателя на следующий свободный — узор.
        CHECK(bytes[sizeof(void*)] == kFreedMemoryPattern);
    }
}

TEST_CASE("Пул в учёте памяти") {
    const std::size_t before = memoryStats().pools;
    {
        Pool<Counted> pool("tests.registry", 8);
        Counted* object = pool.create(1);
        CHECK(memoryStats().pools == before + 1);
        const std::vector<PoolInfo> pools = poolList();
        const auto it = std::find_if(pools.begin(), pools.end(),
                                     [](const PoolInfo& info) { return info.name == "tests.registry"; });
        REQUIRE(it != pools.end());
        CHECK(it->used == 1);
        CHECK(it->capacity == 8);
        CHECK(it->blockSize >= sizeof(Counted));
        pool.destroy(object);
    }
    CHECK(memoryStats().pools == before);
}

TEST_CASE("Плотный массив: хэндлы, удаление переставляет последний") {
    SlotMap<std::string> map;
    const SlotKey a = map.insert("a");
    const SlotKey b = map.insert("b");
    const SlotKey c = map.insert("c");
    CHECK(map.size() == 3);
    REQUIRE(map.get(b) != nullptr);
    CHECK(*map.get(b) == "b");
    CHECK(map.erase(a));
    CHECK_FALSE(map.erase(a));
    CHECK(map.get(a) == nullptr);
    CHECK(map.size() == 2);
    // Последний ("c") встал на место удалённого: данные подряд.
    CHECK(map.valueAt(0) == "c");
    CHECK(map.keyAt(0) == c);
    CHECK(*map.get(c) == "c");
    CHECK(*map.get(b) == "b");
    // Слот удалённого занят снова — старый хэндл туда не попадает (поколение другое).
    const SlotKey d = map.insert("d");
    CHECK(d.index == a.index);
    CHECK(d.generation != a.generation);
    CHECK(map.get(a) == nullptr);
    CHECK(*map.get(d) == "d");
    std::vector<std::string> all(map.begin(), map.end());
    std::sort(all.begin(), all.end());
    CHECK(all == std::vector<std::string>{"b", "c", "d"});
    CHECK_FALSE(SlotKey{}.valid());
    CHECK(map.get(SlotKey{}) == nullptr);
    map.clear();
    CHECK(map.empty());
    CHECK(map.get(b) == nullptr);
}

TEST_CASE("Плотный массив: много вставок и удалений") {
    SlotMap<int> map;
    std::vector<SlotKey> keys;
    keys.reserve(1000);
    for (int i = 0; i < 1000; ++i) {
        keys.push_back(map.insert(i));
    }
    for (std::size_t i = 0; i < keys.size(); i += 2) {
        CHECK(map.erase(keys[i]));
    }
    CHECK(map.size() == 500);
    for (std::size_t i = 1; i < keys.size(); i += 2) {
        REQUIRE(map.get(keys[i]) != nullptr);
        CHECK(*map.get(keys[i]) == static_cast<int>(i));
    }
    for (const SlotKey key : map.keys()) {
        CHECK(map.contains(key));
    }
}

TEST_CASE("Счётчик выделений: operator new считается в своём потоке") {
    // В тестах ядра operator new заменён (rccfrg_core_alloc_counter); под санитайзерами замены нет.
    if (!sanitizedBuild()) {
        CHECK(allocationCounting());
    }
    if (!allocationCounting()) {
        return;
    }
    const std::uint64_t before = threadAllocations();
    const std::uint64_t total = totalAllocations();
    // Не std::vector: в отладочной сборке MSVC контейнер выделяет ещё и прокси отладочных итераторов.
    auto* number = new int(5); // NOLINT(cppcoreguidelines-owning-memory): считается именно new
    const auto numbers = std::make_unique<std::array<int, 100>>();
    CHECK(threadAllocations() == before + 2);
    CHECK(totalAllocations() >= total + 2);
    delete number; // NOLINT(cppcoreguidelines-owning-memory)
    std::uint64_t other = 0;
    std::thread thread([&other] {
        const std::uint64_t start = threadAllocations();
        const auto local = std::make_unique<std::array<int, 10>>();
        other = threadAllocations() - start;
    });
    const std::uint64_t mine = threadAllocations();
    thread.join();
    CHECK(other == 1);
    CHECK(threadAllocations() == mine);
}
