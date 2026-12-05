#include <rccfrg/core/frame_arena.hpp>
#include <rccfrg/core/memory.hpp>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <new>

namespace rccfrg::core {

namespace {

// Не меньше 8: выделения идут по границам ячеек ASan (8 байт), и пометка недоступной памяти точна.
constexpr std::size_t kMinAlignment = 8;
// Слитый блок округляется до 64 КБ.
constexpr std::size_t kRound = std::size_t{64} * 1024;

std::size_t alignUp(std::size_t value, std::size_t alignment) {
    return (value + alignment - 1) / alignment * alignment;
}

} // namespace

FrameArena::FrameArena(std::size_t blockSize) : m_blockSize(std::max(blockSize, kRound)) {
    detail::registerArena(this);
}

FrameArena::~FrameArena() {
    detail::unregisterArena(this);
    freeBlocks();
}

void FrameArena::freeBlocks() noexcept {
    for (const Block& block : m_blocks) {
        detail::unpoisonMemory(block.data, block.size);
        ::operator delete(block.data, std::align_val_t(alignof(std::max_align_t)));
    }
    m_blocks.clear();
    m_capacity.store(0, std::memory_order_relaxed);
    m_block = 0;
    m_offset = 0;
}

void* FrameArena::do_allocate(std::size_t bytes, std::size_t alignment) {
    alignment = std::max(alignment, kMinAlignment);
    bytes = std::max<std::size_t>(bytes, 1);
    const auto newBlock = [&](std::size_t size) {
        auto* data = static_cast<std::byte*>(::operator new(size, std::align_val_t(alignof(std::max_align_t))));
        if (kMemoryDebug) {
            std::memset(data, kFreedMemoryPattern, size);
        }
        detail::poisonMemory(data, size);
        m_blocks.push_back({data, size});
        m_capacity.fetch_add(size, std::memory_order_relaxed);
    };
    if (m_blocks.empty()) {
        newBlock(std::max(m_blockSize, alignUp(bytes + alignment, kRound)));
    }
    for (;;) {
        const Block& block = m_blocks[m_block];
        const auto base = reinterpret_cast<std::uintptr_t>(block.data);
        const std::size_t start = alignUp(base + m_offset, alignment) - base;
        if (start + bytes <= block.size) {
            std::byte* result = block.data + start;
            m_used += start + bytes - m_offset;
            m_offset = start + bytes;
            detail::unpoisonMemory(result, bytes);
            return result;
        }
        // Блока не хватило: следующий (из прежних кадров) или новый.
        ++m_overflows;
        if (m_block + 1 == m_blocks.size()) {
            newBlock(std::max(m_blockSize, alignUp(bytes + alignment, kRound)));
        }
        ++m_block;
        m_offset = 0;
    }
}

void FrameArena::scrub(std::size_t fromBlock, std::size_t fromOffset) noexcept {
    for (std::size_t index = fromBlock; index <= m_block && index < m_blocks.size(); ++index) {
        const Block& block = m_blocks[index];
        const std::size_t begin = index == fromBlock ? fromOffset : 0;
        const std::size_t end = index == m_block ? m_offset : block.size;
        if (end <= begin) {
            continue;
        }
        if (kMemoryDebug) {
            detail::unpoisonMemory(block.data + begin, end - begin); // узор пишется и в пропуски выравнивания
            std::memset(block.data + begin, kFreedMemoryPattern, end - begin);
        }
        detail::poisonMemory(block.data + begin, end - begin);
    }
}

void FrameArena::rewind(const Marker& marker) noexcept {
    if (marker.block > m_block || (marker.block == m_block && marker.offset >= m_offset)) {
        return;
    }
    m_framePeak = framePeak();
    scrub(marker.block, marker.offset);
    m_block = marker.block;
    m_offset = marker.offset;
    m_used = marker.used;
}

void FrameArena::reset() noexcept {
    m_lastFrame = framePeak();
    m_peak = std::max(m_peak, m_lastFrame);
    m_framePeak = 0;
    if (m_blocks.size() > 1) {
        // Блока не хватило: со следующего кадра — один блок на всё (O(блоков), только когда кадр вырос).
        std::size_t total = 0;
        for (const Block& block : m_blocks) {
            total += block.size;
        }
        m_blockSize = alignUp(total, kRound);
        freeBlocks();
    } else {
        scrub(0, 0);
    }
    m_block = 0;
    m_offset = 0;
    m_used = 0;
}

FrameArena& frameArena() noexcept {
    thread_local FrameArena arena;
    return arena;
}

} // namespace rccfrg::core
