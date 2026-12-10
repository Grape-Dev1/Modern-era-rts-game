#pragma once

#include <cstdint>
#include <string>

#include "rts/sim/scenario.hpp"
#include "rts/sim/world.hpp"

namespace rts {

struct NetplayOptions {
    enum class Mode { Local, Host, Join } mode = Mode::Local;
    std::uint32_t players = 2;
    std::string joinAddress;
    std::uint16_t port = 27450;
    int lagMs = 0;
    float lossPercent = 0;
    std::uint32_t delayTurns = 0;  // 0: chosen from ping
    bool bots = true;
    std::uint32_t ticks = 36000;
    int timeoutSeconds = 1800;
    std::string recordPath;
    std::string assetDir;
    sim::WorldConfig world;
    sim::ScenarioDesc scenario;
};

int runNetplay(const NetplayOptions& options);

}  // namespace rts
