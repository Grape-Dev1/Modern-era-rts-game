#include "rts/sim/command.hpp"

namespace rts::sim {

void writeCommand(ByteWriter& w, const Command& c) {
    w.u32(c.tick);
    w.u8(c.player);
    w.u8(static_cast<std::uint8_t>(c.type));
    w.fixed(c.target.x);
    w.fixed(c.target.y);
    w.u32(c.targetUnit);
    w.u8(c.param);
    w.u32(static_cast<std::uint32_t>(c.units.size()));
    for (std::uint32_t id : c.units) w.u32(id);
}

bool readCommand(ByteReader& r, Command& out) {
    out.tick = r.u32();
    out.player = r.u8();
    out.type = static_cast<CommandType>(r.u8());
    out.target.x = r.fixed();
    out.target.y = r.fixed();
    out.targetUnit = r.u32();
    out.param = r.u8();
    std::uint32_t n = r.u32();
    if (!r.ok() || n > 100000 || out.type < CommandType::Move || out.type > CommandType::CancelTrain) return false;
    out.units.resize(n);
    for (auto& id : out.units) id = r.u32();
    return r.ok();
}

}  // namespace rts::sim
