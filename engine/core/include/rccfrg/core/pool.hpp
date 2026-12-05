#pragma once

// Пулы и плотный массив с хэндлами (шаг M12d).
//
//   core::Pool<Voice> voices("audio.voice", 32, core::PoolGrowth::Fixed);
//   Voice* voice = voices.create(…);   // O(1), без обычного выделения памяти (пока есть свободный блок)
//   voices.destroy(voice);
//
// Пул хранит блоки одного размера кусками по 64 блока. Кусок не двигается — указатель на объект верен, пока объект
// жив. Свободные блоки лежат списком: выделение и освобождение — O(1), фрагментации нет. Пул растёт кусками (Grow)
// или не больше предела (Fixed: create при полном пуле даёт nullptr). В отладочной сборке освобождённый блок
// заполняется узором и помечается для ASan.
//
//   core::SlotMap<Sprite> sprites;
//   core::SlotKey key = sprites.insert(sprite);
//   if (Sprite* found = sprites.get(key)) { … }   // удалённый — nullptr, даже если слот занят снова
//   for (Sprite& each : sprites) { … }            // данные лежат подряд
//
// Плотный массив хранит значения подряд (обход — по памяти подряд), хэндл — индекс слота и поколение. Удаление
// переставляет последний элемент на место удалённого: ссылки и указатели на значения верны только до следующей
// вставки или удаления, хэндлы — всегда.
//
// Пул и плотный массив — для одного потока (кто создал, тот и пользуется). Учёт памяти (core/memory.hpp) читает
// число блоков пула из любого потока.

#include <rccfrg/core/memory.hpp>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <new>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace rccfrg::core {

enum class PoolGrowth : std::uint8_t {
    Grow, // кусками по 64 блока, без предела
    Fixed, // не больше заданного числа блоков
};

// Пул блоков одного размера (без типа).
class BlockPool {
public:
    static constexpr std::size_t kChunkBlocks = 64;

    // name — в учёте памяти; limit — сколько блоков сразу (Fixed — и больше не будет, Grow — запас).
    BlockPool(std::string_view name, std::size_t blockSize, std::size_t alignment, std::size_t limit = kChunkBlocks,
              PoolGrowth growth = PoolGrowth::Grow);
    BlockPool(const BlockPool&) = delete;
    BlockPool& operator=(const BlockPool&) = delete;
    // Блоки, которые не освободили, пропадают вместе с кусками (объекты не удаляются) — в отладочной сборке это
    // строка в лог.
    ~BlockPool();

    // Свободный блок; пул полон (Fixed) — nullptr.
    [[nodiscard]] void* allocate();
    // Блок этого пула (nullptr — ничего).
    void deallocate(void* block) noexcept;
    // Блок принадлежит пулу (проверка в отладке и тестах; O(число кусков)).
    [[nodiscard]] bool owns(const void* block) const noexcept;

    [[nodiscard]] const std::string& name() const noexcept { return m_name; }
    [[nodiscard]] std::size_t blockSize() const noexcept { return m_blockSize; }
    [[nodiscard]] std::size_t used() const noexcept { return m_used.load(std::memory_order_relaxed); }
    [[nodiscard]] std::size_t capacity() const noexcept { return m_capacity.load(std::memory_order_relaxed); }
    [[nodiscard]] std::size_t peak() const noexcept { return m_peak.load(std::memory_order_relaxed); }
    // Память кусков.
    [[nodiscard]] std::size_t bytes() const noexcept { return capacity() * m_blockSize; }

private:
    void addChunk(std::size_t blocks);

    std::string m_name;
    std::size_t m_blockSize = 0;
    std::size_t m_alignment = 0;
    std::size_t m_limit = 0;
    PoolGrowth m_growth = PoolGrowth::Grow;
    std::vector<std::pair<std::byte*, std::size_t>> m_chunks; // начало и число блоков
    void* m_free = nullptr; // список свободных: в начале блока — следующий
    std::atomic<std::size_t> m_used{0};
    std::atomic<std::size_t> m_capacity{0};
    std::atomic<std::size_t> m_peak{0};
};

// Пул объектов T.
template <typename T> class Pool {
public:
    explicit Pool(std::string_view name, std::size_t limit = BlockPool::kChunkBlocks,
                  PoolGrowth growth = PoolGrowth::Grow)
        : m_blocks(name, sizeof(T), alignof(T), limit, growth) {}

    // Объект в свободном блоке; пул полон — nullptr. Исключение конструктора — блок возвращается в пул.
    template <typename... Args> [[nodiscard]] T* create(Args&&... args) {
        void* block = m_blocks.allocate();
        if (block == nullptr) {
            return nullptr;
        }
        try {
            return ::new (block) T(std::forward<Args>(args)...);
        } catch (...) {
            m_blocks.deallocate(block);
            throw;
        }
    }
    void destroy(T* object) noexcept {
        if (object != nullptr) {
            object->~T();
            m_blocks.deallocate(object);
        }
    }

    // Владеющий указатель: удаление возвращает блок в пул. Пул живёт дольше указателей.
    struct Deleter {
        Pool* pool = nullptr;
        void operator()(T* object) const noexcept { pool->destroy(object); }
    };
    using Ptr = std::unique_ptr<T, Deleter>;
    template <typename... Args> [[nodiscard]] Ptr make(Args&&... args) {
        return Ptr(create(std::forward<Args>(args)...), Deleter{this});
    }

    [[nodiscard]] bool owns(const T* object) const noexcept { return m_blocks.owns(object); }
    [[nodiscard]] std::size_t used() const noexcept { return m_blocks.used(); }
    [[nodiscard]] std::size_t capacity() const noexcept { return m_blocks.capacity(); }
    [[nodiscard]] const BlockPool& blocks() const noexcept { return m_blocks; }

private:
    BlockPool m_blocks;
};

