#include "rts/net/loopback.hpp"

#include <algorithm>
#include <map>

namespace rts::net {

namespace {
struct Delivery {
    std::uint32_t at = 0;
    TransportEvent event;
};
}  // namespace

struct LoopbackNetwork::Impl {
    class End final : public Transport {
    public:
        End(Impl& net, bool isHost, PeerId self) : net_(net), isHost_(isHost), self_(self) {}
        void send(PeerId peer, std::span<const std::byte> data) override {
            TransportEvent e;
            e.kind = TransportEvent::Kind::Data;
            e.data.assign(data.begin(), data.end());
            net_.post(*this, peer, std::move(e));
        }
        void poll(std::vector<TransportEvent>& out) override {
            auto due = std::stable_partition(inbox_.begin(), inbox_.end(), [&](const Delivery& d) { return d.at <= net_.owner->now(); });
            for (auto it = inbox_.begin(); it != due; ++it) out.push_back(std::move(it->event));
            inbox_.erase(inbox_.begin(), due);
        }
        void close(PeerId peer) override {
            TransportEvent e;
            e.kind = TransportEvent::Kind::Disconnected;
            net_.post(*this, peer, std::move(e));
            closed_.push_back(peer);
        }
        int pingMs(PeerId) const override { return static_cast<int>(net_.options.latencyMs * 2); }

        Impl& net_;
        bool isHost_;
        PeerId self_;  // for a client: its peer id at the host
        std::vector<Delivery> inbox_;
        std::vector<PeerId> closed_;
        std::map<PeerId, std::uint32_t> lastAt_;  // keeps each link in order
    };

    LoopbackNetwork* owner = nullptr;
    Options options;
    std::uint64_t rng = 1;
    std::unique_ptr<End> hostEnd;
    std::vector<std::unique_ptr<End>> clients;  // client i is peer i + 1 at the host

    std::uint32_t delay() {
        rng = rng * 6364136223846793005ULL + 1442695040888963407ULL;
        std::uint32_t jitter = options.jitterMs ? static_cast<std::uint32_t>((rng >> 33) % (options.jitterMs + 1)) : 0;
        return options.latencyMs + jitter;
    }

    // Sends from `from` to its `peer` (kHostPeer from a client, a client id from the host).
    void post(End& from, PeerId peer, TransportEvent e) {
        if (std::find(from.closed_.begin(), from.closed_.end(), peer) != from.closed_.end()) return;
        End* to = nullptr;
        if (from.isHost_) {
            if (peer == 0 || peer > clients.size()) return;
            to = clients[peer - 1].get();
            e.peer = kHostPeer;
        } else {
            to = hostEnd.get();
            e.peer = from.self_;
        }
        if (!to) return;
        std::uint32_t at = std::max(owner->now() + delay(), from.lastAt_[peer]);
        from.lastAt_[peer] = at;
        to->inbox_.push_back({at, std::move(e)});
    }
};

LoopbackNetwork::LoopbackNetwork(Options options) : impl_(std::make_unique<Impl>()) {
    impl_->owner = this;
    impl_->options = options;
    impl_->rng = options.seed;
}

LoopbackNetwork::~LoopbackNetwork() = default;

Transport& LoopbackNetwork::host() {
    if (!impl_->hostEnd) impl_->hostEnd = std::make_unique<Impl::End>(*impl_, true, kHostPeer);
    return *impl_->hostEnd;
}

Transport& LoopbackNetwork::connect() {
    host();
    const auto id = static_cast<PeerId>(impl_->clients.size() + 1);
    impl_->clients.push_back(std::make_unique<Impl::End>(*impl_, false, id));
    Impl::End& c = *impl_->clients.back();
    TransportEvent hello;
    hello.kind = TransportEvent::Kind::Connected;
    impl_->post(c, kHostPeer, hello);           // the host hears about the new client
    impl_->post(*impl_->hostEnd, id, hello);     // and the client about the host
    return c;
}

void LoopbackNetwork::advance(std::uint32_t ms) { now_ += ms; }

}  // namespace rts::net
