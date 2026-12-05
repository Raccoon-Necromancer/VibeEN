#include <rccfrg/core/message.hpp>

#include <atomic>
#include <mutex>
#include <utility>

namespace rccfrg::core {

namespace {

struct TableSlot {
    std::mutex mutex;
    std::shared_ptr<const MessageTable> table;
    std::atomic<unsigned> generation{0};
};

TableSlot& slot() {
    static TableSlot instance;
    return instance;
}

} // namespace

void setMessageTable(std::shared_ptr<const MessageTable> table) {
    TableSlot& current = slot();
    {
        const std::lock_guard lock(current.mutex);
        current.table = std::move(table);
    }
    current.generation.fetch_add(1, std::memory_order_acq_rel);
}

std::shared_ptr<const MessageTable> messageTable() {
    TableSlot& current = slot();
    const std::lock_guard lock(current.mutex);
    return current.table;
}

unsigned messageTableGeneration() noexcept {
    return slot().generation.load(std::memory_order_acquire);
}

std::string formatMessage(std::string_view text, std::span<const std::string> args) {
    std::string result;
    result.reserve(text.size());
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '{' && i + 2 < text.size() && text[i + 1] >= '0' && text[i + 1] <= '9' && text[i + 2] == '}') {
            const auto index = static_cast<std::size_t>(text[i + 1] - '0');
            if (index < args.size()) {
                result += args[index];
                i += 2;
                continue;
            }
        }
        result += text[i];
    }
    return result;
}

namespace detail {

std::string message(std::string_view key, std::string_view ru, std::span<const std::string> args) {
    const std::shared_ptr<const MessageTable> table = messageTable();
    if (table != nullptr) {
        if (const auto it = table->find(std::string(key)); it != table->end()) {
            return formatMessage(it->second, args);
        }
    }
    return formatMessage(ru, args);
}

} // namespace detail

} // namespace rccfrg::core
