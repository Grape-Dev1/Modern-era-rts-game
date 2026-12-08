#include "rts/net/report.hpp"

#include <cstdio>
#include <fstream>

#include "rts/sim/components.hpp"

namespace rts::net {

sim::Replay matchReplay(const Session& session, const std::vector<std::uint64_t>& checksums) {
    sim::Replay r;
    r.world = session.setup().world;
    r.scenario = session.setup().scenario;
    r.commands = session.executed();
    r.checksums = checksums;
    return r;
}

std::vector<std::string> writeDesyncReport(const Session& session, const sim::World& world,
                                           const std::vector<std::uint64_t>& checksums, const std::string& prefix) {
    std::vector<std::string> written;
    const std::string replayPath = prefix + ".rtsreplay";
    if (matchReplay(session, checksums).save(replayPath)) written.push_back(replayPath);

    const std::string dumpPath = prefix + ".txt";
    std::ofstream f(dumpPath);
    if (!f) return written;
    f << "Modern Era RTS desync report\n";
    f << "player slot " << int(session.localSlot()) << ", team " << int(session.localTeam()) << "\n";
    if (auto d = session.desync()) f << "desync found at tick " << d->tick << " between slots " << int(d->slotA) << " and " << int(d->slotB) << "\n";
    f << "world tick " << world.tick() << ", checksum " << std::hex << world.lastChecksum() << std::dec << "\n";
    for (sim::TeamId t = 0; t < 2; ++t) f << "team " << int(t) << " supply " << world.player(t).supplyWhole() << "\n";
    f << "\nid kind team x y hp\n";
    const auto& reg = world.registry();
    for (auto e : reg.view<const sim::UnitKind, const sim::Owner, const sim::Transform, const sim::Health>()) {
        const auto& tr = reg.get<const sim::Transform>(e);
        char line[160];
        std::snprintf(line, sizeof line, "%u %u %u %lld %lld %d\n", sim::World::idOf(e), unsigned(reg.get<const sim::UnitKind>(e).id),
                      unsigned(reg.get<const sim::Owner>(e).team), static_cast<long long>(tr.pos.x.raw()),
                      static_cast<long long>(tr.pos.y.raw()), reg.get<const sim::Health>(e).hp);
        f << line;
    }
    written.push_back(dumpPath);
    return written;
}

}  // namespace rts::net
