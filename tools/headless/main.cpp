// Headless simulation runner: soak tests, benchmarks and replay verification.
//
//   rts_headless [--ticks N] [--units N] [--seed S] [--record FILE]
//   rts_headless --skirmish [--difficulty easy|normal|hard|brutal] [--map valley|harbor|random] [--ticks N] ...
//   rts_headless --verify FILE
//   rts_headless --skirmish --netplay N [--net-lag MS] [--net-loss PCT] [--net-delay TURNS] ...
//   rts_headless --skirmish --host [--players N] [--port P]  |  --join ADDRESS
//
// --skirmish plays a full match between two computer players and stops when one wins.
// --airshow plays the small air battle scenario (jets and helicopters against armour and anti-air).

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <optional>
#include <string>

#include "netplay.hpp"
#include "rts/core/log.hpp"
#include "rts/sim/replay.hpp"
#include "rts/sim/scenario.hpp"
#include "rts/sim/world.hpp"

using namespace rts;
using namespace rts::sim;

namespace {

// The assets folder: --assets, else next to the executable, else the source tree's.
std::string findAssets(const char* argv0, const std::string& given) {
    if (!given.empty()) return given;
    std::string exe = argv0;
    auto slash = exe.find_last_of("/\\");
    std::string dir = (slash == std::string::npos ? std::string(".") : exe.substr(0, slash)) + "/assets";
    if (std::ifstream(dir + "/maps/fulda_gap.rtsmap").good()) return dir;
#ifdef RTS_SOURCE_ASSET_DIR
    return RTS_SOURCE_ASSET_DIR;
#else
    return dir;
#endif
}

}  // namespace

