#pragma once

// FNV-1a 64-bit hashing, used for per-tick simulation checksums.

#include <cstddef>
#include <cstdint>
#include <span>

namespace rts {

class Hasher {
public:
    constexpr void addBytes(std::span<const std::byte> bytes) {
        for (std::byte b : bytes) {
            hash_ ^= static_cast<std::uint64_t>(b);
            hash_ *= 0x100000001b3ULL;
        }
    }

    constexpr void add(std::uint64_t v) {
        for (int i = 0; i < 8; ++i) {
            hash_ ^= (v >> (i * 8)) & 0xffu;
            hash_ *= 0x100000001b3ULL;
        }
    }
    constexpr void add(std::int64_t v) { add(static_cast<std::uint64_t>(v)); }
    constexpr void add(std::uint32_t v) { add(static_cast<std::uint64_t>(v)); }
    constexpr void add(std::int32_t v) { add(static_cast<std::uint64_t>(static_cast<std::int64_t>(v))); }

    constexpr std::uint64_t value() const { return hash_; }

private:
    std::uint64_t hash_ = 0xcbf29ce484222325ULL;
};

}  // namespace rts
