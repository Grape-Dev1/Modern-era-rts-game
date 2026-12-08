#pragma once

// A transport moves byte messages between the host and its clients: reliable and in order,
// like a TCP stream cut into messages. The host sees one peer per client; a client sees the
// host as peer kHostPeer.

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace rts::net {

using PeerId = std::uint32_t;
inline constexpr PeerId kHostPeer = 0;

struct TransportEvent {
    enum class Kind : std::uint8_t { Connected, Disconnected, Data };
    Kind kind = Kind::Data;
    PeerId peer = 0;
    std::vector<std::byte> data;  // Data only
};

class Transport {
public:
    virtual ~Transport() = default;
    // Queues a reliable, ordered message to `peer`.
    virtual void send(PeerId peer, std::span<const std::byte> data) = 0;
    // Appends whatever has arrived since the last poll.
    virtual void poll(std::vector<TransportEvent>& out) = 0;
    // Hangs up on `peer` (the host drops a client; a client leaves).
    virtual void close(PeerId peer) = 0;
    // Round-trip time to `peer` in milliseconds, or -1 if not known yet.
    virtual int pingMs(PeerId peer) const = 0;
};

// Real networking over UDP through GameNetworkingSockets.
struct GnsOptions {
    int fakeLagMs = 0;          // added to every packet sent (both ways, so the round trip grows by twice this)
    float fakeLossPercent = 0;  // packets dropped on send; reliable messages are resent
};
// Starts the library once per process. Returns false with a reason if it cannot.
bool initGns(const GnsOptions& options, std::string* error = nullptr);
void shutdownGns();
std::unique_ptr<Transport> gnsListen(std::uint16_t port, std::string* error = nullptr);
// `address` is "ip" or "ip:port" (default port kDefaultPort).
std::unique_ptr<Transport> gnsConnect(const std::string& address, std::string* error = nullptr);
inline constexpr std::uint16_t kDefaultPort = 27450;

}  // namespace rts::net