int main(int argc, char** argv) {
    log::init();
    std::uint32_t ticks = 1200;
    std::uint32_t units = 500;
    std::uint64_t seed = 1;
    std::string recordPath, verifyPath;
    bool skirmish = false;
    bool airshow = false;
    std::array<Nation, World::kMaxTeams> nations{};
    std::uint32_t teams = 2;
    std::optional<std::array<std::uint8_t, World::kMaxTeams>> alliances;
    std::string mapName;
    std::string assetDir;
    AiDifficulty difficulty = AiDifficulty::Normal;
    MapPreset preset = MapPreset::IronValley;
    std::optional<NetplayOptions> net;
    auto netOpts = [&]() -> NetplayOptions& {
        if (!net) net.emplace();
        return *net;
    };

    for (int i = 1; i < argc; ++i) {
        auto arg = [&](const char* name) { return std::strcmp(argv[i], name) == 0 && i + 1 < argc; };
        if (arg("--ticks")) ticks = static_cast<std::uint32_t>(std::strtoul(argv[++i], nullptr, 10));
        else if (arg("--units")) units = static_cast<std::uint32_t>(std::strtoul(argv[++i], nullptr, 10));
        else if (arg("--seed")) seed = std::strtoull(argv[++i], nullptr, 10);
        else if (arg("--record")) recordPath = argv[++i];
        else if (arg("--verify")) verifyPath = argv[++i];
        else if (std::strcmp(argv[i], "--skirmish") == 0) skirmish = true;
        else if (arg("--netplay")) {
            netOpts().mode = NetplayOptions::Mode::Local;
            net->players = static_cast<std::uint32_t>(std::strtoul(argv[++i], nullptr, 10));
        } else if (std::strcmp(argv[i], "--host") == 0) netOpts().mode = NetplayOptions::Mode::Host;
        else if (arg("--join")) {
            netOpts().mode = NetplayOptions::Mode::Join;
            net->joinAddress = argv[++i];
        } else if (arg("--players")) netOpts().players = static_cast<std::uint32_t>(std::strtoul(argv[++i], nullptr, 10));
        else if (arg("--port")) netOpts().port = static_cast<std::uint16_t>(std::strtoul(argv[++i], nullptr, 10));
        else if (arg("--net-lag")) netOpts().lagMs = std::atoi(argv[++i]);
        else if (arg("--net-loss")) netOpts().lossPercent = static_cast<float>(std::atof(argv[++i]));
        else if (arg("--net-delay")) netOpts().delayTurns = static_cast<std::uint32_t>(std::strtoul(argv[++i], nullptr, 10));
        else if (std::strcmp(argv[i], "--no-bot") == 0) netOpts().bots = false;
        else if (std::strcmp(argv[i], "--airshow") == 0) airshow = true;
        else if (arg("--nations")) {
            // --nations vantor,varkov,...: team 0, team 1, ... (the last one repeats)
            std::string v = argv[++i];
            Nation last = Nation::Varkov;
            std::size_t pos = 0;
            for (std::uint32_t t = 0; t < World::kMaxTeams; ++t) {
                if (pos <= v.size()) {
                    auto comma = v.find(',', pos);
                    std::string n = v.substr(pos, comma == std::string::npos ? std::string::npos : comma - pos);
                    last = n == "vantor" ? Nation::Vantor : Nation::Varkov;
                    pos = comma == std::string::npos ? v.size() + 1 : comma + 1;
                }
                nations[t] = last;
            }
        } else if (arg("--teams")) {
            teams = static_cast<std::uint32_t>(std::strtoul(argv[++i], nullptr, 10));
        } else if (arg("--alliances")) {
            // --alliances 0,0,1,1: the side of each team
            std::array<std::uint8_t, World::kMaxTeams> a{0, 1, 2, 3, 4, 5, 6, 7};
            std::string v = argv[++i];
            std::uint32_t t = 0;
            for (std::size_t pos = 0; pos < v.size() && t < World::kMaxTeams; ++t) {
                a[t] = static_cast<std::uint8_t>(std::strtoul(v.c_str() + pos, nullptr, 10));
                auto comma = v.find(',', pos);
                if (comma == std::string::npos) break;
                pos = comma + 1;
            }
            alliances = a;
        } else if (arg("--assets")) {
            assetDir = argv[++i];
        }
        else if (arg("--difficulty")) {
            std::string d = argv[++i];
            difficulty = d == "easy" ? AiDifficulty::Easy : d == "hard" ? AiDifficulty::Hard : d == "brutal" ? AiDifficulty::Brutal : AiDifficulty::Normal;
        } else if (arg("--map")) {
            const char* m = argv[++i];
            preset = std::strcmp(m, "random") == 0   ? MapPreset::Random
                     : std::strcmp(m, "harbor") == 0 ? MapPreset::HarborPoint
                     : std::strcmp(m, "valley") == 0 ? MapPreset::IronValley
                                                      : MapPreset::Imported;
            if (preset == MapPreset::Imported) mapName = std::strcmp(m, "fulda") == 0 ? "fulda_gap" : m;
        }
        else {
            std::fprintf(stderr,
                         "usage: %s [--skirmish [--difficulty D] [--map valley|harbor|fulda|random] [--teams N] [--alliances 0,0,1,1] [--nations A,B,...] [--assets DIR] | --airshow] [--ticks N] [--units N] [--seed S] [--record FILE] | --verify FILE\n"
                         "       network: --skirmish (--netplay N | --host [--players N] | --join ADDRESS) [--port P] [--net-lag MS] [--net-loss PCT] [--net-delay TURNS] [--no-bot]\n",
                         argv[0]);
            return 2;
        }
    }

    if (!verifyPath.empty()) {
        auto replay = Replay::load(verifyPath);
        if (!replay) {
            RTS_ERROR("could not read replay {}", verifyPath);
            return 1;
        }
        std::string mapError;
        if (!resolveMap(replay->world.map, findAssets(argv[0], assetDir), &mapError)) {
            RTS_ERROR("replay map: {}", mapError);
            return 1;
        }
        VerifyResult r = verifyReplay(*replay);
        if (!r.ok) {
            RTS_ERROR("DESYNC at tick {} (of {})", r.firstMismatchTick, replay->checksums.size());
            return 1;
        }
        RTS_INFO("replay OK: {} ticks match", r.ticks);
        return 0;
    }

    WorldConfig config;
    config.seed = seed;
    config.map.seed = seed;
    ScenarioDesc scenario{units, seed + 1};
    if (skirmish) {
        config.map.preset = preset;
        config.map.name = mapName;
        teams = std::clamp<std::uint32_t>(teams, 2, World::kMaxTeams);
        config.teams = teams;
        scenario.mode = ScenarioMode::Skirmish;
        scenario.computerTeams = static_cast<std::uint8_t>((1u << teams) - 1u);  // every side played by the computer
        scenario.difficulty = difficulty;
        scenario.nations = nations;
        // More than two teams: half against half unless --alliances says otherwise.
        for (std::uint32_t t = 0; t < World::kMaxTeams; ++t)
            scenario.alliances[t] = alliances ? (*alliances)[t] : static_cast<std::uint8_t>(teams > 2 ? (t < teams / 2 ? 0 : 1) : t);
    } else if (airshow) {
        scenario.mode = ScenarioMode::AirShow;
    }
    std::string mapError;
    if (!resolveMap(config.map, findAssets(argv[0], assetDir), &mapError)) {
        RTS_ERROR("map: {}", mapError);
        return 1;
    }
    if (net) {
        net->assetDir = findAssets(argv[0], assetDir);
        if (!skirmish) {
            RTS_ERROR("network play needs --skirmish");
            return 2;
        }
        scenario.computerTeams = 0;  // the host gives teams nobody plays to the computer
        net->world = config;
        net->scenario = scenario;
        net->ticks = ticks;
        net->recordPath = recordPath;
        if (net->mode == NetplayOptions::Mode::Local && (net->players < 1 || net->players > 8)) {
            RTS_ERROR("--netplay takes 1 to 8 players");
            return 2;
        }
        return runNetplay(*net);
    }

    World world(config);
    spawnScenario(world, scenario);
    ScriptedOrders orders(seed + 2);
    ReplayRecorder recorder(config, scenario);

    std::uint64_t shots = 0, hits = 0, deaths = 0;
    std::uint64_t behaviorTicks[6] = {};  // soldier-ticks spent in each Behavior
    auto start = std::chrono::steady_clock::now();
    for (std::uint32_t t = 0; t < ticks; ++t) {
        if (!skirmish && !airshow) {
            for (auto& c : orders.generate(world)) {
                recorder.recordCommand(c);
                world.schedule(std::move(c));
            }
        }
        world.step();
        recorder.recordTick(world.lastChecksum());
        for (const SimEvent& ev : world.events()) {
            if (ev.type == SimEvent::Type::Fire) ++shots;
            if (ev.type == SimEvent::Type::Impact && ev.hit) ++hits;
            if (ev.type == SimEvent::Type::Death) ++deaths;
        }
        for (auto e : world.registry().view<const Soldier>()) ++behaviorTicks[static_cast<std::size_t>(world.registry().get<const Soldier>(e).behavior) % 6];
        if (skirmish && world.winner() != World::kNoWinner) {
            ticks = t + 1;
            break;
        }
        if (skirmish && t % 2400 == 0) {
            std::uint32_t n[2] = {0, 0}, b[2] = {0, 0};
            for (auto e : world.registry().view<const Owner, const Health>())
                ++(world.registry().all_of<Building>(e) ? b : n)[world.alliance(world.registry().get<const Owner>(e).team) % 2];
            RTS_INFO("  {:>4}s: supply {} vs {}, units {} vs {}, buildings {} vs {}", t / 20, world.player(0).supplyWhole(),
                     world.player(1).supplyWhole(), n[0], n[1], b[0], b[1]);
        }
    }
    double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();

    RTS_INFO("{} units x {} ticks in {:.1f} ms ({:.3f} ms/tick), final checksum {:016x}", units * 2, ticks, ms, ms / ticks,
             world.lastChecksum());
    std::uint32_t alive[2] = {0, 0};
    for (auto e : world.registry().view<const Owner, const Health>()) ++alive[world.alliance(world.registry().get<const Owner>(e).team) % 2];
    RTS_INFO("combat: {} shots, {} direct hits, {} units destroyed; survivors {} vs {}", shots, hits, deaths, alive[0], alive[1]);
    std::uint64_t soldierTicks = 0;
    for (auto n : behaviorTicks) soldierTicks += n;
    auto pct = [&](std::size_t i) { return soldierTicks ? 100.0 * static_cast<double>(behaviorTicks[i]) / static_cast<double>(soldierTicks) : 0.0; };
    if (skirmish) {
        if (world.winner() != World::kNoWinner)
            RTS_INFO("skirmish: side {} won after {}:{:02}", world.winner(), ticks / 20 / 60, ticks / 20 % 60);
        else
            RTS_INFO("skirmish: no winner after {} ticks", ticks);
    }
    RTS_INFO("soldier time: orders {:.1f}%, to cover {:.1f}%, in cover {:.1f}%, prone {:.1f}%, retreat {:.1f}%, waiting {:.1f}%", pct(0),
             pct(1), pct(2), pct(3), pct(4), pct(5));
    if (!recordPath.empty()) {
        if (!recorder.replay().save(recordPath)) {
            RTS_ERROR("could not write {}", recordPath);
            return 1;
        }
        RTS_INFO("replay written to {}", recordPath);
    }
    return 0;
}
