#include <cmath>

#include <doctest/doctest.h>

#include "rts/core/fixed.hpp"
#include "rts/core/hash.hpp"
#include "rts/core/rng.hpp"

using namespace rts;

TEST_CASE("fixed arithmetic") {
    CHECK((2_fx + 3_fx) == 5_fx);
    CHECK((2_fx - 3_fx) == -1_fx);
    CHECK((1.5_fx * 4_fx) == 6_fx);
    CHECK((7_fx / 2_fx) == 3.5_fx);
    CHECK((-7_fx / 2_fx) == -3.5_fx);
    CHECK((-1.5_fx * 2_fx) == -3_fx);
    CHECK(Fixed::fromRatio(1, 4) == 0.25_fx);
    CHECK((3.75_fx).toInt() == 3);
    CHECK((-0.5_fx).toInt() == -1);  // floor
}

TEST_CASE("fixed sqrt and vectors") {
    CHECK(sqrt(16_fx) == 4_fx);
    CHECK(sqrt(0_fx) == 0_fx);
    CHECK(sqrt(-4_fx) == 0_fx);
    CHECK(std::abs(sqrt(2_fx).toDouble() - 1.41421356) < 1e-4);
    CHECK(sqrt(1000000_fx) == 1000_fx);

    FVec2 v{3_fx, 4_fx};
    CHECK(v.length() == 5_fx);
    FVec2 n = v.normalized();
    CHECK(std::abs(n.x.toDouble() - 0.6) < 1e-4);
    CHECK(std::abs(n.y.toDouble() - 0.8) < 1e-4);
    CHECK(FVec2{}.normalized() == FVec2{});
    CHECK(std::abs(v.clampedLength(1_fx).length().toDouble() - 1.0) < 1e-3);
}

TEST_CASE("rng is deterministic and in range") {
    Rng a(42), b(42), c(43);
    bool differs = false;
    for (int i = 0; i < 1000; ++i) {
        std::uint32_t x = a.next();
        CHECK(x == b.next());
        if (x != c.next()) differs = true;
    }
    CHECK(differs);

    Rng r(1);
    for (int i = 0; i < 1000; ++i) {
        CHECK(r.below(10) < 10u);
        Fixed u = r.unit();
        CHECK(u >= 0_fx);
        CHECK(u < 1_fx);
        auto v = r.range(-3, 3);
        CHECK(v >= -3);
        CHECK(v <= 3);
    }
}

TEST_CASE("pcg32 matches the reference sequence") {
    // First outputs of the reference pcg32 demo (seed 42, stream 54).
    Rng r(42u, 54u);
    CHECK(r.next() == 0xa15c02b7u);
    CHECK(r.next() == 0x7b47f409u);
    CHECK(r.next() == 0xba1d3330u);
}

TEST_CASE("hasher is order sensitive") {
    Hasher a, b;
    a.add(std::uint64_t{1});
    a.add(std::uint64_t{2});
    b.add(std::uint64_t{2});
    b.add(std::uint64_t{1});
    CHECK(a.value() != b.value());
}
