#include "rts/net/protocol.hpp"

#include "rts/sim/replay.hpp"

namespace rts::net {

namespace {

using sim::ByteReader;
using sim::ByteWriter;

constexpr std::uint32_t kMaxString = 64;
constexpr std::uint32_t kMaxCommands = 4096;
constexpr std::uint32_t kMaxSlots = 16;

void str(ByteWriter& w, const std::string& s) {
    const auto n = static_cast<std::uint32_t>(std::min<std::size_t>(s.size(), kMaxString));
    w.u32(n);
    for (std::uint32_t i = 0; i < n; ++i) w.u8(static_cast<std::uint8_t>(s[i]));
}
std::string str(ByteReader& r) {
    std::uint32_t n = r.u32();
    if (n > kMaxString) n = 0;
    std::string s;
    for (std::uint32_t i = 0; i < n && r.ok(); ++i) s.push_back(static_cast<char>(r.u8()));
    return s;
}

void slots(ByteWriter& w, const std::vector<PlayerSlot>& v) {
    w.u32(static_cast<std::uint32_t>(v.size()));
    for (const PlayerSlot& s : v) {
        str(w, s.name);
        w.u8(s.team);
        w.u8(static_cast<std::uint8_t>(s.nation));
    }
}
bool slots(ByteReader& r, std::vector<PlayerSlot>& v) {
    std::uint32_t n = r.u32();
    if (n > kMaxSlots) return false;
    v.resize(n);
    for (PlayerSlot& s : v) {
        s.name = str(r);
        s.team = r.u8();
        std::uint8_t nation = r.u8();
        if (nation >= sim::kNationCount) return false;
        s.nation = static_cast<sim::Nation>(nation);
    }
    return r.ok();
}

void commands(ByteWriter& w, const std::vector<sim::Command>& v) {
    w.u32(static_cast<std::uint32_t>(v.size()));
    for (const auto& c : v) sim::writeCommand(w, c);
}
bool commands(ByteReader& r, std::vector<sim::Command>& v) {
    std::uint32_t n = r.u32();
    if (n > kMaxCommands) return false;
    v.resize(n);
    for (auto& c : v)
        if (!sim::readCommand(r, c)) return false;
    return r.ok();
}

void setup(ByteWriter& w, const MatchSetup& s) {
    sim::Replay header;  // the replay header already describes a whole match setup
    header.world = s.world;
    header.scenario = s.scenario;
    const auto blob = header.serialize();
    w.u32(static_cast<std::uint32_t>(blob.size()));
    for (std::byte b : blob) w.u8(static_cast<std::uint8_t>(b));
    w.u32(s.turnTicks);
    w.u32(s.delayTurns);
    slots(w, s.slots);
}
bool setup(ByteReader& r, MatchSetup& s) {
    std::uint32_t n = r.u32();
    if (n > 4096) return false;
    std::vector<std::byte> blob(n);
    for (auto& b : blob) b = static_cast<std::byte>(r.u8());
    if (!r.ok()) return false;
    auto header = sim::Replay::deserialize(blob);
    if (!header) return false;
    s.world = header->world;
    s.scenario = header->scenario;
    s.turnTicks = r.u32();
    s.delayTurns = r.u32();
    if (s.turnTicks == 0 || s.turnTicks > 20 || s.delayTurns > 100) return false;
    return slots(r, s.slots);
}

enum class Tag : std::uint8_t { Hello = 1, Welcome, Reject, Lobby, Start, Commands, Turn, Checksum, Desync, Bye, Choose };

}  // namespace

std::vector<std::byte> encode(const Message& m) {
    ByteWriter w;
    std::visit(
        [&](const auto& v) {
            using T = std::decay_t<decltype(v)>;
            if constexpr (std::is_same_v<T, msg::Hello>) {
                w.u8(static_cast<std::uint8_t>(Tag::Hello));
                w.u32(v.version);
                str(w, v.name);
                w.u8(static_cast<std::uint8_t>(v.nation));
            } else if constexpr (std::is_same_v<T, msg::Welcome>) {
                w.u8(static_cast<std::uint8_t>(Tag::Welcome));
                w.u8(v.slot);
            } else if constexpr (std::is_same_v<T, msg::Reject>) {
                w.u8(static_cast<std::uint8_t>(Tag::Reject));
                str(w, v.reason);
            } else if constexpr (std::is_same_v<T, msg::Lobby>) {
                w.u8(static_cast<std::uint8_t>(Tag::Lobby));
                setup(w, v.setup);
                w.u8(v.you);
            } else if constexpr (std::is_same_v<T, msg::Start>) {
                w.u8(static_cast<std::uint8_t>(Tag::Start));
                setup(w, v.setup);
            } else if constexpr (std::is_same_v<T, msg::Commands>) {
                w.u8(static_cast<std::uint8_t>(Tag::Commands));
                w.u32(v.turn);
                commands(w, v.commands);
            } else if constexpr (std::is_same_v<T, msg::Turn>) {
                w.u8(static_cast<std::uint8_t>(Tag::Turn));
                w.u32(v.turn);
                commands(w, v.commands);
            } else if constexpr (std::is_same_v<T, msg::Checksum>) {
                w.u8(static_cast<std::uint8_t>(Tag::Checksum));
                w.u32(v.tick);
                w.u64(v.value);
            } else if constexpr (std::is_same_v<T, msg::Desync>) {
                w.u8(static_cast<std::uint8_t>(Tag::Desync));
                w.u32(v.tick);
                w.u8(v.slotA);
                w.u8(v.slotB);
            } else if constexpr (std::is_same_v<T, msg::Bye>) {
                w.u8(static_cast<std::uint8_t>(Tag::Bye));
                w.u32(v.tick);
                w.u64(v.finalChecksum);
            } else if constexpr (std::is_same_v<T, msg::Choose>) {
                w.u8(static_cast<std::uint8_t>(Tag::Choose));
                w.u8(v.team);
                w.u8(static_cast<std::uint8_t>(v.nation));
            }
        },
        m);
    return w.bytes();
}

std::optional<Message> decode(std::span<const std::byte> bytes) {
    ByteReader r(bytes);
    const auto tag = static_cast<Tag>(r.u8());
    std::optional<Message> out;
    switch (tag) {
        case Tag::Hello: {
            msg::Hello m;
            m.version = r.u32();
            m.name = str(r);
            std::uint8_t n = r.u8();
            if (n >= sim::kNationCount) return std::nullopt;
            m.nation = static_cast<sim::Nation>(n);
            out = m;
            break;
        }
        case Tag::Welcome: out = msg::Welcome{r.u8()}; break;
        case Tag::Reject: out = msg::Reject{str(r)}; break;
        case Tag::Lobby: {
            msg::Lobby m;
            if (!setup(r, m.setup)) return std::nullopt;
            m.you = r.u8();
            out = m;
            break;
        }
        case Tag::Start: {
            msg::Start m;
            if (!setup(r, m.setup)) return std::nullopt;
            out = m;
            break;
        }
        case Tag::Commands: {
            msg::Commands m;
            m.turn = r.u32();
            if (!commands(r, m.commands)) return std::nullopt;
            out = m;
            break;
        }
        case Tag::Turn: {
            msg::Turn m;
            m.turn = r.u32();
            if (!commands(r, m.commands)) return std::nullopt;
            out = m;
            break;
        }
        case Tag::Checksum: {
            msg::Checksum m;
            m.tick = r.u32();
            m.value = r.u64();
            out = m;
            break;
        }
        case Tag::Desync: {
            msg::Desync m;
            m.tick = r.u32();
            m.slotA = r.u8();
            m.slotB = r.u8();
            out = m;
            break;
        }
        case Tag::Bye: {
            msg::Bye m;
            m.tick = r.u32();
            m.finalChecksum = r.u64();
            out = m;
            break;
        }
        case Tag::Choose: {
            msg::Choose m;
            m.team = r.u8();
            std::uint8_t n = r.u8();
            if (n >= sim::kNationCount) return std::nullopt;
            m.nation = static_cast<sim::Nation>(n);
            out = m;
            break;
        }
        default: return std::nullopt;
    }
    if (!r.ok() || !r.atEnd()) return std::nullopt;
    return out;
}

}  // namespace rts::net
