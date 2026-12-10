#include "rts/sim/replay.hpp"

#include <algorithm>
#include <fstream>
#include <iterator>

namespace rts::sim {

namespace {
constexpr std::uint32_t kMagic = 0x52535452;  // "RTSR"
}

std::vector<std::byte> Replay::serialize() const {
    ByteWriter w;
    w.u32(kMagic);
    w.u32(kVersion);
    w.u64(world.seed);
    w.i32(world.map.width);
    w.i32(world.map.height);
    w.fixed(world.map.cellSize);
    w.u64(world.map.seed);
    w.fixed(world.map.seaLevel);
    w.u8(static_cast<std::uint8_t>(world.map.preset));
    w.u32(static_cast<std::uint32_t>(std::min<std::size_t>(world.map.name.size(), 64)));
    for (std::size_t i = 0; i < world.map.name.size() && i < 64; ++i) w.u8(static_cast<std::uint8_t>(world.map.name[i]));
    w.u64(world.map.fieldHash);
    w.u32(world.teams);
    w.u32(scenario.unitsPerTeam);
    w.u64(scenario.seed);
    w.u8(static_cast<std::uint8_t>(scenario.mode));
    w.u8(scenario.computerTeams);
    w.u8(static_cast<std::uint8_t>(scenario.difficulty));
    for (Nation n : scenario.nations) w.u8(static_cast<std::uint8_t>(n));
    for (std::uint8_t a : scenario.alliances) w.u8(a);
    w.u32(static_cast<std::uint32_t>(commands.size()));
    for (const auto& c : commands) writeCommand(w, c);
    w.u32(static_cast<std::uint32_t>(checksums.size()));
    for (std::uint64_t c : checksums) w.u64(c);
    return w.bytes();
}

std::optional<Replay> Replay::deserialize(const std::vector<std::byte>& bytes) {
    ByteReader r(bytes);
    if (r.u32() != kMagic || r.u32() != kVersion) return std::nullopt;
    Replay rp;
    rp.world.seed = r.u64();
    rp.world.map.width = r.i32();
    rp.world.map.height = r.i32();
    rp.world.map.cellSize = r.fixed();
    rp.world.map.seed = r.u64();
    rp.world.map.seaLevel = r.fixed();
    rp.world.map.preset = static_cast<MapPreset>(r.u8());
    const std::uint32_t nameLength = r.u32();
    if (nameLength > 64) return std::nullopt;
    for (std::uint32_t i = 0; i < nameLength; ++i) rp.world.map.name.push_back(static_cast<char>(r.u8()));
    rp.world.map.fieldHash = r.u64();
    rp.world.teams = r.u32();
    rp.scenario.unitsPerTeam = r.u32();
    rp.scenario.seed = r.u64();
    rp.scenario.mode = static_cast<ScenarioMode>(r.u8());
    rp.scenario.computerTeams = r.u8();
    rp.scenario.difficulty = static_cast<AiDifficulty>(r.u8());
    bool nationsOk = true;
    for (Nation& n : rp.scenario.nations) {
        std::uint8_t v = r.u8();
        nationsOk = nationsOk && v < kNationCount;
        n = static_cast<Nation>(v);
    }
    for (std::uint8_t& a : rp.scenario.alliances) a = r.u8();
    if (!r.ok() || rp.world.map.width <= 0 || rp.world.map.height <= 0 || rp.world.map.width > 4096 ||
        rp.world.map.height > 4096 || rp.world.teams == 0 || rp.world.teams > 8 ||
        static_cast<std::uint8_t>(rp.scenario.mode) > 2 || static_cast<std::uint8_t>(rp.world.map.preset) > 3 ||
        static_cast<std::uint8_t>(rp.scenario.difficulty) > 4 || !nationsOk)
        return std::nullopt;
    std::uint32_t n = r.u32();
    for (std::uint32_t i = 0; i < n && r.ok(); ++i) {
        Command c;
        if (!readCommand(r, c)) return std::nullopt;
        rp.commands.push_back(std::move(c));
    }
    std::uint32_t m = r.u32();
    if (!r.ok() || m > 100'000'000u) return std::nullopt;
    rp.checksums.reserve(m);
    for (std::uint32_t i = 0; i < m && r.ok(); ++i) rp.checksums.push_back(r.u64());
    if (!r.ok()) return std::nullopt;
    return rp;
}

bool Replay::save(const std::string& path) const {
    std::ofstream f(path, std::ios::binary);
    if (!f) return false;
    auto bytes = serialize();
    f.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    return static_cast<bool>(f);
}

std::optional<Replay> Replay::load(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return std::nullopt;
    std::vector<char> raw((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    std::vector<std::byte> bytes(raw.size());
    for (std::size_t i = 0; i < raw.size(); ++i) bytes[i] = static_cast<std::byte>(raw[i]);
    return deserialize(bytes);
}

VerifyResult verifyReplay(const Replay& replay) {
    World world(replay.world);
    spawnScenario(world, replay.scenario);
    for (const auto& c : replay.commands) world.schedule(c);

    VerifyResult result;
    for (std::uint64_t expected : replay.checksums) {
        world.step();
        ++result.ticks;
        if (world.lastChecksum() != expected) {
            result.ok = false;
            result.firstMismatchTick = world.tick() - 1;
            return result;
        }
    }
    return result;
}

}  // namespace rts::sim