// Хэндл значения плотного массива: индекс слота и поколение. Пустой (по умолчанию) — valid() ложно.
struct SlotKey {
    static constexpr std::uint32_t kNone = std::numeric_limits<std::uint32_t>::max();

    std::uint32_t index = kNone;
    std::uint32_t generation = 0;

    [[nodiscard]] bool valid() const noexcept { return index != kNone; }
    friend bool operator==(const SlotKey&, const SlotKey&) = default;
};

template <typename T> class SlotMap {
public:
    using iterator = typename std::vector<T>::iterator;
    using const_iterator = typename std::vector<T>::const_iterator;

    template <typename... Args> SlotKey emplace(Args&&... args) {
        std::uint32_t index = 0;
        if (m_freeHead != SlotKey::kNone) {
            index = m_freeHead;
            m_freeHead = m_slots[index].next;
        } else {
            index = static_cast<std::uint32_t>(m_slots.size());
            m_slots.push_back(Slot{});
        }
        m_values.emplace_back(std::forward<Args>(args)...);
        m_valueSlots.push_back(index);
        Slot& slot = m_slots[index];
        slot.dense = static_cast<std::uint32_t>(m_values.size() - 1);
        slot.next = SlotKey::kNone;
        return SlotKey{index, slot.generation};
    }
    SlotKey insert(T value) { return emplace(std::move(value)); }

    // Удалить значение; хэндл уже неверен — false. Последнее значение встаёт на место удалённого.
    bool erase(SlotKey key) {
        if (!contains(key)) {
            return false;
        }
        Slot& slot = m_slots[key.index];
        const std::uint32_t dense = slot.dense;
        const std::uint32_t last = static_cast<std::uint32_t>(m_values.size() - 1);
        if (dense != last) {
            m_values[dense] = std::move(m_values[last]);
            m_valueSlots[dense] = m_valueSlots[last];
            m_slots[m_valueSlots[dense]].dense = dense;
        }
        m_values.pop_back();
        m_valueSlots.pop_back();
        // Поколение 0 — у пустого хэндла не бывает: после переполнения — 1.
        slot.generation = slot.generation == std::numeric_limits<std::uint32_t>::max() ? 1 : slot.generation + 1;
        slot.dense = SlotKey::kNone;
        slot.next = m_freeHead;
        m_freeHead = key.index;
        return true;
    }

    [[nodiscard]] bool contains(SlotKey key) const noexcept {
        return key.index < m_slots.size() && m_slots[key.index].generation == key.generation &&
               m_slots[key.index].dense != SlotKey::kNone;
    }
    [[nodiscard]] T* get(SlotKey key) noexcept { return contains(key) ? &m_values[m_slots[key.index].dense] : nullptr; }
    [[nodiscard]] const T* get(SlotKey key) const noexcept {
        return contains(key) ? &m_values[m_slots[key.index].dense] : nullptr;
    }

    [[nodiscard]] std::size_t size() const noexcept { return m_values.size(); }
    [[nodiscard]] bool empty() const noexcept { return m_values.empty(); }
    void reserve(std::size_t count) {
        m_values.reserve(count);
        m_valueSlots.reserve(count);
        m_slots.reserve(count);
    }
    // Удалить всё: прежние хэндлы становятся неверными.
    void clear() {
        while (!m_values.empty()) {
            (void)erase(keyAt(m_values.size() - 1));
        }
    }

    // Значения подряд (порядок меняется при удалении).
    [[nodiscard]] iterator begin() noexcept { return m_values.begin(); }
    [[nodiscard]] iterator end() noexcept { return m_values.end(); }
    [[nodiscard]] const_iterator begin() const noexcept { return m_values.begin(); }
    [[nodiscard]] const_iterator end() const noexcept { return m_values.end(); }
    [[nodiscard]] T& valueAt(std::size_t dense) noexcept { return m_values[dense]; }
    [[nodiscard]] const T& valueAt(std::size_t dense) const noexcept { return m_values[dense]; }
    // Хэндл значения номер dense.
    [[nodiscard]] SlotKey keyAt(std::size_t dense) const noexcept {
        const std::uint32_t index = m_valueSlots[dense];
        return SlotKey{index, m_slots[index].generation};
    }
    // Хэндлы всех значений (обход, во время которого значения удаляются).
    [[nodiscard]] std::vector<SlotKey> keys() const {
        std::vector<SlotKey> result;
        result.reserve(m_values.size());
        for (std::size_t dense = 0; dense < m_values.size(); ++dense) {
            result.push_back(keyAt(dense));
        }
        return result;
    }

private:
    struct Slot {
        std::uint32_t dense = SlotKey::kNone; // номер значения; kNone — слот свободен
        std::uint32_t next = SlotKey::kNone; // следующий свободный
        std::uint32_t generation = 1;
    };

    std::vector<T> m_values;
    std::vector<std::uint32_t> m_valueSlots; // слот каждого значения
    std::vector<Slot> m_slots;
    std::uint32_t m_freeHead = SlotKey::kNone;
};

} // namespace rccfrg::core
