#include <rccfrg/core/random.hpp>

namespace rccfrg::core {

int Random::range(int min, int max) {
    if (max <= min) {
        return min;
    }
    const auto span = static_cast<std::uint64_t>(static_cast<std::int64_t>(max) - min) + 1u;
    constexpr std::uint64_t kOutputs = 1ull << 32; // mt19937 — 32 бита
    // Отбрасываем хвост, который не делится на span: иначе младшие числа выпадали бы чаще.
    const std::uint64_t limit = kOutputs - kOutputs % span;
    std::uint64_t value = 0;
    do {
        value = m_engine();
    } while (value >= limit);
    return static_cast<int>(static_cast<std::int64_t>(min) + static_cast<std::int64_t>(value % span));
}

bool Random::chance(int percent) {
    if (percent <= 0) {
        return false;
    }
    if (percent >= 100) {
        return true;
    }
    return range(1, 100) <= percent;
}

double Random::unit() {
    return static_cast<double>(m_engine()) / 4294967296.0;
}

} // namespace rccfrg::core
