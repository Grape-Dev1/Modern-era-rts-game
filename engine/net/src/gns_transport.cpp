// Transport over GameNetworkingSockets (Valve's open-source version of Steam's networking).
// Reliable messages over UDP, with encryption, resends and optional fake lag and loss.

#include <steam/isteamnetworkingsockets.h>
#include <steam/isteamnetworkingutils.h>
#include <steam/steamnetworkingsockets.h>

#include <algorithm>
#include <map>
#include <mutex>

#include "rts/core/log.hpp"
#include "rts/net/transport.hpp"

namespace rts::net {

namespace {

class GnsTransport;
std::vector<GnsTransport*> gTransports;
bool gReady = false;

class GnsTransport final : public Transport {
public:
    GnsTransport() { gTransports.push_back(this); }
    ~GnsTransport() override {
        ISteamNetworkingSockets* api = SteamNetworkingSockets();
        for (auto& [conn, peer] : peers_) api->CloseConnection(conn, 0, "bye", true);
        if (listen_ != k_HSteamListenSocket_Invalid) api->CloseListenSocket(listen_);
        if (group_ != k_HSteamNetPollGroup_Invalid) api->DestroyPollGroup(group_);
        std::erase(gTransports, this);
    }

    bool listen(std::uint16_t port, std::string* error) {
        SteamNetworkingIPAddr addr;
        addr.Clear();
        addr.m_port = port;
        SteamNetworkingConfigValue_t opt;
        opt.SetPtr(k_ESteamNetworkingConfig_Callback_ConnectionStatusChanged, reinterpret_cast<void*>(&onStatus));
        listen_ = SteamNetworkingSockets()->CreateListenSocketIP(addr, 1, &opt);
        group_ = SteamNetworkingSockets()->CreatePollGroup();
        if (listen_ == k_HSteamListenSocket_Invalid || group_ == k_HSteamNetPollGroup_Invalid) {
            if (error) *error = "cannot listen on port " + std::to_string(port) + " (is another game using it?)";
            return false;
        }
        return true;
    }

    bool connect(const std::string& address, std::string* error) {
        SteamNetworkingIPAddr addr;
        addr.Clear();
        std::string text = address;
        if (text.find(':') == std::string::npos) text += ":" + std::to_string(kDefaultPort);
        if (!addr.ParseString(text.c_str())) {
            if (error) *error = "not an IP address: " + address;
            return false;
        }
        SteamNetworkingConfigValue_t opt;
        opt.SetPtr(k_ESteamNetworkingConfig_Callback_ConnectionStatusChanged, reinterpret_cast<void*>(&onStatus));
        HSteamNetConnection c = SteamNetworkingSockets()->ConnectByIPAddress(addr, 1, &opt);
        if (c == k_HSteamNetConnection_Invalid) {
            if (error) *error = "cannot connect to " + address;
            return false;
        }
        client_ = c;
        peers_[c] = kHostPeer;
        return true;
    }

    void send(PeerId peer, std::span<const std::byte> data) override {
        HSteamNetConnection c = connectionOf(peer);
        if (c == k_HSteamNetConnection_Invalid) return;
        SteamNetworkingSockets()->SendMessageToConnection(c, data.data(), static_cast<std::uint32_t>(data.size()),
                                                         k_nSteamNetworkingSend_ReliableNoNagle, nullptr);
    }

    void poll(std::vector<TransportEvent>& out) override {
        SteamNetworkingSockets()->RunCallbacks();  // fills events_ of every transport
        for (auto& e : events_) out.push_back(std::move(e));
        events_.clear();
        ISteamNetworkingMessage* msgs[64];
        for (;;) {
            int n = listen_ != k_HSteamListenSocket_Invalid ? SteamNetworkingSockets()->ReceiveMessagesOnPollGroup(group_, msgs, 64)
                    : client_ != k_HSteamNetConnection_Invalid ? SteamNetworkingSockets()->ReceiveMessagesOnConnection(client_, msgs, 64)
                                                               : 0;
            if (n <= 0) break;
            for (int i = 0; i < n; ++i) {
                auto it = peers_.find(msgs[i]->m_conn);
                if (it != peers_.end()) {
                    TransportEvent e;
                    e.kind = TransportEvent::Kind::Data;
                    e.peer = it->second;
                    const auto* p = static_cast<const std::byte*>(msgs[i]->m_pData);
                    e.data.assign(p, p + msgs[i]->m_cbSize);
                    out.push_back(std::move(e));
                }
                msgs[i]->Release();
            }
        }
    }

    void close(PeerId peer) override {
        HSteamNetConnection c = connectionOf(peer);
        if (c == k_HSteamNetConnection_Invalid) return;
        SteamNetworkingSockets()->CloseConnection(c, 0, "closed", true);  // linger: queued messages still go out
        peers_.erase(c);
        if (c == client_) client_ = k_HSteamNetConnection_Invalid;
    }

