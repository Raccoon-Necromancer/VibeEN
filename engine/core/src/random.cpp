#include <rccfrg/core/random.hpp>

#include <cstdio>

namespace rccfrg::core {

namespace {

constexpr std::uint64_t kMultiplier = 6364136223846793005ull;
// Последовательность по умолчанию (pcg32_srandom из эталонной реализации PCG).
constexpr std::uint64_t kStream = 0xda3e39cb94b95bdbull;

} // namespace

void Random::reseed(std::uint32_t seed) noexcept {
    // Как pcg32_srandom_r(seed, stream) эталонной реализации.
    m_state.state = 0;
    m_state.increment = (kStream << 1u) | 1u;
    (void)next();
    m_state.state += seed;
    (void)next();
}

std::uint32_t Random::next() noexcept {
    const std::uint64_t old = m_state.state;
    m_state.state = old * kMultiplier + m_state.increment;
    const auto shifted = static_cast<std::uint32_t>(((old >> 18u) ^ old) >> 27u);
    const auto rotation = static_cast<std::uint32_t>(old >> 59u);
    return (shifted >> rotation) | (shifted << ((0u - rotation) & 31u));
}

int Random::range(int min, int max) noexcept {
    if (max <= min) {
        return min;
    }
    const auto span = static_cast<std::uint64_t>(static_cast<std::int64_t>(max) - min) + 1u;
    constexpr std::uint64_t kOutputs = 1ull << 32; // PCG32 — 32 бита
    // Отбрасываем хвост, который не делится на span: иначе младшие числа выпадали бы чаще.
    const std::uint64_t limit = kOutputs - kOutputs % span;
    std::uint64_t value = 0;
    do {
        value = next();
    } while (value >= limit);
    return static_cast<int>(static_cast<std::int64_t>(min) + static_cast<std::int64_t>(value % span));
}

bool Random::chance(int percent) noexcept {
    if (percent <= 0) {
        return false;
    }
    if (percent >= 100) {
        return true;
    }
    return range(1, 100) <= percent;
}

double Random::unit() noexcept {
    return static_cast<double>(next()) / 4294967296.0;
}

void Random::setState(RandomState state) noexcept {
    state.increment |= 1u;
    m_state = state;
}

std::string formatRandomState(const RandomState& state) {
    char text[33];
    std::snprintf(text, sizeof(text), "%016llx%016llx", static_cast<unsigned long long>(state.state),
                  static_cast<unsigned long long>(state.increment));
    return text;
}

std::optional<RandomState> parseRandomState(std::string_view text) noexcept {
    if (text.size() != 32) {
        return std::nullopt;
    }
    std::uint64_t parts[2] = {0, 0};
    for (std::size_t i = 0; i < 32; ++i) {
        const char c = text[i];
        std::uint64_t digit = 0;
        if (c >= '0' && c <= '9') {
            digit = static_cast<std::uint64_t>(c - '0');
        } else if (c >= 'a' && c <= 'f') {
            digit = static_cast<std::uint64_t>(c - 'a') + 10;
        } else if (c >= 'A' && c <= 'F') {
            digit = static_cast<std::uint64_t>(c - 'A') + 10;
        } else {
            return std::nullopt;
        }
        parts[i / 16] = (parts[i / 16] << 4u) | digit;
    }
    return RandomState{parts[0], parts[1] | 1u};
}

} // namespace rccfrg::core
