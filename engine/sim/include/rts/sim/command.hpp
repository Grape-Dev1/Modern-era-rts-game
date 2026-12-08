#pragma once

// Commands are the only way to change the simulation from outside. Local input,
// network peers and replays all produce the same Command stream.

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "rts/core/fixed.hpp"

namespace rts::sim {

enum class CommandType : std::uint8_t {
    Move = 1,
    Stop = 2,
    AttackMove = 3,    // move, but stop to fight anything met on the way
    Attack = 4,        // chase and destroy `targetUnit`
    AttackGround = 5,  // fire at `target` (artillery barrages)
    SetAutonomy = 6,   // `param` = Autonomy for all of the player's units
    SetStance = 7,     // `param` = Stance for `units`
    Build = 8,         // place a building of kind `param` centred on `target`
    Train = 9,         // queue unit kind `param` at the buildings in `units`
    SetRally = 10,     // new units from the buildings in `units` gather at `target`
    CancelTrain = 11,  // drop the last queued unit at the buildings in `units`, with a refund
    Board = 12,        // infantry in `units` climb into the transport `targetUnit`
    Unload = 13,       // transports in `units` fly to `target` and set their passengers down
};

struct Command {
    std::uint32_t tick = 0;      // simulation tick that executes it
    std::uint8_t player = 0;     // issuing player (team)
    CommandType type = CommandType::Move;
    FVec2 target;
    std::uint32_t targetUnit = 0xFFFFFFFFu;  // entity id for Attack
    std::uint8_t param = 0;                  // SetAutonomy / SetStance value, Build / Train kind
    std::vector<std::uint32_t> units;  // entity ids

    bool operator==(const Command&) const = default;
};

// Little-endian binary encoding, shared by replays and (later) the network layer.
class ByteWriter {
public:
    void u8(std::uint8_t v) { bytes_.push_back(static_cast<std::byte>(v)); }
    void u32(std::uint32_t v) { for (int i = 0; i < 4; ++i) u8(static_cast<std::uint8_t>(v >> (i * 8))); }
    void u64(std::uint64_t v) { for (int i = 0; i < 8; ++i) u8(static_cast<std::uint8_t>(v >> (i * 8))); }
    void i32(std::int32_t v) { u32(static_cast<std::uint32_t>(v)); }
    void i64(std::int64_t v) { u64(static_cast<std::uint64_t>(v)); }
    void fixed(Fixed v) { i64(v.raw()); }
    const std::vector<std::byte>& bytes() const { return bytes_; }

private:
    std::vector<std::byte> bytes_;
};

class ByteReader {
public:
    explicit ByteReader(std::span<const std::byte> data) : data_(data) {}
    bool ok() const { return ok_; }
    bool atEnd() const { return pos_ >= data_.size(); }
    std::uint8_t u8() {
        if (pos_ >= data_.size()) { ok_ = false; return 0; }
        return static_cast<std::uint8_t>(data_[pos_++]);
    }
    std::uint32_t u32() { std::uint32_t v = 0; for (int i = 0; i < 4; ++i) v |= static_cast<std::uint32_t>(u8()) << (i * 8); return v; }
    std::uint64_t u64() { std::uint64_t v = 0; for (int i = 0; i < 8; ++i) v |= static_cast<std::uint64_t>(u8()) << (i * 8); return v; }
    std::int32_t i32() { return static_cast<std::int32_t>(u32()); }
    std::int64_t i64() { return static_cast<std::int64_t>(u64()); }
    Fixed fixed() { return Fixed::fromRaw(i64()); }

private:
    std::span<const std::byte> data_;
    std::size_t pos_ = 0;
    bool ok_ = true;
};

void writeCommand(ByteWriter& w, const Command& c);
bool readCommand(ByteReader& r, Command& out);

}  // namespace rts::sim