    int pingMs(PeerId peer) const override {
        HSteamNetConnection c = connectionOf(peer);
        if (c == k_HSteamNetConnection_Invalid) return -1;
        SteamNetConnectionRealTimeStatus_t st;
        if (SteamNetworkingSockets()->GetConnectionRealTimeStatus(c, &st, 0, nullptr) != k_EResultOK) return -1;
        return st.m_nPing;
    }

private:
    HSteamNetConnection connectionOf(PeerId peer) const {
        for (const auto& [c, p] : peers_)
            if (p == peer) return c;
        return k_HSteamNetConnection_Invalid;
    }

    void handle(SteamNetConnectionStatusChangedCallback_t* info) {
        ISteamNetworkingSockets* api = SteamNetworkingSockets();
        const HSteamNetConnection c = info->m_hConn;
        switch (info->m_info.m_eState) {
            case k_ESteamNetworkingConnectionState_Connecting:
                if (listen_ != k_HSteamListenSocket_Invalid && info->m_info.m_hListenSocket == listen_) {
                    if (api->AcceptConnection(c) != k_EResultOK) {
                        api->CloseConnection(c, 0, nullptr, false);
                        break;
                    }
                    api->SetConnectionPollGroup(c, group_);
                    peers_[c] = nextPeer_++;
                }
                break;
            case k_ESteamNetworkingConnectionState_Connected:
                if (auto it = peers_.find(c); it != peers_.end()) events_.push_back({TransportEvent::Kind::Connected, it->second, {}});
                break;
            case k_ESteamNetworkingConnectionState_ClosedByPeer:
            case k_ESteamNetworkingConnectionState_ProblemDetectedLocally:
                if (auto it = peers_.find(c); it != peers_.end()) {
                    events_.push_back({TransportEvent::Kind::Disconnected, it->second, {}});
                    peers_.erase(it);
                }
                if (c == client_) client_ = k_HSteamNetConnection_Invalid;
                api->CloseConnection(c, 0, nullptr, false);
                break;
            default: break;
        }
    }

    bool owns(SteamNetConnectionStatusChangedCallback_t* info) const {
        if (listen_ != k_HSteamListenSocket_Invalid && info->m_info.m_hListenSocket == listen_) return true;
        return peers_.count(info->m_hConn) > 0;
    }

    static void onStatus(SteamNetConnectionStatusChangedCallback_t* info) {
        for (GnsTransport* t : gTransports)
            if (t->owns(info)) {
                t->handle(info);
                return;
            }
    }

    HSteamListenSocket listen_ = k_HSteamListenSocket_Invalid;
    HSteamNetPollGroup group_ = k_HSteamNetPollGroup_Invalid;
    HSteamNetConnection client_ = k_HSteamNetConnection_Invalid;
    std::map<HSteamNetConnection, PeerId> peers_;
    PeerId nextPeer_ = 1;
    std::vector<TransportEvent> events_;
};

void debugOutput(ESteamNetworkingSocketsDebugOutputType type, const char* text) {
    if (type <= k_ESteamNetworkingSocketsDebugOutputType_Error) RTS_WARN("networking: {}", text);
}

}  // namespace

bool initGns(const GnsOptions& options, std::string* error) {
    if (!gReady) {
        SteamDatagramErrMsg err;
        if (!GameNetworkingSockets_Init(nullptr, err)) {
            if (error) *error = err;
            return false;
        }
        gReady = true;
        SteamNetworkingUtils()->SetDebugOutputFunction(k_ESteamNetworkingSocketsDebugOutputType_Error, debugOutput);
    }
    SteamNetworkingUtils()->SetGlobalConfigValueInt32(k_ESteamNetworkingConfig_FakePacketLag_Send, options.fakeLagMs);
    SteamNetworkingUtils()->SetGlobalConfigValueFloat(k_ESteamNetworkingConfig_FakePacketLoss_Send, options.fakeLossPercent);
    // Stay connected through long loading or a debugger pause.
    SteamNetworkingUtils()->SetGlobalConfigValueInt32(k_ESteamNetworkingConfig_TimeoutConnected, 20000);
    return true;
}

void shutdownGns() {
    if (!gReady) return;
    GameNetworkingSockets_Kill();
    gReady = false;
}

std::unique_ptr<Transport> gnsListen(std::uint16_t port, std::string* error) {
    if (!gReady && !initGns({}, error)) return nullptr;
    auto t = std::make_unique<GnsTransport>();
    if (!t->listen(port, error)) return nullptr;
    return t;
}

std::unique_ptr<Transport> gnsConnect(const std::string& address, std::string* error) {
    if (!gReady && !initGns({}, error)) return nullptr;
    auto t = std::make_unique<GnsTransport>();
    if (!t->connect(address, error)) return nullptr;
    return t;
}

}  // namespace rts::net
