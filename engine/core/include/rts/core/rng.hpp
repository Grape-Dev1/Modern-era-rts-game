#pragma once

// Deterministic random numbers (PCG32). Same seed, same sequence, on every platform.
// The simulation owns one instance; never use std::rand or <random> distributions
// in the simulation, because their output differs between standard libraries.

#include <cstdint>

#include "rts/core/fixed.hpp"

namespace rts {

class Rng {
public:
    explicit constexpr Rng(std::uint64_t seed = 0x853c49e6748fea9bULL, std::uint64_t stream = 0xda3e39cb94b95bdbULL)
        : state_(0), inc_((stream << 1u) | 1u) {
        next();
        state_ += seed;
        next();
    }

    constexpr std::uint32_t next() {
        std::uint64_t old = state_;
        state_ = old * 6364136223846793005ULL + inc_;
        auto xorshifted = static_cast<std::uint32_t>(((old >> 18u) ^ old) >> 27u);
        auto rot = static_cast<std::uint32_t>(old >> 59u);
        return (xorshifted >> rot) | (xorshifted << ((32u - rot) & 31u));
    }

    // Uniform integer in [0, bound). Uses rejection to avoid modulo bias.
    constexpr std::uint32_t below(std::uint32_t bound) {
        if (bound == 0) return 0;
        std::uint32_t threshold = (0u - bound) % bound;
        for (;;) {
            std::uint32_t r = next();
            if (r >= threshold) return r % bound;
        }
    }

    // Uniform integer in [lo, hi].
    constexpr std::int32_t range(std::int32_t lo, std::int32_t hi) {
        return lo + static_cast<std::int32_t>(below(static_cast<std::uint32_t>(hi - lo + 1)));
    }

    // Uniform Fixed in [0, 1).
    constexpr Fixed unit() { return Fixed::fromRaw(static_cast<std::int64_t>(next() >> 16)); }

    // Uniform Fixed in [lo, hi).
    constexpr Fixed range(Fixed lo, Fixed hi) { return lo + (hi - lo) * unit(); }

    constexpr std::uint64_t state() const { return state_; }

private:
    std::uint64_t state_;
    std::uint64_t inc_;
};

}  // namespace rts
