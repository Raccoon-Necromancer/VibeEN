#pragma once

// Кадровая арена (шаг M12d): временная память на один кадр.
//
//   std::pmr::vector<DrawItem> items(&core::frameArena());   // память — из арены потока
//   std::pmr::string label(&core::frameArena());
//   …                                                         // в конце кадра плеер сбрасывает арену
//
// Арена сдвигает указатель по блоку (256 КБ): выделение — сложение, освобождение ничего не делает, сброс в конце
// кадра — O(1). Если блока не хватило, берётся следующий, а при сбросе блоки сливаются в один большой — со
// следующего кадра места хватает. Арена — std::pmr::memory_resource: временные std::pmr::vector и
// std::pmr::string берут память из неё. Память арены верна до сброса (или отката к метке): контейнер из арены
// не должен пережить кадр.
//
// У каждого потока своя арена (frameArena()): главный поток сбрасывает её в конце кадра, а задача планировщика
// (core/jobs.hpp) получает её с меткой — после задачи арена откатывается к метке. В отладочной сборке после сброса
// память заполняется узором и помечается для ASan: указатель, переживший кадр, ловится сразу.

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory_resource>
#include <string>
#include <vector>

namespace rccfrg::core {

class FrameArena final : public std::pmr::memory_resource {
public:
    static constexpr std::size_t kDefaultBlock = std::size_t{256} * 1024;

    // Блок берётся при первом выделении.
    explicit FrameArena(std::size_t blockSize = kDefaultBlock);
    FrameArena(const FrameArena&) = delete;
    FrameArena& operator=(const FrameArena&) = delete;
    ~FrameArena() override;

    // Место в арене: откат к нему освобождает всё, что выделено после.
    struct Marker {
        std::size_t block = 0;
        std::size_t offset = 0;
        std::size_t used = 0;
    };
    [[nodiscard]] Marker mark() const noexcept { return {m_block, m_offset, m_used}; }
    void rewind(const Marker& marker) noexcept;

    // Конец кадра: всё выделенное освобождается. Блоков было больше одного — они сливаются в один.
    void reset() noexcept;

    // Байт выделено с последнего сброса.
    [[nodiscard]] std::size_t used() const noexcept { return m_used; }
    // Больше всего байт сразу с последнего сброса (откаты к меткам его не уменьшают) — память кадра.
    [[nodiscard]] std::size_t framePeak() const noexcept { return m_used > m_framePeak ? m_used : m_framePeak; }
    // Память кадра к последнему сбросу и больше всего за кадр.
    [[nodiscard]] std::size_t lastFrame() const noexcept { return m_lastFrame; }
    [[nodiscard]] std::size_t peak() const noexcept { return m_peak; }
    // Память блоков (учёт памяти читает её из любого потока).
    [[nodiscard]] std::size_t capacity() const noexcept { return m_capacity.load(std::memory_order_relaxed); }
    // Сколько раз блока не хватило (взят следующий).
    [[nodiscard]] std::uint64_t overflows() const noexcept { return m_overflows; }

private:
    struct Block {
        std::byte* data = nullptr;
        std::size_t size = 0;
    };

    void* do_allocate(std::size_t bytes, std::size_t alignment) override;
    void do_deallocate(void* /*address*/, std::size_t /*bytes*/, std::size_t /*alignment*/) override {}
    [[nodiscard]] bool do_is_equal(const std::pmr::memory_resource& other) const noexcept override {
        return this == &other;
    }
    // Освобождённый хвост: узор и пометка для ASan.
    void scrub(std::size_t fromBlock, std::size_t fromOffset) noexcept;
    void freeBlocks() noexcept;

    std::size_t m_blockSize = kDefaultBlock;
    std::vector<Block> m_blocks;
    std::size_t m_block = 0; // текущий блок
    std::size_t m_offset = 0; // занято в текущем блоке
    std::size_t m_used = 0;
    std::size_t m_framePeak = 0;
    std::size_t m_lastFrame = 0;
    std::size_t m_peak = 0;
    std::atomic<std::size_t> m_capacity{0};
    std::uint64_t m_overflows = 0;
};

// Арена этого потока (создаётся при первом обращении).
[[nodiscard]] FrameArena& frameArena() noexcept;

// Временные контейнеры в арене потока.
template <typename T> using FrameVector = std::pmr::vector<T>;
using FrameString = std::pmr::string;
template <typename T> [[nodiscard]] FrameVector<T> frameVector() {
    return FrameVector<T>(&frameArena());
}
[[nodiscard]] inline FrameString frameString() {
    return FrameString(&frameArena());
}

// Откат арены потока к метке при выходе из блока (задача планировщика, временная работа вне кадра).
class FrameArenaScope {
public:
    FrameArenaScope() : m_arena(frameArena()), m_marker(m_arena.mark()) {}
    ~FrameArenaScope() { m_arena.rewind(m_marker); }
    FrameArenaScope(const FrameArenaScope&) = delete;
    FrameArenaScope& operator=(const FrameArenaScope&) = delete;

private:
    FrameArena& m_arena;
    FrameArena::Marker m_marker;
};

} // namespace rccfrg::core
