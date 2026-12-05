#include <rccfrg/core/log.hpp>
#include <rccfrg/core/pool.hpp>

#include <algorithm>
#include <cstring>
#include <functional>

namespace rccfrg::core {

namespace {

// Блок держит указатель на следующий свободный: не меньше указателя и выровнен под него.
std::size_t blockSizeFor(std::size_t size, std::size_t alignment) {
    const std::size_t align = std::max(alignment, alignof(void*));
    const std::size_t bytes = std::max(size, sizeof(void*));
    return (bytes + align - 1) / align * align;
}

void* nextOf(void* block) noexcept {
    void* next = nullptr;
    std::memcpy(&next, block, sizeof(next));
    return next;
}

void setNext(void* block, void* next) noexcept {
    std::memcpy(block, &next, sizeof(next));
}

} // namespace

BlockPool::BlockPool(std::string_view name, std::size_t blockSize, std::size_t alignment, std::size_t limit,
                     PoolGrowth growth)
    : m_name(name), m_blockSize(blockSizeFor(blockSize, alignment)), m_alignment(std::max(alignment, alignof(void*))),
      m_limit(std::max<std::size_t>(limit, 1)), m_growth(growth) {
    addChunk(m_limit);
    detail::registerPool(this);
}

BlockPool::~BlockPool() {
    detail::unregisterPool(this);
    if (kMemoryDebug && used() > 0) {
        RCCFRG_LOG_WARN("core", "Пул «%s» удаляется, а блоков занято: %zu", m_name.c_str(), used());
    }
    for (const auto& [data, blocks] : m_chunks) {
        detail::unpoisonMemory(data, blocks * m_blockSize);
        ::operator delete(data, std::align_val_t(m_alignment));
    }
}

void BlockPool::addChunk(std::size_t blocks) {
    auto* data = static_cast<std::byte*>(::operator new(blocks * m_blockSize, std::align_val_t(m_alignment)));
    m_chunks.emplace_back(data, blocks);
    // Блоки куска — в начало списка свободных, по порядку адресов.
    for (std::size_t i = blocks; i-- > 0;) {
        void* block = data + i * m_blockSize;
        if (kMemoryDebug) {
            std::memset(block, kFreedMemoryPattern, m_blockSize);
        }
        setNext(block, m_free);
        m_free = block;
    }
    detail::poisonMemory(data, blocks * m_blockSize);
    m_capacity.fetch_add(blocks, std::memory_order_relaxed);
}

void* BlockPool::allocate() {
    if (m_free == nullptr) {
        const std::size_t capacity = this->capacity();
        if (m_growth == PoolGrowth::Fixed && capacity >= m_limit) {
            return nullptr;
        }
        addChunk(kChunkBlocks);
    }
    void* block = m_free;
    detail::unpoisonMemory(block, m_blockSize);
    m_free = nextOf(block);
    const std::size_t used = m_used.fetch_add(1, std::memory_order_relaxed) + 1;
    if (used > m_peak.load(std::memory_order_relaxed)) {
        m_peak.store(used, std::memory_order_relaxed);
    }
    return block;
}

void BlockPool::deallocate(void* block) noexcept {
    if (block == nullptr) {
        return;
    }
    if (kMemoryDebug) {
        std::memset(block, kFreedMemoryPattern, m_blockSize);
    }
    setNext(block, m_free);
    m_free = block;
    detail::poisonMemory(block, m_blockSize);
    m_used.fetch_sub(1, std::memory_order_relaxed);
}

bool BlockPool::owns(const void* block) const noexcept {
    const auto* address = static_cast<const std::byte*>(block);
    const std::less<const std::byte*> before;
    return std::any_of(m_chunks.begin(), m_chunks.end(), [&](const auto& chunk) {
        const std::byte* begin = chunk.first;
        const std::byte* end = begin + chunk.second * m_blockSize;
        return !before(address, begin) && before(address, end) &&
               static_cast<std::size_t>(address - begin) % m_blockSize == 0;
    });
}

} // namespace rccfrg::core
