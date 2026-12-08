#pragma once

// An in-memory network for tests: no sockets and no threads, with simulated latency on a
// virtual clock that the test advances. Deterministic for a given seed.

#include <cstdint>
#include <memory>
#include <vector>

#include "rts/net/transport.hpp"

namespace rts::net {

class LoopbackNetwork {
public:
    struct Options {
        std::uint32_t latencyMs = 0;  // one way
        std::uint32_t jitterMs = 0;   // up to this much extra, per message (order is kept)
        std::uint64_t seed = 1;
    };
    explicit LoopbackNetwork(Options options);
    LoopbackNetwork() : LoopbackNetwork(Options{}) {}
    ~LoopbackNetwork();

    // The host end. Call once.
    Transport& host();
    // A new client end, connected to the host.
    Transport& connect();
    // Moves the virtual clock forward; messages due by then become visible to poll().
    void advance(std::uint32_t ms);
    std::uint32_t now() const { return now_; }

    struct Impl;

private:
    std::unique_ptr<Impl> impl_;
    std::uint32_t now_ = 0;
};

}  // namespace rts::net
