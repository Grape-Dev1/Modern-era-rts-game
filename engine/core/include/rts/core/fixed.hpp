#pragma once

// Deterministic fixed-point math for the simulation.
//
// Floating point results can differ between compilers, CPUs and optimisation
// levels, which breaks lockstep multiplayer and replays. Everything inside
// `rts::sim` therefore uses `Fixed`: a signed 64-bit integer with 16
// fractional bits (Q47.16). Only integer operations are used, so results are
// bit-identical on every platform.
//
// Range: products of two values are computed in 64 bits, so keep operands
// below about +/-46000 when multiplying two large values. Map coordinates
// (a few thousand metres) are far inside that.

#include <compare>
#include <cstdint>
#include <limits>

namespace rts {

class Fixed {
public:
    static constexpr int kFracBits = 16;
    static constexpr std::int64_t kOne = std::int64_t{1} << kFracBits;

    constexpr Fixed() = default;

    static constexpr Fixed fromRaw(std::int64_t raw) {
        Fixed f;
        f.raw_ = raw;
        return f;
    }
    static constexpr Fixed fromInt(std::int64_t v) { return fromRaw(v * kOne); }
    // Exact for ratios that are representable; rounds toward zero otherwise.
    static constexpr Fixed fromRatio(std::int64_t num, std::int64_t den) { return fromRaw(num * kOne / den); }
    // Only for constants and tools. Never call this with runtime simulation data.
    static constexpr Fixed fromDouble(double v) {
        return fromRaw(static_cast<std::int64_t>(v * static_cast<double>(kOne) + (v >= 0 ? 0.5 : -0.5)));
    }

    constexpr std::int64_t raw() const { return raw_; }
    constexpr std::int64_t toInt() const { return raw_ >> kFracBits; }  // floor
    // For rendering and debugging only.
    constexpr float toFloat() const { return static_cast<float>(raw_) / static_cast<float>(kOne); }
    constexpr double toDouble() const { return static_cast<double>(raw_) / static_cast<double>(kOne); }

    static constexpr Fixed zero() { return fromRaw(0); }
    static constexpr Fixed one() { return fromRaw(kOne); }
    static constexpr Fixed half() { return fromRaw(kOne / 2); }
    static constexpr Fixed max() { return fromRaw(std::numeric_limits<std::int64_t>::max()); }

    constexpr Fixed operator-() const { return fromRaw(-raw_); }
    constexpr Fixed operator+(Fixed o) const { return fromRaw(raw_ + o.raw_); }
    constexpr Fixed operator-(Fixed o) const { return fromRaw(raw_ - o.raw_); }
    constexpr Fixed operator*(Fixed o) const { return fromRaw((raw_ * o.raw_) >> kFracBits); }
    constexpr Fixed operator/(Fixed o) const { return fromRaw((raw_ << kFracBits) / o.raw_); }
    constexpr Fixed operator*(std::int64_t s) const { return fromRaw(raw_ * s); }
    constexpr Fixed operator/(std::int64_t s) const { return fromRaw(raw_ / s); }

    constexpr Fixed& operator+=(Fixed o) { raw_ += o.raw_; return *this; }
    constexpr Fixed& operator-=(Fixed o) { raw_ -= o.raw_; return *this; }
    constexpr Fixed& operator*=(Fixed o) { *this = *this * o; return *this; }
    constexpr Fixed& operator/=(Fixed o) { *this = *this / o; return *this; }

    constexpr auto operator<=>(const Fixed&) const = default;

private:
    std::int64_t raw_ = 0;
};

constexpr Fixed operator""_fx(unsigned long long v) { return Fixed::fromInt(static_cast<std::int64_t>(v)); }
constexpr Fixed operator""_fx(long double v) { return Fixed::fromDouble(static_cast<double>(v)); }

constexpr Fixed abs(Fixed v) { return v < Fixed::zero() ? -v : v; }
constexpr Fixed min(Fixed a, Fixed b) { return a < b ? a : b; }
constexpr Fixed max(Fixed a, Fixed b) { return a < b ? b : a; }
constexpr Fixed clamp(Fixed v, Fixed lo, Fixed hi) { return v < lo ? lo : (hi < v ? hi : v); }
constexpr Fixed lerp(Fixed a, Fixed b, Fixed t) { return a + (b - a) * t; }

// Integer square root of a 64-bit unsigned value (floor).
constexpr std::uint64_t isqrt(std::uint64_t n) {
    std::uint64_t result = 0;
    std::uint64_t bit = std::uint64_t{1} << 62;
    while (bit > n) bit >>= 2;
    while (bit != 0) {
        if (n >= result + bit) {
            n -= result + bit;
            result = (result >> 1) + bit;
        } else {
            result >>= 1;
        }
        bit >>= 2;
    }
    return result;
}

// sqrt(v) for v >= 0; negative input returns zero.
constexpr Fixed sqrt(Fixed v) {
    if (v.raw() <= 0) return Fixed::zero();
    // sqrt(raw / 2^16) * 2^16 == sqrt(raw * 2^16)
    return Fixed::fromRaw(static_cast<std::int64_t>(isqrt(static_cast<std::uint64_t>(v.raw()) << Fixed::kFracBits)));
}

struct FVec2 {
    Fixed x;
    Fixed y;

    constexpr FVec2 operator+(FVec2 o) const { return {x + o.x, y + o.y}; }
    constexpr FVec2 operator-(FVec2 o) const { return {x - o.x, y - o.y}; }
    constexpr FVec2 operator-() const { return {-x, -y}; }
    constexpr FVec2 operator*(Fixed s) const { return {x * s, y * s}; }
    constexpr FVec2 operator/(Fixed s) const { return {x / s, y / s}; }
    constexpr FVec2& operator+=(FVec2 o) { x += o.x; y += o.y; return *this; }
    constexpr FVec2& operator-=(FVec2 o) { x -= o.x; y -= o.y; return *this; }
    constexpr bool operator==(const FVec2&) const = default;

    constexpr Fixed dot(FVec2 o) const { return x * o.x + y * o.y; }
    constexpr Fixed lengthSq() const { return dot(*this); }
    constexpr Fixed length() const { return sqrt(lengthSq()); }

    // Unit vector in the same direction, or zero for a zero vector.
    constexpr FVec2 normalized() const {
        Fixed len = length();
        if (len.raw() == 0) return {};
        return {x / len, y / len};
    }
    // Same direction, length at most `maxLen`.
    constexpr FVec2 clampedLength(Fixed maxLen) const {
        Fixed lenSq = lengthSq();
        if (lenSq <= maxLen * maxLen) return *this;
        return normalized() * maxLen;
    }
};

}  // namespace rts
